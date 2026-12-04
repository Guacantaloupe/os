# MsSecWfp.sys 黑盒契约分析

Microsoft Security WFP Callout Driver，10.0.26100+，49.5 KB，纯 WDM + WFP（fwpkclnt）。
非 minifilter：FLTMGR 只借用 4 个 push lock API。另从 NETIO.SYS 动态解析
`KfdRegisterLayerEventNotifyEx` / `KfdDeregisterLayerEventNotify`（内核层事件通知，非 IAT）。

## 1. 导入面

- ntoskrnl：设备栈（IoCreateDevice/IoCreateSymbolicLink/IoDelete*/ZwClose/ObOpenObjectByPointer/
  ZwSetSecurityObject/IofCompleteRequest）、安全（Rtl*Sid/Acl/Sd、SeAccessCheck、SeCaptureSubjectContext、
  PsImpersonateClient/PsRevertToSelf/PsReferencePrimaryToken/PsDereferencePrimaryToken）、
  ETW（EtwRegister/Unregister/EventEnabled/Write）、lookaside（ExInitializeNPagedLookasideList/ExDelete*/
  Ex*SList）、WMI 块（IoWMIOpenBlock）、版本门（RtlGetVersion/VerSetConditionMask/RtlVerifyVersionInfo，
  RtlVerifyVersionInfo 经 MmGetSystemRoutineAddress 动态探测）、ZwQuerySystemInformation、
  PsGetProcessCreateTimeQuadPart/PsGetProcessId/IoGetCurrentProcess/PsInitialSystemProcess、
  SeExports、RtlImageDirectoryEntryToData（manifest 定位）、KeBugCheckEx。
- NDIS.SYS：仅 `NdisGetDataBuffer`（在 classify 中取网络数据）。
- fwpkclnt：FwpmEngineOpen0/Close0、FwpmCalloutAdd0/DeleteByKey0、FwpsCalloutRegister0/
  UnregisterByKey0、FwpsNetBufferListAssociateContext0/RetrieveContext0/GetTagForContext0、
  FwpmBfeStateGet0/SubscribeChanges0/UnsubscribeChanges0。
- FLTMGR.SYS：FltInitializePushLock/FltDeletePushLock/FltAcquirePushLockExclusiveEx/SharedEx/
  FltReleasePushLockEx。
- 动态解析（RtlInitUnicodeString + MmGetSystemRoutineAddress，名字串在 .rdata 0x3c30/0x3c60/0x3c90）：
  `PsGetProcessStartKey`、`EtwGetProcessStartKey`、`SeConvertSecurityDescriptorToStringSecurityDescriptor`。
  结果存全局函数指针，调用前判空（缺失返回 STATUS_NOT_SUPPORTED 0xC0000225）。

## 2. 初始化序列（DriverEntry 0xa250 → RealInit 0xa108）

1. `InitSafeBootMode > 0` → 直接返回 STATUS_FAILED_DRIVER_ENTRY(0xC000035F)。
2. RtlGetVersion + MmGetSystemRoutineAddress("RtlVerifyVersionInfo")；存在则版本门（VerSetConditionMask+
   RtlVerifyVersionInfo），通过置全局字节 0x52c0。探测失败不清除（按现状复刻）。
3. 0x796c 初始化：清零 0x5308 起 0xf8 字节状态区；三个 CPU/平台特性探测置字节 0x5324/0x5325/0x5326；
   动态解析三个可选函数指针存 0x53d0/0x53d8/0x53e0；
   ExInitializeNPagedLookasideList（List@0x5340，Tag='SwSs'=0x73537753，Node 参数按观测）；
   0x7c7c：FwpmBfeStateSubscribeChanges0(回调=0x74d0, 上下文@0x5410) → 句柄存 0x5318。
4. 0xa0a8 → 0x74ec 前置 + FwpmBfeStateGet0() 存 0x5320；==3(RUNNING) 时调 0x732c 启动 WFP，置 0x5330=1。
5. 0x7654 设备与分发（见 §3）。
6. 失败路径：ObOpenObjectByPointer 打开的句柄 ZwClose（0x77f4 关闭 0x53c8 句柄）。

