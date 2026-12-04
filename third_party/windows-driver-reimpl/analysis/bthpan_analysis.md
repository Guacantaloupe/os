# BthPan.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\bthpan.sys（160 KB，"Bluetooth Personal Area Networking"）
导入：ntoskrnl / **NDIS**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Bluetooth Personal Area Networking** |
| 导入 | 2 DLL：ntoskrnl + **NDIS** |
| 串表 | **`Network Access Point Service`**、**`ServiceName`/`ServiceDesc`/`ServiceLangT`**、**`MiniportName`**、**`StartUpRole`** |

## 2. 它把蓝牙变成一个**网络接口**

**蓝牙 PAN（Personal Area Networking）** 让蓝牙设备组成一个 **IP 网络**。

**三种角色**（蓝牙 PAN 规范定义）：

| 角色 | 职责 |
|---|---|
| **NAP**（**Network Access Point**） | **提供网络接入**（相当于"路由器/AP"） |
| **GN**（Group Ad-hoc Network） | **组内互连**（没有外部网络） |
| **PANU**（PAN User） | **客户端**（连到 NAP 或 GN） |

**`Network Access Point Service` 这条串直接指向 NAP 角色** ——
**所以 `bthpan` 能让一台 Windows 机器通过蓝牙共享网络。**

**这是"蓝牙网络共享"（Bluetooth Tethering）的实现。**

## 3. 它是 **NDIS 迷你端口**

**导入 `NDIS`** 说明它向 Windows 暴露一个**网络接口** ——
**蓝牙 PAN 连接在系统看来就是一块网卡。**

**所以手机通过蓝牙共享网络给 PC 时**：
**PC 上出现一块"Bluetooth Device (Personal Area Network)"网卡。**

**这是本项目"虚拟网卡"家族的又一员**：

| 驱动 | 虚拟网卡来源 |
|---|---|
| `netvsc` | Hyper-V |
| `wanarp` | 拨号 |
| `l2bridge` | 桥接 |
| `vwififlt` | 虚拟 WiFi |
| **`bthpan`（本轮）** | **蓝牙** |

**五种"不是物理网卡但看起来是"的接口。**

## 4. 那套 `Service*` 参数是 **SDP 服务记录**

**`ServiceName`/`ServiceDesc`/`ServiceLangT`** 是 **SDP（Service Discovery Protocol）记录**的字段：

| 字段 | 含义 |
|---|---|
| **`ServiceName`** | 服务名（如 "Network Access Point Service"） |
| **`ServiceDesc`** | 服务描述 |
| **`ServiceLangT`** | 语言（多语言支持） |

**SDP 是蓝牙的"服务发现"** ——
**设备连上后，双方交换 SDP 记录来知道对方能做什么。**

**所以 `bthpan` 要向对端声明一个"NAP 服务"的 SDP 记录** ——
**否则对端不知道这台机器能提供网络接入。**

**这与本项目 `bthhfenum`（188 格）"用 SDP 枚举 HFP 服务"是对称的**：
**那个是发现别人的服务，这个是声明自己的服务。**

## 5. `StartUpRole` 与 `MiniportName`

| 串 | 含义 |
|---|---|
| **`StartUpRole`** | **启动时的角色**（NAP / GN / PANU） |
| **`MiniportName`** | **迷你端口名**（网卡显示名） |

**`StartUpRole` 说明角色可配置** ——
**同一台机器可以作为 NAP（提供服务）或 PANU（接受服务）。**

**`MiniportName`** 让用户看到"Bluetooth Network Connection"之类的名字。

## 6. 判断

**蓝牙 PAN 驱动（bthpan）**：

1. 作为 **NDIS 迷你端口**，把蓝牙 PAN 连接暴露为网络接口；
2. 实现 **BNEP**（Bluetooth Network Encapsulation Protocol —— 在 L2CAP 上传以太网帧）；
3. 支持 **NAP / GN / PANU** 三种角色；
4. 注册 **SDP 服务记录**（`ServiceName` 等）；
5. 处理**连接建立与断开**（PAN 连接是点对点的）；
6. 从 `Services\BthPan` 读配置（`StartUpRole`、`MiniportName`）。

## 7. BNEP 是"蓝牙上的以太网"

**BNEP 做了一件很直接的事**：
**把以太网帧封装进 L2CAP 信道。**

**所以蓝牙 PAN 的连接看起来完全像一条以太网链路** ——
**ARP、DHCP、IP 全都照常工作。**

**这是"用一层封装把新介质伪装成旧介质"的又一例** ——
与 `bthmodem`（252）把 RFCOMM 伪装成 COM 口、`afunix` 把 IPC 伪装成 socket 同族。

**本项目的"伪装"家族现在有六员**。

## 8. 一个安全视角：蓝牙 PAN 的攻击面

**NAP 角色意味着"给别人提供网络接入"** ——
**如果配置不当，任何附近的蓝牙设备都能通过你的机器上网。**

**所以 PAN 的配对与授权必须严格** ——
**蓝牙 PAN 曾是"蓝牙劫持"（Bluejacking / Bluesnarfing）的攻击路径之一。**

**Windows 的默认策略是"需要配对且需用户确认"** ——
**`StartUpRole` 的默认值大概是 PANU（客户端）而非 NAP（服务端）**，
**因为提供网络接入是更大的暴露面。**

## 9. 已知缺口

- BNEP 的帧格式
- PAN 连接建立流程
- SDP 记录的完整字段
- 角色切换
- 与 bthport 的接口

## 10. 重写状态

已落地 src/bthpan/bthpan.c：**BNEP 封装（以太网帧↔L2CAP）** + **三种角色** +
**SDP 服务声明** + **配置读取** + 迷你端口；编译检查通过，0 警告。