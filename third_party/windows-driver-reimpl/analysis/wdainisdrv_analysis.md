# WdAiNisDrv.sys 黑盒契约分析

Microsoft Defender Network inspection driver for AI，4.18.26100.4，50 KB，纯 WDM + WFP
连接重定向（FwpsCalloutRegister3 / RedirectHandle）。FLTMGR 仅 2 个 push lock API。

## 1. 导入面

- ntoskrnl：设备栈（IoCreateDevice/IoCreateSymbolicLink/IoDelete*/ZwClose/ObOpenObjectByPointer/
  ZwOpenSymbolicLinkObject/ZwSetSecurityObject/ObGetObjectSecurity/ObReleaseObjectSecurity/
  IoDeviceObjectType/IofCompleteRequest/IoWMIRegistrationControl）、同步（ExInitializePushLock/
  ExAcquire/ReleasePushLockExclusiveEx/SharedEx、ExInitializeRundownProtection/ExAcquireRundownProtection/
  ExReleaseRundownProtection/ExWaitForRundownProtectionRelease/ExRundownCompleted、KeInitializeEvent/
  KeSetEvent/KeWaitForSingleObject/ZwWaitForSingleObject/KeEnter/LeaveCriticalRegion）、
  AVL 通用表（RtlInitialize/Insert/Delete/Lookup/EnumerateElementGenericTableAvl）、
  线程（PsCreateSystemThread/PsTerminateSystemThread）、进程信息（PsGetCurrentProcessId/
  IoGetCurrentProcess/PsGetProcessStartKey/SeLocateProcessImageName/ZwQueryInformationProcess）、
  安全（Rtl*SecurityDescriptor/Acl/Ace/Sid、SeCaptureSecurityDescriptor/SeExports）、
  注册表（ZwCreateKey/ZwOpenKey/ZwQueryValueKey/ZwSetValueKey）、RtlGetVersion/InitSafeBootMode/
  MmGetSystemRoutineAddress/KeBugCheckEx/_snwprintf/wcsnlen/_wcsnicmp/wcschr/ExAllocatePoolWithTag/
  ExFreePoolWithTag/IoIsWdmVersionAvailable/RtlAbsoluteToSelfRelativeSD。
- fwpkclnt：FwpsRedirectHandleCreate0/Destroy0、FwpsCalloutRegister3/UnregisterByKey0、
  FwpsAcquireClassifyHandle0/ReleaseClassifyHandle0、FwpsAcquireWritableLayerDataPointer0/
  ApplyModifiedLayerData0、FwpsQueryConnectionRedirectState0。（无 Fwpm* —— 纯内核 callout，无用户态引擎会话）
- FLTMGR.SYS：FltInitializePushLock/FltDeletePushLock。
- NETIO.SYS：NotifyUnicastIpAddressChange/CancelMibChangeNotify2/GetUnicastIpAddressTable/
  FreeMibTable/GetIfEntry2（内核态 IP 接口监控）。
- 动态解析（MmGetSystemRoutineAddress，str16 0x28b0-0x2ea8）：
  `IoCreateDeviceSecure`、`IoValidateDeviceIoControlAccess`、
  `SeConvertStringSecurityDescriptorToSecurityDescriptor`、`ExAllocatePool2`、`PsGetVersion`、
  `WmiTraceMessage`、`WmiQueryTraceInformation`、`EtwRegisterClassicProvider`、`NtQuerySystemInformation`。

## 2. 设备对象与 SDDL

- 设备：`\Device\WdAiNisDrv`（0x2c40），符号链接 `\??\WdAiNisDrv`（0x2c68）。
- SDDL 字符串（0x2c90，UTF-16）：
  `D:P(A;;GR;;;SY)(A;;GA;;;BA)(A;;GA;;;S-1-5-80-1913148863-3492339771-4165695881-2087618961-4109116736)S:P(TL;;0x80;;;S-1-19-512-1536)`
  （SYSTEM 读、Built-in Administrators 完全、Defender 服务 SID 完全；进程信任级别 SACL）
