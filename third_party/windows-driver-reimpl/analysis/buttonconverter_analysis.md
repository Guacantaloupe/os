# buttonconverter.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\buttonconverter.sys（88 KB，"Button Converter Driver"）
导入：ntoskrnl / **HIDPARSE** / WppRecorder / **CEA** / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Button Converter Driver** |
| 导入 | 5 DLL：ntoskrnl + **HIDPARSE** + WppRecorder + **CEA** + **WDFLDR** |
| 串表 | **`UseMobileButtonsMapping`**、**`\Registry\Machine\SYSTEM\Input\FingerKB`**、**`ButtonsToDisableInCS`**、**`ButtonConverter\ConvertedDevice`**、`EnableTestFeatures` |

## 2. 它把"HID 按钮"转换成"系统事件"

**物理按钮**（电源键、音量键、Windows 键、旋转锁定）在 ACPI 与 HID 之间有**两套表示**：
- **ACPI**：`Power Button`、`Sleep Button`、`Fixed Feature` 事件；
- **HID**：使用页 0x0C（Consumer）或 0x0D（Digitizer）里的按钮报告。

**平板/二合一设备常把按钮接到 HID 上**（而不是 ACPI 固定特性），
但**系统期待的是 ACPI 事件**（否则电源键不生效、音量键无反应）。

**`buttonconverter` 就是这两者之间的翻译器**：把 HID 按钮报告转换成系统能识别的输入事件。

## 3. 串表逐项

| 串 | 含义 |
|---|---|
| **`UseMobileButtonsMapping`** | **移动设备按钮映射**（手机式的按键布局：音量+/-、电源、返回） |
| **`\Registry\Machine\SYSTEM\Input\FingerKB`** | **触摸键盘（Finger Keyboard）** 的注册表路径 |
| **`ButtonsToDisableInCS`** | **在"连接待机（Connected Standby）"期间禁用的按钮列表** |
| `ButtonConverter\ConvertedDevice` | 转换后设备的标识 |
| `EnableTestFeatures` | 测试特性开关 |

## 4. `ButtonsToDisableInCS` 是最实用的一条

**CS = Connected Standby（连接待机）** —— 手机式待机（S0ix）。

**为什么要在 CS 期间禁用某些按钮**：
- 待机时**误触**电源键会唤醒设备（耗电）；
- 某些按钮在待机时应**被硬件直接处理**而非上报系统；
- **音量键在待机时可能不该唤醒**（否则口袋里就唤醒了）。

**所以有一个"待机期间屏蔽哪些按钮"的列表** —— 这是移动设备电源管理的实际需求。

## 5. `FingerKB` 这个路径

**Finger Keyboard = 触摸键盘**（屏幕键盘）。
`\Registry\Machine\SYSTEM\Input\FingerKB` 说明按钮转换与**触摸键盘的调用条件**有关：

某些按钮（如"键盘切换"键）在**触摸键盘不可用时应该被忽略**，
否则按了没反应。驱动需要读这个配置判断。

## 6. 判断

**按钮转换驱动（buttonconverter）**：

1. 作为 **HID 客户端**（用 HIDPARSE 解析报告描述符），接收物理按钮报告；
2. 把 HID 按钮**转换成系统输入事件**（电源/音量/Windows 键等）；
3. 支持**移动式按钮映射**（`UseMobileButtonsMapping`）；
4. 在**连接待机期间屏蔽**指定按钮（`ButtonsToDisableInCS`）；
5. 按触摸键盘可用性过滤按键（`FingerKB`）；
6. 经 **`CEA`**（事件聚合）上报或参与策略。

## 7. `CEA` 导入的第三次出现

本项目 `CEA` 已出现在：
- `pdc`（第 163 格）—— 后来更正为"事件聚合"；
- `cnghwassist`（第 196 格）—— 硬件加密的实验框架；
- **`buttonconverter`（本轮）**。

**三次出现、三个领域**（电源/加密/输入）—— 说明 `CEA` 是**内核里通用的事件聚合库**，
被不同子系统共享。这反过来印证了第 197 格的更正：**CEA 是事件聚合，不是能效**。

## 8. 已知缺口

- HID 按钮到系统事件的完整映射表
- 移动映射与桌面映射的差异
- CS 屏蔽的实现位置
- 与 FingerKB 的判定
- CEA 在这里的具体用途

## 9. 重写状态

已落地 src/buttonconverter/buttonconverter.c：**HID 按钮报告解析** + **两类映射（移动/桌面）** +
**CS 期间屏蔽列表** + **触摸键盘可用性过滤** + 事件上报；编译检查通过，0 警告。