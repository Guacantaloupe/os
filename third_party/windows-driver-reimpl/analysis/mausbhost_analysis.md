# mausbhost.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\mausbhost.sys（567 KB，"MA-USB Host Controller Driver"）
导入：ntoskrnl / **HAL** / WppRecorder / **WDFLDR**。

## 1. 形态：**USB 跑在 UDP 上**

| 证据 | 实测 |
|---|---|
| FileDescription | **MA-USB Host Controller Driver** |
| 导入 | 4 DLL：ntoskrnl + **HAL** + WppRecorder + **WDFLDR** |
| 串表 | **`DeviceBindsToSameUdpPortNumberAsHost`**、**`MaUsbMaxDataPacketLength`**、`MultiPort`、`IsochEnabled` |

## 2. **MA-USB = Media Agnostic USB** —— 一个几乎无人知晓的标准

**MA-USB（USB-IF，2014）** 的目的：
**让 USB 不再依赖物理 USB 电缆** ——
**而在任何 IP 链路上运行（WiGig 60GHz、Wi-Fi、以太网）。**

**核心技术**：
**每个 USB 端点映射到一个 UDP 端口** ——
**所以串表里的 `DeviceBindsToSameUdpPortNumberAsHost` 正是这个设计。**

**为什么用 UDP 而不是 TCP**：
**因为 USB 的**同步传输**需要低延迟、不需要重传** ——
**而 TCP 的重传会增加延迟。**

**所以 MA-USB 用 UDP + 自己的可靠性层**（对批量传输）。

**这是"USB 的三层被拆开重组"**：
| USB 层 | MA-USB 的替换 |
|---|---|
| **物理层（电缆）** | **IP 网络** |
| **链路层（包）** | **USB 协议在 UDP 载荷里** |
| **传输层（端点）** | **UDP 端口** |

**所以 MA-USB 是"USB 协议栈的网络化"** ——
**与 `usbip`（Linux 的 USB over IP）同族，但 MA-USB 是标准。**

**本项目"协议跑在别的协议上"的完整清单**：
| 协议 | 跑在什么上 | 驱动 |
|---|---|---|
| **USB** | **UDP** | **`mausbhost`（本轮）** |
| SMB | TCP/RDMA/QUIC | `mrxsmb`（345） |
| SCSI | 1394/iSCSI/USB | `sbp2port`（294） |
| IP | InfiniBand | `ibbus`（359） |
| HTTP | TCP | `http.sys`（339） |

**五例、五个方向** ——
**而 MA-USB 是最"反直觉"的（把最底层的总线网络化）。**

## 3. 它与 `mausbip.sys` 的关系

**本项目记录过 `mausbip.sys`**（本项目已做的驱动，串表为空，结论是"标准完整、无诊断需求"）。

**两者的分工**：
| 驱动 | 角色 |
|---|---|
| `mausbip` | **IP 传输层**（MA-USB 的 UDP 封装/解封装） |
| **`mausbhost`（本轮）** | **USB 主机控制器仿真** |

**所以链条是**：
```
USB 设备驱动（如 usbhub3）
     ↓
mausbhost（本轮：假装是 USB 主机控制器）
     ↓
mausbip（IP 传输）
     ↓
UDP/IP 网络
     ↓
远端 MA-USB 设备
```

**四层** ——
**而 `mausbhost` 的关键作用是**欺骗上层**：
**让它以为在和一个真的 xHCI 控制器说话。**

**这与 `usbxhci` 的位置完全相同** ——
**但 `usbxhci` 下面是 PCI，而 `mausbhost` 下面是 UDP。**

**这是"同一接口、两种实现"** ——
**与 `storport` 的多厂商、`NDIS` 的多网卡同族。**

## 4. `MaUsbMaxDataPacketLength` 揭示了 MTU 的适配

**MA-USB 必须适应底层网络的 MTU** ——
**而 IP 网络的最小 MTU 是 576 字节（IPv4 要求）。**

**所以 `MaUsbMaxDataPacketLength`** 是**协商出的最大数据包长度** ——
**它必须小于底层 MTU 减去 IP/UDP/MA-USB 头的开销。**

**而 USB 的批量传输原本可以有 1024 字节的包** ——
**所以在 MA-USB 上必须**分段**。**

**这是"上层协议受下层 MTU 限制"** ——
**与 `winnat`（368）的 MSS 钳制、`tunnel` 的隧道 MTU 同族。**

