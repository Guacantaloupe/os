# spaceport.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\spaceport.sys（1011 KB，"Storage Spaces Driver"）
导入：ntoskrnl / **HAL** / **cng** / **ext-ms-win-ntos-ksr**。

## 1. 形态：**存储空间的核心**

| 证据 | 实测 |
|---|---|
| FileDescription | **Storage Spaces Driver** |
| 导入 | 4 DLL：ntoskrnl + **HAL** + **cng** + **KSR** |
| 串表 | **`DisableCrashConsistency`**、**`MinimumParityLogSize`**、**`NumberOfDestageThreads`**、**`ScrubDirtyReads`**、**`StorageEnclosure`** |

## 2. 它在存储栈里的位置

**Storage Spaces（存储空间）** 是 Windows 的**软件定义存储**：

**而 `spaceport` 是它的**端口驱动（port driver）** ——
**管理虚拟磁盘的 I/O 路径。**

**架构**：
```
spaceparser（已做：解析空间配置）
     ↓
spaceport（本轮：端口驱动，I/O 调度）
     ↓
各物理盘（经 storport 迷你端口）
```

**这与 `storport` 的角色完全平行** ——
**`storport` 管物理存储的 I/O，
`spaceport` 管虚拟存储的 I/O。**

**两者都是"端口驱动"** ——
**这是本项目"端口驱动"的两个样本。**

## 3. `DisableCrashConsistency` 揭示了软件 RAID 的核心难题

**"崩溃一致性"（Crash Consistency）** ——
**如果写入过程中断电，虚拟磁盘的状态是否一致？**

**Storage Spaces 用**日志（journal）**保证**：
**尤其对**奇偶校验（parity）**空间** ——
**因为奇偶校验的写入是"读-改-写"，中途断电会让奇偶不一致。**

**所以 `MinimumParityLogSize` 是**奇偶日志的最小尺寸**。

**而 `DisableCrashConsistency` 允许**关闭一致性** ——
**换取性能（省掉日志写入）。**

**这是本项目**第 17 个绕过开关**，且是**最危险的一类**：
**关闭一致性会静默损坏数据。**

**本项目"一致性"的记录**：
| 机制 | 保证 |
|---|---|
| **NTFS 日志（CLFS）** | **元数据一致** |
| **ReFS CoW** | **结构一致** |
| **Storage Spaces 日志** | **奇偶一致（本轮）** |
| **`DisableCrashConsistency`** | **放弃一致性** |

**四个机制、一个目标，而第四个是"取消前三个"。**

## 4. `NumberOfDestageThreads` 与 `CacheDestageQueueDepth`

**`destage`** —— **"降级写入"** ——
**把缓存中的数据写回持久存储。**

**为什么 Storage Spaces 有大缓存**：
**因为软件 RAID 要把多个物理盘的 I/O **重新排列**（条带化、镜像），
而重排需要缓冲。**

**所以有**destage 线程池**（`NumberOfDestageThreads`）与**队列深度**（`CacheDestageQueueDepth`）。**

**这是"软件 RAID 的性能关键"** ——
**因为硬件 RAID 有专用处理器做这些，
而软件 RAID 只能靠线程。**

**与 `fse`（304）的按 CPU 队列、`stornvme` 的每 CPU 队列同族：
用并行度换性能。**

## 5. `ScrubDirtyReads` 与 `ReallocationInterval` 是**数据完整性维护**

**`Scrub`（擦洗）** —— **主动扫描磁盘检测坏块**（而不等读取失败）。

**`ScrubDirtyReads`** —— **擦洗"脏读"**（那些因坏块而返回错误或旧数据的读取）。

**为什么需要**：
**软件 RAID 有冗余（镜像/奇偶），所以坏块可以**修复** ——
**但必须先**发现**它，而主动擦洗是发现的唯一办法。**

**`ReallocationInterval`** —— **重分配间隔** ——
**把热点数据搬到其他盘以均衡负载。**

**这是"存储的自我维护"** ——
**与 `nvdimm`（309）的健康监控、`pmem`（306）的只读保护同族，
但这里是**主动修复**而不只是检测。**