- 0xb47c 创建设备：辅助 0x708c 以 DeviceCharacteristics=0x8000?（r9=0x8000）、栈上
  DeviceType=0x100、SDDL=0x39a8 调用（内部为动态解析的 IoCreateDeviceSecure，GAP 细节）；
  然后 IoCreateSymbolicLink；0xb648 进一步：ObGetObjectSecurity(DeviceObject) →
  ZwOpenSymbolicLinkObject(\??\WdAiNisDrv, 0x1f0000) → ZwSetSecurityObject(handle, 4(DACL), SD副本)
  → ZwClose → ObReleaseObjectSecurity（把设备 SD 套到符号链接上，仅 SYSTEM/BA/服务 SID 能打开）。
- 成功后：DriverObject->MajorFunction[0] = MajorFunction[2] = 0x9190；
  MajorFunction[0xE] = 0x8fe0；并 `btrl $7, DeviceObject->Flags`（清 DO_EXCLUSIVE）。
- 失败路径：IoDeleteSymbolicLink + IoDeleteDevice。

## 3. DriverEntry 链

DriverEntry = 0xb000（GS cookie 0xb02c + RealInit 0xb7e4）。

RealInit 0xb7e4：
1. 全局：0x5468=1、0x5440/0x5450/0x5460=0、0x5448=0x3810。
2. call 0x9d30 / 0x9c9c（两个初始化辅助：WPP 初始化 + 动态函数解析，GAP）。
3. RtlGetVersion：ebx=Major、edi=Minor；若 Major>6 或 (Major==6 && Minor>=2) 则 0x52bc=0x200
   （按观测复刻该反向常量语义）。
4. ZwQueryValueKey(0xe3 类信息) 检查启动选项 → 0x52b8=1（SafeBoot 字符串检测，GAP 细节）。
5. call 0x99cc(DriverObject)（分发表默认 + 动态解析，GAP）。
6. `*InitSafeBootMode > 0` → WPP trace(0xa) + 返回 STATUS_FAILED_DRIVER_ENTRY(0xC000035F)。
7. call 0xb47c 创建设备 → 失败 trace(0xb) 返回。
8. 0x53f0=1；call 0xb090 启动监控（见 §4）→ 失败 trace(0xc)。
9. 0x53f1=1；call 0xb2b0 注册 WFP callout（见 §5）→ 失败 trace(0xd/0xe)。
10. 0x53f2=1；call 0x9a30(DriverObject)（注册表类键处理 \Registry\Machine\System\
    CurrentControlSet\Control\Class + Properties/Class/Security 值，GAP）；成功 trace(0xf)。

## 4. 监控启动 0xb090

1. FltInitializePushLock(&0x5480)。
2. RtlInitializeGenericTableAvl(&0x52f0, alloc=0x1780, free=0x17a0, compare=0x1810)（重定向流表）。
3. KeInitializeEvent(&0x52c0, SynchronizationEvent, 0)。
4. PsCreateSystemThread(&0x52d8, 0x1fffff, NULL×3, StartRoutine=0x8f30, NULL) —— 工作线程。
5. NotifyUnicastIpAddressChange(AF_UNSPEC=0, callback=0x8d70, NULL, &0x5358) ——
   接口地址变化通知；失败则 CancelMibChangeNotify2。
6. KeEnterCriticalRegion + ExAcquirePushLockExclusiveEx(&0x5480) + KeSetEvent(&0x52c0) +
   ExReleasePushLockExclusiveEx + KeLeaveCriticalRegion。
7. ZwWaitForSingleObject(0x52d8 线程句柄) + ZwClose + 清零（同步线程启动）。
8. 失败回滚：CancelMibChangeNotify2(0x5358)、ZwClose(0x52d8)、call 0x11f8、FltDeletePushLock。

## 5. WFP callout 注册 0xb2b0

1. FwpsRedirectHandleCreate0(&GUID@0x37f0, 0, &handle@0x53a0)。
2. 循环 2 次 FwpsCalloutRegister3(DeviceObject@[0x5398], &FWPS_CALLOUT, 0)：
   calloutKey 从 rdata 0x37c0/0x37d0 两个 GUID 拷贝，classifyFn=0x1910，notifyFn=0x20c0，
   flowDeleteFn=0。callout 结构 0x30 字节布局（按 xmm 拷贝观测）。
