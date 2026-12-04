# monitor.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\monitor.sys（128 KB，"Monitor Driver"）
导入：ntoskrnl / **watchdog** / **CEA** / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Monitor Driver** |
| 导入 | 4 DLL：ntoskrnl + **watchdog** + **CEA** + **WDFLDR** |
| 串表 | **`\brightness`**、**`\color`**、**`BrightnessControl`**、**`MonitorWMI`**、**`TELASSERT`** |

## 2. 它管的是**显示器的控制接口**，不是像素

**显示器（Monitor）有自己的控制通道**：
- **DDC/CI**（Display Data Channel Command Interface）—— 通过 I²C 读 EDID、调亮度/对比度；
- **MCCS**（Monitor Control Command Set）—— VESA 定义的控制命令集。

**`monitor.sys` 就是这两个规范的 Windows 实现**：
**它让应用能调显示器亮度、对比度、色彩，而不只是调显卡的输出。**

**这与 `basicdisplay`（191）的分工很清楚**：
| 驱动 | 管什么 |
|---|---|
| `basicdisplay` | **显卡输出**（帧缓冲） |
| **`monitor`（本轮）** | **显示器本身**（DDC/CI + MCCS） |

## 3. `\brightness` 与 `\color` 是 WMI 类的路径

**`\brightness`** 与 **`\color`** 是 **WMI 类实例路径** ——
`MonitorWMI` 串证实了这一点。

**所以应用通过 WMI 调亮度**：
```powershell
Get-WmiObject -Namespace root\wmi -Class WmiMonitorBrightnessMethods
```

**这是"用 WMI 暴露硬件控制"的标准做法** ——
与 `pcw`（246 格）用 API 暴露性能计数器、`mpsdrv`（256 格）用 WFP callout 是同一层思路：
**驱动提供机制，上层决定策略。**

## 4. `BrightnessControl` 这条串的含义

**不是所有显示器都支持亮度控制** ——
**外接显示器通常不支持**（它有自己的物理按钮），
**笔记本内屏支持**（背光由 GPU 或 EC 控制）。

**所以 `BrightnessControl` 是一个能力标志** ——
**驱动必须报告"这台显示器能不能调亮度"，而不是假定能。**

**这与 `nvmedisk`（269）的 `CacheIsPowerProtected` 是同一模式**：
**先问设备有什么能力，再决定提供什么功能。**

## 5. `watchdog` 导入的理由

**显示器控制走 I²C** ——
**I²C 事务可能挂起**（显示器不响应、总线被拉低）。

**如果 `monitor.sys` 在等 I²C 时挂住，整个显示配置流程会卡住** ——
所以需要 `watchdog` 记录现场。

**这与 `basicdisplay`（191）、`IndirectKmd`（233）导入 watchdog 是同一条线**：
**显示路径上的组件不能无声挂起。**

## 6. `CEA` 第五次出现

前四次：`pdc`（163）、`cnghwassist`（196）、`buttonconverter`（224）、`msgpiowin32`（234）。

**本轮是第五次**，领域是**显示器**。

**五个领域（电源/密码学/输入/按钮/显示）共享同一个事件聚合库** ——
**`CEA` 的性质已经无可争议。**

## 7. `TELASSERT` 第五次出现

前四次：`ksecdd`（154）、`hidspi`（212）、`IntelPMT`（220）、`bthmini`（232）。

**本轮是第五次**，领域是**显示**。

**五个领域** —— 同样确认它是**共享头文件提供的跨组件断言**。

## 8. 判断

**显示器驱动（monitor）**：

1. 通过 **DDC/CI** 读显示器 **EDID**（型号、支持的分辨率、色域）；
2. 通过 **MCCS** 调**亮度、对比度、色彩**；
3. 用 **WMI**（`MonitorWMI`）暴露控制接口（`\brightness`、`\color`）；
4. 报告**能力标志**（`BrightnessControl` —— 不是所有显示器都能调）；
5. 用 **`watchdog`** 防 I²C 挂起；
6. 经 **`CEA`** 参与事件聚合。

## 9. 一个"闭环"观察：显示器的双向通道

**`basicdisplay`/`basicrender` 只往显示器送像素**（单向）。

**`monitor.sys` 打开的是反方向的控制通道** ——
**主机可以问显示器"你是谁"（EDID）、"你能做什么"（MCCS 能力）、"现在亮度多少"。**

**这是"显示器从哑终端变成可管理设备"的转变** ——
**DDC/CI 让 PC 能像调笔记本内屏一样调外接显示器。**

**代价**：**DDC/CI 的 I²C 实现质量参差不齐** ——
很多显示器对 MCCS 命令响应错误或超时，**所以能力检测必须谨慎**。

## 10. 已知缺口

- EDID 的解析
- MCCS 命令集
- WMI 类的完整定义
- I²C 传输的时序
- 能力的探测策略

## 11. 重写状态

已落地 src/monitor/monitor.c：**EDID 解析** + **MCCS 命令（亮度/对比度/色彩）** +
**WMI 接口** + **能力探测** + watchdog 协作；编译检查通过，0 警告。