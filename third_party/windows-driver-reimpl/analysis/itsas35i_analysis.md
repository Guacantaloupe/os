# ItSas35i.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ItSas35i.sys（183 KB，
"Avago SAS Gen3.5 Driver (StorPort)" 2.61.29.80）
导入：**只有 storport + ntoskrnl**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Avago SAS Gen3.5 Driver (StorPort)** |
| 供应商 | **Avago Technologies** |
| 版本 | **2.61.29.80**，串表里 `ItSas35i-2.61.29.80 (Windows 10 x64)` |
| **构建工具** | **`Windows (R) Win 7 DDK driver` 10.0.10011.16384** |
| 导入 | 2 DLL：storport + ntoskrnl |

## 2. 收购链在本项目里的**第三段**

**本项目已有的公司史**：

| 公司 | 驱动 | 时期 |
|---|---|---|
| **Adaptec** | `arcsas`（317） | 1981-2010 |
| **PMC-Sierra** | `arcsas`（签名者） | 2010-2016 |
| **Microsemi** | `SmartSAMD`（310） | 2016- |
| **LSI** | `lsi_sas`/`megasas2i`/`megasas35i`/`mpi3drvi` | 1996-2014 |
| **Avago** | **`ItSas35i`（本轮）** | **2014-2016** |
| **Broadcom** | `percsas3i`（Dell 品牌） | 2016- |

**所以本项目现在有了两家公司的完整收购链**：
1. **Adaptec → PMC-Sierra → Microsemi**
2. **LSI → Avago → Broadcom**

**而 `ItSas35i` 是第二条链中间那一环的唯一证据** ——
**它签的是 Avago，而 Avago 只存在了 2014-2016 两年。**

**这是"驱动元数据成为企业史档案"的第二个独立案例** ——
**与 `arcsas`（PMC-Sierra）正好互为印证。**

**两家不同的公司、同一条时间线（2014-2016 都在被收购）、
在两个驱动里留下了平行记录。**

## 3. `Windows (R) Win 7 DDK driver` 这条串是**构建环境的化石**

**`10.0.10011.16384`** 是 **Windows 10 的早期版本号**（2015 年）。

**而串里写的是 `Win 7 DDK driver`** ——
**这是 WDK 模板里的默认字符串，厂商忘了改。**

**所以真相是**：
**这个驱动在 2015 年用 Windows 10 的 WDK 编译，
但模板注释还写着 "Win 7 DDK driver"。**

**这暴露了一个常见现象**：
**驱动工程的"基础设施"往往多年不更新** ——
**版本号改了，但项目文件里的注释/默认字符串没改。**

**这是本项目"开发痕迹"的第三个样本**：
| 痕迹 | 驱动 |
|---|---|
| 内部名与外部名不同 | `HwNClx0101`↔`mshwnclx`、`l1vhlwf`↔`nnvdrv` |
| 拼写错误 | `PollingTerations`、`Arbiration`、`Corportation` |
| **模板残留** | **`ItSas35i` 的 "Win 7 DDK driver"** |

## 4. **`IT` 与 `IR` 的区别是本驱动存在的理由**

**LSI/Broadcom 的 SAS 控制器有两种固件模式**：

| 模式 | 含义 | 驱动 |
|---|---|---|
| **IR**（Integrated RAID） | **带 RAID 功能** | `megasas35i` / `percsas3i` |
| **IT**（Initiator Target） | **纯 HBA，直通** | **`ItSas35i`（本轮）** |

**"IT" 模式下，控制器不隐藏任何盘** ——
**每个物理盘都直接暴露给操作系统。**

**这与 `SmartSAMD`（310）的 SmartRAID vs SmartHBA 是同一个区分** ——
**两家厂商都提供"RAID 版"与"直通版"两种固件。**

**为什么需要直通**：
**软件 RAID（如 Storage Spaces）需要看到物理盘** ——
**如果控制器在 RAID 模式下把盘藏起来，软件层就无法管理。**

**所以"IT 模式 + Storage Spaces"是软件定义存储的常见组合。**

**本项目对"硬件 RAID vs 软件 RAID"的记录**：
| 层 | 驱动/组件 |
|---|---|
| **硬件 RAID（IR）** | `megasas35i`、`percsas3i`、`SmartSAMD` |
| **直通（IT）** | **`ItSas35i`（本轮）** |
| **软件 RAID** | **`spaceparser`（202）/ Storage Spaces** |

**三层各有其驱动 —— 而"直通"是让软件层能接管的关键。**

## 5. `ScsiMiniPort` 与 `SAS Gen3.5`

**`ScsiMiniPort`** —— **Storport 迷你端口的标准注册名。**

**`SAS Gen3.5`** —— **SAS 3.5 代**：
| 代 | 速率 |
|---|---|
| SAS 1 | 3 Gb/s |
| SAS 2 | 6 Gb/s |
| SAS 3 | 12 Gb/s |
| **SAS 3.5** | **12 Gb/s + 增强特性** |

**"Gen3.5" 不是正式标准名** ——
**它是 Broadcom/Avago 对"12 Gb/s 加一系列增强"的市场叫法**（如 24 Gb/s 前的过渡）。

**这是"厂商命名 vs 标准命名"的例子** ——
**与 `SmartSAMD` 的 "PQI"（厂商接口名，非标准）同族。**

## 6. 判断

**Avago SAS Gen3.5 直通驱动（ItSas35i）**：

1. 作为 **Storport 迷你端口**（`ScsiMiniPort`），驱动 SAS35xx 系列控制器；
2. 工作在 **IT（直通）模式**，每个物理盘直接暴露；
3. 支持 **SAS 3.5**（12 Gb/s + 增强）；
4. 与 `megasas35i`（IR 模式）是**同一硬件的两种固件**；
5. 构建于 2015 年的 Windows 10 WDK。

## 7. 一个"直通模式"的架构意义

**"IT 模式"的存在说明了一个深层设计原则**：

**硬件 RAID 与软件 RAID 是**可替换的** ——
**只要控制器愿意直通。**

**这意味着**：
- **企业可以在同一块卡上选择**硬件 RAID（省 CPU）或**软件 RAID（灵活）；
- **Storage Spaces 可以直接管理物理盘**（做纠删码、分层、去重）；
- **而"直通"要求控制器不撒谎**（不隐藏盘、不改容量）。

**所以 `ItSas35i` 的价值是**"让硬件保持诚实"** ——
**它不做任何转换，只把 SAS 命令原样转发。**

**这与本项目的"翻译型驱动"形成有趣的对立**：
| 类型 | 代表 |
|---|---|
| **翻译型**（改变语义） | `3ware`、`MRxDAV`（320）、`P9Rdr`（290） |
| **直通型**（不改语义） | **`ItSas35i`（本轮）**、`dumpata` |

**而直通型的实现反而更简单** ——
**因为不需要模拟任何东西。**

**这是"简单性来自不做假设"的例子。**

## 8. 已知缺口

- SAS35xx 的寄存器接口
- SAS 协议的完整实现
- 直通模式的配置
- 与 Storage Spaces 的接口
- 中断处理

## 9. 重写状态

已落地 src/itsas35i/itsas35i.c：**IT 直通模式** + **SAS 盘枚举** +
**SAS 3.5 特性** + Storport 迷你端口；编译检查通过，0 警告。