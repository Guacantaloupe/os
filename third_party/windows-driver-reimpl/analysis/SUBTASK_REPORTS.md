# 子代理取证报告存档（第 103 轮，尚未实现的驱动）

## usbehci.sys —— "EHCI eUSB Miniport Driver"，.text 73015，142688 字节
- 导入 DLL 仅 3 个：`ntoskrnl.exe`、`HAL.dll`、`USBPORT.SYS`（与 usbohci 同构：USBPORT 类迷你端口）
- 节区含 `fothk`（forwarder hook）、INIT、PAGE —— 典型的 WI-hooked inbox 驱动
- 注册表参数名（全部 UTF-16）：EnHcAsyncIdle、MissedMicroframePerSecRetryCount、HcSoftPerSecRetryCount、NoInterlockedOpOnCommonBuffers、NakReloadCount、EnHcSoftRetry、IntegratedTTType、DisableAMDAsyncQhCache、SlotsPerEndpoint、EnHcPeriodicIdle、En64BitAddressing、ResetRecoveryEnable
- 待补：per-DLL 函数名列表（报告里未取到）

## dmvsc.sys —— "Dynamic Memory" 10.0.26100.5074，.text 9527
- 导入：ntoskrnl(48) + **vmbkmcl.sys(11)** + WDFLDR(5)
- vmbkmcl 是 **VMBus KMCL 通道库**：`VmbChannelAllocate/Enable/GetRingBuffer/GetPointer/SetPointer/SendInterrupt/InitSetRingBufferPageCount/InitSetStateChangeCallbacks/InitSuppressQueueManagement/Disable/Cleanup`
- 关键 ntoskrnl 导入：**`PcwRegister`/`PcwCreateInstance`/`PcwCloseInstance`/`PcwUnregister`**（性能计数器）、**`MmAddPhysicalMemory`**（热添加物理内存！）、`MmAllocateNodePagesForMdlEx`/`MmFreePagesFromMdl`、**`ZwManagePartition`**（内存分区）、`ZwQueryLicenseValue`、`ZwPowerInformation`、`MmProbeAndLockPages`/`MmMapLockedPagesSpecifyCache`
- 串表：`\KernelObjects\LowMemoryCondition`、`Kernel-MaxPhysicalPage`、`Kernel-WindowsMaxMemAllowedx64`、ETW 提供方 `Microsoft-Windows-Hyper-V-Guest-Drivers-Dynamic-Memory`、任务名 "Hot add memory range"/"Unballoon memory"/"Remove memory"/"Protocol negotiation"/"Query NUMA node count"/"Query license limit"
- 注册表值：PageCount、MinPageCount、MajorVersion、MinorVersion、HighestHotAddPage、IsHighestPageDetermined、SupportsHotAdd、SupportsHotRemove、SupportsContiguousAllocations、SupportsFastContiguousAllocations、SupportsHugePageAllocations

## hidusb.sys —— 已实现（第 88 行）

