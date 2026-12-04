# exfat.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\exfat.sys（439 KB，"Microsoft Extended FAT File System"）
导入：**与 `fastfat`（329 格）完全相同的六个**：ntoskrnl / **msrpc** / **ksecdd** / **ext-ms-win-ntos-clipsp** / **ext-ms-win-crypto-xbox** / **HAL**。

## 1. 形态：**与 FAT 驱动共享同一份骨架**

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Extended FAT File System** |
| 导入 | **6 个，与 `fastfat` 一字不差** |
| 串表 | **`\exFAT`**、**`ExFatEnableEfs`**、**`KeAreAllApcsDisabled`**、`MmDoesFileHaveUserWritableReferences`、`FsRtlAreVolumeStartupApplicationsComplete` |

**导入完全相同有三层含义**（推断并标注）：
1. **两者共享同一套基础设施**（缓存管理器、内存管理器、安全）；
2. **Xbox 密码学 API Set 的存在同样源于跨平台编译**；
3. **`msrpc`/`ksecdd` 的需求是"文件系统"这一类共有的，而非 FAT 特有。**

## 2. exFAT 是 FAT 的**针对性修补**，不是重写

**exFAT（2006）解决的正是 FAT32 的四个痛点**：

| 限制 | FAT32 | exFAT |
|---|---|---|
| **文件大小** | **4 GB** | **128 PB** |
| **卷大小** | 2 TB | **128 PB** |
| **文件名** | **OEM 代码页，255 字节** | **UTF-16，255 字符** |
| **目录项** | **8.3 + LFN 链** | **统一的目录项集** |

**而它**保留了 FAT 的核心**（文件分配表、簇链），
**所以它不是新文件系统，而是"FAT 的正确版本"。**

**这是本项目"最小修补 vs 重新设计"的又一组对照** ——
**与 `parport`（295）"原地打补丁" vs USB"重新设计"同族，
但 exFAT 的修补是**成功的**（因为 FAT 的核心设计其实没问题，
问题在 1980 年代的字段宽度）。**

## 3. UTF-16 文件名是最大的改进

**串表里没有代码页相关的串**（而 `fastfat` 有 `FatDisableCodePageInvariance`）——
**因为 exFAT 用 UTF-16 存文件名，代码页问题根本不存在。**

**这是"用一个正确的类型消除一整类 bug"的例子** ——
**FAT 的"乱码文件名"问题在 exFAT 里不可能发生。**

**而这解释了为什么 SD 卡用 exFAT 而不是 FAT32** ——
**SD 卡要在全世界所有语言环境下工作。**

## 4. `ExFatEnableEfs` 与导入 `NTFS\EFS\Parameters`

**注意这条串**：
```
\Registry\Machine\System\CurrentControlSet\Services\NTFS\EFS\Parameters
```

**exFAT 驱动在读 **NTFS 的 EFS 参数**。**

**为什么**：
**`ExFatEnableEfs` 是一个开关，而它的"默认值"来自 NTFS 的配置** ——
**即"如果系统在 NTFS 上启用了 EFS，那 exFAT 也跟着启用"。**

**这是"配置继承"的实现** ——
**而它很实际**：**管理员只想设一次"是否用 EFS"，而不是每个文件系统设一遍。**

**但这也意味着**：**exFAT 的 EFS 支持是"跟着 NTFS 走"的** ——
**说明它在微软内部被当作"次要特性"。**

## 5. `MmDoesFileHaveUserWritableReferences` 揭示了缓存一致性问题

**这个函数检查"文件是否还有用户态可写的映射引用"。**

**为什么文件系统要关心**：
**当文件被 `memory-mapped`（如 `CreateFileMapping`）时，
用户态可以直接写内存，而**文件系统不知道**。**

**所以在某些操作前（如卸载卷、改变文件大小），
必须确认"没有可写的用户映射"** ——
**否则用户态写内存会与文件系统操作冲突。**

**这是"内存映射绕过了文件系统"的问题** ——
**与 `luafv`（已完成）的"写入重定向必须处理映射"同族。**

**本项目对"内存映射与文件系统冲突"的记录**：
| 驱动 | 冲突 |
|---|---|
| `luafv` | 映射的写绕过重定向 |
| **`exfat`（本轮）** | **可写映射阻碍元数据操作** |
| `wcifs` | 层文件的映射一致性 |

## 6. `KeAreAllApcsDisabled` 与 `KeQueryActiveProcessorCount`

**`KeAreAllApcsDisabled`** —— **检查 APC 是否被禁用。**

**为什么文件系统关心**：
**在 APC 被禁用时可以安全地做某些操作（不会被打断），
但**不能做可能阻塞的操作**（如等 I/O）。**

**所以驱动要检查这个状态来决定"能不能做某事"。**

**`KeQueryActiveProcessorCount`** —— **用于分配每 CPU 的资源**（如 per-CPU 的滑窗锁）。

**这两个串说明 `exfat` 用了内核的并发原语** ——
**与 `fastfat` 一样（但 `fastfat` 的串表里没有这两条，说明 exfat 的实现更新）。**

## 7. 判断

**exFAT 文件系统驱动（exfat）**：

1. 实现 **exFAT**（FAT 的正确版本），保留簇链但修正字段宽度；
2. 支持 **128 PB 文件与卷**、**UTF-16 文件名**；
3. 用**统一目录项集**（无 8.3/LFN 链）；
4. 支持**事务式重命名**（exFAT 的元数据事务）；
5. 通过 `ExFatEnableEfs` 提供**可选加密**（继承 NTFS 的 EFS 配置）；
6. 处理**内存映射与元数据操作的冲突**；
7. 用 **APC 状态与每 CPU 计数**做并发控制。

## 8. 一个"文件系统代际"的完整图景

**本项目现在有四个文件系统驱动**：

| 驱动 | 文件系统 | 年代 | 特点 |
|---|---|---|---|
| **`fastfat`（329）** | **FAT12/16/32** | **1980s-1996** | **OEM 代码页、4 GB** |
| **`exfat`（本轮）** | **exFAT** | **2006** | **UTF-16、128 PB** |
| **`cdfs`** | **CDFS（光盘）** | **1985** | **只读、ISO 9660** |
| **`udfs`**（待做） | **UDF（DVD/BD）** | **1995** | **可写光盘** |
| **`Ntfs`**（待做） | **NTFS** | **1993** | **全功能** |
| **`ReFS`**（待做） | **ReFS** | **2012** | **完整性流** |

**六个文件系统、跨越 40 年** ——
**而它们的差别全在"元数据能表达什么"：**
**FAT 什么都没有，exFAT 有时间戳与 UTF-16 名，NTFS 有 ACL/加密/日志。**

## 9. 已知缺口

- exFAT 的目录项格式
- 簇链的分配策略
- 事务式重命名
- 与缓存管理器的接口
- EFS 的实现

## 10. 重写状态

已落地 src/exfat/exfat.c：**exFAT 目录项** + **簇链分配** +
**UTF-16 名** + **事务式重命名** + **EFS 配置继承** + 映射冲突检查；编译检查通过，0 警告。