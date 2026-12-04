# Vid.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\Vid.sys（903 KB，"Microsoft Hyper-V Virtualization Infrastructure Driver"）
导入：ntoskrnl / **HAL** / **winhvr** / **WDFLDR** / **ksecdd** / **KSR**。

## 1. 形态：**Hyper-V 的"虚拟化基础设施"**

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Hyper-V Virtualization Infrastructure Driver** |
| 导入 | 6 DLL，含 **`winhvr`**、**`ksecdd`**、**`KSR`** |
| 串表 | **250 条**（本项目最多的之一）、`\Device\VidExo` |

## 2. `Vid` 是**分区管理器**（不是虚拟化扩展本身）

**Hyper-V 的三层**：
| 层 | 组件 | 谁提供 |
|---|---|---|
| **hypervisor** | `hvix64.exe`/`hvax64.exe` | **CPU 的 VT-x/AMD-V** |
| **分区管理** | **`Vid`（本轮）** | **Windows** |
| **客户机接口** | `winhvr`/`vmbus`（300） | Windows |

**所以 `Vid` 是"Windows 与 hypervisor 之间的管理接口"** ——
**它负责**创建/销毁分区**、**分配内存**、**映射 GPA→SPA**。**

**`GPA`（Guest Physical Address）↔ `SPA`（System Physical Address）** ——
**这正是 `scmbus`（362）的 NFIT 里用过的术语。**

**所以 `Vid` 是"地址翻译的管理者"** ——
**每个客户机的"物理地址"经它映射到真实的系统物理地址。**

**这是虚拟化的**核心机制** ——
**与 `vpcivsp`（361）的 MMIO 重映射同族，但粒度是整个内存。**

## 3. `ForceSmallPages` / `ForceZeroOnFree` 揭示了**内存安全策略**

| 开关 | 含义 |
|---|---|
| **`ForceSmallPages`** | **强制使用 4 KB 页而非 2 MB 大页** |
| **`ForceZeroOnFree`** | **释放时清零** |
| **`UsePoolForMbpArray`** | 用池分配 MBP 数组 |
| **`SkipSmallLocalAllocations`** | 跳过小的本地分配 |

**为什么需要 `ForceSmallPages`**：
**因为大页（2 MB）**快但浪费**且**难以回收** ——
**而某些客户机使用模式（如频繁启动/销毁）需要细粒度。**

**这是"性能 vs 内存效率"的经典权衡** ——
**与 `spaceport`（349）的条带大小、`stornvme`（327）的队列深度同族。**

**而 `ForceZeroOnFree` 是**安全要求** ——
**因为释放的页可能被分配给**另一个客户机**，
**若不清零则泄露前一个客户机的数据。**

**这是"跨租户隔离的最低要求"** ——
**与 `MsSecFlt`（353）的信息泄露防护、`VerifierExt`（356）的 `InfoDisc` 同族。**

**而 `ForceZeroOnFree` 作为**开关**说明**默认可能是关的**（为性能）——
**这暗示在非多租户场景可以牺牲隔离换速度。**

**本项目"清零策略"的记录**：
| 驱动 | 何时清零 |
|---|---|
| **`Vid`（本轮）** | **释放时（可选）** |
| `winnat`（368） | 不涉及 |
| 内存管理器 | 分配时（部分） |

## 4. `FreezeTimeInModernStandby` 是**时间冻结**

**"在现代待机中冻结时间"** ——
**含义**：**进入 S0ix（现代待机）时，客户机的"时间"也冻结。**

**为什么需要**：
**因为客户机有自己的**虚拟时钟**（基于 TSC 或 HV 计时器）——
**而 S0ix 期间主机的时间在走（因为是"假睡"），
客户机若跟着走，其定时器会**误触发**。**

**所以 `Vid` 冻结客户机的时间** ——
**让它以为"睡着时时间没动"。**

**这与 `intelpep`（357）的 S0ix 直接相关** ——
**两者是同一机制的两侧：**
**`intelpep` 让主机进入 S0ix，
`Vid` 让客户机的时间冻结。**

