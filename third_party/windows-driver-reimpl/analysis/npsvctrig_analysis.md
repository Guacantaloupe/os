# npsvctrig.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\npsvctrig.sys`（64 KB，Network Service Triggers）`.text` 8055 字节。

## 串表

```
\Registry\Machine\Software\Microsoft\Windows\CurrentVersion\NetworkServiceTriggers\Config\
    NamedPipeTimeout
bc90d167-9470-4139-a9ba-be0bbbf5b74d
1f81d131-3fac-4537-9e0c-7e7b0c2f4b55
```

## 导入表（部分）

`RtlCompareMemory`、`RtlNotifyFeatureUsage`、`RtlRegisterFeatureUsageProvider`（Wil）、
`ZwOpenKey`/`ZwQueryValueKey`/`ZwClose`（配置）、`EtwRegister`、`IoWMIRegistrationControl`、
`MmGetSystemRoutineAddress`、`KeCancelTimer`/timer 系（超时）、`ExFreePoolWithTag`。

## 结构判断

**网络服务触发器**：监视命名管道活动，按 `NamedPipeTimeout` 配置的超时决定何时触发/取消网络服务启动。
两个 GUID 分别应为 **ETW/WMI 提供方**与**设备/接口标识**。Wil 特性提供方用于灰度开关。

## 已知缺口

- 两个 GUID 的确切用途（提供方 vs 接口）
- 命名管道活动从哪条通道获得（RtlCompareMemory 提示按名字匹配）
- 超时后的具体动作（启动服务 vs 取消挂起请求）
- ETW 事件结构

## 重写状态

已落地 `src/npsvctrig/npsvctrig.c`：配置读取 + 超时定时器 + 两 GUID 常量 + Wil/ETW 骨架；编译检查通过，0 警告。
## 服务触发与配置地址（PDB 实证，第 50 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| 管道/服务触发 | NptrigWaitNamedPipeTimeoutCallback | 00000001`40001440 |
| 管道/服务触发 | wil_details_FeatureReporting_ReportUsageToService | 00000001`40001df8 |
| 管道/服务触发 | wil_details_FeatureReporting_ReportUsageToServiceDirect | 00000001`40001e74 |
| 管道/服务触发 | NAMED_PIPE_EVENT_GUID | 00000001`40004210 |
| 管道/服务触发 | RTDS_TRIGGER_KEY | 00000001`40004220 |
| 管道/服务触发 | ServiceTriggerPerfServiceTriggered | 00000001`400042e0 |
| 管道/服务触发 | Microsoft_Windows_ServiceTriggerPerfEventProviderKeywords | 00000001`40004408 |
| 管道/服务触发 | Microsoft_Windows_EndpointTriggerProviderKeywords | 00000001`40004408 |
| 管道/服务触发 | SERVICE_TRIGGER_PERF_EVENT_GUID | 00000001`40004410 |
| 管道/服务触发 | Microsoft_Windows_EndpointTriggerProviderLevels | 00000001`40004420 |
| 管道/服务触发 | Microsoft_Windows_ServiceTriggerPerfEventProviderLevels | 00000001`40004420 |
| 管道/服务触发 | ServiceTriggerPerfServiceTimedOut | 00000001`40004438 |
| 管道/服务触发 | ServiceTriggerPerfServiceArrived | 00000001`40004448 |
| 管道/服务触发 | WNF_RTDS_NAMED_PIPE_TRIGGER_CHANGED | 00000001`40004500 |
| 配置/注册表 | NptrigWaitNamedPipeTimeoutCallback | 00000001`40001440 |
| 配置/注册表 | load_config_used | 00000001`400040b0 |
| 配置/注册表 | g_wil_details_subscribeFeatureStateCacheToConfigurationChanges | 00000001`40006200 |
| 配置/注册表 | g_wil_details_ensureSubscribedToFeatureConfigurationChanges | 00000001`40006248 |
| 配置/注册表 | _imp_ZwQueryValueKey | 00000001`400080e8 |
| 配置/注册表 | _imp_RtlUnregisterFeatureConfigurationChangeNotification | 00000001`40008118 |
| 配置/注册表 | _imp_RtlQueryFeatureConfigurationChangeStamp | 00000001`40008138 |
| 配置/注册表 | _imp_RtlQueryFeatureConfiguration | 00000001`40008168 |
| 配置/注册表 | _imp_RtlRegisterFeatureConfigurationChangeNotification | 00000001`40008170 |
| 配置/注册表 | wil_RtlStagingConfig_QueryFeatureState | 00000001`400098e8 |
| 配置/注册表 | wil_details_ReevaluateOnFeatureConfigurationChange | 00000001`40009ce0 |
| 配置/注册表 | wil_details_UpdateFeatureConfiguredStates | 00000001`40009db0 |
| 配置/注册表 | NptrigWaitNamedPipeTimeoutWorkItem | 00000001`4000b570 |
| 配置/注册表 | wil_details_PopulateInitialConfiguredFeatureStates | 00000001`4000c13c |
| Wil/ETW | McTemplateK0zz_EtwWriteTransfer | 00000001`400015e0 |
| Wil/ETW | McGenEventRegister_EtwRegister | 00000001`400016b0 |
| Wil/ETW | McGenEventWrite_EtwWriteTransfer | 00000001`400017f0 |
| Wil/ETW | Feature_Servicing_NpSvcTrigWorkitemLeakFix__private_IsEnabledDeviceUsageNoInline | 00000001`400018e0 |
| Wil/ETW | Feature_Servicing_NpSvcTrigWorkitemLeakFix__private_IsEnabledFallback | 00000001`40001918 |
| Wil/ETW | McGenEventUnregister_EtwUnregister | 00000001`40001930 |
| Wil/ETW | WppClassicProviderCallback | 00000001`400019c0 |
| Wil/ETW | wil_details_FeatureDescriptors_SkipPadding | 00000001`40001a94 |
| Wil/ETW | wil_details_FeatureReporting_IncrementOpportunityInCache | 00000001`40001abc |
| Wil/ETW | wil_details_FeatureReporting_IncrementUsageInCache | 00000001`40001b94 |
| Wil/ETW | wil_details_FeatureReporting_RecordUsageInCache | 00000001`40001c78 |
| Wil/ETW | wil_details_FeatureReporting_ReportUsageToService | 00000001`40001df8 |
| Wil/ETW | wil_details_FeatureReporting_ReportUsageToServiceDirect | 00000001`40001e74 |
| Wil/ETW | wil_details_FeatureStateCache_ReevaluateCachedFeatureEnabledState | 00000001`40001f60 |
| 设备/PNP | Feature_Servicing_NpSvcTrigWorkitemLeakFix__private_IsEnabledDeviceUsageNoInline | 00000001`400018e0 |
| 设备/PNP | wil_details_FeatureStateCache_TryEnableDeviceUsageFastPath | 00000001`40002074 |
| 设备/PNP | _imp_ZwClose | 00000001`400080c8 |
| 设备/PNP | NptrigPostCreateCallback | 00000001`4000a030 |
| 设备/PNP | NptrigPostCreateNamedPipeCallback | 00000001`4000a260 |
| 设备/PNP | NptrigCreateTrigger | 00000001`4000baa0 |
| 设备/PNP | GsDriverEntry | 00000001`4000c010 |
| 设备/PNP | DriverEntry | 00000001`4000c230 |
