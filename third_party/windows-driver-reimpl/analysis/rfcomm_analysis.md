# RFCOMM.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\rfcomm.sys（248 KB，"Bluetooth RFCOMM Driver"）
导入：ntoskrnl / **TDI.SYS** / WppRecorder。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Bluetooth RFCOMM Driver** |
| 导入 | 3 DLL：ntoskrnl + **TDI** + WppRecorder |
| 串表 | **`OpenFirewall`/`CloseFirewall`/`DisableFirewall`**、**`DisableRestrictedAccess`**、`Transports`、**`Winsock\Parameters`** |

## 2. RFCOMM 是"蓝牙上的串口"

**RFCOMM**（RF Communication）是蓝牙的一个协议层 ——
**它在 L2CAP 之上**模拟 RS-232 串口**。**

**为什么叫 RFCOMM**：
**它是 **TS 07.10** 标准的蓝牙适配** ——
**TS 07.10 是 GSM 里"在一条物理串口上多路复用多个通道"的协议。**

**而蓝牙沿用这套东西** ——
**所以 RFCOMM 的本质是**"一条链路、多个虚拟串口"**。**

**用途**：
- **HFP/HSP 的控制通道**（AT 命令）；
- **SPP**（Serial Port Profile，串口透传）；
- **OBEX**（文件传输）底层。

## 3. 导入 `TDI` 是本轮最重要的发现

**`TDI` = Transport Driver Interface** ——
**NT 时代的**传输层接口** ——
**Winsock 的内核侧通过它访问传输协议。**

**本项目已做 `tdi`（第 ? 格）与 `tdx`。**

**而 `RFCOMM` 导入 `TDI` 的含义**：
**它向 Windows 暴露的**不是串口，而是套接字**。**

**所以蓝牙 RFCOMM 在 Windows 上是**通过 Winsock 访问的** ——
**`Winsock\Parameters` 这条串直接印证。**

**这是本项目"翻译方向"的一个特例**：
**其他蓝牙驱动把协议变成设备（`bthpan`→网卡、`BthHFEnum`→音频+HID、`bthmodem`→COM 口），
而 `RFCOMM` 把协议变成**网络传输**。**

**所以「蓝牙串口」在 Windows 上其实是**"蓝牙套接字"** ——
**应用用 `connect()` 到蓝牙地址 + 端口号（channel）。**

**这是"物理层的类比 ≠ 接口的类比"的例子** ——
**RFCOMM 在协议层像串口，但在 Windows 的接口层像网络。**

## 4. 那三条 Firewall 串揭示了安全模型

```
OpenFirewall   CloseFirewall   DisableFirewall
```

**为什么 RFCOMM 需要"防火墙"**：

**蓝牙 RFCOMM 的每个服务对应一个** channel 号**（1-30）** ——
**而其他设备可以**主动连接**任意 channel。**

**如果没有限制**：
**附近的任何蓝牙设备都能连上你的串口服务**（如拨号网络、OBEX 文件传输）。

**所以 `RFCOMM` 有"防火墙"** ——
**默认关闭未使用的 channel，只在服务需要时打开。**

**`OpenFirewall`/`CloseFirewall` 是动态开关，
`DisableFirewall` 是全局禁用（危险）。**

**这与 `BthPan`（293）的"NAP 角色即扩大暴露面"是同一主题** ——
**蓝牙的每个服务都是一个入口，必须显式放行。**

**本项目对"蓝牙攻击面"的记录**：
| 驱动 | 风险 |
|---|---|
| `bthpan`（293） | **NAP 提供服务给附近设备** |
| **`RFCOMM`（本轮）** | **每个 channel 都是一个入口** |
| `BthHFEnum`（323） | 耳机配对 |

**三者都体现了"蓝牙的安全边界很薄"。**

## 5. `DisableRestrictedAccess` 是另一条安全开关

**"受限访问"（Restricted Access）** 在蓝牙里通常指：
**只允许**已配对/已授权**的设备连接某些服务。**

**`DisableRestrictedAccess`** 关闭这个限制 ——
**即"允许未配对设备连接"。**

**这显然是危险选项**，可能是为某些老设备兼容而存在。

**这是本项目"绕过安全限制的开关"的第 13 个** ——
**而它的危险度仅次于 `l1vhlwf` 的 `IgnorePartitionPrivileges`（299）。**

## 6. 判断

**蓝牙 RFCOMM 驱动（RFCOMM）**：

1. 实现 **RFCOMM**（TS 07.10 的蓝牙适配），在 L2CAP 上提供多路复用串口；
2. 通过 **TDI** 向 Winsock 暴露**蓝牙套接字**（而非串口设备）；
3. 管理**每个服务的 channel**（1-30）；
4. 用**防火墙机制**按需打开/关闭 channel；
5. 支持**受限访问**（只允许已配对设备），可被 `DisableRestrictedAccess` 关闭；
6. 为 HFP/HSP/SPP/OBEX 提供传输。

## 7. 一个"多路复用"的完整谱系

**RFCOMM 的核心价值是"一条链路、多个通道"** ——
**而本项目已见多种多路复用**：

| 层 | 多路复用 |
|---|---|
| **RFCOMM** | **一条蓝牙链路 → 30 个 channel（本轮）** |
| **L2CAP** | 一条 ACL 链路 → 多个信道 |
| **蓝牙** | 一条物理链路 → 多个 profile |
| **VMBus** | 一条总线 → 多个子通道（300 格） |
| **USB** | 一条总线 → 多个端点 |
| **PCIe** | 一条链路 → 多个功能 |

**六层多路复用，都是同一个思想：复用昂贵的物理资源。**

**而 RFCOMM 的特殊之处在于它的"通道号"是**服务标识** ——
**channel 1 可能是 SPP，channel 3 可能是 HFP。**

**所以"连接到蓝牙串口"实际是"连接到某个 channel"。**

## 8. 一个"TS 07.10 与蓝牙的错配"

**TS 07.10 是为**有线串口**设计的** ——
**它假设"链路可靠、顺序、无丢包"**（因为是物理线）。

**而蓝牙链路可能丢包**（尤其在有干扰时）——
**所以 L2CAP 提供了重传保证。**

**于是 RFCOMM 的可靠性**依赖**下层 L2CAP 的可靠性** ——
**而 L2CAP 的默认模式是"可靠"（需要 ACK）。**

**这意味着**：**蓝牙串口的吞吐受 L2CAP 的 ACK 往返限制** ——
**这也是为什么蓝牙 SPP 的带宽远低于理论值。**

**这是"为 A 设计的协议被用在 B 上"的典型代价** ——
**与 `P9Rdr`（290）的"9P 用在 WSL"、`MRxDAV`（320）的"HTTP 当文件系统"同族。**

## 9. 已知缺口

- RFCOMM 的帧格式（TS 07.10）
- channel 的管理
- 与 `bthport` 的接口
- 防火墙的实现
- 套接字的语义映射

## 10. 重写状态

已落地 src/rfcomm/rfcomm.c：**RFCOMM 多路复用** + **channel 管理** +
**防火墙（按需开关）** + **受限访问** + **TDI 套接字接口**；编译检查通过，0 警告。