3. 部分失败回滚：FwpsCalloutUnregisterByKey0(已注册项) + FwpsRedirectHandleDestroy0(handle)。
4. Redirect 工作集：FwpsAcquireClassifyHandle0、FwpsAcquireWritableLayerDataPointer0/
   FwpsApplyModifiedLayerData0（改写目标地址）、FwpsQueryConnectionRedirectState0、
   FwpsRedirectHandleCreate0 句柄存 0x53a0；classify 0x1910 内部含
   FwpsNetBufferList* / NdisGetDataBuffer?（无 NDIS 导入——用 FwpsAcquireWritable 直接改包）、
   进程映像名匹配（SeLocateProcessImageName）、start key 表（AVL）等（GAP）。

## 6. 分发

### MJ_CREATE / MJ_CLOSE（0x9190）
读 Irp->Tail.Overlay.OriginalFileObject 首字节 ∈ {0,2} → STATUS_SUCCESS，否则
STATUS_INVALID_PARAMETER(0xC0000010)；IofCompleteRequest。精确 FileObject 上下文语义 GAP。

### MJ_DEVICE_CONTROL（0x8fe0）
1. WPP 前导（0xa11c）+ ExAcquireRundownProtection(&0x53e8)，失败 → 0xC0000056。
2. IoControlCode 必须 METHOD_BUFFERED（(code&3)==0），否则 0xC0000010。
3. InputBufferLength>=4，否则 0xC0000023；SystemBuffer 非空，否则 0xC00000E8；
   预处理 call 0x2454。
4. 分派：
   - **0x8000A000**（len>=0x10）→ 0x9664(SystemBuffer)（主配置入口，GAP）。
   - **0x8000A004** → xchg(SystemBuffer? 否) 与全局 0x53e0（返回旧值，置 1）——启用检查。
   - **0x8000A008** → 0x53e0 清零 ——停用检查。
   - **0x8000A00C**（len>=8）→ 0x91d8(buffer, r8=2, len)。
   - **0x8000A010**（len>=8）→ 0x91d8(buffer, r8=0x17, len)。
   - 其他 → 0xC0000010。
5. ExReleaseRundownProtection(&0x53e8) + IofCompleteRequest，Information=0。

## 7. 其他观测常量

- 全局（.data/.bss）：0x52b8 SafeBoot字符串标记 / 0x52bc=0x200 版本常量 / 0x52c0 事件 /
  0x52d8 线程句柄 / 0x52f0 AVL 表 / 0x5358 IP 通知句柄 / 0x5390 DriverObject / 0x5398 DeviceObject /
  0x53a0 redirect handle / 0x53e0 启用标志 / 0x53e8 rundown / 0x53f0-2 初始化阶段字节 /
  0x5440-0x5468 状态字 / 0x5480 push lock。
- 池标签（.text 常量）：`RpEt`（0x74457052? 实读 "RpEt" 小端 = 0x74457052）、`RpIt`。
- 注册表类键处理（0x9a30 调用树）：`\Registry\Machine\System\CurrentControlSet\Control\Class`
  下 Properties/{GUID}/Class、NoDisplayClass、NoUseClass、DeviceType、DeviceCharacteristics、
  Exclusive、Security 值读取 + GUID 格式化串 `{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}`。

## 8. GAP

1. classify 0x1910 / notify 0x20c0 / flowDelete 主体（重定向判定、AVL 流表操作、映像名匹配）。
2. 0x9664 与 0x91d8（selector 2/0x17）配置协议及 0x2454 预处理。
3. 0x708c（IoCreateDeviceSecure 包装）、0x9c9c/0x9d30/0x99cc（WPP + 动态解析）、
   0x9a30（类键处理）、工作线程 0x8f30、IP 通知回调 0x8d70 内部。
4. MJ_CREATE/CLOSE 0x9190 的 FileObject 首字节语义。
5. 两个 callout GUID（0x37c0/0x37d0）与 redirect 层 GUID（0x37f0）取值（在 rdata，
   本回合未解码——重写时按同样方法提取）。

## 9. 复刻策略

完整复刻：DriverEntry 链（版本/SafeBoot 门、动态解析、设备+SDDL+符号链接 SD 同步、
监控启动、WFP 注册、阶段字节）、三个 IOCTL 可见分支（0x8000A004/8 开关、0x8000A000/
0x8000A00C/0x8000A010 入参校验后以 GAP 桩处理）、MJ_CREATE/CLOSE 可见行为、 rundown 保护。
classify/notify/flowDelete、配置协议、工作线程与类键处理为桩 + GAP 注释。

