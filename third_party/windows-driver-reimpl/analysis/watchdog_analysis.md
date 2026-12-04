# watchdog.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\watchdog.sys（147 KB，"Watchdog Driver"）
导入：ntoskrnl / **ext-ms-win-ntos-werkernel-l1-1-0.dll**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Watchdog Driver** |
| 导入 | 2 DLL：ntoskrnl + **ext-ms-win-ntos-werkernel-l1-1-0** |
| 串表 | `\...\Control\Watchdog\Logging`、**`BreakOnError`/`BreakOnAssertion`**、**`SystemSetupInProgress`/`UpgradeInProgress`**、`MaxObjectNumber`、`0-LevelSizeLg2` |

## 2. `wer` 这个 API Set 是判据

**`ext-ms-win-ntos-werkernel-l1-1-0`** —— `wer` = **Windows Error Reporting**。

**所以 `watchdog` 不是"看门狗定时器"，而是 WER 的内核侧实现**：
- 收集**故障现场**（崩溃、挂起、资源耗尽）；
- 决定**是否上报**给微软；
- 在**安装/升级期间抑制上报**。

**这与名字给人的第一印象完全不同**——"watchdog" 听起来像硬件定时器，
实际是**故障报告的内核代理**。

## 3. 串表解读

| 串 | 含义 |
|---|---|
| **`BreakOnError`** / **`BreakOnAssertion`** | 出错/断言时**进入调试器**（开发者开关） |
| **`SystemSetupInProgress`** | **安装进行中**——此时故障多半是已知的第三方驱动问题，**抑制上报**以免淹没数据 |
| **`UpgradeInProgress`** | 升级进行中，同理 |
| `\...\WinSetup` | 安装状态来源 |
| `\...\Watchdog\Logging` | 日志配置 |
| `MaxObjectNumber` | 被监控对象数上限 |
| **`0-LevelSizeLg2`** | 某级索引的大小（2 的幂），说明内部有**分层表** |

**`SystemSetupInProgress` / `UpgradeInProgress` 这两个抑制条件非常重要**：
它们在**避免"自己家的噪声压掉别人的信号"** ——
安装/升级期间崩溃率天然升高，若全量上报会掩盖真实问题。

## 4. 判断

**Watchdog 驱动（watchdog）**：

1. 作为 **WER 的内核侧代理**，监控内核对象的健康；
2. 检测**挂起/死锁/资源耗尽**（不只崩溃）；
3. 收集**故障现场**（栈、对象状态、加载的模块）；
4. 按 `BreakOnError`/`BreakOnAssertion` 决定是否**进调试器**；
5. 在**安装/升级期间抑制上报**（`SystemSetupInProgress`/`UpgradeInProgress`）；
6. 维护**分层对象表**（`MaxObjectNumber` + `0-LevelSizeLg2`）。

## 5. 回扣本项目前两轮

`basicdisplay` 导入了 `watchdog.sys` —— 现在能解释得更准确：
**它不是为了"复位显示驱动"，而是为了在显示驱动挂起时让 WER 收到一份可用的现场**。
因为显示驱动挂起时**用户连蓝屏都看不到**，所以现场必须在系统内部被记录下来，
下次启动时上传。

`basicrender` 的 `TdrDelay` 是另一个层次：**TDR 是恢复**（让图形继续工作），
**WER 是上报**（让问题被修掉）。**两者解决的是不同的问题。**

## 6. 已知缺口

- 被监控对象的具体类型
- 现场数据的格式
- 抑制逻辑的判定顺序
- 与用户态 `WerFault` 的接口
- 报告的限流机制

## 7. 重写状态

已落地 src/watchdog/watchdog.c：**被监控对象表（分层）** + **健康检查（挂起/死锁/资源耗尽）** +
**现场收集** + **调试器断点开关** + **安装/升级抑制** + 日志配置；编译检查通过，0 警告。