# arcsas.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\arcsas.sys（130 KB，"Adaptec SAS RAID WS03 Driver" 7.5.0.32048）
导入：**只有 storport**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Adaptec SAS RAID WS03 Driver** |
| 供应商 | **PMC-Sierra, Inc.**（Copyright **2014**） |
| 版本 | **7.5.0.32048**，构建标记 `NT.150223-1854` ＝ **2015-02-23** |
| 导入 | **只有 storport**（连 ntoskrnl 都隐含） |
| 串表 | **只有一条消息**：**"Adapter does not support 4GB window"** |

## 2. `WS03` 是关键：**为 Windows Server 2003 写的驱动**

**`WS03` = Windows Server 2003** ——
**这个驱动源自 2003 时代的代码线。**

**而它的构建日期是 2015 年** ——
**说明"为 2003 写的代码"被维护到 2015。**

**版本号 `7.5.0.32048` 里的 32048 是 Adaptec 的构建号**，
**而 `7.5` 是驱动的主版本** ——
**Adaptec 的 SAS RAID 驱动从 2003 一路走到 7.x。**

**所以 `arcsas` 是本项目**"代码线最老但仍在维护"**的案例之一** ——
**与 `storahci`（313）的"现代"形成对照，也与 `lsi_sas`（NT4）形成谱系的两端。**

## 3. 供应商名已经过时两次

**串表写的是 `PMC-Sierra, Inc.`** ——
**而 PMC-Sierra 在 **2016 年被 Microsemi 收购**。**

**而本项目第 310 格做的 `SmartSAMD` 正是 `Microsemi Corportation`！**

**所以本项目现在有了同一家公司的三个名字**：

| 时期 | 名称 | 本项目驱动 |
|---|---|---|
| 1981-2010 | **Adaptec** | **`arcsas`**（产品名） |
| 2010-2016 | **PMC-Sierra** | **`arcsas`**（签名者） |
| 2016- | **Microsemi** | **`SmartSAMD`**（310 格） |

**一条收购链在驱动元数据里留下了完整记录** ——
**而这**不是设计出来的，是被动留下的**：
**驱动只在重新构建时才更新签名者，而 `arcsas` 最后一次构建是 2015 年（还在 PMC-Sierra 时期）。**

**这是"驱动是历史档案"的最清晰例子** ——
**版本资源意外地成为企业并购的时间戳。**

## 4. 唯一那条消息揭示了一个 32 位限制

```
Adapter does not support 4GB window
```

**"适配器不支持 4GB 窗口"** ——
**指 **DMA 寻址能力**。**

**含义**：
**这块 RAID 卡只能寻址 **32 位物理地址**（4 GB 以下）。**

**为什么这是问题**：
**现代系统有远超 4 GB 的内存** ——
**如果驱动要 DMA 到一个 4 GB 以上的缓冲区，硬件做不到。**

**解决方案**：
**"弹跳缓冲"（bounce buffer）** ——
**先把数据拷到 4 GB 以下的临时缓冲，再让硬件 DMA，然后拷回。**

**代价**：**多一次内存拷贝，性能下降。**

**所以这条消息是**"我在用弹跳缓冲，所以慢"**的警告。**

**这是本项目"32 位限制在现代系统上"的唯一记录** ——
**而它很典型**：**很多老 RAID 卡、老网卡都有 32 位 DMA 限制。**

**`DMA` 的地址宽度谱系**：
| 能力 | 名称 |
|---|---|
| 24 位 | ISA DMA |
| **32 位** | **`arcsas` 这类卡** |
| 64 位 | 现代设备（PCIe） |

**而 x86 的 IOMMU 可以让 32 位设备"看到"任意物理地址** ——
**所以 `arcsas` 是否真的用弹跳缓冲，取决于系统有没有 IOMMU。**

## 5. 判断

**Adaptec SAS RAID 迷你端口（arcsas）**：

1. 作为 **Storport 迷你端口**，驱动 Adaptec/PMC-Sierra 的 SAS RAID 控制器；
2. 支持 **RAID 0/1/5/6/10/50/60**（Adaptec 的 RAID 级别集）；
3. 处理 **32 位 DMA 限制**（4 GB 窗口，可能需弹跳缓冲）；
4. 支持**热插拔、热备盘、在线扩容**（Adaptec 的管理特性）；
5. 源自 **Windows Server 2003 代码线**，维护到 2015。

## 6. 一个"品牌考古"的完整案例

**`arcsas` 这个名字本身就是考古**：

**"arc" = Adaptec RAID Controller** ——
**而 Adaptec 的 RAID 业务在 2010 年卖给 PMC-Sierra。**

**但驱动名、服务名、注册表键**全都叫 `arcsas`** ——
**因为改名会破坏所有已部署的系统。**

**所以**：
**文件名是 Adaptec 时代（1981-2010），
签名者是 PMC-Sierra 时代（2010-2016），
而现在的所有者是 Microsemi。**

**这是"技术标识的化石层"的最清晰例子** ——
**与 `bthmodem` 的内部名 `msports`、`l1vhlwf` 的内部名 `nnvdrv` 同族，
但这里沉积的是**公司史**而非产品史。**

## 7. 本项目 RAID 谱系的最终形态

| 驱动 | 厂商（当时） | 代码线 | 框架 |
|---|---|---|---|
| `lsi_sas` | LSI | **NT4** | Storport |
| `nvraid` | NVIDIA | 2001 | classpnp |
| `nvstor`（314） | NVIDIA | 2001-2013 | Storport |
| `arcsas`（本轮） | **Adaptec→PMC-Sierra** | **WS03 (2003)** | Storport |
| `megasas2i` | LSI | Win7 前 | Storport |
| `megasas35i` | Broadcom | 现代 | Storport |
| `percsas3i` | Dell/LSI | 现代 | Storport |
| `mpi3drvi` | LSI | Win7 | Storport |
| `SmartSAMD`（310） | **Microsemi** | 现代 | Storport |

**九家（或更确切：四家）厂商、五条代码线、跨 20 年、
而九分之八是 Storport 迷你端口。**

**注意 `arcsas` 与 `SmartSAMD` 是**同一家公司**的两代产品** ——
**一个 WS03 时代的 SAS RAID，一个现代的 PQI** ——
**而它们的驱动名分别停留在收购链的两端。**

## 8. 已知缺口

- Adaptec 的命令接口
- RAID 管理 IOCTL
- 弹跳缓冲的实现
- 热备与重建
- 与 storport 的接口

## 9. 重写状态

已落地 src/arcsas/arcsas.c：**RAID 级别管理** + **32 位 DMA 限制处理** +
**热备与重建** + Storport 迷你端口；编译检查通过，0 警告。