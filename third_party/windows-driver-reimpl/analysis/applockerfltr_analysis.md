# applockerfltr.sys — AppLocker/SmartLocker 过滤驱动 — 分析

来源：黑盒静态分析。版本 10.0.26100.x。纯 WDM + FLTMGR.SYS（minifilter）+ 注册表回调 + ETW + Feature Usage Provider。

字符串工件：`\??\AppID`、`\REGISTRY\MACHINE\System\CurrentControlSet\Control\AppID\Configuration\SMARTLOCKER`、Uninstall 注册表路径×4、`UninstallString`、`SMARTLOCKER://ORIGINCLAIM`、`DISABLED`、池标签 `smtR`（0x52746d53）。

## 1. DriverEntry（0xb010 → 0xb078）

- 0xb044：__security_init_cookie（默认 0x2B992DDFA232 → __fastfail(6)）
- 特征块 -0x60(rbp) = {0xA600A4, &0x46a0}
- `ZwOpenKey(&hKey, 0x20019, &attr@0x4748)`（0x8100）—— 打开 SMARTLOCKER 配置键；属性块含 0x120010（OBJ_KERNEL_HANDLE|OBJ_CASE_INSENSITIVE?）与 0x240 长度
- `ZwQueryValueKey` 循环（0x80f8，Level=0x102 KeyValuePartialInformation，tag 'smtR'，缓冲 0x30/0x120010）：重分配重试（0x80000005）；取类型 0xB、尺寸 8、值==0 → DISABLED 标志 edi=1 → 返回 0xC0000001
- `RtlGetVersion`（0x8130，结构 0x114）+ 版本门（不符 → __fastfail(5)）
- `EtwRegister(&guid@-0x10(rbp)（来自 *0x6018-0x10）, &0x9980, &0x6010, &0x6030)`（0x8108）；成功 → `EtwSetInformation(session, 2, *(0x6018), movzwl(0x6018))`（0x8190）
- call 0xb540（初始化助手，GAP）
- 第二次 `EtwRegister(0x4598, 0, &0x6190)`（0x8108）
- `RtlRegisterFeatureUsageProvider(...)`（0x81a8；参数块 0x6160 域）
- `ZwCreateFile(...)`（0x8178，create options 0x22a014）+ `ZwDeviceIoControlFile(...)`（0x8180）：输出存全局 0x6140/0x6180/0x6178/0x6118/0x6138/0x6120（GAP：设备与 IOCTL 语义，疑为 AppID/SmartLocker origin-claim 通道）
- `FltRegisterFilter(DriverObject, &registration@0x40a0, &0x6160?)`（0x8090 槽位）→ `FltStartFiltering(0x6150)`（0x8000）；失败 → `FltUnregisterFilter`（0x8098）
- `CmRegisterCallback(&0x9450, 0, &0x6110)`（0x80c0）—— 注册表变更监控
- 失败清理路径（0xb469）：ZwClose、EtwUnregister×2（0x8120）、RtlUnregisterFeatureUsageProvider（0x8138）、全局清零（0x6158/0x6230/0x6010/0x6030/0x6190）

## 2. 全局（.data 0x6010-0x6230）

- 0x6010 ETW session ×2（0x6010/0x6190）；0x6030 cookie；0x6110 Cm cookie；0x6150 Flt filter；0x6160 注册块；0x6140/0x6180/0x6178/0x6118/0x6138/0x6120 ioctl 输出；0x6230 feature 状态；其余 GAP

## 3. 回调（PAGE/.text，签名观测，体 GAP）

- 0x9450 域：Cm 注册表回调（Uninstall 键路径匹配 ×4 前缀；RtlPrefixUnicodeString）
- Flt 回调组（rdata 0x40a0 注册表）：pre-create / stream-handle context（FltAllocateContext、FltGetStreamHandleContext、FltSetStreamHandleContext、FltGetFileNameInformation、FltParseFileNameInformation、ECP：FltFindExtraCreateParameter、FltGetEcpListFromCallbackData、FltIsEcpFromUserMode）、FltReadFile、FltQueryInformationFile 内容检查
- SeQuerySecurityAttributesToken / PsReferencePrimaryToken / SeLocateProcessImageName：进程 claims 检查
- ZwOpenKey/ZwQueryValueKey（UninstallString 枚举）、ZwCreateFile/ZwDeviceIoControlFile（origin claim）
- EtwRegister 双会话 + EtwSetInformation

## 4. 重写要点

- DriverEntry 按 §1 观测序列重写（open key → query DISABLED → version gate → ETW → feature provider → ZwCreateFile/Ioctl → FltRegister/Start → CmRegisterCallback）
- minifilter 回调、注册表回调、origin-claim 协议全部 GAP 桩

## 文件系统过滤与策略地址（PDB 实证，第 41 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| FS 过滤回调 | FilterRegistration | 00000001`400040a0 |
| FS 过滤回调 | _imp_FltStartFiltering | 00000001`40008000 |
| FS 过滤回调 | _imp_FltFindExtraCreateParameter | 00000001`40008068 |
| FS 过滤回调 | _imp_FltRegisterFilter | 00000001`40008090 |
| FS 过滤回调 | _imp_FltUnregisterFilter | 00000001`40008098 |
| FS 过滤回调 | _imp_ZwCreateFile | 00000001`40008178 |
| FS 过滤回调 | SmInstanceSetup | 00000001`40009010 |
| FS 过滤回调 | SmPostCreate | 00000001`40009030 |
| FS 过滤回调 | SmPreCreate | 00000001`400093b0 |
| 设备/通信 | _report_gsfailure | 00000001`40001010 |
| 设备/通信 | Feature_Servicing_ApplockerPickBestClaim__private_IsEnabledDeviceUsageNoInline | 00000001`40001020 |
| 设备/通信 | wil_details_FeatureReporting_RecordUsageInCache | 00000001`40001444 |
| 设备/通信 | wil_details_FeatureReporting_ReportUsageToService | 00000001`40001738 |
| 设备/通信 | wil_details_FeatureReporting_ReportUsageToServiceDirect | 00000001`40001854 |
| 设备/通信 | wil_details_FeatureStateCache_TryEnableDeviceUsageFastPath | 00000001`40001bf8 |
| 设备/通信 | wil_details_RecordFeatureUsageReporting | 00000001`40001e30 |
| 设备/通信 | Feature_Servicing_ApplockerPickBestClaim__private_reporting | 00000001`40006128 |
| 设备/通信 | Feature_ValLabTest__private_reporting | 00000001`40006168 |
| 设备/通信 | _imp_ZwDeviceIoControlFile | 00000001`40008180 |
| 设备/通信 | _IMPORT_DESCRIPTOR_ntoskrnl | 00000001`40008340 |
| 设备/通信 | _IMPORT_DESCRIPTOR_FLTMGR | 00000001`40008354 |
| Driver | GsDriverEntry | 00000001`4000b010 |
| Driver | DriverEntry | 00000001`4000b078 |
