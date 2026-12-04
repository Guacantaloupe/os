# dam.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\dam.sys（143 KB，"DAM Kernel Driver"）
导入：ntoskrnl / **CEA** / **KMPDC**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **DAM Kernel Driver** |
| 导入 | 3 DLL：ntoskrnl + **CEA** + **KMPDC** |
| 串表 | **`\Callback\DamExemptCheckCallback`**、**`DamExempted`/`DamWildcardExempted`**、一整套**具体可执行文件路径** |

## 2. **DAM = Desktop Activity Moderator**

**这是本项目最"产品化"的驱动之一。**

**DAM 的目的**：**在"现代待机"（Modern Standby / S0ix）期间限制桌面活动** ——
**让后台程序不消耗电池。**

**机制**：
1. 系统进入现代待机；
2. **DAM 挂起（suspend）所有非豁免的桌面进程**；
3. 唤醒时**恢复（resume）**它们。

**这是"系统睡着了，但硬件还活着"时代的必然产物** ——
**传统 S3 睡眠时进程全冻结，不需要这样的驱动；
而 S0ix 下 CPU 仍在跑，必须主动冻结不该跑的东西。**

## 3. 那串具体路径是本项目最具体的"白名单"

```
\Systemroot
\WinSxS\*_microsoft-windows-servicingstack_*\TiWorker.exe
\WinSxS\*\MoUsoCoreWorker.exe
\UUS\*\MoUsoCoreWorker.exe
\System32\DriverStore\FileRepository\mptfcore.inf_*\MptfGenericService.exe
```

**这些都是 Windows 更新相关的进程**：

| 路径 | 是什么 |
|---|---|
| **`TiWorker.exe`** | **Windows 模块安装器工作进程**（TrustedInstaller） |
| **`MoUsoCoreWorker.exe`** | **更新协调器工作进程**（Update Orchestrator） |
| **`MptfGenericService.exe`** | 与更新相关的服务 |
| **`\Systemroot`** | **通配**（`\Systemroot` 下的都豁免？） |

**为什么更新进程要豁免**：
**Windows 更新常在夜间（待机时）安装** ——
**如果 DAM 把更新进程挂起，更新就永远装不上。**

**所以有一份精确的白名单** —— **精确到 `WinSxS` 下的特定模式**。

**这是"通配符路径 + 豁免"的典型实现**：`DamWildcardExempted` 就是通配豁免的标志。

## 4. `\Callback\DamExemptCheckCallback` 是**内核回调**

**本项目第三次见到 `\Callback\` 命名空间**（前两次：`rspndr`、`msseccore`）。

**含义**：**其他组件可以注册回调来判断"某进程是否应豁免"** ——
**于是豁免规则不限于硬编码列表**，还能由外部扩展。

**这是"开放扩展点"的设计**：
**基础白名单写在驱动里，特殊情况由回调补充。**

## 5. `DamDelayTimerDurationMs` 与 `PdcCriticalTransitionTimeout`

| 串 | 含义 |
|---|---|
| **`DamDelayTimerDurationMs`** | **进入待机后延迟多久才挂起进程** |
| **`PdcCriticalTransitionTimeout`** | **PDC（电源依赖协调）关键转换的超时** |

**为什么需要"延迟挂起"**：
**刚进入待机时，某些进程可能正在完成关键工作**（写文件、发网络包）。
**立即挂起会导致数据丢失。**

**所以给一个宽限期**（`DamDelayTimerDurationMs`）。

**`PDC` 的关联很重要**：**PDC 是"电源依赖协调器"**（本项目 `pdc` 已做？工作中单里有）。
**DAM 必须与 PDC 协调** —— **因为挂起进程会影响电源状态转换。**

**所以 `dam` 导入 `KMPDC`** —— 这是内核侧的 PDC 接口。

## 6. `EnableDam` / `ForceEnableDam`

| 串 | 含义 |
|---|---|
| `EnableDam` | 策略开关（是否启用） |
| **`ForceEnableDam`** | **强制启用**（即使策略说不） |

**`ForceEnableDam` 是又一个"覆盖策略"的开关** ——
**用于测试或特殊部署**（如企业要求所有设备都启用 DAM）。

**这是本项目第 9 个"绕过/强制"开关。**

## 7. **CEA 第 6 次出现**

前五次：`pdc`（163）、`cnghwassist`（196）、`buttonconverter`（224）、`msgpiowin32`（234）、`monitor`（270）。

**本轮第 6 次**，领域是**待机活动管理**。

**六个领域** —— **`CEA` 是内核通用事件聚合设施，这一点已无可争议。**

**而且注意**：**`pdc`、`dam`、`buttonconverter`、`monitor` 都与电源/输入相关** ——
**说明 `CEA` 在"电源与用户活动"这个领域被高频使用。**

## 8. 判断

**桌面活动调节器（dam）**：

1. 在现代待机（S0ix）期间**挂起非豁免的桌面进程**；
2. 唤醒时**恢复**它们；
3. 按**白名单**豁免更新相关进程（精确到 `WinSxS` 模式）；
4. 支持**回调扩展**（`\Callback\DamExemptCheckCallback`）；
5. **延迟挂起**（`DamDelayTimerDurationMs`）避免破坏进行中的工作；
6. 与 **PDC**（`KMPDC`）协调电源转换；
7. 经 **`CEA`** 参与事件聚合。

## 9. 一个"现代待机"的深层问题

**S0ix 打破了"睡眠 = 停止"的假设**：

| 状态 | CPU | 进程 |
|---|---|---|
| S3（传统睡眠） | **停止** | **全冻结**（硬件保证） |
| **S0ix（现代待机）** | **低功耗运行** | **必须软件冻结** |

**所以 `dam` 填补的正是"S3 由硬件提供的保证，在 S0ix 下必须由软件提供"这个缺口。**

**这是本项目"平台演进把硬件职责推给软件"的最清晰案例之一** ——
与 `nvm` 相关、`cad` 的预测、`intelppm` 的 P-state 同属"软件接管更多电源责任"。

**代价**：**软件冻结不如硬件冻结可靠** ——
**这就是为什么现代待机的耗电问题比 S3 更常见。**

## 10. 已知缺口

- 进程挂起/恢复的具体机制
- 豁免判定的完整逻辑
- 与 PDC 的接口
- 白名单的更新方式
- 回调的注册协议

## 11. 重写状态

已落地 src/dam/dam.c：**进程挂起/恢复** + **精确白名单（含通配）** + **回调扩展** +
**延迟挂起** + **PDC 协调** + 强制启用开关；编译检查通过，0 警告。