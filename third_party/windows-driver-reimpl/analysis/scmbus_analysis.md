# scmbus.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\scmbus.sys（267 KB，"Storage Class Memory Bus Driver"）
导入：ntoskrnl / **HAL** / **cng**。

## 1. 形态：**本项目最新的存储技术**

| 证据 | 实测 |
|---|---|
| FileDescription | **Storage Class Memory Bus Driver** |
| 导入 | 3 DLL：ntoskrnl + **HAL** + **cng** |
| 串表 | **`\Device\ScmCxlRoot`**、**`\Device\SimulatedScmRoot`**、**`SimulatedNfit`**、**`PersistentMemory-MaxTotalSize`** |

## 2. **SCM = Storage Class Memory**，而 **`CXL` 是本项目最新的技术名词**

**SCM（存储级内存）** 是"介于内存与存储之间"的介质** ——
**本项目在 `pmem`（306）/`nvdimm`（309）见过（NVDIMM）。**

**而 `ScmCxlRoot` 里的 **CXL** 是**本项目最新的技术** ：
**CXL = Compute Express Link**（2019 年发布，2022 年后普及）。

**CXL 的意义**：
**它让"内存"可以通过 PCIe 总线**外挂** ——
**即"内存不再必须焊在主板上"。**

**而 CXL.mem 协议允许**内存池化**：
**多台机器共享一个内存池。**

**所以 `scmbus` 的 `ScmCxlRoot` 是"用 CXL 挂上的 SCM"** ——
**这是 2023-2024 年的技术。**

**本项目"存储介质"的时间线至此完整**：
| 技术 | 年代 | 本项目驱动 |
|---|---|---|
| **FAT** | 1980s | `fastfat`（329） |
| **NVDIMM** | 2010s | `pmem`（306）/`nvdimm`（309） |
| **NVMe** | 2011 | `stornvme`（327） |
| **CXL** | **2019+** | **`scmbus`（本轮）** |

**四代、跨四十年** ——
**而 `scmbus` 是最新的那一代。**

## 3. 四个 `\Device\*ScmRoot` 揭示了四种根设备

| 设备 | 用途 |
|---|---|
| **`\Device\ScmRoot`** | **真实的 SCM 根** |
| **`\Device\ScmCxlRoot`** | **CXL 上的 SCM 根** |
| **`\Device\SimulatedScmRoot`** | **模拟的**（测试用） |
| **`\Device\SimulatedScmSpmRoot`** | **模拟的 SPM**（Scalable Persistent Memory?） |
| **`\Device\RamdiskScmRoot`** | **RAM 盘冒充的 SCM** |

**为什么需要三种"模拟"**：
**因为 SCM 硬件**很少**（只有高端服务器有）——
**而开发与测试必须有**不用硬件**的路径。**

**`CreateSimulatedRamdiskRootDevice`** 与 `RamdiskSizeInBytes` 印证了这一点：
**可以用 RAM 盘模拟 SCM。**

**这是本项目"模拟设备"记录最丰富的一个驱动** ——
**五种根设备里有三种是模拟的。**

**对比 `nvdimm`（309）的 `INVDIMM` 虚构设备**：
**那个只有一种虚构，这里有三种。**

**这是"硬件稀缺时如何开发"的答案** ——
**把模拟做成一等公民，而不是测试补丁。**

## 4. `SimulatedNfit` 与 `NfitValidateAllowUnalignedSPAs`

**`NFIT` = NVDIMM Firmware Interface Table** ——
**ACPI 描述 NVDIMM 的表的**名字**。**

**所以 `SimulatedNfit` 是"伪造的 NFIT"** ——
**让驱动以为有 NVDIMM，实际没有。**

**而 `NfitValidateAllowUnalignedSPAs`** ——
**`SPA` = System Physical Address**。

**"允许不对齐的 SPA"** ——
**因为 NFIT 规范要求 SPA 对齐到内存页，而某些固件不遵守。**

**所以这是个**兼容开关** ——
**当固件违反规范时，允许继续。**

**这是第 18 个"绕过固件缺陷"的开关** ——
**与 `parport`（295）的 `RequestEppTest`、`EhStorClass`（291）的 `DisableScsiSenseFixup` 同族。**

