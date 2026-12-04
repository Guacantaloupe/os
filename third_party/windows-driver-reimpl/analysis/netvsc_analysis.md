# netvsc.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\netvsc.sys`（280 KB，**"Virtual NDIS Miniport"**）
`.text` **245815 字节**（本项目最大）。INF：`wnetvsc.inf` → **Class = Net**（VFPP 包 `wnetvsc_vfpp.inf` → NetTrans）。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Virtual NDIS Miniport"** |
| INF `Class` | **Net**（+ NetTrans 虚拟功能代理包） |
| 导入 DLL | **6 个**：ntoskrnl(80) + **NDIS(67)** + WppRecorder(7) + **vmbkmcl(32)** + WDFLDR(5) + **NETIO(4)** |

## 2. 导入表 → 机制

**① NDIS 迷你端口（67 个）**
`NdisMRegisterMiniportDriver`/`NdisMDeregisterMiniportDriver`、`NdisMSetMiniportAttributes`、
`NdisMSendNetBufferListsComplete`/`NdisMIndicateReceiveNetBufferLists`（**NBL 收发**）、
`NdisMNetPnPEvent`/`NdisMPauseComplete`、`NdisMOidRequestComplete`/`NdisMDirectOidRequestComplete`、
`NdisAllocateNetBufferListPool`/`NdisAllocateNetBufferAndNetBufferList`、
**`NdisGetRssProcessorInformation`**/**`NdisGroupMaxProcessorCount`**（**RSS**）、`NdisMAllocatePort`/`FreePort`、
`NdisOpenNDKAdapter`/`NdisCloseNDKAdapter`（**NDK**）、`NdisAcquireRWLockRead/Write`、`NdisMSleep`。

**② VMBus 通道（`vmbkmcl` 32 个，网络专用子集）**
`VmbChannelCreateGpadl`/`GetSystemAddressForGpadl`/`DeleteGpadl`（**共享环**）、
`VmbChannelAllocateBounceBuffer`、`VmbChannelPollRingBuffer`/`SetPollingMode`、
`VmbPacketSend`/`SetCompletionRoutine`、`VmbChannelInitSetMaximumPacketSize`/`SetMaximumExternalData`、
`VmbChannelPurge`、`VmbChannelInitSetClientContextSize`。

**③ NETIO（4 个 NMR）**
`NmrRegisterClient`/`NmrClientAttachProvider`/`NmrDeregisterClient`/`NmrWaitForClientDeregisterComplete`
→ 它同时是 **NMR 客户端**（向其他网络模块注册，典型是向 NDIS 之上的协议栈提供接口）。

**④ 运行保护（缓存感知）**
**`ExAllocateCacheAwareRundownProtection`**/`ExAcquireRundownProtectionCacheAware`/
`ExReleaseRundownProtectionCacheAware`/`ExWaitForRundownProtectionReleaseCacheAware`/`ExReInitializeRundownProtectionCacheAware`/`ExFreeCacheAwareRundownProtection`
→ **缓存感知运行保护**（比普通 rundown 更快，网络收发热路径用）。

**⑤ 其它**
`MmMapIoSpaceEx`/`MmUnmapIoSpace`（**VFPP 的 VF 映射**）、`ExAllocatePool3`、
SLIST + lookaside、`KeQueryTimeIncrement`/`KeQueryInterruptTimePrecise`（时间戳）、Wil 七件套、ETW。

## 3. 串表

```
\Registry\Machine\System\CurrentControlSet\Services\NetVsc\Parameters
\Device\VPCIVSC          \DosDevices\NetVsc
D:P(A;;GA;;;SY)(A;;GA;;;BA)
HyperVNetworkAdapterName  RndisMsgTimeoutMS  ForwardingOptimization  AllowAllDevicesWhenIsolated
*NetworkDirect *PacketDirect *RSSProfile *RssBaseProcGroup *NumaNodeId *NumRssQueues
*JumboPacket *EncapOverhead *RscIPv4 *RscIPv6 *DisableVLAN *VlanId *IfType *MediaType
PacketTracking NblTracking DriverGlobal DpcBudget ReceiveBufferSize SendBufferSize
```

## 4. 判断

**Hyper-V 合成网络适配器（NDIS 迷你端口）**：

1. `NdisMRegisterMiniportDriver` 注册迷你端口；
2. 打开 VMBus 网络通道，用 **GPADL 共享收发环**（不拷贝）；
3. 收：通道回调 → `NdisMIndicateReceiveNetBufferLists`；发：`NdisMSendNetBufferListsComplete`；
4. **RSS**：按 `*RSSProfile`/`*NumRssQueues` 分配队列并绑定处理器（`NdisGetRssProcessorInformation`）；
5. **NDK**（Network Direct Kernel）提供 RDMA 式零拷贝；
6. **VFPP**：SR-IOV 虚拟功能代理——`MmMapIoSpaceEx` 映射 VF 的 MMIO，把高速路径切到 VF（NetTrans 包）；
7. NMR 客户端身份让它能被其他网络模块发现；
8. 热路径用**缓存感知 rundown** 保护通道上下文。

## 5. 已知缺口

- RNDIS 消息格式（`RndisMsgTimeoutMS` 相关）
- 收发环的区段划分与完成语义
- RSS 间接表配置
- VFPP 的 VF 切换时序
- NDK 的提供方接口
- 计数器（PacketTracking/NblTracking/DpcBudget）

## 6. 重写状态

已落地 `src/netvsc/netvsc.c`：NDIS 迷你端口注册骨架（本地声明 Ndis*/Vmb* 原型）+ GPADL 环共享 +
NBL 收发桩 + RSS 队列分配 + 缓存感知 rundown + VFPP MMIO 映射桩 + NMR 客户端注册；编译检查通过，0 警告。
**骨架级**（246 KB 只取主干）。