## 3. 控制设备与分发（0x7654）

- IoCreateDevice：名 `\Device\MsSecWfp`（0x3b20，UNICODE_STRING len 0x22），DeviceType=0x22
  (FILE_DEVICE_UNKNOWN)，DeviceCharacteristics=0x100 (FILE_DEVICE_SECURE_OPEN)，Exclusive=0，
  DeviceObject 存 0x5308，DriverObject 存 0x5300。
- ObOpenObjectByPointer(DeviceObject, HandleAttributes=0x200(OBJ_KERNEL_HANDLE), DesiredAccess=0x40000(WRITE_DAC),
  KernelMode, &Handle) → ZwSetSecurityObject(Handle, 0x84, SD@0x3b90) → ZwClose。
  SD@0x3b90 为自相对二进制 SD（rev 1, control 0x9014）：
  Owner=S-1-5-18 (SYSTEM)，Group=S-1-5-18，
  DACL = 1 ACE：ACCESS_ALLOWED SYSTEM 0x1FFF（FA），
  SACL = 1 ACE（标签类型 0x14，mask 0x200，SID S-1-16-8192 = 中完整性）。
  等价 SDDL：`O:SYG:SYD:(A;;FA;;;SY)` + Medium 强制完整性 SACL。
- IoCreateSymbolicLink(\??\MsSecWfp → \Device\MsSecWfp)；随后 0x91a8 辅助（设置 DO_* 标志/清 DO_EXCLUSIVE，
  细节 GAP）。
- DriverObject 分发表：
  - +0x68 DriverUnload = 0x7630
  - +0x70 MJ_CREATE = 0x78e0
  - +0x80 MJ_CLOSE = 0x7830（清零 0x53c0/0x53c8 类客户状态后 IofCompleteRequest）
  - +0xE0 MJ_DEVICE_CONTROL = 0x7860
  - 其余 MajorFunction 默认（IopInvalidDeviceRequest）。

### MJ_CREATE（0x78e0）——单客户端门禁
两个环境谓词（0x9494、0x96c8，疑似 HVCI/调试检查）任一失败 → STATUS_ACCESS_DENIED。
然后 IoGetCurrentProcess → 0x7a9c（PsGetProcessStartKey 比较，0x7a9c 内含
PsInitialSystemProcess/PsReferencePrimaryToken/PsImpersonateClient/PsRevertToSelf/ZwQueryInformationProcess
调用块，疑似"以系统进程上下文查询/放行 start key"，细节 GAP）。
通过则当前进程指针存 0x53c0，返回 STATUS_SUCCESS；否则 STATUS_ACCESS_DENIED (0xC0000022)。
即：同时只允许一个持有者进程打开设备。

### MJ_DEVICE_CONTROL（0x7860）
取 IrpSp->Parameters.DeviceIoControl.IoControlCode：
- 0x222004：DriverObject->DriverUnload = 0x7630（重新允许卸载），STATUS_SUCCESS。
- 0x222008：调用 0x7dd8(DeviceObject, IrpSp->Parameters.DeviceIoControl.Type3InputBuffer(+0x18),
  InputBufferLength(+0x10))——下发过滤规则/配置的入口（内部含 ETW Event_WfpFilterCondition 等写入，
  字段语义 GAP）。
- 其他：STATUS_INVALID_PARAMETER (0xC000000D)。
统一 IofCompleteRequest(Irp, IO_NO_INCREMENT)，Irp->IoStatus.Information=0。

## 4. WFP 会话（0x732c 启动 / 0x7584 停止 / 0x74d0 BFE 回调）

### BFE 状态回调 0x74d0
保存新状态到 0x5320；若 == 3 (FWPM_SERVICE_RUNNING) 调 0x732c 启动。

### 启动 0x732c
1. 开头存在一段以 PsInitialSystemProcess 为起点、经 PsReferencePrimaryToken/PsImpersonateClient/
   ZwQueryInformationProcess 的系统进程上下文块（含 0x5326 字节判断），疑似特权提升/审计辅助，
   失败仅跳过该块（细节 GAP）。
