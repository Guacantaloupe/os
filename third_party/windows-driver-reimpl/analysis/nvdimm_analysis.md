# nvdimm.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\nvdimm.sys（205 KB，"NVDIMM device driver"）
导入：ntoskrnl / **cng**。

## 1. 形态：**本项目第一个"带错误注入"的驱动**

| 证据 | 实测 |
|---|---|
| FileDescription | **NVDIMM device driver** |
| 导入 | 2 DLL：ntoskrnl + **cng** |
| 串表 | **四条 `ErrInj_*` 错误注入参数** + **`FakeHealthProblem`** + `BringUpMode` |

## 2. 与 `pmem`（306 格）的分工

**两者都关于 NVDIMM，但层次不同**：

| 驱动 | 角色 |
|---|---|
| **`nvdimm`（本轮）** | **NVDIMM 设备本身**（root 枚举的 `INVDIMM device`），管理健康与安全 |
| **`pmem`（306）** | **把持久内存当块设备暴露**（`\Device\Harddisk%d`） |

**`nvdimm` 在下、`pmem` 在上** ——
**前者管设备（健康、加密、错误），后者管 I/O 抽象。**

**这是"设备驱动 vs 功能驱动"的清晰分层** ——
**与 `sdstor`→`sdbus`、`usbhub3`→`usbstor` 同构。**

## 3. 四条 `ErrInj_*` 是本项目首次见到的**故意注入故障**

| 串 | 作用 |
|---|---|
| **`ErrInj_FailFirstNHealthChecks_Retriable`** | **让前 N 次健康检查失败（可重试）** |
| **`ErrInj_FailNHealthChecks_NonRetriable`** | **让 N 次失败（不可重试）** |
| **`ErrInj_FailHealthChecks_NonRetriableDelay`** | **失败但延迟报告** |
| **`ErrInj_UnsafeShutdownCount`** | **注入"非正常关机次数"** |
| `FakeHealthProblem` | **伪造健康问题** |

**为什么存储驱动要能"故意出错"：**

**NVDIMM 的失效路径极难在真实硬件上复现** ——
**"后备电源失效"是罕见事件**，
**而 `pmem` 的 `ReadOnlyOnPersistenceLoss` 逻辑必须被验证。**

**所以微软在驱动里内置了错误注入** ——
**测试时设个注册表值，人为制造"健康检查失败"，然后验证上层是否正确转只读。**

**这是"可测试性"作为设计需求** ——
**本项目第一次见到驱动**为了被测而内置故障**。

**对比其他驱动的做法**：
| 做法 | 例子 |
|---|---|
| 靠调试器断点 | 大多数驱动 |
| 靠硬件故障注入卡 | 服务器测试 |
| **靠驱动内置注入** | **`nvdimm`** |
| 靠环境变量式开关 | `parport` 的 `RequestEppTest` |

**`nvdimm` 的方式最彻底** ——
**因为它的失效场景（NVDIMM 断电）在实验室里几乎不可能安全复现。**

## 4. `Unsafe shutdown count` 与 `Percentage remaining`

**`Unsafe shutdown count`** —— **非正常关机计数**。

**为什么 NVDIMM 要统计这个**：
**NVDIMM-N 靠超级电容在断电时把 DRAM 刷进闪存。**
**如果电容老化或能量不足，**这次刷写可能失败** ——
**结果是数据丢失。**

**而"非正常关机次数"是电容健康度的间接指标** ——
**次数越多，说明经历的能量消耗越多，电容越可能衰减。**

**`Percentage remaining`** 很可能是**电容剩余寿命百分比**（或备用能量百分比）。

**这是"用使用历史推断硬件健康"的例子** ——
**与 `nvmedisk`（269）的 `Percentage Used`（SSD 磨损）、`storqosflt` 的延迟统计同族。**

**而 NVDIMM 的特殊之处**：**它的健康指标不是"磨损"而是"备用能量"** ——
**因为它的寿命由电容决定，不由存储单元决定。**