## mountmgr.sys —— "Mount Point Manager"，.text 13943，**149 个 ntoskrnl 导入**（无 INF）
- 串表：`\Registry\Machine\System\MountedDevices`(+`\Offline`)、`\Device\MountPointManager`、`\DosDevices\MountPointManager`、`\GLOBAL??\`、`\??\Volume`、`\Device\VolumesSafeForWriteAccess`、`\Device\CdRom`、`\Device\Floppy`、`\System Volume Information\MountPointManagerRemoteDatabase`、`NoAutoMount`、ETW 提供方 `Microsoft-Windows-MountMgr`
- 关键导入族：挂载点/盘符持久化（`ZwWriteFile`/`ZwReadFile` 直接读写 MountedDevices）、GUID（`RtlStringFromGUID`、`ExUuidCreate`）、安全描述符手工构造（`RtlCreateAcl`/`RtlAddAccessAllowedAce`/`RtlSetDaclSecurityDescriptor`/`RtlLengthSid`/`RtlSetOwnerSecurityDescriptor`/`RtlSetGroupSecurityDescriptor`/`ObSetSecurityObjectByPointer`、`SeExports`）、**Silo/容器**（`PsGetJobSilo`/`PsIsHostSilo`/`PsAttachSiloToCurrentThread`/`PsCreateSiloContext`/`PsInsertPermanentSiloContext`/`PsAllocSiloContextSlot`）、PnP 通知（`IoRegisterPlugPlayNotification`/`IoReportTargetDeviceChangeAsynchronous`）、`FsRtlGetVirtualDiskNestingLevel`、`RtlCreateSystemVolumeInformationFolder`、Wil 七件套
## 第 104 轮新增取证（尚未实现）

### storvsc.sys —— "Storage VSC Driver"，.text 25463
导入 3 个 DLL：ntoskrnl(45) + **vmbkmcl(30)** + **storport(6)**：
`StorPortInitialize`/`StorPortNotification`/`StorPortLogError`/`StorPortStallExecution`/`StorPortGetPhysicalAddress`/`StorPortExtendedFunction`
+ `VmbChannelAllocateForStorage`、`VmbPacketSendWithExternalMdl`、`VmbChannelCreateGpadl`（存储专用）、`VmbChannelSendSynchronousRequest`、`VmbPacketSetCompletionRoutine`、`VmbChannelInitSetBounceBufferSizes`
+ `KeWaitForMultipleObjects`、`PsCreateSystemThread`、`qsort`、`KeBugCheckEx`、Wil 七件套
串表：`...\Services\storvsc\Parameters\Device`、`MultiPhaseResumeEnabled`、`MaximumTransferSize`、`StorChannel`、`ChannelCount`、`ChannelMask`
→ **StorPort 迷你端口**，但传输层是 VMBus（第 9 个存储迷你端口，也是唯一走 vmbkmcl 的）

### usbccgp.sys —— "USB Common Class Generic Parent Driver"，.text 84151
ntoskrnl(110) + WMILIB(2) + USBD(2：`USBD_ParseConfigurationDescriptorEx`/`USBD_ParseDescriptors`) + WppRecorder(8)
关键族：**I/O 取消安全队列**（`IoCsqInitialize`/`IoCsqInsertIrp`/`IoCsqRemoveNextIrp`/`IoAcquireCancelSpinLock`）、
移除锁、`IoInvalidateDeviceRelations`（复合设备子 PDO 关系）、WMI（`WmiSystemControl`/`WmiCompleteRequest`）、
`PoFxNotifySurprisePowerOn`/`PoDirectedDripsSetDeviceFlags`（现代电源）、`IoBuildSynchronousFsdRequest`、
Wil 七件套、`RtlRunOnceExecuteOnce`、`MmIsDriverVerifying`
串表：`USB:USB\VID_%04X&PID_%04X`、`UsbVerifier*` 族、`IdleTimeoutPeriodInMilliSec`、`AllowIdleIrpInD3`、接口 GUID `{6AA3BDAC-3C99-4BA3-B2CA-A751DB8B808D}`、`WinUsbMon\OptInModels`

### netvsc.sys —— "Virtual NDIS Miniport"，.text **245815**（本项目最大）
6 个 DLL：ntoskrnl(80) + **NDIS(67)** + WppRecorder(7) + **vmbkmcl(32)** + WDFLDR(5) + **NETIO(4：Nmr*）**
关键：`ExAllocateCacheAwareRundownProtection` 族（缓存感知运行保护）、`NdisMRegisterMiniportDriver`、NDK（`NdisOpenNDKAdapter`）、
`NdisGetRssProcessorInformation`/`NdisGroupMaxProcessorCount`（RSS）、`VmbChannelCreateGpadl`/`GetSystemAddressForGpadl`（共享环）、
`MmMapIoSpaceEx`、`ExAllocatePool3`
串表：`D:P(A;;GA;;;SY)(A;;GA;;;BA)`、`\Device\VPCIVSC`、`\DosDevices\NetVsc`、`RndisMsgTimeoutMS`、`HyperVNetworkAdapterName`、
`ForwardingOptimization`、RSS/jumbo/VLAN/RSC/NetworkDirect 一族参数
INF：`wnetvsc.inf` → **Class=Net**；`wnetvsc_vfpp.inf` → Class=NetTrans

### vmbus.sys —— "Microsoft Hyper-V Virtual Machine Bus Child Driver"，.text 98039
导入 7 个 DLL：ntoskrnl(145) + HAL(1) + **vmbkmcl(78)** + **winhv.sys(12)** + **ext-ms-win-vmbus-hvsocket-l1-1-0.dll(3)** + WDFLDR(5)
关键：**`HvlRegisterInterruptCallback`/`HvlInvokeHypercall`/`HvlSchedulerAssist*`**（hypervisor 层）、
`WinHvSetSintMessage2`/`WinHvSignalEvent`/`WinHvModifySparseGpaPageHostVisibility`（SynIC/SINT）、
`HvSocketProviderStart`/`FillInterface`/`Stop`（hvsocket 提供方）、`KeQueryNodeActiveAffinity`（NUMA）、
`MmAllocatePagesForMdlEx`、`MmMapMemoryDumpMdlEx`、`PoSetHiberRange`、`DbgkWerCaptureLiveKernelDump`、
AVL 通用表（`RtlInitializeGenericTableAvl` 族）、`KeInitializeQueue`/`KeInsertQueue`
串表：`VMBUS\PowerDevice`、`VMBUS\SUBCHANNEL`、`VMBUS\{%08lx-...}`、`VMBUS(%wZ#%wZ)`、`\Device\VMBus`、`\Device\VMBus\%wZ`、`\Callback\SoftRestart`、`vmbusr`
## 第 105 轮新增取证

### hypervideo.sys —— "Microsoft VMBus Video Device Miniport Driver"，**INF Class = Display**，.text 7274
ntoskrnl(44) + HAL(1)。**无 VMBus 通道导入**，而是走 **DXGKrnl 的 IOCTL**：
`\Device\DxgKrnl`、`\Registry\...\Services\DXGKrnl`、`IoGetDeviceObjectPointer` + `IoBuildDeviceIoControlRequest` + `IoAllocateIrp`/`IoReuseIrp`
另有 rundown 保护、fast mutex、工作项、MDL、`RtlGetProductInfo`、**`ZwLoadDriver`/`ZwUnloadDriver`**（自己要装/卸别的驱动）
串表即配置面：`MonitorCount`、`Video\Virtualization`、`HorizontalSizeInCm`/`VerticalSizeInCm`、`InternalDisplay`、
`VirtualModeSupport`、`HorizontalResolution`/`VerticalResolution`/`Auxiliary`、`MaskWidth`、`HyperVNonStandardVideoResolution`

### vmbusr.sys —— "Microsoft Hyper-V Virtual Machine Bus Root Driver"，**INF Class = SYSTEM**，.text 133175
ntoskrnl(170) + **hvsocket(3)** + **vmbkmclr(108)** + **winhvr(22)** + WDFLDR(5)
- `vmbkmclr.sys` 是**服务端**版 KMCL（`VmbServerChannelInit*`、`VmbChannelSaveBegin/SaveContinue/SaveEnd` 保存恢复、
  `VmbChannelMapChildMmioSpace`/`LockChildPages`（子分区内存）、`VmbChannelMapGpadl`）
- `winhvr.sys` 提供 hypervisor 端口原语（`WinHvCreatePort`/`ConnectPort`/`LookupPortId`/`SetPortProperty`/SINT）
- ntoskrnl 侧有 SECURITY 全套（`SeAccessCheck`/`SeAssignSecurity`/`SeCaptureSubjectContext`/`SeReleaseSubjectContext`）、
  **bugcheck 回调**（`KeRegisterBugCheckReasonCallback` + `KeAddTriageDumpDataBlock`）、AVL 通用表、PCW 计数器
- 串表：`\Device\RootVMBus`、`\Device\VMBus\%wZ`、`\DosDevices\VMBus`、SDDL `D:P(A;;GA;;;SY)(A;;GA;;;BA)`、
  计数器 `VmBus Stats`/`VmBus Internal Stats`/`incoming_size`/`outgoing_size`

### hvsocket.sys —— "Microsoft Hyper-V Socket Provider" 10.0.26100.9974，.text 49591
导入仅 3 个 DLL：ntoskrnl / **NETIO.SYS** / **NDIS.SYS**（函数名未取到，代理如实报告失败）
串表：`...\Virtualization\HvSocket\Addresses`、`GuestHostProvider`/`GuestHostClient`、`AzureFeatureSet`、`LocalAddress`/`ParentAddress`

### ⚠ 工作单异常：`vmbuspiper` 不是内核驱动
`vmbuspiper.sys` 在本机**不存在**（drivers 与 DriverStore 递归均无）。同名的只有
`C:\Windows\system32\vmbuspiper.dll`（**用户态 DLL**，"VmBus User Mode Pipe DLL"），
导出 `VmbusPipeClientOpenChannel`/`VmbusPipeServerOfferChannel` 等，走 `\??\VMBus\pipe\` + DEVOBJ 枚举。
→ **该项应从驱动清单中剔除或改为"用户态组件，不在本目标范围"**，不能当驱动做。
## 第 106 轮新增取证

### usbd.sys —— "Universal Serial Bus Driver" 10.0.26100.9818，**INF Class=USB**，.text 13815，**22 个导出**
- **它是导出库（DLL 形态的内核模块）**，不是设备驱动：导出 `USBD_ParseConfigurationDescriptor(Ex/Ex2)`、
  `USBD_ParseDescriptors(2)`、`USBD_CreateConfigurationRequest(Ex)`、`USBD_ValidateConfigurationDescriptor`、
  `USBD_CalculateUsbBandwidth`、`USBD_QueryBusTime`、`USBD_RegisterHcFilter`、`USBD_AllocateHubNumber`、
  `USBD_AddDeviceToGlobalList`/`RemoveDeviceFromGlobalList`、`USBD_GetPdoRegistryParameter`、`DllInitialize`/`DllUnload`
- 导入仅 ntoskrnl 30 个：位图（`RtlInitializeBitMap`/`RtlSetBits`/`RtlClearBits`/**`RtlFindClearBitsAndSet`**）→ **hub 编号分配器**；
  锁、IRP 取消/下发、`IoGetLowerDeviceObject`、`RtlCompareMemory`
- 串表含 shim 名：`usbshim`、`KseRegisterShimEx`、`KseUnregisterShim`、**`FixNokiaUsbserFilterStop9F`**（具体兼容性 shim），
  且 Etw*/Wmi*/PsGetVersion 都**不在 IAT**，是经 `MmGetSystemRoutineAddress` 动态解析

### vmbushid.sys —— "Microsoft VMBus HID Miniport"，INF **Class=HIDClass**（`{745A17A0-74D3-11D0-B6FE-00A0C90F57DA}`），.text 11703
- 硬件 ID：`VMBUS\{CFA8B69E-5B4A-4cc0-B98B-8BA1A1F3F95A}`
- 只 2 个 DLL：ntoskrnl(33) + **HIDCLASS.SYS(1) = `HidRegisterMinidriver`** → **HID 迷你驱动**（与 hidusb 同形，但传输是 VMBus 而非 USB）
- 关键：**`IoCsq*` 取消安全队列**（`IoCsqInitialize`/`IoCsqInsertIrp`/`IoCsqRemoveNextIrp`）、移除锁、MDL 映射、电源 `PoSetPowerState`
- 整镜像只有 7 个可打印 UTF-16 串（全是版本资源）→ **配置不来自串**

### vmbusproxy.sys —— "Microsoft Hyper-V VMBus Proxy Driver" 10.0.26100.4066，.text 39735
- 导入仅 ntoskrnl 92 个，无 INF（Class 不可得）
- **安全：手工构 SD**（`RtlCreateSecurityDescriptor`/`RtlAddAccessAllowedAce`/`RtlLengthSid`/`RtlAbsoluteToSelfRelativeSD`/
  `RtlSetDaclSecurityDescriptor`/`SeCaptureSecurityDescriptor`/`ObOpenObjectByPointer`/**`ZwSetSecurityObject`**、`SeExports`）
  —— 与 mshwnclx 同型"先建对象后补 SD"；`IoCreateDeviceSecure`/`SeConvertStringSecurityDescriptorToSecurityDescriptor` 仅作字符串动态解析
- **DPC 事件**：`ExCreateDpcEvent`/`ExQueueDpcEventWait`/`ExCancelDpcEventWait`/`ExDeleteDpcEvent`（较少见）
- 串表：`\Device\vmbusproxy`、SDDL `D:P(A;;GA;;;SY)(A;;GA;;;BA)`、`\...\Control\Class`、`NoDisplayClass`/`NoUseClass`、
  `DeviceCharacteristics`、`Exclusive`、`offer`

### usbhub.sys —— "Default Hub Driver for USB" 10.0.26100.1，**INF Class=USB**，.text **392951**（本项目最大）
- 6 个 DLL：ntoskrnl、HAL、**WMILIB**、**ksecdd.sys**（内核安全！）、**USBD.SYS**、WppRecorder
- 逐函数导入名**未取到**（objdump 对 393 KB 的 .text 先输出 .pdata 洪水，代理如实报告失败）
- 串表（compat 数据库）：`\Registry\Machine\System\CurrentControlSet\Control\usbflags`、`usbflags`、
  `IgnoreHWSerNum%04x%04x`、`UxdGlobalDeleteOnDisconnect`、`ResetOnResume`、`DisableOnSoftRemove`、
  `RequestConfigDescOnReset`、`SkipBOSDescriptorQuery`、`MSOSDescriptorHang`、`MSFT100`
## 第 107–108 轮新增取证

### hidbth.sys —— "Bluetooth Miniport Driver for HID Devices"，INF **Class=HIDClass**，.text 52727
- 4 个 DLL：ntoskrnl(67) + **HIDCLASS(2：`HidRegisterMinidriver` + `HidNotifyPresence`)** + WppRecorder(4) + **ksecdd.sys(7：BCrypt 全套)**
- **`HidNotifyPresence`** 是"存在性通知"（HID 设备上线/下线），配合蓝牙链路
- **ksecdd 的 BCrypt**（`BCryptOpenAlgorithmProvider`/`CreateHash`/`HashData`/`FinishHash`/`GetProperty`/`DestroyHash`/`CloseAlgorithmProvider`）
  → **对 HID 报告做哈希**（蓝牙 HID 的完整性/配对校验）
- 串表：`BTHENUM`、`BTHENUM:`、`%04x%08x`（蓝牙地址 + 属性 ID 组合）、`\...\Services\HIDBTH\Parameters`、
  `BluetoothAddress`、`BthBrDevice`、`VirtuallyCabled`、`QosSetting`、`SSRSupportLevel`、
  `HostMaxLatency`/`HostMinTimeout`/`HostPageScanWindow`（**蓝牙 QoS/嗅探参数**）

### usbprint.sys —— "USB Printer driver"，INF **Class=USB**，.text 45056(raw)/42039(virt)
- 只有 2 个 DLL：ntoskrnl(66) + **USBD(2：`USBD_ParseConfigurationDescriptorEx`/`USBD_CreateConfigurationRequestEx`)**
- 关键导入：**`ZwUpdateWnfStateData`**（WNF 状态发布——打印机状态变化）、`ZwDeleteValueKey`/`ZwSetValueKey`/
  `IoSetDevicePropertyData`（属性持久化）、`IoRegisterDeviceInterface`/`IoSetDeviceInterfaceState`、
  `IoInvalidateDeviceRelations`、`PoRequestPowerIrp`、`RtlLogUnexpectedCodepath`、Wil 七件套
- **串表信息量很大**（罕见——多数驱动串很少）：`IRP_MN_QUERY_DEVICE_TEXT` 处理设备 ID、
  **1284 ID**（IEEE 1284 打印机标识，`ParPnpGetId`）、`MAX_ID_SIZE` 不变式校验、
  `\SystemRoot\System32\DafIppUsb.Dll`（IPP over USB 的用户态组件）、`USBPRINT_ResetWorkItem`、
  `Pending iocount`（引用计数）