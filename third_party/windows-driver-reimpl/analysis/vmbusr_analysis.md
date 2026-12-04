# vmbusr.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\vmbusr.sys`（323 KB，**"Microsoft Hyper-V Virtual Machine Bus Root Driver"** 10.0.26100.8524）
`.text` **133175 字节**（本项目第二大）。INF：`wvmbusr.inf` → **Class = SYSTEM**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Microsoft Hyper-V Virtual Machine Bus Root Driver"** |
| INF `Class` | **SYSTEM** |
| 导入 DLL | 5 个：ntoskrnl(**170**) + **hvsocket(3)** + **vmbkmclr(108)** + **winhvr(22)** + WDFLDR(5) |

## 2. 导入表 → 机制（五组）

**① VMBus 服务端（`vmbkmclr.sys` = KMCL 的 *Server/Root* 版本）**
`VmbChannelAllocate`、`VmbServerChannelInit*`（`SetOfferData`/`SetTargetInterfaceId`/`SetMmioMegabytes`/
`SetVmId`/`SetVmbusHandle`/`SetTargetVtl`/`SetFlags`/`SetMonitoredNotifications`/`InitSetSaveRestorePacketCallbacks`）、
**`VmbChannelSaveBegin`/`SaveContinue`/`SaveEnd`/`RestoreFromBuffer`**（**保存/恢复**）、
**`VmbChannelMapChildMmioSpace`/`UnmapChildMmioSpace`/`MapChildVaSpace`/`LockChildPages`/`UnlockChildPages`**（**子分区内存映射**）、
`VmbChannelMapGpadl`/`UnmapGpadl`、`VmbChannelCreateGpadlFromPfnList`/`FromMdl`。

**② hypervisor 端口原语（`winhvr.sys` 22 个）**
`WinHvCreatePort`/`ConnectPort`/`DeletePort`/`DisconnectPort`、`WinHvSetPortProperty`/`GetPortProperty`、
`WinHvAllocatePortId`/`FreePortId`/`LookupPortId`、**`WinHvAllocatePartitionSintIndex`/`FreePartitionSintIndex`**、
`WinHvSetSint`、`WinHvGetNextQueuedPort`、`WinHvGetVpRegisters`、`WinHvPostMessage2`/`SetEndOfMessage2`。

**③ 向下提供 HvSocket（`hvsocket.sys` 3 个）**
`HvSocketProviderStart` / `HvSocketFillInterface` / `HvSocketProviderStop` —— **vmbusr 是这组接口的调用方**。

**④ 安全（完整 SECURITY 栈）**
`SeAccessCheck`、`SeAssignSecurity`、`SeDeassignSecurity`、`SeCaptureSubjectContext`/`SeReleaseSubjectContext`、
`IoGetFileObjectGenericMapping`、`ObOpenObjectByPointer`、`ObReferenceObjectByHandle(WithTag)`、`IoFileObjectType`、
`MmUserProbeAddress`、`ExRaiseDatatypeMisalignment`。

**⑤ 可诊断与统计**
`KeRegisterBugCheckReasonCallback` + **`KeAddTriageDumpDataBlock`** + `KeInitializeTriageDumpDataArray`、
`PcwRegister`/`PcwAddInstance`/`PcwUnregister`（**性能计数器**）、AVL 通用表全套、`KeInitializeQueue`/`KeInsertQueue`/`KeRemoveQueue`（工作队列）、
`DbgkWerCaptureLiveKernelDump`、`IoQueryFullDriverPath`、`RtlGetElementGenericTableAvl`。

**其它关键**：`PsCreateSystemThreadEx`、rundown、快互斥、推锁（`ExBlockOnAddressPushLock`/`Unblock`）、
`KeSetSystemGroupAffinityThread`/`KeQueryNodeActiveAffinity`（NUMA 亲和）、`MmAllocatePagesForMdlEx`、Hvl* hypercall。

## 3. 串表

```
\Device\RootVMBus
\Device\VMBus\%wZ
\DosDevices\VMBus
VMBUS\SUBCHANNEL
VMBUS(%wZ#%wZ)
D:P(A;;GA;;;SY)(A;;GA;;;BA)          ← 仅 SYSTEM + Administrators
{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}-%04x   ← 通道实例 GUID + 序号
VmBus Stats / VmBus Internal Stats / incoming_size / outgoing_size
offer / kmcl_interface / RetryPostMessage / DedicatedProcessor / Loopback partition
```

## 4. 判断

**VMBus 根驱动（宿主/根分区侧的总线控制器）**：

1. 建 `\Device\RootVMBus`，按 `\Device\VMBus\%wZ` 为每个通道建子设备，`\DosDevices\VMBus` 对外；
2. 用 **`winhvr` 的端口原语**与 hypervisor 建消息端口、分配 SINT、投递消息（`WinHvPostMessage2`）；
3. 用 **`vmbkmclr` 的服务端 API** 创建/提供子通道（`VmbServerChannelInitSetOfferData`、
   `SetTargetVtl`（虚拟信任级）、`SetMmioMegabytes`），把子分区的 MMIO/页映射进来（`MapChildMmioSpace`/`LockChildPages`）；
4. **保存/恢复**（`VmbChannelSaveBegin`…`RestoreFromBuffer`）支持休眠与热迁移；
5. 通过 `HvSocketProviderStart` 把 HvSocket 接进 VMBus；
6. 安全：`SeAccessCheck` + `SeAssignSecurity` 完整判定；崩溃时贡献 triage dump；PCW 暴露通道统计。

## 5. 已知缺口

- offer 消息结构（VMBus 通道提供协议）
- `SetTargetVtl` 的 VTL 分配与语义
- 保存/恢复的状态格式
- 子分区页映射的权限校验
- PCW 计数器集合定义
- 工作队列的线程模型

## 6. 重写状态

已落地 `src/vmbusr/vmbusr.c`：根总线设备 + 通道创建（服务端 KMCL 原型本地声明）+ 端口原语 +
GUID 实例命名 + 安全判定桩 + bugcheck 回调 + PCW 注册 + 工作队列骨架；编译检查通过，0 警告。**骨架级**（133 KB 只取主干）。