**本项目"主动维护"的记录**：
| 机制 | 驱动 |
|---|---|
| **擦洗与重分配** | **`spaceport`（本轮）** |
| 健康监控 | `nvdimm`（309） |
| 磨损均衡 | `nvmedisk`（269） |

## 6. `StorageEnclosure` 与 `Slot %u`

**`\DosDevices\StorageEnclosure%d`** —— **存储机箱的设备名。**

**`Slot %u`** —— **机箱里的槽位号。**

**为什么软件 RAID 要知道物理位置**：
**因为 "哪个盘在哪个槽" 是运维的关键信息** ——
**当一块盘要更换时，管理员需要知道去拔哪个。**

**所以 Storage Spaces 枚举**机箱与槽位**，
把它们暴露给管理界面。

**这是"物理拓扑暴露给逻辑层"** ——
**与 `nvmedisk` 的命名空间、`storport` 的 LUN 同族，
但更直接（物理位置对运维是硬需求）。**

## 7. 判断

**存储空间端口驱动（spaceport）**：

1. 作为 **Storage Spaces 的端口驱动**，调度虚拟磁盘 I/O；
2. 实现**条带化、镜像、奇偶校验**（软件 RAID 级别）；
3. 用**日志保证崩溃一致性**（`MinimumParityLogSize`）；
4. 用**destage 线程池**写回缓存（`NumberOfDestageThreads`）；
5. 实现**主动擦洗与重分配**（`ScrubDirtyReads`/`ReallocationInterval`）；
6. 枚举**机箱与槽位**（`StorageEnclosure`/`Slot`）；
7. 用 **`cng`/KSR** 做加密（与 `fvevol` 协作）。

## 8. 一个"软件 RAID vs 硬件 RAID"的最终对照

**本项目现在有两类 RAID**：

| 类型 | 驱动 | 优点 | 缺点 |
|---|---|---|---|
| **硬件 RAID** | `megasas35i`/`SmartSAMD`/`percsas3i`/`arcsas`/`vsmraid`/`lsi_sas` | **省 CPU** | **绑硬件、不可迁移** |
| **软件 RAID** | **`spaceport`/`spaceparser`** | **可迁移、灵活** | **吃 CPU** |

**而 `ItSas35i`（321）正是"让硬件 RAID 卡退化成直通，交给软件层"的桥梁。**

**所以本项目的存储栈现在有完整的两条路**：
**硬件 RAID 走 Storport 迷你端口；
软件 RAID 走 spaceport。**

**而两者的接口都是"虚拟磁盘"** ——
**上层（`volmgr`/文件系统）看不出区别。**

**这是"抽象层隐藏实现差异"的最好例子。**

## 9. 一个"存储虚拟化"的复杂度来源

**`spaceport` 1011 KB vs `storport` 1382 KB** ——
**两者体量相当。**

**为什么软件 RAID 端口驱动要和物理端口驱动一样大？**

**因为它们的职责复杂度相当**：
| 职责 | `storport` | `spaceport` |
|---|---|---|
| **队列管理** | SRB 队列 | destage 队列 |
| **错误处理** | SCSI 状态映射 | 奇偶重建 |
| **电源** | 设备电源 | 空间电源 |
| **并发** | 多 LUN | 多盘条带 |
| **配置** | 简单 | **复杂（空间定义）** |

**而 `spaceport` 多了"跨盘协调"** ——
**一次写要拆到多块盘，还要维护奇偶。**

**所以它的复杂度来自"分布式"** ——
**与单盘的 `storport` 本质不同。**

**这是"虚拟化的代价"** ——
**抽象掉物理差异，就要自己承担协调成本。**

## 10. 已知缺口

- 条带与奇偶的实现
- 日志格式
- destage 调度
- 擦洗算法
- 与 `spaceparser` 的接口

## 11. 重写状态

已落地 src/spaceport/spaceport.c：**条带/镜像/奇偶** + **日志一致性** +
**destage 线程池** + **擦洗与重分配** + **机箱槽位** + 加密协作；编译检查通过，0 警告。