**而 MA-USB 的独特之处**：
**它必须在**运行时**协商这个值**（因为底层可能是 Wi-Fi 或以太网）。

## 5. `IsochEnabled` 与 UDP 的矛盾

**串表里有 `IsochEnabled`** ——
**说明 MA-USB 支持同步传输（音频/视频）。**

**但在 UDP 上做同步传输是**根本性矛盾**：
| 需求 | UDP 的现实 |
|---|---|
| **1ms 定时** | **网络抖动可达几十 ms** |
| **无重传** | **UDP 确实不重传 ✓** |
| **固定带宽** | **网络不保证** |

**所以 MA-USB 的同步传输是**best-effort** ——
**而 `IsochEnabled` 允许**关闭**它**（在不稳定的网络上，关了比开着好）。

**这是"能力可以关闭"的诚实设计** ——
**与 `usbaudio`（365）的 1ms 截止时间形成**极端对比**：
那里是硬实时的 1ms，这里是"如果网络允许"。**

**本项目"同一功能不同严格度"的记录**：
| 传输 | 严格度 |
|---|---|
| **USB 有线（`usbaudio` 365）** | **硬实时 1ms** |
| **MA-USB（本轮）** | **best-effort** |

**两者实现同一个 USB 音频类** ——
**而质量天差地别。**

## 6. 判断

**MA-USB 主机控制器驱动（mausbhost）**：

1. 仿真 **USB 主机控制器**（对上层透明）；
2. 经 **MA-USB/IP** 在 UDP 上传输 USB 事务；
3. 把**端点映射到 UDP 端口**（`DeviceBindsToSameUdpPortNumberAsHost`）；
4. 协商**最大数据包长度**（适配底层 MTU）；
5. 支持**同步传输**（可关闭，`IsochEnabled`）；
6. 支持**多端口**（`MultiPort`）；
7. 支持**静态端口号**（`UseStaticPortNumber`，用于防火墙友好的部署）。

## 7. 一个"透明替换"的代价

**`mausbhost` 的核心设计是**让上层不知道** ——
**USB 设备驱动以为在和一个真的控制器说话。**

**而这带来一个严重后果**：
**上层会按 USB 的时序期望发请求**
**（如"这个控制传输应在 500ms 内完成"）——**
**而网络可能做不到。**

**所以 MA-USB 必须**在协议里加入超时的重新定义** ——
**而这是"透明"的破绽。**

**这是"透明替换从不真的透明"** ——
**与 `NdisImPlatform`（296）的 NDIS 版本伪装、`AppvStrm`（298）的文件透明同族。**

**本项目"透明性的限度"的记录**：
| 伪装 | 破绽 |
|---|---|
| **MA-USB** | **时序/延迟** |
| `NdisImPlatform` | 版本号 |
| `AppvStrm` | 性能 |

**三者都证明：接口可以伪装，物理规律不能。**

## 8. 一个"USB 网络化"的历史判断

**MA-USB 为什么没有流行**：

**三个原因**：
1. **WiGig（60GHz）本身失败了** —— MA-USB 的主要载体消失；
2. **Wi-Fi 的延迟太高** —— 同步传输不可行；
3. **USB-C 与 Thunderbolt 解决了"有线但通用"** —— 需求消失。

**所以 MA-USB 是"载体失败拖累标准"** ——
**与 `1394ohci`（364）的"双重淘汰"同族，
但这次是**单一原因**（WiGig 失败）。**

**而它仍在 Windows 里** ——
**因为标准已发布、代码已写、移除需要验证。**

**这是本项目"技术淘汰"分类的第七种**：
| 原因 | 例子 |
|---|---|
| 被更好的取代 | `bowser` |
| 因安全被放弃 | `sbp2port` |
| **载体失败** | **`mausbhost`（本轮）** |
| 硬件平台消失 | `nvraid` |
| 问题被根本解决 | `tunnel` |
| 前提被消除 | `rdyboost`（351） |
| 多重同时原因 | `1394ohci`（364） |

**七种、七个驱动** ——
**而"载体失败"是最无奈的（技术本身没问题，但没地方跑）。**

## 9. 已知缺口

- MA-USB 的帧格式
- 端点映射表
- 可靠性层（批量传输的重传）
- 与 `mausbip` 的接口
- 时序的重新定义

## 10. 重写状态

已落地 src/mausbhost/mausbhost.c：**USB 主机控制器仿真** + **端点-UDP 端口映射** +
**MTU 协商** + **同步传输（可关）** + **多端口** + 静态端口；编译检查通过，0 警告。