## WFP 重定向与表操作地址（PDB 实证，第 36 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| WFP redirect/callout | AipPortRedirectClassifyConnect | 00000001`40001910 |
| WFP redirect/callout | AipPortRedirectNotify | 00000001`400020c0 |
| WFP redirect/callout | _imp_FwpsReleaseClassifyHandle0 | 00000001`40003048 |
| WFP redirect/callout | _imp_FwpsApplyModifiedLayerData0 | 00000001`40003050 |
| WFP redirect/callout | _imp_FwpsAcquireWritableLayerDataPointer0 | 00000001`40003058 |
| WFP redirect/callout | _imp_FwpsAcquireClassifyHandle0 | 00000001`40003060 |
| WFP redirect/callout | _imp_FwpsQueryConnectionRedirectState0 | 00000001`40003068 |
| WFP redirect/callout | _imp_FwpsRedirectHandleDestroy0 | 00000001`40003070 |
| WFP redirect/callout | _imp_FwpsCalloutUnregisterByKey0 | 00000001`40003078 |
| WFP redirect/callout | _imp_FwpsCalloutRegister3 | 00000001`40003080 |
| 引擎/子层 | WppClassicProviderCallback | 00000001`40002750 |
| 引擎/子层 | WDAINISDRV_PROVIDER_GUID | 00000001`400037f0 |
| 引擎/子层 | pfnEtwRegisterClassicProvider | 00000001`40005370 |
| AVL/表 | AipIpTableAvlCleanup | 00000001`400011f8 |
| AVL/表 | AipTableAvlAllocateRoutine | 00000001`40001780 |
| AVL/表 | AipTableAvlCompareRoutine | 00000001`400017a0 |
| AVL/表 | AipTableAvlFreeRoutine | 00000001`40001810 |
| AVL/表 | _imp_GetUnicastIpAddressTable | 00000001`40003028 |
| AVL/表 | _imp_FreeMibTable | 00000001`40003030 |
| AVL/表 | _imp_FwpsAcquireWritableLayerDataPointer0 | 00000001`40003058 |
| AVL/表 | _imp_RtlLookupElementGenericTableAvl | 00000001`40003168 |
| AVL/表 | _imp_RtlInsertElementGenericTableAvl | 00000001`400031a0 |
| AVL/表 | _imp_RtlDeleteElementGenericTableAvl | 00000001`400031c8 |
| 线程/通知 | AipPortRedirectNotify | 00000001`400020c0 |
| 线程/通知 | _imp_NotifyUnicastIpAddressChange | 00000001`40003018 |
| 线程/通知 | _imp_CancelMibChangeNotify2 | 00000001`40003020 |
| 线程/通知 | _imp_PsTerminateSystemThread | 00000001`400031a8 |
| 线程/通知 | _imp_PsCreateSystemThread | 00000001`40003210 |
| 线程/通知 | AipIpAddressUpdateWorkerEvent | 00000001`400052c0 |
| 线程/通知 | AipIpAddressUpdateWorkerHandle | 00000001`400052d8 |
| 线程/通知 | AipUpdateIPAddressListWorkerRoutine | 00000001`40008f30 |
| 设备/IOCTL | _imp_FwpsRedirectHandleCreate0 | 00000001`40003088 |
| 设备/IOCTL | _imp_IoCreateSymbolicLink | 00000001`40003100 |
| 设备/IOCTL | _imp_IoDeleteDevice | 00000001`40003110 |
| 设备/IOCTL | _imp_RtlCreateSecurityDescriptor | 00000001`40003190 |
| 设备/IOCTL | _imp_ZwClose | 00000001`400031e0 |
| 设备/IOCTL | _imp_PsCreateSystemThread | 00000001`40003210 |
| 设备/IOCTL | IoDeviceObjectType | 00000001`40003238 |
| 设备/IOCTL | _imp_IoDeviceObjectType | 00000001`40003238 |
| 设备/IOCTL | _imp_IoCreateDevice | 00000001`40003240 |
| 设备/IOCTL | _imp_ZwCreateKey | 00000001`400032c8 |
