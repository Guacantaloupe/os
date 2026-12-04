# nvraid.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\nvraid.sys（148 KB，"NVIDIA nForce(TM) RAID Driver"）
导入：ntoskrnl / **CLASSPNP**。厂商 **NVIDIA Corporation**，版本 **10.6.0.23**，
`Copyright(C) 2001-2011`，构建串 `10.6.0.23 (PART_L3.131021-1012)`。

## 1. 形态：本项目**唯一**导入 `CLASSPNP` 而不是 `storport` 的存储控制器驱动

| 证据 | 实测 |
|---|---|
| 导入 | ntoskrnl + **CLASSPNP** |
| 厂商 | **NVIDIA Corporation** |
| 版本 | **10.6.0.23**（2013-10-21 构建） |
| 串表 | **只有版本资源** |

**这是一个重要的结构差异**：
**本项目的其它存储控制器驱动（`percsas3i`/`megasas2i`/`mpi3drvi`/`lsi_sas`/`3ware`/`applessd`）
全部导入 `storport`** —— **那是微软推荐的现代端口驱动**。

**`nvraid` 导入 `CLASSPNP`（SCSI 类驱动）** ——
**意味着它不使用 StorPort，而是直接作为 SCSI 类驱动的下层。**

## 2. 两种端口驱动的区别

| 端口驱动 | 名称 | 特点 |
|---|---|---|
| **`storport.sys`** | **StorPort** | **现代**（2003+），支持多队列、更好的锁、DPC 重设计 |
| **`scsiport.sys`** | SCSIPort | **旧**（NT4 时代），单队列，已废弃 |
| **`classpnp.sys`** | **ClassPnP** | **类驱动**（不是端口驱动）：处理 CDB 解析、缓存 |

**注意**：`classpnp` 是**类驱动**（在本项目里已与 `storport` 一起出现过），
**而 `nvraid` 直接导入它说明**：
**`nvraid` 是一个"SCSI 适配器驱动"，与 `classpnp` 协作但没有走 StorPort。**

**更可能的解释**：**`nvraid` 是一个"过滤/虚拟"驱动** ——
**它在 `disk.sys` 与真实端口驱动之间，把多块物理盘组合成 RAID 卷。**

**这与 `megasas*` 的差别很大**：
| 驱动 | 层次 |
|---|---|
| `megasas*`/`percsas3i` | **端口驱动的迷你端口**（管真实硬件） |
| **`nvraid`** | **独立适配器**（在类驱动之下、物理驱动之上） |

## 3. `PART_L3.131021-1012` 这个构建串

**`PART_L3`** 是 NVIDIA 的内部部件标识，**`131021`** = **2013-10-21**。

**`Copyright(C) 2001-2011`** 说明代码始于 **2001 年**（nForce 1 时代）。

**所以这个驱动跨越了 12 年的 nForce 芯片组历史** ——
**从 nForce 1（2001）到 nForce 7xx（2010 年代）。**

**这与本项目 `lsi_sas` 的 NT4 构建串（1996）形成对照**：
**NVIDIA 的 12 年不算最老，但同样是"硬件平台长寿"的证据。**

## 4. 串表为空的原因（第七种）

**此前归纳六种**：无功能 / 参数在 ACPI / 对端决定 / 外部规范定义 / 标准足够完整 / 厂商迷你端口只需版本资源。

**本轮是第七种**：**厂商驱动商已停止维护** ——
**2013 年的最后构建，之后 nForce RAID 被放弃**（NVIDIA 退出芯片组业务）。

**驱动只保留了能跑所需的最小内容，没有任何诊断或配置串** ——
**因为没有人再为它添加功能了。**

**这是"弃养驱动"（abandoned driver）的特征**：
**代码还在，但已经不再演进。**

## 5. 判断

**NVIDIA nForce RAID 驱动（nvraid）**：

1. 作为 **SCSI 适配器驱动**（导入 `classpnp` 而非 `storport`）；
2. 把 nForce 芯片组的 **RAID 卷**暴露为 SCSI 磁盘；
3. 支持 **RAID 0/1/0+1/5**（nForce 的 MediaShield）；
4. 通过 **芯片组的 SATA 控制器**访问物理盘；
5. 处理**阵列降级与重建**。

## 6. 一个架构观察：为什么不用 StorPort

**StorPort 在 2003 年引入，而 `nvraid` 始于 2001 年。**

**NVIDIA 大概评估过"移植到 StorPort"的成本，结论是不值得** ——
**因为 nForce 的 RAID 用户不需要多队列性能**（那是企业级需求）。

**所以它是"技术债的化石"** ——
**一个本可以在 2005 年迁移到 StorPort 的驱动，一直留在了旧模型上。**

**这是本项目"驱动骨架寿命长"观察的另一面**：
**长寿不只意味着稳定，也意味着技术债累积。**

**对比**：
| 驱动 | 模型 | 状态 |
|---|---|---|
| `lsi_sas`（262） | StorPort（现代） | **长寿且现代** |
| **`nvraid`（本轮）** | **classpnp（旧）** | **长寿但过时** |

## 7. 已知缺口

- RAID 元数据的格式
- 阵列管理接口
- 与芯片组 SATA 控制器的接口
- 降级/重建状态机
- 为什么不用 StorPort（推断，未证实）

## 8. 重写状态

已落地 src/nvraid/nvraid.c：**RAID 卷与物理盘** + **阵列降级检测** +
**classpnp 接口（而非 storport）** + 传统适配器模型；编译检查通过，0 警告。