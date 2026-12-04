# battc.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\battc.sys（"Battery Class Driver"）
导入 DLL：ntoskrnl / **WMILIB**。串表：**一串轮询速率参数**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Battery Class Driver** |
| 导入 | 2 个：ntoskrnl + WMILIB |
| 串表 | `BatteryMinPollRate`、`BatteryMinBackupPollRate`、`BatteryMinBackupPollRateAc`、**`BatteryFastestStatusNotifyUpdateIntervalMilliSec`**、**`BatteryAcDcUpdateStormPingWindowMilliSec`**、`IdleResiliencyTimerDurationInMinutes`、`BATTCWMI` |

## 2. 它是什么：电池类驱动（对上聚合，对下驱动迷你驱动）

`battc` 位于电池栈的**类层**：
- **向下**：加载并驱动各电池**迷你驱动**（`hidbatt` 就是其中之一，还有 ACPI 电池等），
  通过 **Battery Mini-Class 接口**查询（`BatteryMiniQueryInformation`/`QueryStatus`/`SetInformation`）；
- **向上**：向电源管理器与 WMI 提供**统一的电池设备接口**（`GUID_DEVCLASS_BATTERY` 类下的设备）。

**它没有任何自己的硬件访问**——这正是"类驱动"的定义，与 `mouclass`/`kbdclass` 同层。

## 3. 串表：轮询与"风暴"防护（本驱动最有价值的部分）

| 串 | 含义 |
|---|---|
| `BatteryMinPollRate` | 最小**轮询速率**（不能比这更频繁地查电池——电池查询要走 ACPI/HID 通信，代价高） |
| `BatteryMinBackupPollRate` / `...Ac` | **备用轮询速率**（交流/直流两套） |
| **`BatteryFastestStatusNotifyUpdateIntervalMilliSec`** | 状态通知的**最快更新间隔**（毫秒）——限制向用户态推送的频率 |
| **`BatteryAcDcUpdateStormPingWindowMilliSec`** | **"交流/直流更新风暴"的检测窗口**：插拔电源时状态会瞬间反复跳变（接触抖动），需要窗口去抖 |
| `IdleResiliencyTimerDurationInMinutes` | 空闲弹性定时器时长（省电时降低轮询频率） |

**`BatteryAcDcUpdateStormPingWindowMilliSec` 这个名字本身就是一段事故记录**：
插拔电源适配器时，硬件会在几毫秒内产生多次 AC/DC 状态跳变（触点抖动、电容放电），
若不限制，上层会收到一串风暴式的状态变化通知。所以驱动有一个**去抖窗口**。

这与 `pacer` 的 `DisableRecursionFix`、`tdx` 的 `TdxPrematureConnectIndDisabled` 同类：
**一个参数名揭示了曾经的缺陷**。

## 4. 判断

**电池类驱动（battc）**：

1. 枚举各电池迷你驱动并为每个建一个电池设备；
2. 按 `BatteryMinPollRate` 等参数**周期查询**迷你驱动，而不是事件驱动
   （因为很多电池接口不支持异步通知）；
3. 用 `BatteryFastestStatusNotifyUpdateIntervalMilliSec` 限制向上通知的频率；
4. 用 `BatteryAcDcUpdateStormPingWindowMilliSec` **去抖** AC/DC 跳变；
5. 空闲时按 `IdleResiliencyTimerDurationInMinutes` 延长轮询间隔省电；
6. 通过 WMI（`BATTCWMI`）与 `Control\Power` 参数暴露状态。

## 5. 已知缺口

- Battery Mini-Class 接口的确切版本与结构
- 轮询调度的实现（定时器树？工作项？）
- 去抖窗口的算法
- 多电池的聚合策略
- WMI MOF 定义

## 6. 重写状态

已落地 src/battc/battc.c：**电池设备表** + **轮询调度（含最小速率约束）** +
**通知频率限制** + **AC/DC 跳变去抖窗口** + **空闲弹性定时器** + WMI 注册；编译检查通过，0 警告。