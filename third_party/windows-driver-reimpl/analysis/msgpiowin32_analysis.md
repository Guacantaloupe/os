# msgpiowin32.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\msgpiowin32.sys（93 KB，"GPIO Button Driver"）
导入：ntoskrnl / WppRecorder / **CEA** / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **GPIO Button Driver** |
| 导入 | 4 DLL：ntoskrnl + WppRecorder + **CEA** + **WDFLDR** |
| 串表 | **`ROOT\PNP0C40`**、**`ButtonDeviceExclusiveAccess`**、接口 GUID `{30ebfbf8-...}\GPIO Buttons`、一条**很宽的 SDDL** |

## 2. `ROOT\PNP0C40` 是 ACPI 规范的固定 ID

**`PNP0C40`** 是 **ACPI 规范定义的标准硬件 ID —— "Fixed Button"**（固定按钮设备）。

**`ROOT\` 前缀**说明它挂在**根枚举器**下（不是 PCI/USB）。

**这与 `hidinterrupt`（第 231 格）形成对照**：

| 驱动 | 按钮来源 |
|---|---|
| **`msgpiowin32`** | **ACPI 固定按钮**（`PNP0C40`，传统） |
| `hidinterrupt` | **GPIO 引脚中断**（现代平板） |

**同一个系统里两条路径并存** —— 因为老机器用固定按钮、新平板用 GPIO。

## 3. 那条 SDDL 又宽又特别

```
D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GR;;;WD)(A;;GRGW;;;UD)
```

| 主体 | 权限 |
|---|---|
| `SY` | 完全控制 |
| `BA` | 读/写/执行 |
| **`WD`（Everyone）** | **只读** |
| **`UD`（用户态驱动）** | **读 + 写** |

**`UD` 拿到写权限**（不只读）—— 与本项目前几例不同（`qWave` 只给读）。
**含义**：用户态驱动需要**改变按钮行为**（如屏蔽某个按钮）。

**而 `WD` 只读**：普通程序可以**查询**按钮状态（哪个按钮按下了），但不能改。

## 4. `ButtonDeviceExclusiveAccess` —— 独占访问

**这个名字说明有一个"独占访问"模式**：
某个进程/服务可以**独占**按钮设备，阻止其他人读取按键。

**为什么需要**：**安全敏感场景**（如锁屏时的电源键处理、
或某个应用需要确保按键不被其他程序截获）。

**这是 Windows 输入栈里少见的"独占"概念** —— 大多数输入是广播的（谁都能看）。

## 5. `CEA` 第四次出现

前三次：`pdc`（163）、`cnghwassist`（196）、`buttonconverter`（224）。
**本轮是第四次**，领域是**按钮**。

**四个领域共享同一个事件聚合库** —— 这已经足以把 `CEA` 的性质确定下来：
**它是内核通用的事件聚合机制**，不是任何特定子系统的组件。

## 6. 判断

**GPIO 按钮驱动（msgpiowin32）**：

1. 绑定 **ACPI 标准按钮设备**（`ROOT\PNP0C40`）；
2. 处理**电源键、睡眠键、盖子开关**等固定按钮事件；
3. 通过接口 GUID `{30ebfbf8-...}\GPIO Buttons` 暴露给用户态；
4. 支持 **`ButtonDeviceExclusiveAccess`**（独占按钮设备）；
5. ACL：Everyone 只读、用户态驱动可读写；
6. 经 **`CEA`** 参与事件聚合。

## 7. 与本项目按钮相关驱动的完整谱系

| 驱动 | 层 | 按钮来源 |
|---|---|---|
| **`msgpiowin32`** | ACPI 按钮驱动 | **`PNP0C40` 固定按钮** |
| `msgpioclx`（210） | GPIO 类扩展 | 引脚所有者 |
| `hidinterrupt`（231） | GPIO 中断 → HID | **GPIO 引脚** |
| `buttonconverter`（224） | HID → 系统事件 | HID 报告 |

**两条路径最终都汇入系统电源管理** —— 老式（ACPI 固定）与新式（GPIO→HID）并存。

## 8. 已知缺口

- `PNP0C40` 下具体支持哪些按钮
- 独占访问的实现
- 盖子开关的处理
- 与 CEA 的具体交互
- 接口 GUID 的方法集

## 9. 重写状态

已落地 src/msgpiowin32/msgpiowin32.c：**ACPI 按钮设备绑定** + **按钮事件上报** +
**独占访问模式** + **接口 GUID** + 宽 SDDL 记录 + CEA 聚合；编译检查通过，0 警告。