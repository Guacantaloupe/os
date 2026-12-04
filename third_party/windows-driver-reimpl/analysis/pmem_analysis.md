# pmem.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\pmem.sys（195 KB，"Persistent memory driver"）
导入：ntoskrnl / **HAL** / **cng**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Persistent memory driver** |
| 导入 | 3 DLL：ntoskrnl + **HAL** + **cng** |
| 串表 | **`\Device\PhysicalMemory`**、**`DefaultAtomicityMode`**、**`IgnorePhysicalNvdimms`**、**一整套"何时转只读"的策略** |

## 2. 持久内存（PMem）与 NVDIMM 是什么

**PMem** 是一种**断电后仍保留内容的内存**：
- **NVDIMM-N**：DRAM + 闪存 + 超级电容（断电时把 DRAM 刷进闪存）；
- **NVDIMM-F**：纯闪存，像内存一样寻址；
- **Intel Optane DC Persistent Memory**（3D XPoint）。

**关键特性**：**CPU 可以直接用 `mov` 指令读写它**（字节寻址），
**而不是像磁盘那样需要块 I/O。**

**所以它介于内存与存储之间** ——
**而 `pmem.sys` 把它**当磁盘暴露**（`\Device\Harddisk%d`），
于是文件系统可以像用 SSD 一样用它，**但获得了接近内存的延迟。**

## 3. 串表里那套"何时转只读"是核心安全设计

| 串 | 含义 |
|---|---|
| **`ReadOnlyOnPersistenceLoss`** | **持久性丢失时转只读** |
| **`ReadOnlyOnDataLoss`** | **数据丢失时转只读** |
| **`ReadOnlyOnHealthCheckFailure`** | **健康检查失败时转只读** |
| `NeverReadOnly` | 永不转只读（危险） |
| `CheckBttAtStart` | 启动时检查 BTT |
| `ZeroFirstSectors` | 清零首扇区 |

**为什么"持久性丢失"必须转只读**：

**PMem 的整个价值是"断电后数据还在"。**
**如果控制器报告"我的后备电源坏了"（持久性丢失），
那么后续写入**可能在下一次断电时丢失** ——
**而应用以为它已持久化。**

**所以最安全的反应是**：**立刻转只读** ——
**让写入失败，而不是让写入"看起来成功但实际会丢"。**

**这是"宁可拒绝服务，不可欺骗"的原则** ——
**与 `cdfs` 拒绝写、`storqosflt` 拒绝不可达延迟目标同族。**

## 4. `DefaultAtomicityMode` 揭示了 PMem 的另一个难题

**原子性（Atomicity）**：**一次写入要么全成功，要么全失败。**

**PMem 的原子性单位是 8 字节（或 16 字节）** ——
**超过这个大小的写入**可能被撕裂（torn write）。

**而文件系统与数据库需要**更大的原子单位**（如 4 KB 扇区）。**

**解决方案**：**BTT（Block Translation Table）** ——
**在 PMem 上模拟"原子扇区"**（用日志/影子写）。

**`DefaultAtomicityMode` 就是选**：
- **`None`** —— 无原子性（最快）；
- **`Sector`** —— 扇区原子（BTT，较慢但安全）；
- **`Memory`** —— 内存原子（仅 8 字节）。

**`CheckBttAtStart` 印证了 BTT 的存在。**

**这是"硬件原子性小于软件需求"的经典问题** ——
**与 `UASPStor`（277）的"USB 无 ACK 所以协议层自带校验"同构。**

## 5. `\Device\PhysicalMemory` 与 `cng` 导入

**`\Device\PhysicalMemory`** 是**物理内存的裸访问接口** ——
**`pmem` 用它来映射 PMem 的物理地址范围。**

**注意**：**这个接口在现代 Windows 上对用户态受限**（只给内核），
**因为直接访问物理内存是极大的能力。**

**而 `cng` 导入的含义**：
**PMem 设备可能支持"加密"** —— 或者更可能：
**DriveLock / 持久内存的命名空间加密**（类似 SED）。

**推断并标注**：**PMem 的命名空间可以被加密（Intel 的 PMem 支持），
`cng` 用于密钥处理。**

## 6. 判断

**持久内存驱动（pmem）**：

1. 把 **NVDIMM/PMem** 暴露为 **`\Device\Harddisk%d`**（块设备）；
2. 用 **`\Device\PhysicalMemory`** 映射物理范围；
3. 实现 **BTT**（块翻译表）提供原子扇区（`CheckBttAtStart`）；
4. 按 `DefaultAtomicityMode` 选择原子性级别；
5. **在持久性/数据/健康三类故障时转只读**；
6. 可能支持**命名空间加密**（`cng`）。

## 7. 一个"介质语义"的深层问题

**PMem 打破了存储的一个基本假定**：**"写下去就安全了"。**

**磁盘上**：`write()` 返回后数据在缓存里，**`flush` 后才安全**。
**PMem 上**：`write()` 返回后数据**真的在介质里**（如果持久性正常）——
**所以 `flush` 几乎免费。**

**这正是 PMem 最大的卖点**（数据库不需要 WAL 能省很多）。

**但代价是**：**"持久性"本身成了需要监控的状态**（那三条 `ReadOnlyOn*`）——
**磁盘不需要监控"我的数据会不会消失"，而 PMem 需要。**

**这是"新硬件带来新的失效模式"的清晰例子** ——
**与 `ExecutionContext`（281）"隔离核带来 NUMA 亲和性问题"同族。**

## 8. 本项目"存储抽象"的完整层次

| 驱动 | 抽象成什么 |
|---|---|
| `storport`/迷你端口 | **SCSI 磁盘** |
| `nvmedisk`（269） | **NVMe 磁盘** |
| `applessd`（253） | **Apple SSD** |
| `vdrvroot`（258） | **VHD 磁盘（虚构）** |
| **`pmem`（本轮）** | **持久内存（当磁盘）** |

**五种完全不同的物理介质、同一个 `\Device\Harddisk%d` 抽象。**

**这是本项目对"存储抽象层"最完整的呈现** ——
**而差异全在 `ReadOnlyOn*` 这类"介质特性的显式表达"里。**

## 9. 已知缺口

- NVDIMM 的 ACPI/NFIT 描述
- BTT 的实现
- 原子性模式的具体行为
- 健康检查的来源
- 加密的实现

## 10. 重写状态

已落地 src/pmem/pmem.c：**块设备暴露** + **BTT 原子性** + **三类只读转换** +
**物理内存映射** + 健康状态；编译检查通过，0 警告。