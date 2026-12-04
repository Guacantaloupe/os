# storvsc.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\storvsc.sys`（104 KB，**"Storage VSC Driver"** 10.0.26100.9818）
`.text` 25463 字节，含 2 个导出。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Storage VSC Driver"** |
| 导入 DLL | ntoskrnl(45) + **vmbkmcl(30)** + **storport(6)** |

结论：**StorPort 迷你端口**，但传输层不是 PCI，而是 **VMBus**（经 `vmbkmcl.sys`）。
本项目存储迷你端口族的第 **9** 个，也是**唯一走 VMBus 的**。

## 2. 导入表 → 机制

**① StorPort 侧（只有 6 个，属最精简的一档）**
`StorPortInitialize`、`StorPortNotification`、`StorPortLogError`、`StorPortStallExecution`、
`StorPortGetPhysicalAddress`、`StorPortExtendedFunction`
→ 只保留注册、完成通知、错误日志、忙等、物理地址转换；**没有** `StorPortBusy/Ready/SynchronizeAccess`
（说明队列管理交给 StorPort 默认行为，不像 HpSAMD 那样手工门控）。

**② VMBus 存储通道（`vmbkmcl` 30 个，存储专用子集）**
`VmbChannelAllocateForStorage`、`VmbChannelCreateGpadl`（把客户机页共享给宿主）、
`VmbPacketSendWithExternalMdl`（用外部 MDL 发包）、`VmbChannelSendSynchronousRequest`、
`VmbPacketSetCompletionRoutine`、`VmbChannelInitSetBounceBufferSizes`（缓冲尺寸）、
`VmbChannelInitSetMaximumPacketSize`、`VmbClientChannelInitSetRingBufferPageCount`、
`VmbChannelGetSystemAddressForGpadl`、`VmbChannelPacketDeferToPassive`
→ **GPADL（Guest Physical Address Descriptor List）是核心**：把 SRB 的数据缓冲以 GPADL 形式交给宿主。

**③ 线程与错误**
`KeWaitForMultipleObjects`、`PsCreateSystemThread`/`PsTerminateSystemThread`（工作线程）、
`KeBugCheckEx`（不可恢复路径）、`qsort`（多通道排序/选择）、
1 Wil 七件套（第 9 例）、ETW。

## 3. 串表

```
\REGISTRY\MACHINE\System\CurrentControlSet\Services\storvsc\Parameters\Device
\Registry\Machine\System\CurrentControlSet\Control\CrashControl
MultiPhaseResumeEnabled
MaximumTransferSize
StorChannel / ChannelCount / ChannelMask     ← 多通道配置
%wZ.sys
```

## 4. 判断

1. `DriverEntry` 填充 StorPort 的 HW_INITIALIZATION_DATA 并 `StorPortInitialize`；
2. `HwFindAdapter` 打开 VMBus 通道（`VmbChannelAllocateForStorage`），按 `ChannelCount/ChannelMask` 分配多条；
3. 每个 SRB 的数据缓冲用 `VmbChannelCreateGpadl` 共享，再 `VmbPacketSendWithExternalMdl` 发给宿主；
4. 完成经 `StorPortNotification(RequestComplete)` 上报；
5. 工作线程处理通道事件（`KeWaitForMultipleObjects`）；
6. `MultiPhaseResumeEnabled` 控制多阶段恢复（休眠/恢复时逐通道重连）。

## 5. 已知缺口

- GPADL 的粒度与复用策略
- 多通道选择算法（`qsort` 的排序键）
- VSC 协议消息格式（SCSI 命令封装）
- `MultiPhaseResumeEnabled` 的状态机
- 导出函数（2 个）的用途

## 6. 重写状态

已落地 `src/storvsc/storvsc.c`：StorPort 迷你端口骨架 + VMBus 通道（本地声明 `Vmb*` 原型）+ GPADL 路径 +
多通道配置 + 工作线程；编译检查通过，0 警告。**骨架级**。