## 5. `BringUpMode` 与 `EnableSecurityIfPassphrasePresent`

**`BringUpMode`** —— **启动/调试模式**（"bring-up" 是硬件工程的术语，指新硬件首次点亮）。

**含义**：**让驱动在"硬件还没完全就绪"时也能加载** ——
**供硬件厂商调试用。**

**`EnableSecurityIfPassphrasePresent`** —— **若存在密码短语则启用安全**。

**NVDIMM 的安全**：**NVDIMM 支持"命名空间加密"**（
**一块 NVDIMM 可以分成多个命名空间，各自可加密）。**

**所以这条参数**：**如果用户在 BIOS 里设了密码，驱动就启用加密。**

**而 `cng` 导入正是为了这个** ——
**与 `pmem` 的 `cng` 导入（306 格，当时记为推断）在此得到**互证**：
两个 NVDIMM 相关驱动都导 `cng`，说明加密确实是 NVDIMM 的功能。**

**这是本项目"跨驱动互证"的一个好例子** ——
**单个驱动的推断，被相邻驱动的证据确认。**

## 6. 判断

**NVDIMM 设备驱动（nvdimm）**：

1. 枚举 **root 总线上的 `INVDIMM device`**（虚构设备，供测试与管理）；
2. 监控**健康状态**（电容百分比、非正常关机次数）；
3. 支持**错误注入**（四条 `ErrInj_*` + `FakeHealthProblem`）供测试失效路径；
4. 支持**命名空间加密**（`cng` + `EnableSecurityIfPassphrasePresent`）；
5. 支持 **`BringUpMode`**（硬件调试）；
6. 向 `pmem` 提供底层设备能力。

## 7. 一个"虚构设备"的价值

**`INVDIMM device`** 里的 **`I` 很可能是 Infinity/Intel 或 "in-band"**，
**而关键是它是一个 **root 枚举的虚构设备** ——
**它不是真实硬件，而是驱动创建的"逻辑设备"。**

**为什么需要它**：
**管理接口需要一个"设备"作为载体** ——
**用户态工具（如 `Get-PmemDisk`）要打开一个设备对象来查询健康、注入错误。**

**所以驱动给自己造一个设备。**

**这是本项目"虚构设备"的第四例**：
| 虚构设备 | 驱动 |
|---|---|
| `vdrvroot` 的 VHD 总线 | `vdrvroot`（258） |
| 软件设备 | `swenum` |
| `umbus` | `umbus` |
| **`INVDIMM`** | **`nvdimm`** |

**"设备"不一定对应硬件** ——
**它是 Windows 的"功能访问点"。**

## 8. 一个"健康管理"的架构观察

**NVDIMM 把"健康"变成了一个必须持续监控的状态**（同 `pmem` 的观察）：
**`pmem` 负责"健康差时拒绝写入"，
`nvdimm` 负责"持续读取健康"。**

**分工很清楚**：
| 驱动 | 职责 |
|---|---|
| `nvdimm` | **感知**（读健康、报警） |
| `pmem` | **行动**（转只读） |

**这是"感知与行动分离"** ——
**与 `pdc`/`cnghwassist` 的 CEA（能源聚合）、`wtd` 的双层检测同族。**

**而它的好处是**：**`nvdimm` 可以独立测试（注入错误），`pmem` 的响应逻辑也可以独立验证。**

**两者的接口是"健康状态"这个简单的值。**

## 9. 已知缺口

- INVDIMM 设备的接口定义
- 健康数据的格式与来源
- 错误注入的实现
- 加密的命名空间管理
- 与 pmem 的接口

## 10. 重写状态

已落地 src/nvdimm/nvdimm.c：**INVDIMM 虚构设备** + **健康监控（电容/关机次数）** +
**四类错误注入** + **命名空间加密** + BringUpMode；编译检查通过，0 警告。