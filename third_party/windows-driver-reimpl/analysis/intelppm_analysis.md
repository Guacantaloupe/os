# intelppm.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\intelppm.sys（303 KB，"Processor Device Driver" 10.0.26100.9818）
.text 64503 字节。服务 Group = **Extended Base**，Start=3（demand）。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Processor Device Driver** |
| 服务 Group | Extended Base |
| 导入 | **5 DLL / 118 函数** —— ntoskrnl(**107**) + WppRecorder(4) + **HAL(2)** + **WDFLDR(5)** |
| 模式 | **KMDF**（WDFLDR 的 `WdfVersionBind` 动态加载器模式） |

## 2. 它是什么：PPM（处理器电源管理）驱动

`intelppm` 是 Intel 平台的 **P-state（性能状态）驱动**。它通过 **MSR** 读写 CPU 的频率/电压状态，
向上通过 `PoFx`（电源框架）与 `PROCESSOR_POWER_ENGINE` 交互。
AMD 平台上对应的是 `amdppm`。

**注意：它没有导入 `__readmsr`/`__writemsr`**（那由 HAL 的 `HalDispatchTable`/`HalPrivateDispatchTable` 提供），
也没有 `MmMapIoSpaceEx` 之外的特殊访问——这点与"PCI 设备驱动直接 MMIO"不同。

## 3. 导入表 -> 机制

**① 亲和性代数（本项目最完整的一套）**：
```
KeInitializeAffinityEx2/2  KeAddProcessorAffinityEx   KeAddGroupAffinityEx
KeOrAffinityEx2  KeAndAffinityEx2  KeCopyAffinityEx2  KeCountSetBitsAffinityEx
KeIsEmptyAffinityEx  KeIsEqualAffinityEx  KeCheckProcessorAffinityEx
KeRemoveProcessorAffinityEx  KeReinitializeAffinityEx  KeFirstGroupAffinityEx
KeQueryGroupAffinityEx  KeQueryActiveProcessorAffinity2  KeProcessorGroupAffinity
```
→ **按处理器组计算"哪些 CPU 需要调频"**。超过 64 个逻辑处理器后必须有组概念，
所以这套 Ex2 代数不可少。

**② HVL 性能状态计数器（虚拟化感知）**：
```
HvlQueryActiveProcessors        HvlQueryStartedProcessors     HvlQueryProcessorTopology
HvlReadPerformanceStateCounters HvlUpdatePerformanceStateCountersForLp
HvlGetLpIndexFromApicId         HvlGetLpIndexFromProcessorIndex
```
→ **Hyper-V 客户机里也能做 P-state 管理**：hypervisor 提供虚拟 MSR，
HVL 接口读"性能状态计数器"（MPERF/APERF 类），并做 APIC ID ↔ LP 索引映射。

**③ 电源框架与能耗**：
`PoFxRegisterDevice`/`PoFxActivateComponent`/**`PoFxProcessorNotification`**（处理器专用通知）/
`PoFxReportDevicePoweredOn`/`PoEnergyEstimationEnabled` + **`EmClientQueryRuleState`**（能耗模型）

**④ 拓扑枚举**：`KeEnumerateNextProcessor`/`KeInitializeEnumerationContext`/
`KeQueryLogicalProcessorRelationship`/`NtQuerySystemInformationEx`

**⑤ 注册表与 WMI**：`ZwCreateKey`/`ZwNotifyChangeKey`/`CmRegisterMachineHiveLoadedNotification`
（配置变化即改策略）+ `IoWMIRegistrationControl`（`PROCESSORWMI` 类）

**⑥ 其它**：`MmAllocateContiguousNodeMemory`（每节点连续内存）、`HalGetProcessorIdByNtNumber`
（CPU 型号识别）、`KeQueryInterruptTimePrecise`（时间戳）、`_itoa_s`（生成实例名）

## 4. 串表

```
\Registry\Machine\Hardware\Description\System\CentralProcessor\0   ← CPU 型号信息
%s_Package%d_Core%d_%s        ← PPM 实例命名：封装/核心/组件
%s_Package%d_%s
ENERGY_UNIT                   ← ACPI 能耗单位
PowerEnvelope                 ← 功耗包络
FrequencyPercent   PointCount ← 频率百分比与曲线点数
\...\Control\Power\EnergyEstimation\CPU
%s\EfficiencyClass\%d\PowerCurve    ← 每能效类一条功耗曲线
PROCESSORWMI
```

**`%s_Package%d_Core%d_%s`** 是 PPM 的设备命名规则：**封装号 + 核心号 + 组件名**——
CPU 电源管理是按"封装/核心"两级组织的。

**`EfficiencyClass` + `PowerCurve`** 说明驱动支持 **Intel 的能效类模型**（同型号 CPU 按体质分档，
每档一条不同的频率-功耗曲线）。

## 5. 判断

**Intel 处理器电源管理驱动**：

1. 为每个**物理封装**注册一个 PoFx 设备，每个**核心**是一个组件；
2. 通过 HAL/hypervisor 读写性能状态（P-state），按利用率调频；
3. 用**亲和性代数**决定哪些逻辑处理器受影响（多组、超 64 逻辑 CPU 场景）；
4. 读 `CentralProcessor\0` 得到 CPU 型号，据此选择**能效类与功耗曲线**；
5. `PowerEnvelope`（功耗包络）做整封装级的功耗限制；
6. 在 Hyper-V 客户机里走 HVL 虚拟计数器；
7. 提供 WMI `PROCESSORWMI` 类与 ETW 事件；
8. 注册表变化（`ZwNotifyChangeKey`）可即时改变策略。

## 6. 已知缺口

- P-state 表的实际 MSR 编码
- 功耗曲线的插值算法
- 能效类的判定依据（熔丝？型号？）
- 功耗包络的约束求解
- HVL 计数器到频率的换算
- KMDF 对象与 PoFx 组件的对应

## 7. 重写状态

已落地 src/intelppm/intelppm.c：**亲和性代数（或/与/复制/计数/判空/相等六运算，手工实现）** +
**封装-核心两级拓扑** + **PoFx 组件注册与处理器通知** + **能效类与功耗曲线选择** +
**功耗包络** + HVL 计数器路径 + 频率百分比换算 + 注册表通知 + WMI；编译检查通过，0 警告。