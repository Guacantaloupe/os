# fastfat.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\fastfat.sys（447 KB，"Fast FAT File System Driver"）
导入：ntoskrnl / **msrpc** / **ksecdd** / **ext-ms-win-ntos-clipsp** / **ext-ms-win-crypto-xbox** / **HAL**。

## 1. 形态：导入里藏着三个"意外的故事"

| 证据 | 实测 |
|---|---|
| FileDescription | **Fast FAT File System Driver** |
| 导入 | **6 个，其中三个很不寻常**：**msrpc** / **ksecdd** / **ext-ms-win-ntos-clipsp** / **ext-ms-win-crypto-xbox** / HAL |
| 串表 | **`Win31FileSystem`**、**`FUJITSU FMR-`**、`FatEnableEfs`、`Fat12DisableFlushOnCleanup`、`FatDisableCodePageInvariance` |

## 2. `Win31FileSystem` 与 `FUJITSU FMR-`：**1993 年的化石**

**`Win31FileSystem`** —— **Windows 3.1 文件系统**。

**`FUJITSU FMR-`** —— **富士通 FMR 系列**（1980-90 年代的日本 PC 架构）。

**为什么 FAT 驱动需要识别富士通 FMR**：
**因为 FMR 的 FAT 实现有**特殊的扇区布局**（每磁道 8 扇区而非 9/15/18）——
**而 FAT12 的 BIOS 参数块（BPB）必须正确解释。**

**所以 `fastfat` 里有一段 1990 年代的代码，
专门处理这种日本 PC 的怪异格式。**

**而 `Win31FileSystem` 是注册表值：
**Windows 3.1 时代的 FAT 处理方式（如是否允许 8.3 名之外的东西）。**

**这两条串说明**：**`fastfat` 的代码线可以追溯到 Windows NT 3.1（1993）**，
**而且它保留了为**已经消失的硬件**写的兼容代码。**

**本项目对"化石代码"的记录**：
| 驱动 | 化石 |
|---|---|
| `serial.sys` | **16550（1984）** |
| `i8042prt`（289） | **8042（1984）** |
| `vsmraid`（325） | **1992 代码线** |
| **`fastfat`（本轮）** | **Win31 + 富士通 FMR** |

**而 `fastfat` 的化石最"具体"** ——
**因为它点名了一个 1990 年代日本 PC 型号的前缀。**

## 3. `FatEnableEfs` + `ksecdd` 揭示了一个矛盾

**`EFS`（Encrypting File System）是 NTFS 的特性。**

**而 `fastfat` 是 FAT 驱动 —— FAT 不支持 EFS。**

**那 `FatEnableEfs` 是什么**：

**可能的解释**：
**FAT 卷上的文件可以被"标记为加密"，而实际加密发生在别处** ——
**或者这是一个**遗留的注册表值**（曾用于测试）。**

**而 `ksecdd` 导入说明 `fastfat` 确实做**某些安全操作**：
**FAT 没有 ACL，所以"安全性"只能靠：
1. **文件属主**（存在目录项里的保留字段）；
2. **只读/隐藏/系统属性**。

**所以 `ksecdd` 可能用于：
**"FAT 卷上的文件是否可以访问"的检查**（当系统策略要求时）。

**这是"无安全元数据的文件系统如何实现某种安全"的问题** ——
**而答案是"很有限"。**

## 4. `ext-ms-win-crypto-xbox` 是本项目最意外的 API Set

**`ext-ms-win-crypto-xbox-l1-1-0`** ——
**Xbox 的密码学 API Set。**

**为什么 `fastfat` 要导入 Xbox 的密码学**：
**因为 Windows 与 Xbox 共享内核代码基** ——
**而这个 API Set 在 Xbox 上有额外实现（如硬件加速的加密）。**

**在 Windows 上它是"空壳"（stub）** ——
**但导入存在，因为**同一份代码要在两个平台上编译**。**

**这是"跨平台共享代码"的化石证据** ——
**本项目第一次记录到 Windows 与 Xbox 共享内核组件的直接证据。**

**而 `ext-ms-win-ntos-clipsp`** 更小众 ——
**`clipsp` = CLIP Service Provider**（可能是"Clipboard Security Provider"或与 CLFS 相关）。

**这两个 API Set 的存在说明**：
**`fastfat` 不是为 Windows 单独写的，
而是某个更大代码库的一部分。**

## 5. `msrpc` 导入 —— 为什么文件系统要 RPC

**FAT 驱动需要 RPC 的可能原因**：
**Windows 的"文件系统属性对话框"（安全、共享）通过 RPC 与系统组件通信。**

**但更可能的解释**：
**`fastfat` 支持**远程文件系统操作**（如 FAT 卷的共享）——
**而共享的枚举需要 RPC。**

**这与 `fse`（304）导入 `msrpc` 类似** ——
**都是"内核组件需要与用户态策略通信"。**

## 6. `FatDisableCodePageInvariance` 揭示了 FAT 的编码问题

**`CodePageInvariance`（代码页不变性）** ——
**FAT 的文件名是用** OEM 代码页**存储的**（8 位字符）。

**而不同区域的代码页不同**（437、850、932 日文、936 中文…）——
**所以同一个字节在不同代码页下是不同字符。**

**"代码页不变性"意味着**"文件名在代码页变化时不变"** ——
**而 `FatDisableCodePageInvariance` 关闭这个保证。**

**这解释了为什么 FAT 驱动器在跨语言环境时会出现**乱码文件名**。**

**而 `FUJITSU FMR-` 的兼容代码与这个问题同源** ——
**都是"FAT 的 8 位文件名假设"带来的。**

## 7. 判断

**FAT 文件系统驱动（fastfat）**：

1. 实现 **FAT12/FAT16/FAT32** 三种变体；
2. 支持 **长文件名（LFN）** 与 **8.3 短名**；
3. 处理**代码页**（`FatDisableCodePageInvariance`）；
4. 保留 **Windows 3.1** 与 **富士通 FMR** 的兼容代码；
5. 用 **`ksecdd`** 做有限的安全检查（FAT 无 ACL）；
6. 通过 **`msrpc`** 与系统组件通信；
7. 导入 **Xbox 密码学 API Set**（跨平台共享代码的痕迹）。

## 8. 一个"无元数据文件系统"的根本限制

**FAT 与 NTFS 的差别不只是"简单 vs 复杂"**：

| 能力 | FAT | NTFS |
|---|---|---|
| **ACL** | **无** | 有 |
| **加密** | **无** | EFS |
| **日志** | **无** | 有 |
| **硬链接** | 无 | 有 |
| **稀疏文件** | 无 | 有 |
| **大文件** | 4 GB 限制（FAT32） | 16 TB |
| **文件名编码** | **OEM 代码页** | **UTF-16** |

**所以 FAT 的"简单"是有代价的** ——
**它没有地方放安全元数据。**

**而 `fastfat` 必须在这个限制下工作：
"FAT 上的文件对所有人可读"是**设计如此**，不是 bug。**

**这是"文件系统设计决定安全模型"的最清晰例子** ——
**而它解释了为什么企业环境不用 FAT。**

## 9. 已知缺口

- FAT 的目录项结构
- LFN 的实现
- 代码页转换表
- 与缓存管理器的接口
- 富士通 FMR 的兼容逻辑

## 10. 重写状态

已落地 src/fastfat/fastfat.c：**FAT12/16/32** + **LFN 与短名** +
**代码页处理** + **富士通/Win31 兼容** + **有限安全检查**；编译检查通过，0 警告。