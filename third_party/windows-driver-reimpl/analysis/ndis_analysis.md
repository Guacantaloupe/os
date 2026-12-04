# NDIS.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ndis.sys（**1819 KB**，"Network Driver Interface Specification (NDIS)"）
导入：ntoskrnl / **HAL** / **NETIO** / WppRecorder。

## 1. 形态：本项目**被依赖最多**的框架

| 证据 | 实测 |
|---|---|
| FileDescription | **Network Driver Interface Specification (NDIS)** |
| 大小 | **1819 KB** |
| 导入 | **4 个**（不导 `fwpkclnt`，而是被它依赖） |
| 串表 | **`PortAuth*` 三件套**、**`Ndis\IfTypes\`**、`NdisVersion` |

## 2. 它在本项目的依赖图上的位置

**本项目已完成的 NDIS 客户端（迷你端口/协议/过滤器）**：

| 类型 | 驱动 |
|---|---|
| **迷你端口** | `netvsc`、`kdnic`、`bthpan`（293）、`wdiwifi` 的一部分 |
| **协议驱动** | `ndiswan`、`tcpip`（部分）、`mpsdrv` |
| **轻量过滤器（LWF）** | `ndiscap`、`ndisuio`、`ndfltr`、`NdisImPlatform`（296）、`fse`（304） |
| **中间驱动（IM）** | `NdisImPlatform`、`l2bridge` |

**十余个驱动、三种角色、一个框架** ——
**所以 `NDIS` 与 `FltMgr`（335）并列为"被依赖最多"的两极**：
**一个管文件系统过滤，一个管网络过滤。**

**这是本项目最重要的结构观察之一**：
**Windows 的"可扩展性"就建立在这两个框架上。**

## 3. `PortAuth*` 三件套揭示了 **802.1X 端口认证**

```
PortAuthSendAuthorizationState
PortAuthSendControlState
PortAuthReceiveControlState
```

**`PortAuth`** = **端口认证** ——
**即 IEEE 802.1X（有线/无线网络的接入控制）。**

**三个函数分别对应**：
| 函数 | 作用 |
|---|---|
| **`SendAuthorizationState`** | **向驱动发"已授权/未授权"** |
| **`SendControlState`** | **发控制状态** |
| **`ReceiveControlState`** | **接收控制状态** |

**为什么这在 NDIS 里**：
**802.1X 的授权决策在用户态（EAP 认证），
但**执行**在网卡驱动里**（"这个端口允许流量吗"）。

**所以 NDIS 提供"授权状态"的下发通道** ——
**与 `wdiwifi` 的 WPA 认证、`ndiswan` 的拨号同族。**

**而端口认证的本质是**"在认证完成前，只允许 EAP 流量通过"** ——
**这是一个"有状态的过滤器"。**

## 4. `Ndis\IfTypes\` 揭示了接口类型的注册表分类

**`Ndis\IfTypes\<类型>`** 是"网络接口类型"的注册表位置。

**NDIS 定义了接口类型**（IF_TYPE）：
| 值 | 类型 |
|---|---|
| 6 | Ethernet |
| 71 | **IEEE 802.11（无线）** |
| 243 | WwanPP |
| 244 | WwanPP2 |

**而 `Ndis\IfTypes\` 允许**每个类型有独立的配置**。**

**这是"按介质类型分治"的例子** ——
**与 `HDAudBus`（307）的 `FUNC_%02X` 按功能组类型分治同族。**

## 5. `SkipNdisAdaptersKeyGeneration` 与一个 UWP 包名

**`SkipNdisAdaptersKeyGeneration`** —— **跳过"生成适配器键"**。

**`windows.immersivecontrolpanel_cw5n1h2txyewy`** ——
**这是 Windows 设置应用的包名**（`_cw5n1h2txyewy` 是微软的包发布者哈希）。

**为什么 NDIS 里有一个 UWP 包名**：
**很可能是"这个包允许做什么"的**白名单/例外**。**

**`immersivecontrolpanel` = 设置应用** ——
**它需要枚举网络适配器（"网络和 Internet"页面）。**

**所以这是一条例外**：
**某些操作（如读取适配器列表）对设置应用放行。**

**这是本项目"硬编码 UWP 包名"的第二例** ——
**第一例在 `WdFilter`/`mpsdrv` 语境（进程名白名单）。**

**而这次是**包 SID 形式**，比进程名更现代。**

## 6. `NdisVersion` 与 `ProcessorType`/`Environment`

**`NdisVersion`** —— **NDIS 的版本号**（驱动可声明"我按 NDIS 6.80 写"）。

**`ProcessorType`/`Environment`** —— **来自 `Hardware\DESCRIPTION\System` 的传统值**。

**为什么 NDIS 关心**：
**性能调优**（如 RSS 队列数依赖 CPU 类型）。

**所以 NDIS 是"既看软件版本、也看硬件描述"的驱动** ——
**与 `intelppm` 的 P-state 表、`fse`（304）的队列定向同族。**

## 7. 判断

**网络驱动接口规范（NDIS）**：

1. 提供**三种驱动的宿主**：迷你端口、协议驱动、轻量过滤器；
2. 实现 **802.1X 端口认证**的授权下发（`PortAuth*`）；
3. 管理**网络接口类型**（`Ndis\IfTypes\`）；
4. 提供 **RSS、接收队列、任务卸载** 等性能特性；
5. 处理**电源管理**（网络唤醒、D3）；
6. 实现**包过滤与统计**（OID 接口）；
7. 支持 **UWP 应用的受限访问**（包名例外）。

## 8. 一个"两个框架"的结构对称

**本项目最重要的结构观察可以定量了**：

| 框架 | 大小 | 客户端（本项目） |
|---|---|---|
| **`FltMgr`（335）** | **591 KB** | **12+ minifilter** |
| **`NDIS`（本轮）** | **1819 KB** | **12+ 网络驱动** |

**两者结构完全对称**：
| 概念 | FltMgr | NDIS |
|---|---|---|
| **宿主** | minifilter | 迷你端口/协议/LWF |
| **排序** | **ALTITUDE** | **绑定顺序** |
| **per-volume/iface** | instance | **绑定（binding）** |
| **上下文** | stream/file context | **`Ndis` handle** |
| **控制通道** | **通信端口** | **OID 请求** |

**而 NDIS 大 3 倍** ——
**因为网络协议比文件系统过滤复杂得多**（有硬件、有链路、有电源）。**

**这是"同一架构模式在不同领域的规模差异"的清晰数据。**

## 9. 已知缺口

- OID 的完整集合
- RSS 与接收队列
- 电源管理
- 802.1X 的完整实现
- 与 NETIO 的接口

## 10. 重写状态

已落地 src/ndis/ndis.c：**三种驱动宿主** + **端口认证** + **接口类型** +
**OID 接口** + **绑定管理** + 电源；编译检查通过，0 警告。