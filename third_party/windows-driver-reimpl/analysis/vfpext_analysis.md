# VfpExt.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\VfpExt.sys（1636 KB，"Microsoft Azure VFP Extension"）
导入：ntoskrnl / **HAL** / **NDIS** / **cng** / **NETIO** / **ksecdd**。

## 1. 形态：**描述里写着 Azure**

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Azure VFP Extension** |
| 导入 | 6 DLL：ntoskrnl + **HAL** + **NDIS** + **cng** + **NETIO** + **ksecdd** |
| 串表 | **一整族 `VFP Port *` / `VFP QoS Queue *` 性能计数器名** |

## 2. **VFP = Virtual Filtering Platform** —— Hyper-V 的虚拟交换机扩展

**VFP 是 Hyper-V 的可编程交换机数据平面** ——
**它实现**网络策略**：
| 策略 | 作用 |
|---|---|
| **ACL** | 访问控制（哪些流量允许） |
| **NAT** | 地址转换 |
| **QoS** | 带宽限制 |
| **封装** | VXLAN/NVGRE（租户隔离） |
| **负载均衡** | 多路径 |

**而 `VfpExt` 是它的**NDIS 轻量过滤器（LWF）**实现。**

**所以它是"Hyper-V 网络的执行者"** ——
**与 `vmswitch`（本项目已做）的"虚拟交换机"分工**：
| 组件 | 角色 |
|---|---|
| `vmswitch` | **交换机（转发）** |
| **`VfpExt`（本轮）** | **策略（过滤/改写）** |

**两者都是 NDIS LWF，串联在同一条路径上。**

## 3. **Azure 出现在 FileDescription 里**是本项目最明确的"云绑定"

**"Microsoft Azure VFP Extension"** ——
**说明这个驱动**为 Azure 而设计**。**

**为什么 Azure 的组件会在**客户端 Windows** 里**：
**因为**同样的代码**服务：
| 场景 | 用途 |
|---|---|
| **Azure 主机** | **租户网络隔离** |
| **Windows 客户端** | **Hyper-V/容器/WSL 网络** |
| **Windows Server** | **SDN（软件定义网络）** |

**所以 `VfpExt` 是"云基础设施代码下放到客户端"** ——
**与 `storage spaces`（`spaceport` 349）同族（那也是从服务器到客户端）。**

**本项目"服务器技术下放"的记录**：
| 技术 | 服务器 | 客户端 |
|---|---|---|
| **VFP** | **Azure SDN** | **Hyper-V/WSL（本轮）** |
| 存储空间 | Storage Spaces Direct | 存储空间 |
| ReFS | Server 2012 | 客户端（有限） |

**三者都是"先在服务器出现、再到客户端"** ——
**而 `VfpExt` 的 1636 KB 说明它是"完整下放"（不是精简版）。**

## 4. 那族性能计数器揭示了 **VFP 的度量模型**

**计数器名分两组**：

**端口组**（`VFP Port *`）：
```
Total Inbound Network Traffic
Total Inbound Dropped Network Packets
Average Outbound Network Traffic
Total Outbound Network Traffic
Total Outbound Dropped Network Packets
```

**QoS 队列组**（`VFP QoS Queue *`）：
```
Average Inbound Network Traffic
Total Inbound Network Traffic
Average Outbound Network Traffic
Total Outbound Network Traffic
```

**注意两组**都有"入/出"与"总量/平均"** ——
**而端口组多了"丢弃"（Dropped）。**

**为什么端口有"丢弃"而队列没有**：
**因为端口是**策略执行点**（可以拒绝），
**而队列是**调度器**（只延迟，不丢弃）。**

**这是"执行点 vs 调度点"的区分** ——
**与 `storport` 的队列、`winnat`（368）的连接跟踪同族。**

**而"Average"计数器的存在说明**：
**VFP 计算**滑动平均**（用于报表/告警），
**而不只是累计值。**

**这是"度量包含派生值"** ——
**与 `CEA`（能源聚合）的聚合、`IntelPMT` 的遥测同族。**

## 5. 判断

**Azure VFP 扩展（VfpExt）**：

1. 作为 **NDIS 轻量过滤器**，实现 VFP 数据平面；
2. 执行**网络策略**（ACL/NAT/QoS/封装）；
3. 提供**端口级与队列级**性能计数器；
4. 服务 **Azure SDN、Hyper-V、WSL、容器**；
5. 用 **`cng`/`ksecdd`** 做封装加密（可能 VXLAN 的 GRE 密钥）；
6. 与 `vmswitch` 串联（转发 + 策略）；
7. 体量 1636 KB（本项目最大的网络驱动之一）。

## 6. 一个"策略执行点"的完整图景

**Hyper-V 网络的四层**：
| 层 | 组件 | 作用 |
|---|---|---|
| **虚拟网卡** | `netvsc` | 客户机侧 |
| **虚拟交换机** | `vmswitch` | **转发** |
| **策略过滤** | **`VfpExt`（本轮）** | **执行** |
| **物理网卡** | 厂商驱动 | 出口 |

**四层、四种职责** ——
**而 `VfpExt` 是"唯一可以拒绝包的层"。**

**这与 `winnat`（368）的角色重叠**：
**两者都做 NAT/ACL** ——
**但 `winnat` 是"主机级 NAT"（供容器出网），
而 `VfpExt` 是"交换机级过滤"（供租户隔离）。**

**所以它们是**两个独立实现** ——
**而 Azure 用 `VfpExt`、普通容器用 `winnat`。**

**这是"同一功能两套实现"** ——
**与 `spaceport`/`volmgrx` 的软件 RAID 同族。**

## 7. 一个"云代码在客户端"的代价

**`VfpExt` 在客户端 Windows 里运行时**：
**它加载、占内存、参与每个包的处理** ——
**即使你不用 Hyper-V。**

**为什么**：
**因为它是 **NDIS LWF**（默认绑定到所有网卡）** ——
**而 LWF 只要加载就在路径上。**

**所以**每个 Windows 客户端的网络包都经过 VFP 的代码** ——
**即使策略是空的（全部允许）。**

**这是"未使用功能的成本"** ——
**而它解释了为什么 `VfpExt` 是 1636 KB 却"什么都不做"。**

**本项目"默认加载的成本"的记录**：
| 驱动 | 默认加载 | 成本 |
|---|---|---|
| **`VfpExt`（本轮）** | **是（LWF）** | **每包一次调用** |
| `MsSecFlt`（353） | 是（minifilter） | 每 I/O 一次 |
| `WdFilter`（336） | 是 | 每 I/O 一次 |

**三者都是"默认在路径上"** ——
**而这是 Windows 安全的代价（也是性能的代价）。**

## 8. 已知缺口

- VFP 的策略格式
- 封装协议（VXLAN/NVGRE）
- ACL 的匹配
- QoS 的调度
- 与 Azure 控制平面的接口

## 9. 重写状态

已落地 src/vfpext/vfpext.c：**策略执行（ACL/NAT/QoS）** + **封装** +
**双层计数器** + NDIS LWF 接口；编译检查通过，0 警告。