2. FwpmEngineOpen0：观测参数 rcx=0, edx=0xa, r8=0, r9=0, 出参=0x5310；前置 0x58 字节会话结构清零。
   （0x2121 为 IAT thunk 包装，edx=0xa 的精确语义 GAP，按观测常量复刻。）
3. 循环 12 次（结构表 0x5000 起，每项 0x30 字节）调 FwpmCalloutAdd0(engine, &fwpmCallout, NULL, &id)：
   本地 0x60 字节结构：+0x00 calloutKey(16B 拷贝)，+0x28 displayData.name = PCWSTR 名，
   +0x30 0（displayData.description），+0x40 layerKey 指针，+0x48 flags 位(0x10000 常量)，+0x50 0x10000。
   返回值 0xC0220009 (FWP_E_ALREADY_EXISTS) 视为成功。
4. 循环 12 次调 FwpsCalloutRegister0(DeviceObject, &fwpsCallout, &calloutId)：
   0x58 字节结构清零后：+0x20/+0x28 calloutKey GUID，+0x30 classifyFn，+0x38 notifyFn(0x1610)，
   +0x40 flowDeleteFn=0，+0x48 flags=0。
5. 任意失败即返回错误码（ZwClose 由调用方统一处理）。

### 停止 0x7584
1. 0x5318 非 0 → FwpmBfeStateUnsubscribeChanges0，清零。
2. 引擎句柄 0x5310 非 0 → 12 次 FwpmCalloutDeleteByKey0(engine, calloutKey) → FwpmEngineClose0 → 清零。
3. 无条件 12 次 FwpsCalloutUnregisterByKey0(DeviceObject, calloutKey)。

## 5. Callout 表（.data 0x5000，12 项 × 0x30 字节）

每项：{calloutKey*, layerKey*, PCWSTR name, classifyFn, notifyFn(恒 0x1610), flags}。

| # | name (rdata) | classify | flags |
|---|---|---|---|
| 0 | outbound ALE IPv4 | 0x1410 | 0 |
| 1 | outbound ALE IPv6 | 0x1410 | 0 |
| 2 | inbound ALE IPv4 | 0x1410 | 0 |
| 3 | inbound ALE IPv6 | 0x1410 | 0 |
| 4 | outbound ALE IPv4 for isolation | 0x15d0 | 0 |
| 5 | outbound ALE IPv6 for isolation | 0x15d0 | 0 |
| 6 | inbound ALE IPv4 for isolation | 0x15d0 | 0 |
| 7 | inbound ALE IPv6 for isolation | 0x15d0 | 0 |
| 8 | outbound IPv4 | 0x1620 | 0 |
| 9 | outbound IPv6 | 0x1620 | 0 |
| 10 | outbound MAC frame ethernet | 0x1620 | 0 |
| 11 | outbound MAC native ethernet | 0x1690 | 4 |

Layer keys（rdata 0x3480–0x34f0，8 个，自定义/非公开 GUID）：
1e5c9fae-8a84-4135-a331-950b54229ecd / a3b3ab6b-3564-488c-9117-f34e82142763 /
e1cd9fe7-f4b5-4273-96c0-592e487b8650 / a3b42c97-9f04-4672-b87e-cee9c483257f /
c38d57d1-05a7-4c33-904f-7fbceee60e82 / 4a72393b-319f-44bc-84c3-ba54dcb3b6b4 /
694673bc-d6db-4870-adee-0acdbdb7f4b2 / 94c44912-9d6f-4ebf-b995-05ab8a088d1b

Callout keys（rdata 0x3500–0x35d0，12 个）：
e6dfd3e7-6d1c-4247-a8fd-93e1c03e8299 / f15831f1-11df-4104-ac45-c1a0ff6c5c03 /
700c4d9f-4c85-49b7-a60b-b855d495737c / 0b49f425-66b8-49a1-aeee-708c98e8156f /
a3f1d2e4-5b6c-7d8e-9f0a-1b2c3d4e5f6a / b4e2f3d5-6c7d-8e9f-0a1b-2c3d4e5f6a7b /
c5f3e4d6-7d8e-9f0a-1b2c-3d4e5f6a7b8c / d6e4f5d7-8e9f-0a1b-2c3d-4e5f6a7b8c9d /
26c6548f-171e-438e-ab5e-3a0ab354bad3 / 5a16104d-6f22-4e6e-8008-79cd6416a2cc /
df9a9ba5-a0c7-4ec7-b21a-dd95337eb699 / b105f330-944b-4775-b4bc-1577464f125e
未直接引用：a635f93e-56a9-469d-8b4c-9f922b254efd / 62834e12-795f-5ab2-b404-8d6d870dbbeb
（疑为 sublayer/额外 callout key，由代码 lea 引用，GAPPED 常量）。

