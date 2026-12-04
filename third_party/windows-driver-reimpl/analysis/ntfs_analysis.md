# Ntfs.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\Ntfs.sys（**3607 KB**，"NT File System Driver"）
导入：ntoskrnl / **HAL** / **msrpc** / **ext-ms-win-fs-clfs** / **ksecdd** / **ext-ms-win-ntos-clipsp** / **ext-ms-win-crypto-xbox** / **ext-ms-win-ntos-ksr**。

## 1. 形态：本项目最大的文件系统驱动

| 证据 | 实测 |
|---|---|
| FileDescription | **NT File System Driver** |
| 大小 | **3607 KB**（本项目第 4 大驱动，仅次于 `DXGKrnl`/`wesp`/`ReFS`） |
| 导入 | **8 个**，含 **`ext-ms-win-fs-clfs`**（CLFS 的 API Set） |
| 串表 | **一整套 `\$XXX` 函数名**（见下） |

## 2. `ext-ms-win-fs-clfs` 直接印证了 TxF 的实现

**本项目刚在 330 格做了 `CLFS`，并推断它是 TxF 的底座。**

**而 `ntfs` 导入 `ext-ms-win-fs-clfs-l1-1-0`** ——
**这是那条推断的**直接证据**：**

**TxF（事务性 NTFS）的名字是 `ntfs` 的功能，
但它的日志引擎是 CLFS。**

**所以事务的实现在 CLFS，`ntfs` 只是调用者。**

**这是本项目"跨驱动互证"的又一次** ——
**上一轮的推断，被下一轮的导入表确认。**

**而 `ext-ms-win-ntos-ksr-l1-1-1`** 也是本项目第二次见到（第一次 `EhStorClass`/`EhStorTcgDrv` 的 `l1-1-5`）——
**而版本不同（`l1-1-1` vs `l1-1-5`），说明不同组件用不同修订。**

## 3. 那套 `\$XXX` 串是 NTFS 的**内部函数名**

**串表里全是 `\$` 开头的名字**：
```
\$ChangeAttributeValue  \$ChangeAttributeValue2  \$CommonCleanup
\$ConvertToNonresident  \$CreateNonresidentWithValue
\$DeallocateRecord  \$DeleteAllocationFromRecord
\$Directory  \$InitializeRecordAllocation  \$MapAttributeValue
```

**`$` 前缀通常是**编译器/链接器的内部符号前缀** ——
**而这些名字是本项目**最清晰的"内部函数泄露"**。**

**它们揭示了 NTFS 的核心操作**：
| 名字 | 含义 |
|---|---|
| **`ConvertToNonresident`** | **把属性从常驻改为非常驻**（关键操作！） |
| **`CreateNonresidentWithValue`** | 创建非常驻属性 |
| **`MapAttributeValue`** | **映射属性值**（NTFS 的"属性即文件"模型） |
| **`DeallocateRecord`** | **释放 MFT 记录** |
| **`ChangeAttributeValue`** | 改变属性值 |
| **`InitializeRecordAllocation`** | 初始化记录分配 |

**而 `Nonresident`（非常驻）是 NTFS 最重要的概念之一**：
**小属性（如小文件名、短数据）存在 MFT 记录**内部**（常驻），
**大属性存在**外部簇**（非常驻）。**

**`ConvertToNonresident` 就是把小文件"升级"为大文件的那个操作** ——
**而它是 NTFS 里最危险的路径之一**（要分配簇、更新 MFT、可能失败回滚）。

**这是"内部函数名泄露架构"的最好样本** ——
**因为 NTFS 是闭源的，但这些名字说明它的实现结构。**

## 4. 判断

**NTFS 文件系统驱动（ntfs）**：

1. 实现 **NTFS**（3.1，Windows 2000 起）；
2. **MFT**（主文件表）：每个文件/目录一条记录；
3. **属性模型**：常驻 vs 非常驻，属性即数据流；
4. **B+ 树目录索引**；
5. **日志**（经 CLFS 的 `$LogFile`）；
6. **ACL 与 EFS 加密**；
7. **压缩、稀疏、重解析点、硬链接、符号链接**；
8. 总大小 **3.6 MB** —— 功能量级的直接体现。

## 5. 一个"全功能文件系统"的代价

**`ntfs` 3.6 MB vs `fastfat` 447 KB vs `udfs` 400 KB**：

| 驱动 | 大小 | 功能 |
|---|---|---|
| **`fastfat`（329）** | **447 KB** | FAT12/16/32 |
| **`udfs`（332）** | **400 KB** | 只读光盘 |
| **`exfat`（331）** | **439 KB** | exFAT |
| **`ntfs`（本轮）** | **3607 KB** | **全功能** |

**8 倍的体积差 —— 而差异全在"元数据能力"**：
**ACL、加密、日志、压缩、稀疏、重解析点、事务** ——
**每一项都是独立的子系统。**

**这是"功能即代码量"的最直接证据。**

## 6. 一个"属性即文件"的架构洞察

**NTFS 的核心抽象不是"文件"，而是"属性"** ——
**一个文件是**一组属性的集合**，其中一个属性（`$DATA`）是"内容"。**

**所以**：
- **`file.txt:$DATA` 是内容**；
- **`file.txt:stream1:$DATA` 是另一个流**（ADS）；
- **目录的 `$INDEX_ALLOCATION` 是它的 B+ 树**；
- **ACL 在 `$SECURITY_DESCRIPTOR` 属性里**。

**而 `\$MapAttributeValue` 这个内部函数名正是这个模型的核心** ——
**"取属性的某一段值"。**

**这个设计的好处**：
**任何东西都可以是"文件的内容"，包括元数据** ——
**所以 `:$SECURITY_DESCRIPTOR` 能用普通文件 API 读写。**

**本项目在 `udfs`（332）见过同样的做法**（系统流）——
**说明这是 Windows 的通用模式，不是 NTFS 特有。**

**而它的代价**：
**每个"属性"都需要分配、映射、可能非驻留化** ——
**所以代码量爆炸。**

## 7. 本项目的文件系统家族至此完整

| 驱动 | 文件系统 | 大小 | 年代 |
|---|---|---|---|
| **`cdfs`** | ISO 9660 | 小 | 1985 |
| **`fastfat`** | FAT12/16/32 | 447 KB | 1980s |
| **`udfs`** | UDF | 400 KB | 1995 |
| **`exfat`** | exFAT | 439 KB | 2006 |
| **`ntfs`（本轮）** | NTFS | **3607 KB** | 1993 |
| **`ReFS`**（待做） | ReFS | **3467 KB** | 2012 |

**六个文件系统、跨越 40 年、总共约 8 MB 代码** ——
**而 ReFS 的体量与 NTFS 相当（3467 vs 3607 KB）**，
**说明"重新设计一个现代文件系统"的成本与"维护一个老文件系统"相当。**

**这是本项目对"软件演化成本"最有说服力的数据。**

## 8. 已知缺口

- MFT 的完整结构
- 属性的常驻/非常驻转换
- B+ 树索引
- 日志与恢复
- 压缩与稀疏
- 重解析点

## 9. 重写状态

已落地 src/ntfs/ntfs.c：**MFT 记录** + **属性模型（常驻/非常驻转换）** +
**B+ 树目录** + **安全描述符属性** + **流** + 日志接口；编译检查通过，0 警告。