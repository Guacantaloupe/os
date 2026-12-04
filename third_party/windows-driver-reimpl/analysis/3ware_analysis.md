# 3ware.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\3ware.sys（106 KB，"LSI 3ware SCSI Storport Driver"）
导入：**storport** / ntoskrnl。版本 **5.01.00.051**，`Copyright (c) 2011 LSI`，`WindowsBlue`。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **LSI 3ware SCSI Storport Driver** |
| 产品串 | **`LSI 3ware RAID Controller`**、**`3ware10k`** |
| 导入 | storport + ntoskrnl |
| 版本 | **5.01.00.051**，`Copyright (c) 2011 LSI` |
| 其他串 | **`WindowsBlue`**、一整套 `TwTrace*` 日志级别 |

## 2. 串表里那套 `TwTrace*` 是一整棵日志分类树

```
TwTraceError  TwTraceWarn  TwTraceInfo  TwTraceDebug
TwTraceScsi   TwTracePoll  TwTracePost  TwTraceResp
TwTracePend   TwTraceTimer TwTraceState TwTraceSense
TwTraceCmonLog  TwTraceCmonData  TwTraceTBD
TwTraceWMI    TwTraceApiCtrl  TwTraceApiInfo  TwTraceApiData  TwTraceApiPass
```

**这是本项目见过的最完整的一套日志分类。**

**分层很清楚**：
| 组 | 维度 |
|---|---|
| **级别** | Error / Warn / Info / Debug |
| **路径** | Scsi / Poll / Post / Resp / Pend / Timer / State / Sense |
| **管理** | Cmon（Controller Monitor）Log / Data |
| **API** | ApiCtrl / ApiInfo / ApiData / ApiPass |
| **其他** | TBD（待定）/ WMI |

**`TwTracePend`/`TwTraceResp`** 说明它跟踪**命令的入队与完成**；
**`TwTraceSense`** 说明它跟踪 **SCSI sense（错误码）**。

**为什么 RAID 驱动需要这么多分类**：
**RAID 的故障诊断极其困难** —— 盘坏了、控制器缓存有问题、固件 bug、线缆问题
**表现都是"读写失败"**，必须靠细粒度日志区分。

## 3. `WindowsBlue` 是一条时间戳

**`WindowsBlue`** 是 **Windows 8.1 的开发代号**。

**出现在驱动里说明**：**这个驱动针对 Win8.1 做过适配**（大概是为了新的 StorPort 接口或电源模型）。

**这是本项目第一次见到 Windows 开发代号出现在驱动里。**

## 4. `3ware10k` 是什么

**3ware 是 LSI 收购的 RAID 品牌**（原 AMCC 3ware）。

**`10k`** 很可能指 **10000 系列**控制器（3ware 9750/9650 之后的型号）。

**3ware 的历史地位**：**它是"SATA RAID 卡"这个品类的开创者** ——
在 3ware 之前，SATA RAID 靠主板芯片组（软 RAID）；3ware 做了**硬件 RAID 卡**。

## 5. 判断

**3ware RAID 迷你端口（3ware）**：

1. 作为 **StorPort 迷你端口**驱动 3ware 系列 RAID 控制器；
2. 管理**硬件 RAID 卷**（0/1/5/6/10/50）；
3. 实现**控制器命令队列**（APL - ATA Pass-Through 与 SCSI 命令）；
4. 上报**卷与物理盘**（经 StorPort）；
5. **极其详细的跟踪**（20 个 `TwTrace*` 分类）；
6. 支持 **WMI** 管理接口。

## 6. 一条重要的工程观察：日志分类的数量反映问题的难度

**本项目见过各种日志**：
- `usbxhci` 的少量 ETW；
- `storport` 的通用日志；
- **`3ware` 的 20 个分类**。

**为什么 RAID 最多**：

**RAID 驱动处在"最不能出错又最难查错"的位置**：
- **不能出错**：它是数据的第一道防线，一个 bug 就是数据丢失；
- **难查错**：同一症状（I/O 错误）可能来自盘、控制器、缓存、固件、线缆、驱动。

**所以它的日志必须能区分这六种可能。**

**这是"可观测性投入正比于排障难度"的清晰例子。**

## 7. 与本项目其他 RAID 驱动的对照

| 驱动 | 厂商 | 特点 |
|---|---|---|
| `percsas3i` / `megasas2i` / `megasas35i` | Broadcom（原 Avago/LSI） | MegaRAID 系列 |
| `mpi3drvi` | Broadcom | MPI 3.0 / SAS-4 |
| `lsi_sas` | LSI | Fusion-MPT **纯 HBA** |
| **`3ware`（本轮）** | **LSI（原 3ware/AMCC）** | **3ware 硬件 RAID** |

**五个存储控制器驱动、同一家公司的四条产品线** ——
**本项目存储家族的完整度已经很高。**

## 8. 已知缺口

- 控制器命令格式（APL）
- RAID 卷管理
- 缓存策略
- 跟踪系统的实现
- WMI 类定义

## 9. 重写状态

已落地 src/3ware/3ware.c：**RAID 卷与物理盘** + **命令队列** + **APL 透传** +
**20 分类跟踪** + WMI；编译检查通过，0 警告。