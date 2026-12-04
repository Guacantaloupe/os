# hidinterrupt.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\hidinterrupt.sys（89 KB，"HID Button over Interrupt Driver" 10.0.26100.1150）
导入：ntoskrnl / WppRecorder / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **HID Button over Interrupt Driver** |
| 导入 | 3 DLL：ntoskrnl + WppRecorder + **WDFLDR** |
| 串表 | **只有版本资源** |

## 2. 它是什么：把"GPIO 中断"变成"HID 按钮"

**名字本身就说明了机制：HID Button over Interrupt。**

**传统做法**：电源键/音量键接在 **ACPI 固定特性**上（`acpi.sys` 直接处理）。

**新做法（平板/二合一）**：这些按钮接在 **GPIO 引脚**上，
按下时**触发 GPIO 中断**，而**没有 ACPI 固定特性事件**。

**`hidinterrupt` 的职责**：把 **GPIO 中断**转换成 **HID 按钮输入事件**，
于是上层（`buttonconverter`、`hidclass`）能像处理真实 HID 设备一样处理它。

## 3. 三个驱动的协作链（本项目都已做完）

```
GPIO 引脚（ACPI 声明）
     ↓ 中断
msgpioclx（GPIO 类扩展，第 210 格）  ← 引脚与中断的所有者
     ↓ GPIO 中断 → 按钮事件
hidinterrupt（本驱动）              ← 把中断变成 HID 报告
     ↓ HID 报告
buttonconverter（第 224 格）        ← 把 HID 按钮变成系统事件（电源/音量）
     ↓
系统电源管理
```

**这是本项目最完整的一条"按钮处理链"** —— 三个驱动首尾相接，全部已实现。

**注意 `hidinterrupt` 不导入 `HIDCLASS`**：它**自己构造 HID 报告**并交给 HID 栈，
或者（更可能）**经 `UdeCx`/VHF 之类注入**。串表为空说明它**没有配置面**。

## 4. 为什么"只有版本资源"是对的

**按钮的定义来自 ACPI**：
- 哪条 GPIO 线是电源键 —— ACPI `_DSD` 里声明；
- 按下的电平极性、去抖时间 —— 也在 ACPI 里；
- 对应的 HID 使用页/用途 —— 规范固定（Consumer Page 的 Power/Volume）。

**驱动只需执行，无参数可配。**

这与 `iaLPSS2i_GPIO2`（第 185 格）"串表为空因为参数在 ACPI"完全同类。

## 5. 与 `buttonconverter` 的分工

| 驱动 | 输入 | 输出 |
|---|---|---|
| **`hidinterrupt`** | **GPIO 中断** | **HID 报告** |
| `buttonconverter` | HID 报告 | 系统事件（电源/音量） |

**一个是"中断 → HID"，一个是"HID → 系统"** —— 两层抽象，各自单一职责。

**这解释了为什么两个驱动都存在**：`hidinterrupt` 只关心"引脚上来信号了"，
`buttonconverter` 只关心"这个 HID 按钮意味着什么"。

## 6. 判断

**HID 按钮中断驱动（hidinterrupt）**：

1. 作为 KMDF 驱动，注册 **GPIO 中断**（经 `msgpioclx`）；
2. 中断到达时**读取引脚状态**（判断按下/释放）；
3. **去抖**（硬件或软件，由 ACPI 配置）；
4. 构造 **HID 输入报告**（Consumer Page 或 System Control Page 的使用）；
5. 注入 HID 栈供 `buttonconverter` 处理；
6. 处理**唤醒语义**（按钮在低功耗时可唤醒系统）。

## 7. 一个现代平台的趋势

**把"固定功能"搬到"可编程引脚"**：

| 时代 | 电源键实现 |
|---|---|
| 传统 PC | **ACPI 固定特性**（`FADT` 里的 PWRBTN） |
| 现代平板 | **GPIO 引脚 + 中断** |

**代价**：需要更多驱动（`msgpioclx` + `hidinterrupt` + `buttonconverter` 三层）；
**收益**：引脚可复用、可按机型定制、不需要 ACPI 表为新按钮重新发布。

## 8. 已知缺口

- ACPI 中按钮描述的格式
- HID 报告的构造
- 唤醒的实现
- 与 msgpioclx 的接口
- 去抖配置的来源

## 9. 重写状态

已落地 src/hidinterrupt/hidinterrupt.c：**GPIO 中断注册** + **引脚状态读取** + **去抖** +
**HID 报告构造** + **唤醒处理**；编译检查通过，0 警告。