# bam.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\bam.sys（128 KB，"BAM Kernel Driver"）
导入：**只有 ntoskrnl.exe**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **BAM Kernel Driver** |
| 导入 | 1 个 DLL（ntoskrnl） |
| 串表 | `\Device\Bam`、**`\...\Session Manager\BAM`**、**`WIN://SYSAPPID`** + 一串定时参数 |

## 2. BAM = Background Activity Moderator（后台活动调控器）

Windows 的一项省电/性能机制：**限制后台应用的活动**。它基于**应用使用历史**——
哪些应用最近被用户前台使用过，就该让它们多跑；长期未用的应用进入**"静默"状态**。

**`WIN://SYSAPPID`** 是关键串：它是 Windows 的**属性证书（claim）名**，
打包应用（MSIX/UWP）的令牌里带有这个 claim，值为**系统应用 ID**。
所以 `bam` 是通过**查询进程令牌里的这个 claim** 来识别"这是哪个应用"——
而不是靠映像路径（同一应用可能有多个进程）。

这与本项目 `npfs` 用 `RtlGetAppContainerSidType`、`filecrypt` 用 `PackageSid` 是同一族技术：
**按应用身份而非进程身份做决策**。

## 3. 串表：一堆定时器参数

```
TimerDelayMs        TimerCoalesceMs      ← 定时器延迟与合并（省电：合并唤醒）
TelemetryIntervalMs                      ← 遥测上报间隔
DebounceIntervalMs                       ← 去抖（避免频繁切换状态）
RecheckSettingsIntervalMs                ← 重读策略的间隔
ScavengeUserSettingsIntervalMs           ← 清理用户设置缓存的间隔
UserSettingsLifetimeMs                   ← 用户设置的生命周期
GlobalPolicy   ImagePolicy               ← 两级策略
```

**`TimerCoalesceMs`** 特别值得注意：这是**定时器合并（timer coalescing）**——
把多个到期时间接近的定时器合并到同一次 CPU 唤醒，从而**减少唤醒次数省电**。
本项目 `battc` 用 `KeSetCoalescableTimer` 也是同一思路，但 `bam` 用毫秒参数显式控制。

## 4. 判断

**后台活动调控器（bam）**：

1. 建 `\Device\Bam`，跟踪**每个应用**（按 `WIN://SYSAPPID`）的后台活动；
2. 维护使用历史（`\...\Session Manager\BAM` 注册表键持久化）；
3. 按 **`GlobalPolicy` / `ImagePolicy` 两级策略**决定某应用是否允许后台运行；
4. 用**合并定时器**（`TimerCoalesceMs`）批量处理到期判定，减少 CPU 唤醒；
5. **去抖**（`DebounceIntervalMs`）——避免应用在"前台↔后台"边界反复切换时状态抖动；
6. 定期**重读策略**（`RecheckSettingsIntervalMs`）与**清理用户设置缓存**（`ScavengeUserSettingsIntervalMs`）；
7. 上报遥测（`TelemetryIntervalMs`）。

## 5. 已知缺口

- 使用历史的存储格式与过期规则
- `GlobalPolicy`/`ImagePolicy` 的具体字段
- claim 查询的实现（`SeQueryInformationToken` + claim 类型）
- 定时器合并的实现
- 与 `psm.sys`（服务主机）的协同

## 6. 重写状态

已落地 src/bam/bam.c：**应用身份（WIN://SYSAPPID claim）** + **应用活动记录表** +
**两级策略判定** + **合并定时器（含 coalesce 窗口）** + **去抖** + **重读/清理间隔** + 遥测间隔；
编译检查通过，0 警告。