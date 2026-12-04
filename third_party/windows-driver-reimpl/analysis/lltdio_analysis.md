# lltdio.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\lltdio.sys（104 KB，"Link-Layer Topology Mapper I/O Driver" 10.0.26100.9974）
.text 43255 字节。服务 Group = **NDIS**，Start=2（auto），Type=1。

## 1. 形态

- FileDescription：**Link-Layer Topology Mapper I/O Driver**
- 导入：**4 个 DLL / 122 个函数** —— ntoskrnl(**92**) + HAL(1) + **NDIS(26)** + **NETIO(3)**

与已完成的 `rspndr`（Responder）配对：**lltdio 发起拓扑发现，rspndr 应答**。

## 2. 导入表 -> 机制

1. **NDIS 协议驱动（26 个）**：`NdisRegisterProtocolDriver`、`NdisOpenAdapterEx`/`NdisCloseAdapterEx`、
   **`NdisSendNetBufferLists`**/**`NdisReturnNetBufferLists`**、**`NdisOidRequest`**、
   `NdisAllocateNetBufferListPool`/`NdisAllocateNetBufferAndNetBufferList`、
   NBL 操作四件套（`AdvanceNetBufferDataStart`/`RetreatNetBufferDataStart`/`AdjustNetBufferCurrentMdl`/`GetDataBuffer`）、
   **`NdisQueryAdapterInstanceName`**（取网卡友好名，拓扑图上要显示）、
   **`NdisGeneratePartialCancelId`**（部分取消——一个发送被取消不影响其他）、`NdisWaitEvent`
2. **回调对象**：**`ExCreateCallback`** + **`ExRegisterCallback`** + 串 **`\Callback\LLTDCallback`**
   → 与 rspndr 会合的那条通道（**双向已证**：两个驱动都导入同一个回调名）
3. **预留映射地址**：**`MmAllocateMappingAddress`**/**`MmMapLockedPagesWithReservedMapping`**/
   `MmUnmapReservedMapping`/`MmFreeMappingAddress` + `IoBuildPartialMdl` + `MmMapLockedPagesSpecifyCache`
   → 把 NBL 的零散 MDL **映射到一段预留的连续地址**（拓扑报文要在连续缓冲里拼装）
4. **安全**：`SeAccessCheck` + 手工描述符四件套 + `RtlInitializeSid`/`RtlLengthRequiredSid`/
   `RtlSubAuthoritySid`/`RtlMapGenericMask`/`IoGetFileObjectGenericMapping` + `ObSetSecurityObjectByPointer`
   → `\Device\lltdio` 的 ACL，且要**构造 SID**（不是用现成的）
5. **事件与注册表**：`ZwCreateEvent`/`ZwResetEvent`/`ZwWaitForSingleObject`/`ZwNotifyChangeKey`、
   `ZwOpenKey`/`ZwQueryValueKey`
6. **定时与 DPC**：`KeSetTimer`/`KeCancelTimer`/`KeInsertQueueDpc`/`KeRemoveQueueDpc`/`KeFlushQueuedDpcs`
7. **NETIO(3)**：`NsiRegisterChangeNotification`/`NsiDeregisterChangeNotification`/**`NsiGetParameter`**
   → 订阅网络参数变化（网卡增删时重新发现）

## 3. 串表：**策略控制面**（本项目里最完整的一组网络策略开关）

```
AllowLLTDioOnDomain            ← 域网络允许
AllowLLTDioOnPublicNet         ← 公用网络允许
ProhibitLLTDioOnPrivateNet     ← 专用网络禁止（注意是 Prohibit，语义反过来）
EnableLLTDio
EnableNetTestAccessCheck       ← 网络测试需访问检查
\Device\lltdio                 \Callback\LLTDCallback
```

**三个网络类型（域/公用/专用）各有独立开关，且专用网络的项名叫 `Prohibit` 而不是 `Allow`** ——
这不是笔误：默认行为相反（专用网络默认允许，该项用于**禁止**）。这正是"网络地图"在
公用网络上默认受限的原因（拓扑发现会暴露主机名与地址）。

## 4. 判断

**LLTD 发现发起方**：

1. 注册 NDIS 协议驱动，打开每个适配器；
2. 按策略开关决定**哪些网络类型上允许发现**（域/公用/专用三档）；
3. 构造 LLTD 发现请求（在**预留连续映射**里拼装），`NdisSendNetBufferLists` 发出；
4. 通过 `\Callback\LLTDCallback` 通知 rspndr 协同应答；
5. `NdisGeneratePartialCancelId` 支持单个探测取消；
6. `EnableNetTestAccessCheck` 为网络测试加访问检查（防未授权拓扑探测）；
7. `NsiGetParameter`/`NsiRegisterChangeNotification` 跟踪网络变化。

## 5. 已知缺口

- LLTD 报文 TLV 结构（与 rspndr 共享，两边都未取到）
- 三个策略开关的默认值与判定顺序
- 预留映射的大小与复用策略
- SID 构造的用途（哪个主体）
- 发现周期与超时

## 6. 重写状态

已落地 src/lltdio/lltdio.c：NDIS 协议骨架 + **三档网络策略判定（域/公用/专用，含 Prohibit 反向语义）** +
**回调对象注册** + **预留映射地址 + 部分 MDL 映射** + 手工 SID/ACL 记录 + 定时器/DPC +
NsiGetParameter 骨架 + 部分取消 ID；编译检查通过，0 警告。