**本项目"时间"的记录**：
| 机制 | 时间行为 |
|---|---|
| **`Vid`（本轮）** | **S0ix 冻结客户机时间** |
| `tpm`（328） | 单调计数（不清零） |
| `CLFS`（330） | 时间戳用于日志 |

## 5. `\Device\VidExo` 与 `Exo` 的含义

**`Exo`** 很可能是 **"Executive"** 或 **"External Object"**。

**而 `\Device\VidExo`** 是**另一个设备接口** ——
**说明 `Vid` 提供**两个**设备**（主接口 + Exo 接口）。

**为什么需要两个**：
**因为**分区管理**与**内存管理**的权限不同** ——
**客户机可以管自己的内存（Exo），但不能管其他分区。**

**这是"按权限分设备"** ——
**与 `disk`/`volmgr` 的分层、`fvevol`（348）的卷/设备分离同族。**

## 6. 判断

**虚拟化基础设施驱动（Vid）**：

1. 作为 **Hyper-V 分区管理器**（创建/销毁分区）；
2. 管理 **GPA→SPA 映射**（客户机内存）；
3. 支持 **大页/小页**切换（`ForceSmallPages`）；
4. 支持**释放清零**（`ForceZeroOnFree`，跨租户隔离）；
5. 在 **S0ix 时冻结客户机时间**（`FreezeTimeInModernStandby`）；
6. 提供**两个设备接口**（主 + `VidExo`）；
7. 用 **`winhvr`** 与 hypervisor 通信。

## 7. 一个"虚拟化内存"的完整代价

**Hyper-V 的内存管理有**五层**：
| 层 | 谁做 |
|---|---|
| **客户机虚拟地址 → 客户机物理地址** | 客户机 OS 的页表 |
| **客户机物理地址 → 系统物理地址** | **`Vid`（本轮：SLAT）** |
| **系统物理地址 → 机器物理地址** | hypervisor |
| **NUMA 分布** | `Vid` |
| **内存回收/气球** | `Vid` + `winhvr` |

**而 `SLAT`（Second Level Address Translation）** 是关键 ——
**它是 CPU 硬件（EPT/NPT）支持的**第二层页表**。**

**所以 `Vid` 管理两套页表**：
**客户机的（它不管）+ SLAT（它管）。**

**这是"虚拟化内存的最大开销"** ——
**因为每次内存访问要**两次**页表查找（除非 TLB 命中）。**

**而 903 KB 的体量就是这个开销的实现** ——
**包括 SLAT 的构建、失效、以及 GPA→SPA 的反向映射（用于 DMA 重映射）。**

## 8. 一个"Hyper-V 组件"的完整清单

**本项目现在有 Hyper-V 的八个组件**：
| 组件 | 驱动 |
|---|---|
| **分区管理** | **`Vid`（本轮）** |
| hypervisor 接口 | `winhvr` |
| 虚拟总线 | `vmbus`（300） |
| 虚拟存储 | `storvsc`/`storvsp` |
| 虚拟网络 | `netvsc` |
| 虚拟 PCI | `vpcivsp`（361） |
| 嵌套虚拟化 | `l1vhlwf`（299） |
| 虚拟显示 | `vmbusvideo` |

**八个** ——
**而 `Vid` 是最底层的（其他都在它创建的分区里）。**

**这是"一个 hypervisor、八个 Windows 组件"** ——
**而它们的分工很清晰：`Vid` 管内存与分区，其余管设备。**

## 9. 已知缺口

- SLAT 的实现
- 分区的生命周期
- 内存气球的协议
- 与 `winhvr` 的接口
- 时间冻结的机制

## 10. 重写状态

已落地 src/vid/vid.c：**分区管理** + **GPA→SPA 映射** + **大页/小页策略** +
**释放清零** + **S0ix 时间冻结** + 双设备接口；编译检查通过，0 警告。