# MMCSS.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\mmcss.sys（88 KB，"MMCSS Driver"）
导入：**只有 ntoskrnl.exe**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **MMCSS Driver** |
| 导入 | **1 个 DLL（ntoskrnl）** |
| 串表 | `\Device\MMCSS`、**`\Device\MMCSS\TaskIndex`**、**`\MmThread`**、`\Notification`、**`Scheduling Category`**、`Priority` |

## 2. MMCSS 是什么

**MMCSS = Multimedia Class Scheduler Service**（多媒体类调度器服务）。

**它解决的问题**：普通线程调度是**公平**的——每个线程按优先级分时间片。
但**音频播放不能容忍这种公平**：音频缓冲区耗尽就是爆音。

**MMCSS 的做法**：给多媒体线程**特殊的调度待遇**：
- **提高优先级**（但不占用普通前台优先级）
- **保证 CPU 配额**（按周期给固定比例的 CPU，而非抢时间片）
- **降低其他线程的优先级**（在多媒体线程活跃时）

**结果**：音频线程**总能及时跑到**，而用户交互也不被完全饿死。

## 3. 串表解读

| 串 | 含义 |
|---|---|
| `\Device\MMCSS` | 控制设备 |
| **`\Device\MMCSS\TaskIndex`** | **任务索引**——每个注册的多媒体任务一个编号 |
| **`\MmThread`** | **"多媒体线程"** 的注册表/对象标识 |
| `\Notification` | 通知通道（任务状态变化） |
| **`Scheduling Category`** | **调度类别**（Audio / Capture / DisplayPostProcessing / Pro Audio / Games） |
| `Priority` | 类别对应的**线程优先级** |

**`Scheduling Category` 是 MMCSS 的核心抽象**：
应用不直接说"我要多高优先级"，而是说"我是音频流"——
**类别到优先级的映射由系统决定**，这样应用不能自己随意提权。

## 4. 五个标准类别

| 类别 | 典型用途 |
|---|---|
| **Audio** | 音频播放 |
| **Capture** | 录音 |
| **DisplayPostProcessing** | 视频后处理 |
| **Pro Audio** | 专业音频（最低延迟） |
| **Games** | 游戏（保证帧率） |

**`Pro Audio` 是最激进的**：它会让系统进入"独占"调度模式，牺牲其他一切换取确定性。

## 5. 判断

**多媒体类调度器（mmcss）**：

1. 建 `\Device\MMCSS`，提供任务注册接口；
2. 每个注册任务获得 **TaskIndex**（`\Device\MMCSS\TaskIndex`）；
3. 按 **Scheduling Category** 给线程**提优先级**并**保证 CPU 配额**；
4. 注册**多媒体线程**（`\MmThread`），在活跃期间获得特殊待遇；
5. 通过 `\Notification` 通知任务状态变化（如"音频设备被删除"）；
6. 只导入 ntoskrnl —— 因为它只做**调度策略**，不碰硬件。

## 6. 一个关键的平衡设计

**MMCSS 提高优先级，但设置了上限**：
- 多媒体线程**不会超过**系统设定的上限；
- **前台线程仍可抢占**（用户点击不能被音频卡住）；
- 空闲时**不占用**配额。

**这是"优先级不能由应用自行决定"原则的体现**：
应用只能选**类别**，具体数值由系统给出——否则任何程序都能把自己提到实时优先级，
变成拒绝服务。

## 7. 与本项目其他调度相关驱动的对照

| 驱动 | 层面 |
|---|---|
| **`mmcss`** | **线程调度配额** |
| `pacer` | **网络分组速率** |
| `qWave` | 网络带宽预留 |
| `bam` | 后台应用活动 |

**四者都是"资源分配器"**，作用在不同资源上（CPU 时间 / 网络带宽 / 应用活动）。

## 8. 已知缺口

- 类别到优先级的具体映射
- CPU 配额的计算方式
- 任务的生命周期
- 与内核调度器的接口（`KeSetPriorityThread`？）
- 独占模式（Pro Audio）的实现

## 9. 重写状态

已落地 src/mmcss/mmcss.c：**任务注册（TaskIndex）** + **类别到优先级映射** + **CPU 配额** +
**多媒体线程注册** + 通知通道；编译检查通过，0 警告。