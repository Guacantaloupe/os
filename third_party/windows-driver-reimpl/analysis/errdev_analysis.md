# errdev.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\errdev.sys`（52 KB，PE32+ x86-64，"Error Device Driver"，FileVersion 10.0.26100.1150）
身份：**WHEA 错误记录注入/转发设备驱动**——面向固件描述的错误设备，取两块共享错误页，把页面里待报的错误包成 `WHEA_ERROR_PACKET_V2` 交给 WHEA。
框架：真 KMDF（WDFLDR）+ GFIDS/fothk/GS cookie 常规噪音；无 WPP、无 Wil、无 ETW。

## 导入表（全部 14 项，实测）

```
ntoskrnl.exe: MmMapIoSpaceEx, MmUnmapIoSpace, ExAllocatePool2, ExFreePoolWithTag,
              ExAcquirePushLockExclusiveEx, ExReleasePushLockExclusiveEx,
              ExQueueWorkItem, KeEnterCriticalRegion, KeLeaveCriticalRegion,
              WheaConfigureErrorSource, WheaReportHwError, RtlCopyUnicodeString, DbgPrintEx
PSHED.dll   : PshedRetrieveErrorInfo
WDFLDR.SYS  : WdfVersionBind/BindClass/Unbind/UnbindClass, WdfLdrQueryInterface
```

导入表本身就定了角色：**配置 WHEA 错误源（WheaConfigureErrorSource）+ 取 PSHED 错误信息 + 上报硬件错误 + 映射物理页**。没有任何 Zw/Io 设备 IO 类导入 → 不存在设备名/符号链接，只有设备接口。

## 常量与 GUID（全部实测）

| 项 | 值 | 出处 |
|---|---|---|
| 设备接口 GUID | `{f5db5311-ba24-4a6c-970f-95bf4fa49424}` | .rdata 0x4160 |
| 查询的 ACPI 接口 | `{b091a08a-ba97-11d0-bd14-00aa00b7b32a}`（GUID_ACPI_INTERFACE_STANDARD） | .rdata 0x4170 |
| 错误包通知类型 GUID | `{3e62a467-ab40-409a-a698-f362d464b38f}` | .rdata 0x4180 |
| 池标签 | `'ErDv'` = 0x76447245 | 0x84f6 / 0x8416 |
| WHEA 错误源类型 | **8** 与 **0xd** | 0x90fe / 0x9103 |
| 页映射保护 | **0x204** = PAGE_READWRITE\|PAGE_NOCACHE | 0x8303 |
| ACPI 通知码 | **0x80** | 0x1031 |
| 包签名/版本 | `'WHEA'`(0x41454857) / 3 | 0x851c / 0x8526 |
| 结构体名字符串 | `FDO_DATA` | .rdata 0x4150 |

## DriverEntry（0x903c，INIT 节）

1. `WDF_DRIVER_CONFIG{Size=0x20, EvtDriverDeviceAdd=0x8010, EvtDriverUnload=0x1070}` → WdfDriverCreate（表槽 0x3a0）
2. 清零全局 0x5430（armed）、0x53f0/0x53f8（两把 push lock）
3. 初始化两条链表头：0x5450/0x5458 与 0x5440/0x5448
4. **WheaConfigureErrorSource(8, &0x5000)** 与 **WheaConfigureErrorSource(0xd, &0x5038)** —— 失败不检查，DriverEntry 仍返回成功

`.data` 两块 0x38 字节配置（仅两处指针非零，与 0x12d0/0x12f0/0x13f0 对上）：

```
0x5000: +0x00 0, +0x04 0, +0x08 0x12d0, +0x10 0x12f0, 其余 0    → 源类型 8
0x5038: +0x00 0, +0x04 0, +0x08 0x12d0, +0x10 0x13f0, 其余 0    → 源类型 0xd
```

## EvtDriverDeviceAdd（0x8010）

1. 设备属性 {Size=0x38, SynchronizationScope=1, ExecutionLevel=1, Parent=[0x5088]} → WdfDeviceCreate（槽 0x258）
2. **WdfDeviceCreateDeviceInterface(device, {f5db5311-…}, NULL)**（槽 0x268）
3. 建 0x60 字节 **WDF_IO_QUEUE_CONFIG**：`+0x00 = 0x60`、`+0x08/+0x0c = 2`、`+0x0d = 1`、`+0x28 = 0x85e0`（EvtIoDeviceControl）、`+0x50 = 0xffffffff` → **WdfIoQueueCreate**（槽 0x4c0）
4. 取 FDO 的 WDM DEVICE_OBJECT（槽 0x108）存入 ctx+0x68
5. **WdfFdoQueryForInterface(device, {b091a08a-…}, ctx+0x10, 0x58, 1, NULL)**（槽 0x418）——ACPI 接口标准表 0x58 字节、版本 1
6. `InterfaceReference(interface.Context)`（0x81bd-0x81c6）
7. 经 **interface+0x48** 注册通知回调：`slot(ctx+0x68, 0x1020, device)`（0x81d9-0x81e0）；失败则 `InterfaceDereference(Context)` 并清 ctx+0x60/ctx+0x28 后返回错误

## 设备控制契约：**全部拒绝**

`0x85e0`（EvtIoDeviceControl 体仅 5 条指令）：
```
WdfRequestComplete(request, STATUS_INVALID_DEVICE_REQUEST(0xC0000010), 0)
```
即该设备发布了设备接口但**不接受任何 IOCTL**——所有控制请求固定返回 `0xC0000010`。

