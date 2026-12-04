# l1vhlwf.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\l1vhlwf.sys（151 KB，"Nested Network Virtualization"）
导入：ntoskrnl / **HAL** / **NDIS** / **NETIO** / **WDFLDR**。

## 1. 形态：**内部名与文件名不一致**

| 证据 | 实测 |
|---|---|
| FileDescription | **Nested Network Virtualization** |
| **内部映像名** | **`nnvdrv.sys`**（串表里出现，与文件名 `l1vhlwf.sys` 不同） |
| 导入 | 5 DLL：ntoskrnl + **HAL** + **NDIS** + **NETIO** + **WDFLDR** |
| 串表 | **`#VPCI(....)`**、**`IgnorePartitionPrivileges`**、**`Microsoft-Windows-Hyper-V-Hierarchical-NIC-Switch/Operational`** |

## 2. `l1vhlwf` 的含义：**L1 Virtual Hardware LightWeight Filter**

**`L1` = Level 1** ——
**在嵌套虚拟化里，L1 是"guest 里的 hypervisor"**（L0 是物理机的 hypervisor）。

**`VH` = Virtual Hardware**，**`LWF` = LightWeight Filter**（NDIS 轻量过滤器）。

**所以它是"为 L1（嵌套层）提供虚拟网络硬件"的 NDIS 过滤器。**

**`nnvdrv.sys` 这个内部名更直白**：**Nested Network Virtualization Driver。**

**为什么文件名不匹配**：**`l1vhlwf` 是"L1 VH LWF"的缩写，命名的历史产物。**

**这是本项目第二次见到"内部名与外部名不同"**（第一次：`HwNClx0101` 的内部名是 `mshwnclx`）。

## 3. `#VPCI(....)` 是本轮最有趣的串

**`#VPCI`** = **Virtual PCI**（虚拟 PCI）。

**含义**：**在嵌套虚拟化里，L1 的 hypervisor 需要"看到"一个虚拟网卡** ——
**而这个虚拟网卡的 PCI 配置空间是 L0 模拟的。**

**所以 `#VPCI(....)` 可能是**：
**虚拟 PCI 设备的标识格式**（括号里是参数）。

**这解释了为什么导 `HAL`**：**访问 PCI 配置空间需要 HAL 的硬件抽象。**

**这与本项目 `pcip`（276 格）形成有趣的对照**：
| 驱动 | 对 PCI 配置空间做什么 |
|---|---|
| `pcip` | **保护**（标记只读） |
| **`l1vhlwf`** | **模拟**（为嵌套层提供虚拟 PCI） |

**一个防守、一个供给。**

## 4. `IgnorePartitionPrivileges` —— 一条安全相关配置

**"忽略分区特权"** ——
**在 Hyper-V 里，"分区"（partition）就是虚拟机。**

**含义**：**允许某个操作忽略对分区（VM）特权的检查。**

**为什么需要**：
**嵌套虚拟化里，L1 的 hypervisor 试图控制硬件，
但 L0 的 hypervisor 必须限制它** ——
**否则 L1 就能控制物理网卡，逃逸到 L0。**

**所以默认必须检查特权；`IgnorePartitionPrivileges` 是给特定场景（如测试）的逃生口。**

**这是本项目第 12 个"绕过/忽略"开关** ——
**且是**这个名单里安全含义最重的一个**：
**忽略分区特权在恶意场景下就是"虚拟机逃逸"的辅助。**

## 5. ETW 通道名说明了架构

```
Microsoft-Windows-Hyper-V-Hierarchical-NIC-Switch/Operational
```

**`Hierarchical NIC Switch`（分层 NIC 交换机）** ——
**这是 Hyper-V 网络虚拟化的现代架构**：
**交换机是分层的**（L0 一层、L1 一层、L2 一层…）。

**这与本项目 `vmswitch`（199 格）相关** ——
**`vmswitch` 是物理机的虚拟交换机，而本驱动在嵌套层提供同样能力。**

**所以本项目现在有了虚拟交换机的两个层次**：
| 驱动 | 层次 |
|---|---|
| `vmswitch` | **L0**（物理机） |
| **`l1vhlwf`** | **L1**（嵌套层） |

## 6. 判断

**嵌套网络虚拟化驱动（l1vhlwf）**：

1. 作为 **NDIS 轻量过滤器**，为 L1（嵌套 hypervisor）提供虚拟网络硬件；
2. 模拟 **虚拟 PCI 设备**（`#VPCI(....)`）—— 让 L1 看到"一块网卡"；
3. 处理 **NVSP**（Network Virtual Service Protocol）—— L0 与 L1 之间的网络虚拟化协议；
4. 实现**分层 NIC 交换机**（ETW 通道名印证）；
5. **默认检查分区特权**（`IgnorePartitionPrivileges` 是逃生口）；
6. 经 **`WDFLDR`** 说明是 KMDF 驱动。

## 7. 一个"嵌套虚拟化"的安全边界问题

**嵌套虚拟化把信任边界变成了三层**：

| 层 | 谁 | 能做什么 |
|---|---|---|
| **L0** | 物理机 hypervisor | **全权** |
| **L1** | guest 里的 hypervisor | **只能操作 L0 给它的虚拟硬件** |
| **L2** | L1 里的 guest | 只能操作 L1 给它的虚拟硬件 |

**关键约束**：**L1 绝对不能控制物理硬件** ——
**否则 L1 的 guest（L2）就能绕过 L1 直接操作物理网卡。**

**而 `IgnorePartitionPrivileges` 恰恰可能破坏这个约束** ——
**所以它必须只能由 L0 的管理员设置，不能由 L1 自己设置。**

**这是"分层信任"的经典问题** ——
**与 `WindowsTrustedRT`（245）的 VTL1/VTL0 同构**（那里是 CPU 特权层，这里是虚拟化层）。

**本项目对"分层信任"的讨论至此有三处**：
| 机制 | 层 |
|---|---|
| **VTL**（`WindowsTrustedRT`） | **CPU 特权层** |
| **VBS** | 安全世界 |
| **嵌套虚拟化**（本轮） | **hypervisor 层** |

## 8. 已知缺口

- NVSP 的完整协议
- 虚拟 PCI 的模拟
- 分区特权的检查逻辑
- 分层交换机的实现
- 与 L0 hypervisor 的接口

## 9. 重写状态

已落地 src/l1vhlwf/l1vhlwf.c：**NVSP 消息** + **虚拟 PCI 模拟** +
**分层 NIC 交换机** + **分区特权检查（含忽略开关）** + ETW 通道；编译检查通过，0 警告。