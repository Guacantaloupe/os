# CmBatt.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\cmbatt.sys（96 KB，"Control Method Battery Driver" 10.0.26100.9818）
导入：ntoskrnl / **WMILIB** / **BATTC**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Control Method Battery Driver** |
| 导入 | 3 DLL：ntoskrnl + **WMILIB** + **BATTC** |
| 串表 | **`WaitWakeEnabled`**、`...\Services\ACPI\Parameters`、**`BatteryFeaturesGranted`**、**`PopBatteryTestFlags`** |

## 2. 它是 `battc`（第 199 格）的**下层**

本项目已做 **`battc`（电池类驱动）**，它定义**电池接口**。
**`CmBatt` 是这个接口的一个实现** —— 通过 **ACPI 控制方法（`_BST`/`_BIF`/`_BIX`）** 读电池。

| 驱动 | 角色 |
|---|---|
| `battc` | **类驱动**：定义电池接口与电源策略接口 |
| **`CmBatt`** | **迷你驱动**：用 ACPI 方法实现该接口 |
| `hidbatt`（第 198 格） | 另一个迷你驱动：**HID 电池**（如蓝牙外设电池） |

**三个驱动构成完整电池栈** —— 而两个迷你驱动代表**两种电池来源**（ACPI、HID）。

## 3. "Control Method" 的含义

**`Control Method` = ACPI 控制方法**（AML 方法）。

**为什么电池用控制方法而不是固定寄存器**：
- **智能电池的寄存器布局不统一**；
- **固件需要执行逻辑**（如"算剩余时间"需要放电曲线）；
- **ACPI 让固件用 AML 实现这些方法**，OS 只调用。

**所以 `CmBatt` 的工作是**：
1. 找到 ACPI 命名空间里的电池设备（`PNP0C0A`）；
2. **调用 `_BST`**（Battery Status：状态/剩余容量/当前电压）；
3. **调用 `_BIF`**（Battery Information：设计容量/电压/技术）；
4. **调用 `_BIX`**（扩展信息，`_BIF` 的替代）；
5. 把结果翻译成 `battc` 的接口格式。

**这是本项目"ACPI 方法驱动"家族的一员**（含 `acpi`、`mskssrv` 等）。

## 4. 串表解读

| 串 | 含义 |
|---|---|
| **`WaitWakeEnabled`** | **电池唤醒**是否启用（低电量唤醒系统） |
| `...\Services\ACPI\Parameters` | 读 ACPI 驱动的参数 |
| **`BatteryFeaturesGranted`** | **电池特性的授予状态**（哪些特性可用） |
| **`PopBatteryTestFlags`** | **电源管理的电池测试标志**（`Pop` = Power Policy） |

**`BatteryFeaturesGranted` 值得注意**：说明电池特性**是分级的**——
某些特性（如"电池健康报告"）**不是所有系统都有**，需要**授予**。

## 5. 判断

**控制方法电池驱动（CmBatt）**：

1. 绑定 ACPI 电池设备（`PNP0C0A`）；
2. 调用 `_BST`/`_BIF`/`_BIX` 读取状态与信息；
3. 翻译成 **`battc` 接口**（类驱动定义）；
4. 处理**电池事件**（`_Qxx` 通知，如插拔电源）；
5. 支持**低电量唤醒**（`WaitWakeEnabled`）；
6. 经 **`WMILIB`** 提供 WMI 接口（供 `root\wmi` 的电池类查询）。

## 6. 一个可靠性要点：ACPI 方法可能失败

**AML 方法由固件提供，可能**：
- **返回错误**（固件 bug）；
- **超时**（AML 里死循环——真实发生过）；
- **返回不一致的数据**（剩余容量 > 设计容量）。

**所以 `CmBatt` 必须**：
- **给每个 ACPI 调用设超时**；
- **校验返回值**（容量不能为负、不能超过设计容量）；
- **缓存上一次有效值**（而不是把 0 报给用户）。

**这是本项目反复出现的模式**：**固件不可信，驱动必须防御** ——
与 `bthmini`（HCI 事件长度校验）、`iai2c`（时钟拉伸）同一主题。

## 7. 已知缺口

- ACPI 电池方法的完整解析
- 电池事件的处理
- WMI 类的定义
- 特性授予的判定
- 多电池系统

## 8. 重写状态

已落地 src/cmbatt/cmbatt.c：**ACPI 电池方法调用（含超时）** + **返回值校验与缓存** +
**battc 接口翻译** + **低电量唤醒** + WMI 接口；编译检查通过，0 警告。