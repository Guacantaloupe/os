# AsyncMac (asyncmac.sys) — MS Remote Access 串行网络驱动 — 分析

来源：黑盒静态分析。版本 10.0.26100.1150。NDIS 6.x CoNDIS 迷你端口（兼 call manager），纯 WDM 内核侧 + NDIS.SYS。

## 1. 工件

- 设备名：`\Device\ASYNCMAC`、`\DosDevices\ASYNCMAC`
- SDDL：`D:P(A;;GA;;;SY)`（内核可见字符串）
- 注册表参数（NdisReadConfiguration）：`IrpStackSize`、`MaxFrameSize`、`FramesPerPort`、`XonXoff`、`TimeoutBase`、`TimeoutBaud`、`TimeoutReSync`、`WriteBufferingEnabled`、`ExtendedXonXoffEnabled`

## 2. DriverEntry（0x11dc）

- cookie init 0xb044（标准变体，0x8000/0x8008）
- `NdisOpenConfigurationEx`（0xa1e0 域）→ 读配置（GAP：逐项默认值）
- 构建 NDIS_MINIPORT_DRIVER_CHARACTERISTICS：版本头 `0x98028a`、次版本 `0x11e06`（6.30）、flag `0x380185`；回调表（GAP 语义标注 probable：SetOptions、Initialize、Halt、Reset、Pause、Restart、SendNetBufferLists、ReturnNetBufferLists、CancelSend、DevicePnPEvent、Shutdown、OidRequest 等，来自 rdata 0x42d0/0x4b40/0x4bb0 等）
- `NdisMRegisterMiniportDriver`（0xa0d8）→ miniport 驱动句柄存 0x8210
- `NdisSetOptionalHandlers` ×2（0xa1f0：0x7150/0x7178 两个可选表）
- miniport init 属性：`0x150(rbp)=0x300002、0x154=1、0x158=0x280000、0x15c=0x10000000、0x160=0x601、0x164=0x5000000、0x168=0x50` + 5 个魔数 GUID-ish 常量（0xf8ee4d1a/0x1231c877/0x8682c501/0xa1c73fcb/0xd3bf5936）→ `NdisMSetMiniportAttributes`（0xa1b0）
- `NdisMCmRegisterAddressFamilyEx`（0xa208，dl=1 协作）—— CoNDIS 地址族注册
- `NdisMQueryAdapterInstanceName`?（0xa1d8 返回 al 布尔；失败 → 0xC0000079）
- 设备属性 |= 0x1000|0x40000（or 到 miniport 属性 -0x7e）；`NdisMRegisterDevice(0x200, &name, &dosName, Dispatch@0x7000, &handle, &devObj)`（0xa1e0）—— 创建 \Device\ASYNCMAC（SDDL 观察见 §1）
- NetBufferList 池：NdisAllocateNetBufferListPool/NdisAllocateNetBufferList/NdisFreeNetBufferList/NdisFreeNetBufferListPool
- 失败路径：写回 0x8210/0x8240 状态并跳转清理

## 3. 全局（.data 0x8210 域）

- 0x8210 miniport driver handle；0x8240 call mgr 上下文；0x8230/0x8248 UNICODE 常量；0x7150/0x7178 可选处理器表

## 4. 回调（PAGE 0x7000 域，体 GAP）

- 0x7000：设备 dispatch（create/close/devicecontrol → TAPI-ish 语义）
- miniport CoNDIS：ActivateVc/DeactivateVc、CoCreateVc、CoDeleteVc、CoRequest 等（rdata 表）
- OID 处理（0x1130/0x1170）、帧收发（Xon/Xoff、Timeout 簿记）GAP

## 5. 重写要点

- DriverEntry 按 §2 顺序重写；NDIS 回调表以观测偏移列出并标 probable
- 帧协议/超时引擎 GAP

## NDIS 回调与帧处理地址（PDB 实证，第 39 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| NDIS 回调 | AsyncSendLineUp | 00000001`c0002730 |
| NDIS 回调 | AsyncMpCoSendNetBufferListChain | 00000001`c00028f0 |
| NDIS 回调 | AsyncSendNB | 00000001`c00029fc |
| NDIS 回调 | IndicatePacketToNdis | 00000001`c0004164 |
| NDIS 回调 | AsyncMpSendNetBufferListChain | 00000001`c00042d0 |
| NDIS 回调 | AsyncMpCancelSend | 00000001`c00042d0 |
| NDIS 回调 | DoDerefAdapterDataBlockWork | 00000001`c0004d60 |
| NDIS 回调 | NdisUnload | 00000001`c0008208 |
| NDIS 回调 | GlobalAdapter | 00000001`c0008220 |
| NDIS 回调 | GlobalAdapterCount | 00000001`c0008228 |
| NDIS 回调 | MiniportDriverHandle | 00000001`c0008248 |
| NDIS 回调 | _imp_NdisCmCloseAddressFamilyComplete | 00000001`c000a000 |
| PPP/帧 | AssemblePPPFrame | 00000001`c0003908 |
| PPP/帧 | AsyncPPPCompletionRoutine | 00000001`c0003a30 |
| PPP/帧 | AsyncPPPRead | 00000001`c0003d00 |
| PPP/帧 | AsyncPPPWaitMask | 00000001`c0003f04 |
| 线路/状态 | AsyncDriverCleanup | 00000001`c0001020 |
| 线路/状态 | AsyncSendLineUp | 00000001`c0002730 |
| 线路/状态 | AsyncMpShutdown | 00000001`c00042d0 |
| 线路/状态 | AsyncGlobalSupportedOids | 00000001`c0008010 |
| Driver | DriverEntry | 00000001`c00011dc |
| Driver | GsDriverEntry | 00000001`c000b010 |
