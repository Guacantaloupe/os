# msisadrv.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\msisadrv.sys`（71.4 KB，"ISA Driver" 10.0.26100.9974，KMDF）
`.text` 4646 字节。

## 导入表（23 项 ntoskrnl + WDFLDR）

三块能力，边界很清晰：

**① ISA 端口位图**（与 isapnp 同族）
`RtlInitializeBitMap` / `RtlClearAllBits` / `RtlFindClearBitsAndSet` / `RtlClearBits`
—— 1 bit/端口、64K 传统端口空间的分配器。

**② Wil 特性管理全套（9 个 Rtl\*Feature\* 导入）**
`RtlRegisterFeatureUsageProvider`、`RtlUnregisterFeatureUsageProvider`、
`RtlArmFeatureUsageProviderFlushNotification`、`RtlRecordFeatureUsage`、`RtlNotifyFeatureUsage`、
`RtlQueryFeatureConfiguration`、`RtlQueryFeatureConfigurationChangeStamp`、
`RtlRegisterFeatureConfigurationChangeNotification`、`RtlUnregisterFeatureConfigurationChangeNotification`

—— 与 `acpidev.sys` 同一套"特性开关 + 使用量上报"框架（本项目第 20 条方法论）。

**③ 其余**
`HalDispatchTable`、`KeInitializeEvent/KeSetEvent/KeWaitForSingleObject`、
`KeEnterCriticalRegion/KeLeaveCriticalRegion`（临界区保护）、`DbgPrintEx`、`RtlCopyUnicodeString`、`ExAllocatePool2`。

串表：`KmdfLibrary`（KMDF 类扩展绑定）、"ISA Driver"。

## 结构判断

**KMDF ISA 总线驱动**：为传统 ISA 设备提供总线枚举与 I/O 端口分配（位图），
并用 Wil 特性框架控制/上报若干功能开关（具体 feature id 未知）。

## 已知缺口

- Wil 描述符表内容与 feature id 列表（与 acpidev 一样，表在运行时填充）
- 端口位图管理的具体窗口策略（是否预留 0x000-0x0FF 等）
- `HalDispatchTable` 的引用用途
- KMDF 队列/PNP 回调的具体分支

## 重写状态

已落地 `src/msisadrv/msisadrv.c`：总线 FDO + 端口位图 + Wil 特性提供方（结构复刻、内容占位）+ 临界区保护；
编译检查通过，0 警告。
## 端口位图与 Wil 特性地址（PDB 实证，第 54 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| ISA 端口位图 | _report_gsfailure | 00000001`40001010 |
| ISA 端口位图 | wil_details_FeatureReporting_IncrementOpportunityInCache | 00000001`40001138 |
| ISA 端口位图 | wil_details_FeatureReporting_IncrementUsageInCache | 00000001`40001210 |
| ISA 端口位图 | wil_details_FeatureReporting_RecordUsageInCache | 00000001`400012f4 |
| ISA 端口位图 | wil_details_FeatureReporting_ReportUsageToService | 00000001`40001474 |
| ISA 端口位图 | wil_details_FeatureReporting_ReportUsageToServiceDirect | 00000001`400014f0 |
| ISA 端口位图 | wil_details_MapReportingKind | 00000001`400018ec |
| ISA 端口位图 | wil_details_RecordFeatureUsageReporting | 00000001`40001ae0 |
| ISA 端口位图 | Feature_225336633__private_reporting | 00000001`400050e0 |
| ISA 端口位图 | BusNumberBitMap | 00000001`40005330 |
| ISA 端口位图 | _imp_ExAllocatePool2 | 00000001`40007038 |
| ISA 端口位图 | _imp_RtlClearBits | 00000001`40007050 |
| Wil 特性 | Feature_225336633__private_IsEnabledDeviceUsageNoInline | 00000001`40001020 |
| Wil 特性 | Feature_225336633__private_IsEnabledFallback | 00000001`40001058 |
| Wil 特性 | wil_details_FeatureDescriptors_SkipPadding | 00000001`40001110 |
| Wil 特性 | wil_details_FeatureReporting_IncrementOpportunityInCache | 00000001`40001138 |
| Wil 特性 | wil_details_FeatureReporting_IncrementUsageInCache | 00000001`40001210 |
| Wil 特性 | wil_details_FeatureReporting_RecordUsageInCache | 00000001`400012f4 |
| Wil 特性 | wil_details_FeatureReporting_ReportUsageToService | 00000001`40001474 |
| Wil 特性 | wil_details_FeatureReporting_ReportUsageToServiceDirect | 00000001`400014f0 |
| Wil 特性 | wil_details_FeatureStateCache_ReevaluateCachedFeatureEnabledState | 00000001`400015dc |
| Wil 特性 | wil_details_FeatureStateCache_TryEnableDeviceUsageFastPath | 00000001`400016f0 |
| Wil 特性 | wil_details_GetCurrentFeatureEnabledState | 00000001`40001744 |
| Wil 特性 | wil_details_RecordFeatureUsageReporting | 00000001`40001ae0 |
| 设备/PNP | Feature_225336633__private_IsEnabledDeviceUsageNoInline | 00000001`40001020 |
| 设备/PNP | wil_details_FeatureStateCache_TryEnableDeviceUsageFastPath | 00000001`400016f0 |
| 设备/PNP | FxDriverEntry | 00000001`40001ba0 |
| 设备/PNP | FxDriverEntryWorker | 00000001`40001bd4 |
| 设备/PNP | GUID_BUS_TYPE_ISAPNP | 00000001`40004170 |
| 设备/PNP | PnPMinorFunctionTable | 00000001`40005070 |
| 设备/PNP | MsIsaEvtCleanupCallback | 00000001`40008010 |
| 设备/PNP | MsIsaEvtDeviceAdd | 00000001`400080d0 |
| 设备/PNP | MsIsaEvtDriverUnload | 00000001`40008360 |
| 设备/PNP | MsIsaPnPIrpPreProcessingCallback | 00000001`40008380 |
| 设备/PNP | MsIsaEvtDeviceProcessQueryInterface | 00000001`400089f0 |
| 设备/PNP | DriverEntry | 00000001`4000903c |
| 同步 | BusNumberLock | 00000001`40005340 |
| 同步 | _imp_KeSetEvent | 00000001`40007030 |
| 同步 | _imp_KeLeaveCriticalRegion | 00000001`400070a0 |
| 同步 | _imp_KeEnterCriticalRegion | 00000001`400070a8 |
| 同步 | _imp_KeInitializeEvent | 00000001`400070d8 |