## 6. ETW

- Provider：Microsoft-Windows-SEC-WFP，GUID {b4505097-b557-1c53-888d-534b75b375c1}（rdata 0x4158）。
- 事件（manifest 内）：Event_WfpCallout、Event_WfpCalloutExclusion、Event_WfpCalloutAudit、
  Event_WfpWfpGuardBlock、Event_WfpFilterCondition。
- 事件字段（observed）：ModuleTag, ProcessId, ProcessStartKey, ProcessCreationTime, IsBlocked,
  Direction, IsExistingConnection, FilterId, LayerId, InterfaceIndex, Protocol, LocalAddressLength,
  LocalAddress, RemoteAddressLength, RemoteAddress, RuleId, Action, FieldId, MatchType, DataType,
  ComparisonType, Weight, SubLayerWeight, FilterValueLength, FilterValue, ConditionIndex, ConditionCount,
  ConditionValueLength, ConditionValue。级别 win:Info/Informational。
- EtwRegister 句柄存 0x5328；卸载时 EtwUnregister（0x72dc 段）。
- 特性字节 0x5324/0x5325/0x5326（0x9348/0x93f0/0x9494 探测结果，疑似 HVCI/VBS/调试器存在性）。

## 7. Unload（0x7630）

依次：0x8060（KfdDeregisterLayerEventNotify 卸载 NETIO 层通知 + WPP 清理 + 锁释放，内部经
0x2b8 辅助（WPP 相关，GAP））→ 0x7584（停止 WFP）→ 0x72dc（EtwUnregister + ExDeleteNPagedLookasideList
若 0x5330）→ 0x77ac（IoDeleteSymbolicLink + IoDeleteDevice）→ 0x77f4（ZwClose 0x53c8）。

## 8. 关键全局（.data/.bss）

0x5300 DriverObject / 0x5308 DeviceObject / 0x5310 WFP engine handle / 0x5318 BFE subscription /
0x5320 BFE state / 0x5324-26 特性字节 / 0x5328 ETW reg / 0x5330 "callouts registered" bool /
0x5340 lookaside / 0x53c0 client EPROCESS / 0x53c8 handle / 0x53d0-53e0 动态函数指针 /
0x5400 WPP/NETIO notify bool / 0x5410 BFE 回调上下文。

## 9. GAP（明确未逆清，不做臆测）

1. classifyFn 0x1410/0x15d0/0x1620/0x1690 内部规则匹配逻辑（~4K 行，含 lookaside 消息信封、
   FwpsNetBufferList*Context 关联、NdisGetDataBuffer 取包、ETW 写入）。
2. 0x222008 配置下发的完整协议（0x7dd8 调用树）。
3. 0x732c 开头的 PsInitialSystemProcess/impersonation 块的精确语义。
4. FwpmEngineOpen0 edx=0xa 参数语义、FwpmCalloutAdd0 本地结构 +0x40 起的字段精确布局。
5. MJ_CREATE 0x7a9c start-key 比较算法（涉及 ZwQueryInformationProcess 0x5e 类信息）。
6. 0x91a8、0x8060 内部 WPP/锁辅助；0x9348/0x93f0/0x9494 探测的具体 CPU/HVCI 特性。
7. KfdRegisterLayerEventNotifyEx 的参数块（0x3d00/0x3d28 名字 + 0x8d80 回调表）。

## 10. 复刻策略

完整复刻：初始化序列、安全描述符、单客户端 MJ_CREATE 门禁（start-key 比较以
PsGetProcessId+ProcessCreateTimeQuadPart 近似并标注 GAP）、三个 IOCTL 分支的可见行为、
12 callout 注册/注销循环、BFE 订阅/状态机、ETW provider 骨架（事件写入仅在 classify 桩中
保留字段注释）。classify 体与配置协议为桩 + GAP 注释。