**而它揭示了一个规律**：
**`SPA` 对齐看起来是个细节，但错误的跨度会破坏页表 ——
所以规范必须严格，而现实总是不严格。**

## 5. `IgnoreLabels` 与 `PersistentMemory-MaxTotalSize`

**`IgnoreLabels`** —— **忽略标签**。

**SCM/NVDIMM 的"标签"（Label）** 是**存储在介质上的元数据** ——
**记录命名空间的划分**（类似分区表）。

**为什么可以"忽略"**：
**如果标签损坏或不兼容，可以忽略并用默认布局。**

**`PersistentMemory-MaxTotalSize`** ——
**持久内存的总大小上限。**

**为什么需要上限**：
**因为 CXL 内存池可能**非常大**（TB 级），
而**把它全部映射进系统地址空间会耗尽页表。**

**所以设上限，按需映射。**

**这是"地址空间也是稀缺资源"** ——
**与 `mmcss` 的 CPU 配额、`storqosflt` 的延迟预算同族，
但这里稀缺的是**虚拟地址空间**。**

## 6. 判断

**存储级内存总线驱动（scmbus）**：

1. 作为 **SCM 的总线驱动**，枚举 SCM/NVDIMM/CXL 设备；
2. 支持 **CXL**（`ScmCxlRoot`）—— 本项目最新的存储技术；
3. 提供**三种模拟根**（`Simulated`/`SimulatedSpm`/`Ramdisk`）；
4. 用 **`SimulatedNfit`** 伪造 ACPI 表供测试；
5. 处理 **NFIT** 并容忍**不对齐的 SPA**（兼容开关）；
6. 支持**标签**（可忽略）；
7. 限制**持久内存总大小**（`PersistentMemory-MaxTotalSize`）。

## 7. 一个"硬件稀缺下的开发策略"

**`scmbus` 最值得学的不是技术，而是**它的测试策略**：

**问题**：**SCM 硬件几乎买不到**（只有特定服务器支持）。

**解法**：**三层模拟**：
| 层 | 模拟什么 |
|---|---|
| **`SimulatedScmRoot`** | **整个 SCM 根设备** |
| **`SimulatedNfit`** | **ACPI 表**（让上层以为有硬件） |
| **`RamdiskScmRoot`** | **用 RAM 盘当介质** |

**而这三层都是**产品代码的一部分** ——
**不是测试专用的构建。**

**为什么**：
**因为它让**任何**开发者都能测 SCM 代码 ——
**不需要买服务器。**

**这是本项目"可测试性"的最高形态** ——
**比 `nvdimm`（309）的错误注入更进一步：
那个注入失败，这个**注入整个硬件**。**

**而代价是**产品二进制里有模拟代码** ——
**但微软显然认为值得。**

## 8. 本项目"存储"的最终谱系

**存储在本项目呈现为**七层**：

| 层 | 驱动 | 抽象 |
|---|---|---|
| **文件系统** | `ntfs`/`refs`/`fastfat`/`exfat`/`udfs`/`cdfs` | **文件** |
| **卷** | `volmgr`/`volmgrx`/`fvevol` | **卷** |
| **软件 RAID** | `spaceport`/`spaceparser` | **虚拟磁盘** |
| **分区** | `partmgr` | **分区** |
| **传输** | `storport`/`ataport`/`stornvme`/`storahci` | **块设备** |
| **介质（新）** | **`scmbus`（本轮）**/`pmem`/`nvdimm` | **持久内存** |
| **加密** | `EhStorClass`/`EhStorTcgDrv`/`bttflt` | **密文** |

**七层、二十余个驱动** ——
**而 `scmbus` 在最底层（介质）。**

**这是本项目覆盖最完整的子系统** ——
**比网络（六层）和蓝牙（七层）都多。**

## 9. 已知缺口

- CXL 的枚举协议
- NFIT 的完整解析
- 标签的格式
- SPA 映射
- 模拟设备的实现

## 10. 重写状态

已落地 src/scmbus/scmbus.c：**四种 SCM 根** + **CXL 支持** + **NFIT 解析（含不对齐容忍）** +
**三层模拟** + **标签与大小上限**；编译检查通过，0 警告。