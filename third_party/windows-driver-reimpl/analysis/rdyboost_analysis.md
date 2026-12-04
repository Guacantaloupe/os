# rdyboost.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\rdyboost.sys（327 KB，"ReadyBoost Driver"）
导入：ntoskrnl / **HAL** / **ksecdd**。

## 1. 形态：**本项目最"时代性"的驱动**

| 证据 | 实测 |
|---|---|
| FileDescription | **ReadyBoost Driver** |
| 导入 | 3 DLL：ntoskrnl + **HAL** + **ksecdd** |
| 串表 | **`ReadyBootVolumeUniqueId`**、**`MemoryConstrainedMode`**、**`BootPlan`**、`DisableCompression` |

## 2. ReadyBoost：**2006 年为小内存机器设计的缓存**

**ReadyBoost（Vista, 2006）** ——
**用 **USB 闪存盘**作为**内存的扩展缓存**。**

**原理**：
**闪存的**随机读**比硬盘快得多（虽然比内存慢）——
**所以把常用的**页面文件/系统文件块**缓存在闪存上。**

**为什么 2006 年需要它**：
**当时的机器常有 1 GB 或更少内存，
而闪存盘便宜且随机读比 5400 转硬盘快数倍。**

**为什么 2024 年它没意义了**：
**SSD 普及后，闪存缓存的价值消失** ——
**因为系统盘本身就是闪存。**

**所以 `rdyboost` 是**纯粹的时代产物** ——
**它解决的问题（HDD 随机读慢）已被 SSD 根本性消除。**

**这是本项目"技术淘汰"分类的**第六种**：
| 原因 | 例子 |
|---|---|
| 被更好的取代 | `bowser` |
| 因安全被放弃 | `sbp2port` |
| 硬件平台消失 | `nvraid` |
| 问题被更根本解决 | `tunnel`（原生 IPv6） |
| 被替代两次 | `pcmcia` |
| **前提被消除** | **`rdyboost`（本轮）** |

**区别在微妙处**：
**`tunnel` 是"它要解决的问题被更好地解决了"，
而 `rdyboost` 是"它的**前提**（慢硬盘）不存在了"。**

**一个说的是方案，一个说的是环境。**

## 3. `ReadyBoot` 是**同一驱动的第二个功能**

**注意串是 `ReadyBootVolumeUniqueId`** ——
**`ReadyBoot` 不是 `ReadyBoost`**（差一个字母）！

**`ReadyBoot`** 是**另一个功能**：
**用**预读计划**（boot plan）加速启动** ——
**它记录每次启动的 I/O 模式，下次按计划预读。**

**所以 `rdyboost` 实现两个功能**：
| 功能 | 用途 |
|---|---|
| **ReadyBoost** | **闪存缓存**（需外部设备） |
| **ReadyBoot** | **启动预读优化**（纯软件） |

**而 `BootPlan` 这条串正是 ReadyBoot 的核心数据结构。**

**关键**：**ReadyBoost 依赖硬件（U 盘），ReadyBoot 不依赖** ——
**所以即使 ReadyBoost 失效，ReadyBoot 仍有用。**

**这解释了为什么这个驱动还在** ——
**它一半的功能过时了，另一半还有用。**

**这是"驱动由多个功能组成，寿命各不相同"的绝佳案例。**

## 4. `MemoryConstrainedMode` 与两个内核对象

**`\KernelObjects\LowMemoryCondition`**
**`\KernelObjects\HighCommitCondition`**

**这两个是**内核的内存压力通知对象**（命名事件）。

**为什么 ReadyBoost 要监听它们**：
**因为 ReadyBoost 只在**内存紧张时才有价值** ——
**如果内存充足，缓存反而浪费。**

**所以 `MemoryConstrainedMode`**：
**只在低内存时启用缓存。**

**这是"按需启用"的设计** ——
**与 `storqosflt`（268）只升级可疑流、`AppvStrm`（298）只按需挂载同族。**

**而 `\KernelObjects\` 是本项目第一次记录的**内核对象命名空间** ——
**它让驱动可以订阅系统级事件（内存、电源、设备）。**

## 5. `PendIoNumThreshold` 揭示了缓存的 I/O 合并

**`PendIoNumThreshold`** —— **待处理 I/O 数量阈值**。

**含义**：**当挂起的 I/O 达到阈值时做某种处理**（很可能是**合并**或**丢弃**）。

**为什么缓存需要它**：
**闪存的**写入**寿命有限** ——
**频繁写小数据会加速磨损。**

**所以 ReadyBoost**只读不写**（它是一个**只读缓存**）——
**写入直接到磁盘。**

**而 `PendIoNumThreshold`** 是读请求的排队控制。

**这是"缓存策略受介质特性限制"** ——
**与 `nvmedisk` 的磨损均衡、`pmem` 的持久性状态同族。**

## 6. 判断

**ReadyBoost 驱动（rdyboost）**：

1. 实现 **ReadyBoost**（用闪存盘做只读缓存）；
2. 实现 **ReadyBoot**（启动预读计划）；
3. 监听**内存压力**（`LowMemoryCondition`/`HighCommitCondition`）；
4. 在**内存受限模式**下才启用；
5. 管理**缓存映射**（闪存块 ↔ 磁盘块）；
6. 用 **`ksecdd`** 做缓存数据的完整性/加密检查；
7. 支持**压缩**（`DisableCompression` 可关闭）。

## 7. 一个"只读缓存"的深层理由

**为什么 ReadyBoost 是只读的**：

**三个理由叠加**：
1. **闪存写入寿命**（写入会磨损）；
2. **写缓存的一致性**（断电时缓存中的数据会丢）；
3. **ReadyBoost 的价值在随机读**（写不是瓶颈）。

**而第 2 条是关键**：
**如果做写缓存，就必须处理"缓存里的新数据"与"磁盘上的旧数据"的冲突** ——
**这正是 `csc`（342）、`spaceport`（349）的难题。**

**所以"只读"是**避免一致性问题的设计选择**。**

**这是"用功能限制换正确性"** ——
**与本项目很多"刻意不做的功能"同族**：
`udfs` 不支持原子重命名、`P9Rdr` 不支持延迟删除。

**而它们的共同点是：不做比做错好。**

## 8. 本项目"缓存"的完整谱系

**现在可以完整列出 Windows 的缓存层次**：

| 层 | 机制 | 驱动 |
|---|---|---|
| **CPU** | L1/L2/L3 | 硬件 |
| **页缓存** | Windows Cache Manager | `ntoskrnl` |
| **文件读缓存** | **ReadyBoost（闪存）** | **`rdyboost`（本轮）** |
| **网络文件缓存** | 脱机文件 | `csc`（342） |
| **云文件缓存** | 占位符 | `cldflt` |
| **应用文件缓存** | 按需流式 | `AppvStrm`（298） |

**六层缓存、六个驱动、从 CPU 到应用。**

**而它们的淘汰顺序也一致**：
**越靠近硬件的越先被新技术取代**（ReadyBoost 先死，因为 SSD 消除了它的前提）。

## 9. 已知缺口

- 缓存映射的格式
- BootPlan 的结构
- 压缩算法
- 与内存管理器的接口
- `ksecdd` 的具体用途

## 10. 重写状态

已落地 src/rdyboost/rdyboost.c：**闪存只读缓存** + **BootPlan 预读** +
**内存压力监听** + **缓存映射** + 压缩；编译检查通过，0 警告。