## WFP 回调与引擎接口地址（PDB 实证，第 34 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| callout 注册 | SecAuditWfpCallout | 00000001`4000105c |
| callout 注册 | SecEtwWriteWfpCallout | 00000001`400012a4 |
| callout 注册 | SecGetAddressFamilyFromCallout | 00000001`40001c2c |
| callout 注册 | SecGetDirectionFromCallout | 00000001`40001c5c |
| callout 注册 | SecGetFlagsFromCallout | 00000001`40001cbc |
| callout 注册 | SecGetInterfaceIndexFromCallout | 00000001`40001cf4 |
| callout 注册 | SecGetIpV4LocalAddressFromCallout | 00000001`40001d2c |
| callout 注册 | SecGetIpV4RemoteAddressFromCallout | 00000001`40001d48 |
| callout 注册 | SecGetIpV6LocalAddressFromCallout | 00000001`40001d64 |
| callout 注册 | SecGetIpV6RemoteAddressFromCallout | 00000001`40001d84 |
| callout 注册 | SecGetLocalPortFromCallout | 00000001`40001da4 |
| callout 注册 | SecGetProtocolFromCallout | 00000001`40001dc4 |
| 引擎/过滤 | FwpmEngineOpen0 | 00000001`40002121 |
| 引擎/过滤 | FwpmEngineClose0 | 00000001`4000212d |
| 引擎/过滤 | _imp_FwpmEngineOpen0 | 00000001`40003068 |
| 引擎/过滤 | _imp_FwpmEngineClose0 | 00000001`40003090 |
| 引擎/过滤 | Event_WfpFilterCondition | 00000001`40003620 |
| 引擎/过滤 | SecAuditWfpFilterCondition | 00000001`40007000 |
| 引擎/过滤 | SecWfpAuditFilterConditions | 00000001`40008470 |
| 引擎/过滤 | SecWfpShouldEnforcePolicyOnFilterCondition | 00000001`40008bc0 |
| 引擎/过滤 | SecWfpShouldForbidFilterAssignment | 00000001`40008d28 |
| 引擎/过滤 | SecWfpShouldForbidFiltersAssignment | 00000001`40008d80 |
| 设备/IOCTL | _imp_IoCreateDevice | 00000001`400030b0 |
| 设备/IOCTL | _imp_IoDeleteDevice | 00000001`400030c0 |
| 设备/IOCTL | SecCreateDevice | 00000001`40007654 |
| 设备/IOCTL | SecDeleteDevice | 00000001`400077ac |
| 设备/IOCTL | SecDeviceClose | 00000001`40007830 |
| 设备/IOCTL | SecDeviceIoControl | 00000001`40007860 |
| 设备/IOCTL | SecDeviceOpen | 00000001`400078e0 |
| 设备/IOCTL | DriverEntry | 00000001`4000a108 |
| 设备/IOCTL | GsDriverEntry | 00000001`4000a250 |
| 安全/版本 | SecAllocateEtwDescriptors | 00000001`40001000 |
| 安全/版本 | SecAuditWfpCallout | 00000001`4000105c |
| 安全/版本 | SecEtwWriteWfpCallout | 00000001`400012a4 |
| 安全/版本 | SecFreeEtwDescriptors | 00000001`40001444 |
| 安全/版本 | SecALEClassifyRoutine | 00000001`400014b0 |
| 安全/版本 | SecIsolationALEClassifyRoutine | 00000001`400015d0 |
| 安全/版本 | SecCommonNotifyRoutine | 00000001`40001610 |
| 安全/版本 | SecTaggingOutboundClassifyRoutine | 00000001`40001620 |
| 安全/版本 | SecEthernetNativeOutboundClassifyRoutine | 00000001`40001690 |
| 安全/版本 | SecNetBufferListNotify | 00000001`40001730 |
| 安全/版本 | SecGetProcessStartKey | 00000001`40001788 |
| 安全/版本 | SecWfpIsValueGreater | 00000001`400017ac |
