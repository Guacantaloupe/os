# MSPCLOCK.sys 黑盒契约分析

MS Proxy Clock（WDM KS 代理时钟驱动），10.0.26100.9818，52 KB。纯 WDM + ks.sys
（KS 流架构），无 WDF。DeviceType=FILE_DEVICE_KS(0x2F)。

## 1. 导入面

- ks.sys（KS 核心）：KsSetMajorFunctionHandler、KsDefaultDispatchPnp、KsDefaultDispatchPower、
  KsDefaultForwardIrp、KsAllocateDeviceHeader/KsFreeDeviceHeader、KsAllocateObjectHeader/
  KsFreeObjectHeader、KsAllocateDefaultClock/KsFreeDefaultClock、KsSetDefaultClockState/
  KsSetDefaultClockTime、KsSetDevicePnpAndBaseObject、KsEnableEvent/KsDisableEvent/
  KsFreeEventList、KsPropertyHandler、KsReferenceSoftwareBusObject/KsDereferenceSoftwareBusObject、
  KsiPropertyDefaultClockGet{Time,PhysicalTime,CorrelatedTime,CorrelatedPhysicalTime,State,
  Resolution,FunctionTable}、KsiDefaultClockAddMarkEvent。
- ntoskrnl：IoCreateDevice、IoAttachDeviceToDeviceStack、IoDeleteDevice、IofCompleteRequest、
  ExAllocatePoolWithTag/ExFreePool、KeInitializeEvent、ExAcquire/ReleaseFastMutexUnsafe、
  KeEnter/LeaveCriticalRegion、**Windows Feature Configuration 系列**：RtlQueryFeatureConfiguration、
  RtlNotifyFeatureUsage、RtlRegisterFeatureUsageProvider、RtlRegisterFeatureConfigurationChangeNotification、
  RtlUnregisterFeatureConfigurationChangeNotification、RtlUnregisterFeatureUsageProvider、
  RtlRecordFeatureUsage、RtlArmFeatureUsageProviderFlushNotification、RtlQueryFeatureConfigurationChangeStamp。

## 2. DriverEntry（0x9010 → RealInit 0x9078）

1. MF[IRP_MJ_PNP(0x1B)] = KsDefaultDispatchPnp
   MF[IRP_MJ_POWER(0x16)] = KsDefaultDispatchPower
   MF[IRP_MJ_SYSTEM_CONTROL(0x17)] = KsDefaultForwardIrp
2. DriverObject->DriverExtension->AddDevice = AddDevice(0x8330)。
3. DriverUnload = 0x1a00。
4. KsSetMajorFunctionHandler(DriverObject, 2)；KsSetMajorFunctionHandler(DriverObject, 0xE)
   （observed edx=2/0xe；IRP_MJ_CLOSE=2、IRP_MJ_DEVICE_CONTROL=0xE 的 KS 默认处理）。
