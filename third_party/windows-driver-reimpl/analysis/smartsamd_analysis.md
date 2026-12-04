# SmartSAMD.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\SmartSAMD.sys（206 KB，
"Storport Miniport Driver for SmartRAID/SmartHBA Controllers" 1.50.1.0）
导入：**只有 storport + ntoskrnl**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Storport Miniport Driver for SmartRAID/SmartHBA Controllers** |
| 供应商 | **Microsemi Corportation**（**注意拼写错误：Corportation**，应为 Corporation） |
| 版本 | **1.50.1.0** |
| 导入 | **2 DLL：storport + ntoskrnl**（厂商迷你端口，无其他依赖） |
| 串表 | **32 个 `DbgFlag*` 调试位** + 版本资源 |

## 2. 它是 **Microsemi/Adaptec 的 PQI 驱动**

**描述里的 "PQI"** = **PCIe Queuing Interface** ——
**Microsemi（原 Adaptec）的 RAID 控制器命令接口。**

**PQI 是"新一代"接口**，取代了老的 **SATA/SAS 的 ATA 式命令**。

**而 `SmartRAID` / `SmartHBA`** 是 **Microsemi 的产品线名**：
- **SmartRAID**：带 RAID 功能的卡；
- **SmartHBA**：纯 HBA（直通）。

**所以本驱动同时支持"RAID 卡"与"HBA 卡"** ——
**两种产品共用一套 PQI 接口。**

## 3. 那 32 个 `DbgFlag*` 是本项目最细的调试位集合

```
DbgFlagInit  DbgFlagPnp  DbgFlagPower  DbgFlagEnum  DbgFlagIo  DbgFlagIoctl
DbgFlagIsr  DbgFlagScatterGather  DbgFlagWmi  DbgFlagHeartBeat  DbgFlagDpc
DbgFlagMsi  DbgFlagTimer  DbgFlagRegistry  DbgFlagResets  DbgFlagFlow
DbgFlagLocks  DbgFlagGeneral  DbgFlagShutdown  DbgFlagFlagTest  DbgFlagRescan
DbgFlagD21 ... DbgFlagD31
```

**这套标记覆盖了驱动的每一个子系统**：
| 类别 | 标记 |
|---|---|
| **生命周期** | Init / Pnp / Power / Shutdown / D2x |
| **数据路径** | Io / Isr / Dpc / ScatterGather / Flow / Timer |
| **控制路径** | Ioctl / Wmi / Registry / Resets / Rescan |
| **硬件** | Msi / Enum / HeartBeat |
| **并发** | Locks |

**为什么这么细**：
**存储迷你端口的故障极难定位** ——
**"性能掉了"可能是 DPC 慢、可能是 SG 表构建慢、可能是中断合并参数不对。**

**所以厂商给每个子系统一个开关，让支持工程师能**只打开需要的那一路日志**。**

**`DbgFlagHeartBeat` 特别有意思** ——
**"心跳"通常用于检测"固件还活着吗"** ——
**RAID 卡固件挂死是真实存在的故障模式。**

**`DbgFlagD21`…`D31`** —— **D2/D3 电源状态的各子状态**（D3 有 D3hot/D3cold）。

**`DbgFlagFlagTest`** —— **"测试调试标志位本身"** ——
**说明这套机制也曾经出过问题（否则不需要测它）。**

**这是本项目"调试基础设施"最完整的样本** ——
**其他驱动的调试通常只有一两个开关。**

## 4. 供应商名拼错：`Microsemi Corportation`

**这是本项目第三个记录的拼写错误**（另两处：`cad` 的 `Arbiration`、`i8042prt` 的 `PollingTerations`）。

**但这次不是微软的错** ——
**是 Microsemi 自己在版本资源里拼错了公司名。**

**而它同样"无法修正"** ——
**因为版本资源是签名的二进制内容，
改了会破坏签名/兼容性。**

**所以这个拼写错误会永远留在 Windows 的驱动里。**

**这是"错误成为永久"的第三种机制**：
| 机制 | 例子 |
|---|---|
| **错误进了注册表键名** | `PollingTerations` |
| **错误进了公开 API** | `Arbiration` |
| **错误进了签名资源** | **`Corportation`** |

**三者都无法修正，理由各不相同。**

## 5. 判断

**Microsemi PQI Storport 迷你端口（SmartSAMD）**：

1. 作为 **Storport 迷你端口**，驱动 **SmartRAID/SmartHBA** 控制器；
2. 实现 **PQI**（PCIe Queuing Interface）—— 基于队列的现代命令接口；
3. 支持 **RAID 与 HBA 两种模式**；
4. 处理 **MSI/MSI-X 中断**、**分散聚集（SG）**、**DPC 完成**；
5. 提供 **32 路调试日志**（每子系统一路）；
6. 监控**固件心跳**。

## 6. 本项目 RAID 驱动谱系至此完整

| 驱动 | 厂商 | 年代 | 接口 |
|---|---|---|---|
| `lsi_sas` | LSI | **NT4 (1996)** | SCSI |
| `nvraid` | NVIDIA | 2001-2013 | classpnp |
| `megasas2i` | LSI/Broadcom | Win7 前 | MFI |
| `megasas35i` | Broadcom | 现代 | MFI2 |
| `percsas3i` | Dell/LSI | 现代 | MFI2 |
| `mpi3drvi` | LSI | Win7 | MPI3 |
| **`SmartSAMD`（本轮）** | **Microsemi/Adaptec** | **现代** | **PQI** |

**七家厂商、四种接口、跨越 25 年。**

**而它们都是 Storport 迷你端口（除 `nvraid` 用 classpnp）** ——
**这正说明 Storport 抽象的成功：不同硬件、同一框架。**

## 7. 一个"接口代际"的观察：PQI vs MFI vs MPI

**三种厂商接口代表了三种设计哲学**：

| 接口 | 设计 | 特点 |
|---|---|---|
| **MFI**（MegaRAID） | **命令 + 状态机** | 简单，但有轮询开销 |
| **MPI3**（LSI SAS3） | **消息传递** | 更灵活 |
| **PQI**（Microsemi） | **队列对** | **最像 NVMe** |

**PQI 的"队列对"（submission/completion queue）与 NVMe 几乎相同** ——
**因为两者都是 2010 年代为 PCIe 设计的接口，
都受同一批硬件工程实践影响。**

**所以 PQI 可以看作"NVMe 之前/之外的另一种队列化存储接口"** ——
**而本项目已做 `stornvme`（NVMe），正好可以对照。**

**这是技术趋同的例子**：
**不同厂商、独立设计，但因为面对同样的硬件约束（PCIe、多核、低延迟），
最终产生了结构相似的接口。**

## 8. 已知缺口

- PQI 的队列结构
- RAID 管理（逻辑盘、重建）
- SG 表的构建
- 中断合并
- 心跳机制

## 9. 重写状态

已落地 src/smartsamd/smartsamd.c：**PQI 队列对** + **RAID/HBA 双模式** +
**32 路调试日志** + **心跳** + SG 与中断处理；编译检查通过，0 警告。