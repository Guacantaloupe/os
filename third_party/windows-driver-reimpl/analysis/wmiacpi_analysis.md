# wmiacpi.sys 逆向分析记录

目标文件：`C:\Windows\System32\drivers\wmiacpi.sys`（56 KB，PE32+ x86-64，镜像基址 0x1c0000000）
身份：**WMI-ACPI 桥接驱动**——把 ACPI 控制方法经 WMILIB 暴露为 WMI 块/方法。纯 ntoskrnl + WMILIB.SYS。

## 结论：已完成重写（[x]），WMI 回调体标记 GAP

## DriverEntry（0xa078）

- 注册表路径存入 'WmiA' 分页池（g_0x5080/0x5088）
- 分发：CREATE/CLOSE/DEVICE_CONTROL 共享 0x11b0；POWER=0x1400；PNP=0x8c60；SYSTEM_CONTROL=0x99c0；AddDevice=0x8010；Unload=0x9ac0

## AddDevice（0x8010）

- IoCreateDevice(ext=0x120, type=0x22) → KeInitializeMutex(ext+0xE0) → remove lock(ext+0x28, 'WmiA') → attach → 继承 DO_POWER_PAGABLE
- **WMILIB 上下文（ext+0x48）回调表**（经反汇编核实）：
  - QueryWmiRegInfo = 0x92d0
  - QueryWmiDataBlock = 0x90f0
  - SetWmiDataBlock = 0x97b0
  - SetWmiDataItem = 0x9900
  - ExecuteWmiMethod = 0x86c0
  - WmiFunctionControl = 0x8820
  - GuidCount/GuidList 此处为 0（启动时填充）

## SYSTEM_CONTROL（0x99c0）——教科书 WMILIB 模式

remove lock → `WmiSystemControl(&ext->WmiLib, dev, Irp, &disposition)` → disposition 分派：IrpProcessed(0) 完成；IrpNotCompleted(1) → WmiCompleteRequest；IrpNotWmi/IrpForward → 跳栈下传 ACPI 驱动 → 放锁。

## GAP 清单

6 个 WMI 回调体（经 IoBuildDeviceIoControlRequest + ExQueueWorkItem 下 evaluation ACPI 方法）、CREATE/CLOSE/DEVCTL 共享体（0x11b0）、PNP 全状态机（0x8c60）、POWER 体（0x1400）、Unload 体（0x9ac0）、GUID 列表填充点。

## 符号地址表（PDB 实证，第 59 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`c0001010 |
| WmiAcpiAsyncEvalCompletionRoutine | 00000001`c0001020 |
| WmiAcpiEvalMethodIntAsync | 00000001`c0001084 |
| WmiAcpiForwardIrp | 00000001`c00011b0 |
| WmiAcpiNotificationRoutine | 00000001`c0001260 |
| WmiAcpiPowerDispatch | 00000001`c0001400 |
| WmiAcpiStartDeviceIrpIoCompletionRoutine | 00000001`c00014c0 |
| WmiAcpiSynchronousRequest | 00000001`c0001560 |
| guard_check_icall_nop | 00000001`c00015a0 |
| _GSHandlerCheck | 00000001`c00015b8 |
| _GSHandlerCheckCommon | 00000001`c00015dc |
| _cpu_features_init | 00000001`c0001650 |
| _security_check_cookie | 00000001`c0001720 |
| guard_dispatch_icall | 00000001`c0001760 |
