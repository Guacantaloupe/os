# kbdhid.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\kbdhid.sys（"HID Keyboard Filter Driver"）
导入 DLL：ntoskrnl / WMILIB / **HIDPARSE** / WppRecorder —— 与 `mouhid` **完全相同的导入集**。

## 1. 形态

`kbdhid` 与 `mouhid` 是**严格对偶**的一对（键盘 / 鼠标），导入集、结构、设计模式完全一致：
都挂在 `hidclass` 之上，都用 **HIDPARSE** 解释描述符，都向各自的类驱动（`kbdclass`/`mouclass`）上报。

## 2. 串表：两个"调试/崩溃"开关 + 一个行为开关

```
BreakOnSysRq          ← 按 SysRq 时进入调试器
CrashOnCtrlScroll     ← Ctrl 连按两次触发蓝屏（经典的手动崩溃快捷键）
DisableAutoRepeat     ← 禁用自动重复
\Crashdump            ← 与崩溃转储相关的设备/接口名
```

**`CrashOnCtrlScroll` 是 Windows 的一个"隐藏功能"**：按住右 Ctrl 再按两次 Scroll Lock 会人为触发
`MANUALLY_INITIATED_CRASH`（0xE2）蓝屏，用于**验证转储配置是否生效**。这个开关就在 `kbdhid` 里判定——
因为键盘驱动是唯一能在任意时刻捕获该组合的地方。

`BreakOnSysRq` 同理：SysRq 键在现代键盘上常不存在，但该组合可用于**从键盘直接进入内核调试器**
（需要调试器已附加）。

## 3. 判断

**HID 键盘过滤器（kbdhid）**：

1. 打开 hidclass 的键盘报告接口；
2. 用 **HIDPARSE** 解释描述符，定位**修饰键字节、按键数组、LED 输出报告**；
3. 收 HID 报告 → 转成 `KEYBOARD_INPUT_DATA` → 交 `kbdclass`；
4. 处理 **LED 输出报告**（Caps/Num/Scroll Lock 灯）——这是键盘独有的方向（鼠标没有）；
5. 判定两个调试开关（SysRq / Ctrl-Scroll 崩溃）与自动重复抑制；
6. 电源、WMI、移除锁等标准处理。

## 4. 与 mouhid 的差异点

| 项 | mouhid | kbdhid |
|---|---|---|
| 报告方向 | 仅输入 | **输入 + 输出（LED）** |
| 特殊功能 | 坐标/滚轮修正 | **调试器/崩溃快捷键** |
| 类驱动 | mouclass | kbdclass |

## 5. 已知缺口

- HID 键盘报告的位布局（修饰键在前、按键数组 6 字节的标准 boot protocol）
- LED 输出报告的构造
- `CrashOnCtrlScroll` 的精确判定（右 Ctrl + 两次 Scroll Lock）
- `BreakOnSysRq` 的调试器交互
- 自动重复的实现位置（驱动还是类驱动）

## 6. 重写状态

已落地 src/kbdhid/kbdhid.c：**键盘报告字段表** + **报告解析（修饰键/按键码）** +
**LED 输出报告构造** + **CrashOnCtrlScroll 判定（右 Ctrl + 双 Scroll Lock → 手动崩溃快捷键）** +
**BreakOnSysRq** + 自动重复抑制；编译检查通过，0 警告。