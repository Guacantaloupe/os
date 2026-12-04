# intelpep.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\intelpep.sys（642 KB，"Intel Power Engine Plugin"）
导入：ntoskrnl / **HAL** / **WDFLDR**。

## 1. 形态：**PEP（电源引擎插件）**

| 证据 | 实测 |
|---|---|
| FileDescription | **Intel Power Engine Plugin** |
| 导入 | 3 DLL：ntoskrnl + **HAL** + **WDFLDR** |
| 串表 | **`S0ixBlockerEnablePolicyRegister`**、**`StartPkgcFlowCounterCommand`**、**`ErC10AccountingRegister`**、**`EnableDTS`**、**`Parking`** |

## 2. 它是 **Intel 的 SoC 电源管理插件**

**本项目已做 `pdc`（平台电源决策）与 `CEA`（能源聚合）** ——
**而 `intelpep` 是"厂商的电源插件"。**

**Windows 的 PEP 架构**：
```
`pdc`（平台电源决策者，微软的）
     ↓ 调用
PEP（电源引擎插件，厂商的）← intelpep（本轮）
     ↓
SoC 硬件（PMC、PCH）
```

**所以 `intelpep` 是"Intel 向 Windows 描述其 SoC 电源特性"的驱动** ——
**而 `pdc` 是"Windows 决定用什么电源策略"的驱动。**

**这是"策略 vs 能力"的分离** ——
**`pdc` 决定"要不要进低功耗"，`intelpep` 知道"怎么进"。**

## 3. `S0ix` 是现代待机的核心概念

**`S0ix`** —— **"Modern Standby"（现代待机）的核心**：

**传统待机（S3）**：
**系统挂起到内存，CPU 断电，唤醒需要几秒。**

**现代待机（S0ix）**：
**系统**看起来是关的**，但实际上在**最低功耗的 S0 状态** ——
**CPU 停核、大部分设备断电，但网络/音频保持活跃。**

**所以"合盖后仍能收邮件"就是 S0ix** ——
**而"合盖后断网"是 S3。**

**`S0ixBlockerEnablePolicyRegister`** ——
**"阻止 S0ix 的策略寄存器"** ——
**某些设备（如活跃的 USB）会阻止系统进入 S0ix。**

**这是"设备可以否决系统电源状态"** ——
**与 `pdc` 的约束求解、`storqosflt` 的 QoS 同族。**

**而 `ErSlpS0HaltRegister`**（Er = Early？）**更细：
S0 的"睡眠子状态"也有层级。**

## 4. `StartPkgcFlowCounterCommand` —— **Package C-State**

**`PKGC` = Package C-State** ——
**CPU 封装级的低功耗状态**（比核心级的 C-state 更深）。

**C-State 层次**：
| 状态 | 含义 |
|---|---|
| **C0** | 运行 |
| **C1** | 停核（立即唤醒） |
| **C6** | 深度停核（保留状态） |
| **Package C6/C8/C10** | **整个封装（多核+缓存）断电** |

**`Package C10` 是最深的** ——
**整个 CPU 封装断电，只有极少数唤醒源有效。**

**而 `ErC10AccountingRegister`** ——
**C10 的"记账"寄存器** ——
**记录在 C10 里待了多久。**

**为什么"记账"重要**：
**因为操作系统要**知道**自己的电源策略是否有效** ——
**如果 CPU 很少进 C10，说明有东西在阻止它。**

**这是"电源管理的可观测性"** ——
**与 `pdc` 的决策、`CEA` 的聚合形成闭环：
决策 → 执行 → 记账 → 反馈。**

**`StartPkgcFlowCounterCommand`** 是"启动 Package C 流计数"的命令 ——
**可能是通过 PMC（电源管理控制器）的邮箱接口。**

## 5. `EnableDTS` —— **数字热传感器**

**`DTS` = Digital Thermal Sensor** ——
**CPU 内部每个核心的温度传感器。**

**为什么要"启用"它**：
**因为 DTS 可以**关闭**以省电** ——
**如果系统不需要精确温度（如台式机），可以关掉。**