5. call 0x9114（一次性初始化，0x4150 门）：
   - RtlQueryFeatureConfigurationChangeStamp()
   - call 0x92a4（接口表 0x3a60..0x3c90 扫描：8 字节槽 + 0x38 步长条目，
     RtlQueryFeatureConfiguration per-entry，GAP 细节）
   - call 0x8548（同表二次处理：bit9 置位条目的 lock-xor 标志修正 + call 0x8698 注册，GAP）
   - RtlRegisterFeatureUsageProvider → 句柄存 0x4028
   - RtlRegisterFeatureConfigurationChangeNotification → 句柄存 0x4128
     （失败时 0x4128/0x4028 记录部分状态，edi 影响返回值合并）
   - KsAllocateDeviceHeader(&g_DeviceHeader@0x4028?, sizeof=0x38 描述符 @0x87b0 含
     名称串 0x8830，observed 栈结构 {1,0x38,0x38,8,0x18}）
6. 返回 0。

## 3. AddDevice（0x8330）

1. IoCreateDevice(DriverObject, ExtensionSize=8, NULL, DeviceType=0x2F(FILE_DEVICE_KS),
   Characteristics=0, Exclusive=0, &DeviceObject)。
2. KsAllocateDeviceHeader(DeviceObject->DeviceExtension, 1, &Descriptor@0x3050)。
3. IoAttachDeviceToDeviceStack(DeviceObject, PhysicalDeviceObject)。
4. 成功：KsSetDevicePnpAndBaseObject(DeviceObject, AttachedDevice)；
   DeviceObject->Flags |= 0x2000(DO_POWER_PAGABLE)；Flags &= ~0x80(DO_EXCLUSIVE)；返回 0。
5. 失败：KsFreeDeviceHeader；Flags &= ~0x80；IoDeleteDevice；返回错误。

## 4. 时钟状态回调（KSDEVICE_DISPATCH 风格，0x8430 / 0x84c0）

- KeEnterCriticalRegion → ExAcquireFastMutexUnsafe(&Ext->FastMutex@+0x18) →
  KsSetDefaultClockState(Ext->Clock, *(PVOID)r8 状态) / KsSetDefaultClockTime(Ext->Clock, *(PLONGLONG)r8) →
  ExReleaseFastMutexUnsafe → KeLeaveCriticalRegion。

## 5. Unload（0x1a00）

1. 0x4128 非 0：RtlUnregisterFeatureConfigurationChangeNotification；清零。
2. 0x4028 非 0：RtlUnregisterFeatureUsageProvider；清零。
3. 0x4150=0（一次性初始化门复位）。

## 6. 常量与结构

- 时钟接口 GUID：{53172480-4791-11D0-A5D6-28DB04C10000}（rdata 0x3510，UTF-16）。
- 接口/特性表：rdata 0x3a60..0x3c90（0x38 步长；+0x1c..+0x1e 三字节匹配、bit9 标志、
  lock-xor 0x180/0x40 掩码修正——精确语义 GAP）。
- 全局：0x4028 feature usage provider 句柄 / 0x4128 feature change 通知句柄 /
  0x4150 初始化门 / 0x4078 = 0x1bb0（某回调指针）。

## 7. GAP

1. 接口表条目的完整结构与 0x92a4/0x8548/0x8698 处理（含 RtlQueryFeatureConfiguration
   参数块）。
2. KsAllocateDeviceHeader 的描述符 @0x3050/@0x87b0 内容（KSDEVICE_DESCRIPTOR 布局）。
3. KS 属性/事件处理路径中本驱动的私有分支（KsPropertyHandler 私有 property set）。
4. 0x1a58 起的位操作辅助（feature usage 记录，RtlRecordFeatureUsage 调用树）。

## 8. 复刻策略

完整复刻：DriverEntry 分发表/AddDevice/Unload 链、AddDevice 五步、时钟状态/时间回调的
fast mutex 临界区、feature provider 注册/注销骨架。接口表处理、描述符内容、
私有属性集为 GAP 桩。

## KS 时钟回调与时间状态地址（PDB 实证，第 40 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| KS 回调 | KsiPropertyDefaultClockGetFunctionTable | 00000001`40001020 |
| KS 回调 | KsiPropertyDefaultClockGetCorrelatedTime | 00000001`40001040 |
| KS 回调 | KsiDefaultClockAddMarkEvent | 00000001`40001060 |
| KS 回调 | KsiPropertyDefaultClockGetTime | 00000001`40001080 |
| KS 回调 | KsiPropertyDefaultClockGetResolution | 00000001`400010a0 |
| KS 回调 | KsiPropertyDefaultClockGetPhysicalTime | 00000001`400010c0 |
| KS 回调 | KsiPropertyDefaultClockGetState | 00000001`400010e0 |
| KS 回调 | KsiPropertyDefaultClockGetCorrelatedPhysicalTime | 00000001`40001100 |
| KS 回调 | Feature_Servicing_MSPClock_FailAllocation__private_IsEnabledDeviceUsageNoInline | 00000001`40001114 |
| KS 回调 | Feature_Servicing_MSPClock_FailAllocation__private_IsEnabledFallback | 00000001`4000114c |
| KS 回调 | mspClockUnload | 00000001`40001a00 |
| KS 回调 | Feature_Servicing_MSPClock_FailAllocation__private_requiresFeatures | 00000001`40003380 |
| 时间/状态 | KsiPropertyDefaultClockGetCorrelatedTime | 00000001`40001040 |
| 时间/状态 | KsiPropertyDefaultClockGetTime | 00000001`40001080 |
| 时间/状态 | KsiPropertyDefaultClockGetPhysicalTime | 00000001`400010c0 |
| 时间/状态 | KsiPropertyDefaultClockGetState | 00000001`400010e0 |
| 时间/状态 | KsiPropertyDefaultClockGetCorrelatedPhysicalTime | 00000001`40001100 |
| 时间/状态 | wil_details_FeatureStateCache_ReevaluateCachedFeatureEnabledState | 00000001`40001660 |
| 时间/状态 | wil_details_FeatureStateCache_TryEnableDeviceUsageFastPath | 00000001`40001918 |
| 时间/状态 | g_wil_details_subscribeFeatureStateCacheToConfigurationChanges | 00000001`40004040 |
| 时间/状态 | Feature_ConfAccImp__private_featureState | 00000001`40004120 |
| 时间/状态 | Feature_Standalone_26_10_NonSec__private_featureState | 00000001`40004130 |
| 时间/状态 | Feature_TestUxGate__private_featureState | 00000001`40004138 |
| 时间/状态 | Feature_Standalone_26_11_NonSec__private_featureState | 00000001`40004140 |
| 设备/PNP | _imp_KsDefaultDispatchPnp | 00000001`40006008 |
| 设备/PNP | _imp_KsDefaultDispatchPower | 00000001`40006020 |
| 设备/PNP | _imp_KsSetDevicePnpAndBaseObject | 00000001`400060a0 |
| 设备/PNP | _imp_IoCreateDevice | 00000001`40006108 |
| 设备/PNP | ClockDispatchCreate | 00000001`400080d0 |
| 设备/PNP | PnpAddDevice | 00000001`40008330 |
| Driver | GsDriverEntry | 00000001`40009010 |
| Driver | DriverEntry | 00000001`40009078 |
