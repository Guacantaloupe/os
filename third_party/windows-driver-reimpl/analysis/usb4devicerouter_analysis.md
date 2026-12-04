# USB4 路由器双驱动逆向分析记录

**来源**：两者都不在 `drivers\`，而在 **DriverStore**：
- `...\usb4devicerouter.inf_amd64_fff2ee4bfa4cf9a5\Usb4DeviceRouter.sys`（1007.3 KB）
- `...\usb4hostrouter.inf_amd64_038bb1143cb55632\Usb4HostRouter.sys`（699.3 KB）

导入：ntoskrnl / **HAL** / WppRecorder / **WDFLDR**（两个都是 KMDF）。

## 1. 形态：**本项目最新的总线技术 —— USB4（即 Thunderbolt 3）**

**USB4（2019）就是 Intel 捐给 USB-IF 的 Thunderbolt 3 协议。**

**而它的核心概念是**隧道（tunnel）** ——
**一条物理链路上跑三种不同的协议**：

| 隧道类型 | 载荷 |
|---|---|
| **DP tunnel** | **DisplayPort**（视频） |
| **PCIe tunnel** | **PCIe**（外接显卡、NVMe） |
| **USB3 tunnel** | **USB 3.x** |

**所以 USB4 是"一根线里塞进三种总线"** ——
**而 USB4 驱动器要做的核心工作就是**创建、维护、拆除隧道**。**

**这解释了符号名**：
```
TunnelDestroyOutput / TunnelRebuildOutput
tunnelCreateInputParam / tunnelCreatOutputParam   ← 注意 Creat 少了个 e
DPTunnelCreationStart / Success / Failure
TunnelRestoreDuration(Ms)
TunnelInformation / TunnelCount / TunnelHandle
```

## 2. **`Creat` 是本项目第十二处文本缺陷**

**`tunnelCreatOutputParam`** —— **`Creat` 应为 `Create`。**

**而它与 `tunnelCreateInputParam` 在同一组里** ——
**所以是**同一个结构体的输入/输出参数，而一个有拼写错误**。**

**本项目文本缺陷更新为十二处**（前十一：`PollingTerations`、`Arbiration`、
`Corportation`、`inforamtion`、`Enablet`、`7.0.9600,6352`、`RAID 0,1,10,5 `、
`LSI Corporation, Inc.`、`Storport  Driver`、`(C),`、`reserved. `）。

**而它与 `inforamtion`（`AppvVfs`）性质相同：在**内部标识符**里** ——
**所以永久（改了会让符号对不上）。**

## 3. 带宽核算是 USB4 的**真正难题**

**`Usb4HostRouter` 的 Unicode 串表几乎全是**断言**，而它们讲的是**资源账目**：

```
Verify all links have been removed
Verify all tunnels have been removed
Outstanding allocations should not underflow during rebuild
All downstream bandwidth should be freed
All upstream bandwidth should be freed
Link should not be assigned a group ID
All DP tunnels should be torn down on link
Verify usb3&pcie does not exceed available upstream bandwidth
```

**八条断言、一个主题：**资源必须守恒**。**

**为什么**：
**因为 USB4 的带宽是**共享且可分配的** ——
**一条 40 Gbps 链路要同时供 DP、PCIe、USB3 使用，
而每类流量有**上/下行配额**。**

**所以驱动必须：
- 分配时**不超额**（`does not exceed available upstream bandwidth`）；
- 拆除时**全回收**（`All downstream bandwidth should be freed`）；
- 重建时**不欠账**（`should not underflow during rebuild`）。**

**这是本项目**最严格的资源核算** ——
**比 `storport` 的队列、`spaceport`（349）的条带都严，
因为 USB4 的带宽是**物理上限且三类流量竞争**。**

**而"断言式核账"是最诚实的做法**：
**它不假设守恒，而是每次检查。**

## 4. `TopologyID` 与 `IsRootDeviceRouter` 是**树形拓扑**

**USB4 是**树**（host router 为根，device router 为节点）** ——
**而每个路由器有 `TopologyID`。**

**符号里的深度信息**：
```
DPInRouterDepth / DPOutRouterTopologyID
m_IsRootDeviceRouter
IsNewDeviceRouter
HostRouterInformation{Other,Acpi,Pci}
```

**`DPInRouterDepth`** 说明**DP 隧道是有方向的**（进/出），
**而深度说明驱动在**遍历拓扑树**。**

**而 `HostRouterInformation` 有三种来源**：
| 来源 | 说明 |
|---|---|
| **`Acpi`** | **ACPI 描述（_DSD/_DSM）** |
| **`Pci`** | **PCI 配置空间** |
| **`Other`** | **其他（USB4 的 `_OSC`？）** |

**所以同一个 host router 有三条获取路径** ——
**因为 USB4 的枚举同时依赖 ACPI 与 PCI。**

## 5. `Host2Host Link Active` 是 USB4 的**独有能力**

**`Host2Host Link Active`** ——
**即"两台主机直接相连"。**

**这是 Thunderbolt 的**招牌功能** ——
**两台电脑用一根线直连，互传文件、共享屏幕。**

**而 USB4 保留了它。**

**为什么这需要特殊处理**：
**因为"对端也是主机"意味着**对端不是设备** ——
**所以枚举路径、角色协商、隧道建立都不同。**

**本项目"对等主机"的记录**：
| 机制 | 对等什么 |
|---|---|
| **USB4 Host2Host（本轮）** | **主机 ↔ 主机** |
| `ibbus`（359） | 节点 ↔ 节点 |
| `1394ohci`（364） | 节点 ↔ 节点 |

**三者都是**对等拓扑** ——
**而 USB4 的对等是"两个都以为自己是主机"。**

## 6. `\TBT3FWUPDATE` 与固件更新

**`\TBT3FWUPDATE`** 与 `TBT3 device and firmware is upgrading`** ——
**Thunderbolt 3 的**固件升级通道**。**

**为什么单独**：
**因为 Thunderbolt 控制器有自己的固件，
而升级必须**独占**链路（不能有活跃隧道）。**

**所以驱动要**先拆除所有隧道、再升级、再重建** ——
**这正是"`All DP tunnels should be torn down on link`"那条断言。**

## 7. `FailOnDpInUnplug` 与 DP 隧道的重试

**`Max retries for DP tunnel reached (In Standby)`**
**`Max retries for DP tunnel reached (Not in Standby)`**

**两条串的区别是**是否在现代待机中** ——
**因为待机时的行为不同（显示可能电已断）。**

**而 `FailOnDpInUnplug`** 是"拔线时 DP 失败即报错"的开关** ——
**因为热插拔时 DP 隧道重建可能失败，而**有时应该重试、有时应该放弃**。**

**这是"热插拔的语义歧义"** ——
**与 `usbhub3` 的端口复位、`wdiwifi`（377）的漫游同族。**

## 8. 判断（两个驱动统一）

**USB4 路由器驱动（Usb4HostRouter / Usb4DeviceRouter）**：

1. 实现 **USB4（Thunderbolt 3）** 的**隧道管理**（DP/PCIe/USB3）；
2. **Host Router** 是根，**Device Router** 是节点，按 `TopologyID` 组织；
3. 做**严格的带宽核算**（八条守恒断言）；
4. 支持 **Host2Host**（两台主机直连）；
5. 支持 **TBT3 固件升级**（需先拆隧道）；
6. 从 **ACPI/PCI/其他**三条路径取 host router 信息；
7. 用 **KMDF**；
8. 有 `Creat` 拼写错误（第十二处文本缺陷）。

## 9. 一个"一根线三种总线"的架构含义

**USB4 与之前所有 USB 的根本区别**：

| 历代 USB | 本质 |
|---|---|
| USB 1.x/2.0 | **一条总线** |
| USB 3.x | **一条总线 + 并行通道** |
| **USB4（本轮）** | **一个隧道容器** |

**所以 USB4 不是"更快的 USB"** ——
**它是"在一条链路上复用三种总线"。**

**而这带来一个后果**：
**USB4 驱动不再是"设备驱动"，而是"**网络式的资源管理器**"。**

**证据就是那八条带宽断言** ——
**它们读起来像**路由器的 ACL 与 QoS**，而不是 USB 驱动。**

**本项目"USB 驱动形态变化"的记录**：
| 驱动 | 形态 |
|---|---|
| `usbuhci`/`ohci`/`ehci` | **寄存器驱动** |
| `usbxhci` | **调度器** |
| `Ucx01000`（389） | **框架 + 设备工厂** |
| **USB4（本轮）** | **资源管理器** |

**四代、四种形态** ——
**而 USB4 是唯一需要"算带宽"的。**

## 10. 已知缺口

- 隧道协议的线格式
- 带宽分配算法
- 拓扑枚举顺序
- 固件升级协议
- Host2Host 的角色协商

## 11. 重写状态

已落地 src/usb4hostrouter/usb4hostrouter.c 与 src/usb4devicerouter/usb4devicerouter.c：
**隧道生命周期** + **带宽核算（守恒断言）** + **拓扑树** + **固件升级排空** + Host2Host；
编译检查通过，0 警告。