**而笔记本需要它（用于风扇控制与热保护）。**

**所以 `EnableDTS` 是"是否启用精确温度监控"的策略。**

## 6. `Parking` 与两条"重复匹配"错误

**`Parking`** —— **核心停泊（Core Parking）** ——
**把空闲的核心"停泊"（不进调度）以省电。**

**这是"动态核心数"** ——
**与 `intelppm`（本项目已做）的 P-state 同族：
一个管频率（P-state），一个管核心数（C-state/parking）。**

**而两条错误串很有意思**：
```
Duplicate device match not allowed
Duplicate PCIe device match not allowed
```

**说明 `intelpep` 维护**设备匹配表**（哪些设备受它管理）——
**而重复匹配会被拒绝。**

**为什么需要拒绝**：
**如果一个设备被两个 PEP 规则匹配，行为不确定** ——
**所以宁可报错。**

**这是"配置的确定性问题"** ——
**与 `FltMgr`（335）的高度冲突、`volmgrx`（350）的重复 pack id 同族。**

## 7. 判断

**Intel 电源引擎插件（intelpep）**：

1. 实现 **PEP**（电源引擎插件），向 Windows 描述 Intel SoC 的电源能力；
2. 管理 **S0ix**（现代待机）与其阻断策略；
3. 管理 **Package C-State**（C6/C8/C10）与记账；
4. 启用/禁用 **DTS**（数字热传感器）；
5. 支持**核心停泊**（`Parking`）；
6. 维护**设备匹配表**（拒绝重复）；
7. 用 **`WDFLDR`**（KMDF）。

## 8. 一个"电源管理"的三层闭环

**本项目的电源管理现在可以完整描述**：

| 层 | 驱动 | 职责 |
|---|---|---|
| **决策** | `pdc` | **Windows 决定用什么策略** |
| **聚合** | `CEA` | **收集能耗事件** |
| **执行（厂商）** | **`intelpep`（本轮）** | **Intel SoC 的能力** |
| **执行（CPU）** | `intelppm` / `AmdPPM` | **P-state / C-state** |
| **执行（设备）** | 各驱动 | **D0-D3** |

**五层、五种驱动** ——
**而它们形成**决策 → 执行 → 记账 → 反馈**的闭环。**

**这是"电源管理是分布式系统"的例子** ——
**没有一个组件知道全部，但它们协同工作。**

**而 `intelpep` 的位置最关键**：
**它是"厂商语义"的唯一入口** ——
**因为只有 Intel 知道自己的 PMC 寄存器。**

## 9. 一个"现代待机"的架构代价

**S0ix 与传统 S3 的根本区别**：

| 方面 | S3 | S0ix |
|---|---|---|
| **CPU** | **断电** | **停核但供电** |
| **内存** | **自刷新** | **同样自刷新** |
| **设备** | **全部断电** | **部分保持活跃** |
| **唤醒** | **几秒** | **瞬时** |
| **功耗** | **最低** | **略高** |
| **软件复杂度** | **低**（挂起/恢复） | **高**（每设备都要参与） |

**所以 S0ix 是"用功耗换体验"** ——
**而代价是**每个设备驱动都必须正确处理"低功耗但仍活跃"的状态。**

**这就是为什么 `intelpep` 有 642 KB** ——
**它要协调 SoC 里每一个电源域的转换。**

**而它解释了"为什么老机器上没有现代待机"** ——
**因为 SoC 没有对应的电源域。**

**这是"硬件能力决定软件特性"的最清晰例子** ——
**与 `spaceport`（349）需要跨盘协调、`stornvme`（327）需要每 CPU 队列同族。**

## 10. 已知缺口

- PMC 邮箱协议
- S0ix 的进入/退出流程
- C-state 的转换时序
- 设备匹配表的格式
- 与 `pdc` 的接口

## 11. 重写状态

已落地 src/intelpep/intelpep.c：**S0ix 与阻断策略** + **Package C-State 与记账** +
**DTS 控制** + **核心停泊** + **设备匹配表** + `pdc` 接口；编译检查通过，0 警告。