## ACPI 通知回调（0x1020）

```
if (g_armed  [0x5430] != 1)   return;          // 未武装
if (notify code != 0x80)      return;          // 只认 0x80
if (InterlockedIncrement(&g_gate [0x5428]) != 1) return;   // 只放第一个
ExQueueWorkItem(&g_work [0x5408], CriticalWorkQueue /*1*/)
```
`g_work` 的 WorkerRoutine=0x8290（写 0x5418）、Parameter=0x5400（写 0x5420）——两者在 WHEA 回调首次入队时一并写入（见下）。

## 工作项（0x8290）+ 卸载排空（0x1070）

两条链表各用一把 push lock（0x53f0/0x53f8）串行化，节点字段按实际解引用复原：

| 偏移 | 内容 |
|---|---|
| +0x00 | LIST_ENTRY |
| +0x18 | WHEA 错误包缓冲（懒分配，也是 PshedRetrieveErrorInfo 的 Context） |
| +0x20 | 包缓冲大小 |
| +0x28 | 指向 {PHYSICAL_ADDRESS, …} 的块（取 qword 作 PA） |
| +0x30 | 页大小 |
| +0x38 | MmMapIoSpaceEx 结果 |
| +0x40 | PSHED 取回区（0x18 字节，PshedRetrieveErrorInfo 第二参） |
| +0x5c | ErrorSourceId |
| +0x78 | 第二条链表的暂存缓冲 |

每节点处理（0x82e9-0x8376）：
1. `page = node->[0x28]` 指向的状态 dword；**`*(u64)page == -1` 视为空闲跳过**（`cmpq $-1,(%rcx)`）
2. `node->[0x38]` 为空则 `MmMapIoSpaceEx(*(u64)node->[0x28], node->[0x30], 0x204)` 懒映射
3. 读到 `page->Status`：
   - bit1 置位 → 组装错误包 → `PshedRetrieveErrorInfo(packet, node+0x40)` → `WheaReportHwError(packet)` → `page->Status &= ~2`
   - 仅 bit0 置位 → `page->Status &= ~1`
4. 引用计数 `lock xadd -1, [rbp+0x28]`，外层 `jg` 继续（0x849f）

## WHEA 错误源回调（.text）

- **0x12d0**（大小查询）：`*out = ctx->[0x10] + 0x50 + ctx->[0x2c]; ctx->[0x18]++; return 0`
- **0x12f0 / 0x13f0**（每源通知，两体几乎相同）：
  - `packet->[0x40] != 3` → 返回 `0xC00000BB`
  - `arg1 == 0` → 直接返回成功
  - 分别调 0x15f4 / 0x17e0 建节点 → 入对应链表（push lock）
  - 若 `g_armed == 0`：`g_gate = 0`；`g_work.Worker=0x8290`、`g_work.Param=0x5400`、`g_work.Flink=NULL`；`g_armed = 1`
  - 返回节点状态

## 错误包组装（0x84d0，0x18 懒分配 + 0x851c-0x8576 填充）

```
+0x00 'WHEA'      +0x04 3          +0x08 包大小(node+0x20)   +0x0c 0
+0x10 6           +0x14 page[0x10] +0x18 node[0x5c]          +0x1c 8
+0x20 {3e62a467-ab40-409a-a698-f362d464b38f}  +0x38 7
+0x40 0x50(包头大小)  +0x44 min(page[0x08]+page[0x0c]+0x14, node[0x30])
+0x48.. 从 page+0x14 拷 raw（0x2240）
```
分配失败 → `0xC0000017`。

## 已知缺口

- ACPI 接口 `+0x48` 槽（第 7 个指针）的正式成员名不可考；按调用形态记为「注册通知（handle, callback, context）」
- `WHEA_ERROR_SOURCE_CONFIGURATION` 公开头文件未定义；仅复刻两处回调槽与其余全零事实
- 0x15f4 / 0x17e0（从错误包派生 PA/页大小/源 ID 的节点构造体）未复原
- 第二条链表分支的 0x14ec / 0x1a68 记账未复原
- 0x1070 末尾的排空细节（是否二次映射/重试）未逐指令核对
- FxStub/CFG 蹦床（0x2180 = `__guard_dispatch_icall`）按惯例剔除

## 重写状态

已落地 `src/errdev/errdev.c`（编译检查通过，0 警告）。

## 符号地址表（PDB 实证，第 61 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`c0001010 |
| ErrDevAcpiNotifyCallback | 00000001`c0001020 |
| ErrDevDriverUnload | 00000001`c0001070 |
| ErrDevErrSrcCorrect | 00000001`c00012d0 |
| ErrDevErrSrcCorrectV2 | 00000001`c00012d0 |
| ErrDevErrSrcInitialize | 00000001`c00012f0 |
| ErrDevErrSrcInitializeV2 | 00000001`c00013f0 |
| ErrDevExtractCorrectedGenericErrorDataV2 | 00000001`c00014ec |
| ErrDevInitGenericErrorSourceEntry | 00000001`c00015f4 |
| ErrDevInitGenericErrorSourceEntryV2 | 00000001`c00017e0 |
| ErrDevSignalRAS | 00000001`c0001a68 |
| FxStubDriverUnloadCommon | 00000001`c0001afc |
| FxDriverEntry | 00000001`c0001c00 |
| FxDriverEntryWorker | 00000001`c0001c34 |
