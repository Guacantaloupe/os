# mshidumdf.sys — Pass-through Driver for HID-UMDF Interface — 分析

来源：黑盒静态分析。版本 10.0.26100.1150。纯 WDM + HIDCLASS（mshidkmdf 的姊妹驱动，为 HID-UMDF 接口透传）。

导入：HIDCLASS（HidNotifyPresence 0x6000、HidRegisterMinidriver 0x6008）；ntoskrnl（PoCallDriver、IoFreeIrp、RtlInitUnicodeString、KeInitializeSpinLock、IoOpenDeviceRegistryKey、KeReleaseSpinLock、KeSetEvent、ExAllocatePool2、IoQueueWorkItemEx、KeGetCurrentIrql、IoFreeWorkItem、IofCallDriver、ZwQueryValueKey、KeInitializeEvent、IofCompleteRequest、KeWaitForSingleObject、IoReleaseCancelSpinLock、ZwClose、PoStartNextPowerIrp、KeAcquireSpinLockRaiseToDpc、IoAllocateIrp、IoAllocateWorkItem）。

字符串：注册表值名 `EnableDefaultIdleNotificationHandler`（idle 通知开关，ZwQueryValueKey 读取）。

## 1. DriverEntry（0x8078）

- 0x8044：__security_init_cookie（标准变体，无 rdtsc）
- `rep stos` 以 **0x1490** 填充 DriverObject+0x70..+0x150（默认分发，与 mshidkmdf 的 0 填充不同）
- MF 定点写入：+0x70/+0x80/+0x100 = 0x1100；+0x98/+0xa0/+0xb8 = 0x1560；+0xe8 = 0x1240；+0x120 = 0x14e0；+0x148 = 0x71f0；+0x68 = 0x72c0（create 处理）
- DriverExtension->AddDevice = 0x70c0
- HidRegisterMinidriver：Revision=1、DriverObject、RegistryPath、DeviceExtensionSize=**0x48**、DevicesArePolled=FALSE

## 2. AddDevice（0x70c0）

与 mshidkmdf 同型：
- fdi 清零 +0x4/+0xc/+0x14/+0x1c；fdi+0x28=FDO；fdi+0x00=0x10030；fdi+0x20=0x1470（HidNotifyPresence thunk）
- `KeAcquireSpinLockRaiseToDpc` 保护下 IoAllocateIrp（下栈 +0x4c）
- 新栈：0x30=0xC00000BB、0x8=0x3198 描述符、MajorFunction=0x81b、+0x10=0x10030、+0x18=fdi；call 0x1b00（IRP 初始化体，GAP）
- 后续含 idle-notification 工作项路径（GAP：IoAllocateWorkItem/IoQueueWorkItemEx + ZwQueryValueKey 读 EnableDefaultIdleNotificationHandler）
- IoFreeIrp、FDO flags btr 7

## 3. .text 结构

- 0x1100：栈拷贝 + PoStartNextPowerIrp + PoCallDriver（电源）
- 0x1240/0x14e0/0x1490/0x1560：PNP/默认/内部设备控制分发（栈拷贝 + IofCallDriver/IofCompleteRequest）
- 0x1b00：IRP 初始化（spin lock 域）
- 0x19e0： security cookie 校验尾（0x19e0 = __security_check_cookie handler 调用点）
- idle 通知处理（KeInitializeEvent/KeWaitForSingleObject/KeSetEvent/工作项队列）GAP

## 4. 全局

- .data 0x4000/0x4008：cookie/补码；其余 spin lock + idle 状态（GAP）

## 5. 重写要点

- DriverEntry：0x1490 默认分发填充 + 定点 MF + AddDevice + HidRegisterMinidriver(Rev=1, ExtSize=0x48)
- AddDevice：同 mshidkmdf + spin lock + idle 通知 GAP

## UMDF 桥与 HID 报告地址（PDB 实证，第 44 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| UMDF 桥/消息 | HidUmdfCreateCleanupClose | 00000001`c0001100 |
| UMDF 桥/消息 | HidUmdfGetSettings | 00000001`c000114c |
| UMDF 桥/消息 | HidUmdfInternalIoctl | 00000001`c0001240 |
| UMDF 桥/消息 | HidUmdfInternalIoctlWorker | 00000001`c00012dc |
| UMDF 桥/消息 | HidUmdfNotifyPresence | 00000001`c0001470 |
| UMDF 桥/消息 | HidUmdfPassThrough | 00000001`c0001490 |
| UMDF 桥/消息 | HidUmdfPowerPassThrough | 00000001`c00014e0 |
| UMDF 桥/消息 | HidUmdfQuerySetFlush | 00000001`c0001560 |
| UMDF 桥/消息 | HidUmdfAddDevice | 00000001`c00070c0 |
| UMDF 桥/消息 | HidUmdfPnp | 00000001`c00071f0 |
| UMDF 桥/消息 | HidUmdfUnload | 00000001`c00072c0 |
| HID 报告 | _report_gsfailure | 00000001`c0001010 |
| HID 报告 | HidUmdfCreateCleanupClose | 00000001`c0001100 |
| HID 报告 | HidUmdfGetSettings | 00000001`c000114c |
| HID 报告 | HidUmdfInternalIoctl | 00000001`c0001240 |
| HID 报告 | HidUmdfInternalIoctlWorker | 00000001`c00012dc |
| HID 报告 | HidUmdfNotifyPresence | 00000001`c0001470 |
| HID 报告 | HidUmdfPassThrough | 00000001`c0001490 |
| HID 报告 | HidUmdfPowerPassThrough | 00000001`c00014e0 |
| HID 报告 | HidUmdfQuerySetFlush | 00000001`c0001560 |
| HID 报告 | GUID_WDF_HID_INTERFACE_STANDARD | 00000001`c0003198 |
| HID 报告 | _imp_HidNotifyPresence | 00000001`c0006000 |
| HID 报告 | _imp_HidRegisterMinidriver | 00000001`c0006008 |
| IO/设备 | HandleIdleNotification | 00000001`c0001020 |
| IO/设备 | HidUmdfCreateCleanupClose | 00000001`c0001100 |
| IO/设备 | HidUmdfInternalIoctl | 00000001`c0001240 |
| IO/设备 | HidUmdfInternalIoctlWorker | 00000001`c00012dc |
| IO/设备 | IdleNotificationCancellation | 00000001`c0001590 |
| IO/设备 | SyncIrpCompletion | 00000001`c00016c0 |
| IO/设备 | UpdateBufferLocationAndIoctl | 00000001`c00016f8 |
| IO/设备 | UserIoctlCompletion | 00000001`c00017e0 |
| IO/设备 | guard_dispatch_icall | 00000001`c0001a20 |
| IO/设备 | guard_dispatch_icall_nop | 00000001`c0001a50 |
| IO/设备 | guard_xfg_dispatch_icall_nop | 00000001`c0001a80 |
| IO/设备 | guard_dispatch_icall$thunk$10345483385596137414 | 00000001`c0002010 |
| Driver | GsDriverEntry | 00000001`c0008010 |
| Driver | DriverEntry | 00000001`c0008078 |
