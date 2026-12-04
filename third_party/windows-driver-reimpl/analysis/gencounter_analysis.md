# vmgencounter.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\vmgencounter.sys`（57.3 KB，PE32+ x86-64，10.0.26100.1150，~30 个函数）
身份：**Hyper-V 虚拟机代次计数器（VM Generation Counter）设备驱动**（"Virtual Machine Generation Counter"）——向 guest 用户态暴露 128 位代次计数器，支持"等待计数器变化"的挂起语义。
框架：**真 KMDF**（导入 WDFLDR.SYS 5 个绑定函数 + FxStub 全套样板），但全部行为契约可用 WDM 表达（见"重写策略"）。

## 结构总览（FxStub 样板 → 真实逻辑）

- `0x1290` DriverEntry 包装 → `0x12c4` FxStubDriverEntry：WdfVersionBind（KMDF 1.15 绑定块 0x2080000@0x44a0）→ 0x1484 FxStubBindClasses（.kmdfclassbind 节）→ 0x160c FxStubInitTypes（.kmdftypeinit 节）→ **`0x803c` 真实 DriverEntry** → 成功后保存原 Unload 并挂 FxStubDriverUnload(0x1450)；失败 DbgPrintEx("DriverEntry failed 0x%x for driver %wZ")
- `0x803c`：WdfDriverCreate(EvtDriverDeviceAdd=**0x7110**)；**DriverObject->FastIoDispatch = 0x1c0004000（全 NULL 表，SizeOfFastIoDispatch=0xe0）**——显式禁用 fast I/O
- 0x101d = __C_specific_handler thunk；0x18a0 = CFG icall 蹦床（jmp [0x6080]）；0x1030 = FxStub 类事件 shim（edx==0x80 时经 WdfFunctions[+0xbe0] 转发，疑 WdfWorkItemEnqueue）；0x1070 = fast-io 风格的 IOCTL 处理变体（带 ProbeForWrite + SEH，配合全 NULL FastIoDispatch 实际不生效，属冗余路径）；0x1164 = 稳定读助手；0x1790/0x1860/0x16f8/0x171c = CRT（cpuid/cookie/GS）

## WDF 函数表调用（偏移实测，名称按语义推断）

[+0x150]=WdfDeviceGetIoTarget、[+0x5d0]=WdfIoTargetSendIoctlSynchronously、[+0x218]=WdfDeviceInitAssignName、[+0x258]=WdfDeviceCreate、[+0x650]=WdfObjectGetTypedContext、[+0x268]=WdfDeviceCreateDeviceInterface、[+0x280]=WdfDeviceCreateSymbolicLink、[+0x4c0]=WdfIoQueueCreate、[+0x4d8]=WdfIoQueueStart、[+0xbd8]=WdfWorkItemCreate、[+0xbe0]=WdfWorkItemEnqueue、[+0x9c8]/[+0x9d0]=WdfWaitLockAcquire/Release、[+0x4f0]=WdfIoQueueRetrieveNextRequest、[+0x848]=WdfRequestCompleteWithInformation、[+0x870]/[+0x868]=WdfRequestRetrieveOutput/InputBuffer、[+0x8c8]=WdfRequestForwardToIoQueue、[+0x4e8]=WdfIoQueueGetDevice、[+0x3a0]=WdfDriverCreate

## 设备创建（EvtDriverDeviceAdd 0x7110）

1. WdfDeviceInitAssignName(**\Device\VmGenerationCounter**)（.rdata 0x31a8 实测）
2. WDF_PNPPOWER_EVENT_CALLBACKS：EvtDevicePrepareHardware=**0x7860**、EvtDeviceReleaseHardware=**0x7010**
3. WdfDeviceCreate → WdfObjectGetTypedContext（GENCOUNTER_EXTENSION）
4. WdfDeviceCreateDeviceInterface(**{3ff2c92b-6598-4e60-8e1c-0ccf4927e319}**，.rdata 0x3220 实测)
5. WdfDeviceCreateSymbolicLink(**\DosDevices\VmGenerationCounter**，0x31e0 实测)
6. WdfIoQueueCreate ×2：并行队列（IOCTL，EvtIoDeviceControl=**0x75d0**，PowerManaged=1）+ 手工队列（devExt+0x18，挂起请求用）；WdfIoQueueStart
7. WdfWorkItemCreate（EvtWorkItem=**0x7b20** → devExt+0x20）

## 设备扩展字段（行为观测）

| 偏移 | 字段 |
|---|---|
| +0x00 | 计数器页映射 VA（MmMapIoSpaceEx 结果） |
| +0x08/+0x10 | 上次上报的 128 位计数器缓存 |
| +0x18 | 手工队列（挂起的"等待变化"请求） |
| +0x20 | 工作项句柄 |
| +0x28 | 第二接口/通知对象（[+0x418] 输出，GAP） |
| +0x30 | 变更通知上下文（GAP：来源未坐实） |
| +0x40 | 第二注销函数指针（ReleaseHardware 时调用，GAP） |
| +0x70 | 通知注册函数指针（GAP：疑来自 [+0x418]） |
| +0x78 | 通知注册句柄 |
| +0x80 | 已注册标志 |
| +0x88 | WDFWAITLOCK（计数器读写串行化） |

## PrepareHardware（0x7860）——计数器页获取

1. 组查询输入（魔数 **'AeiB'**(0x42696541) + **'ADDR'**(0x52444441)，精确帧格式 GAP）
2. WdfIoTargetSendIoctlSynchronously(IoTarget, **0x32c004**, 输入, 输出 0x24 字节) 下发总线 PDO
3. 校验响应：签名 **'AeoB'**(0x426f6541)（否则 0xC0000225）、版本==2（否则 0xC000000D）、+0x0c 字==0；物理地址 = {dword@+0x10, dword@+0x14+off}（off=word@+0x0e，变长）
4. **ZwSetSystemInformation(0xa1, &pa, 8)**（向内核登记计数器页 PA）
5. **MmMapIoSpaceEx(pa, 0x10, PAGE_READONLY)** → devExt+0x00（失败 0xC000009A）
6. [+0x418]：7 参 WDF 调用，GUID **{e8695f63-1831-4870-a8cf-9c2f03f9dcb5}**（0x34f0 实测），输出 devExt+0x28，参数 0x58/1/0——疑为通知/第二接口注册（GAP）
7. 经 devExt+0x70 注册变更回调 0x1030（ctx=devExt+0x30，句柄→devExt+0x78，置标志 +0x80）
8. 取等待锁，稳定读初始计数器到缓存（devExt+0x08），放锁

## IOCTL 0x32c004（EvtIoDeviceControl 0x75d0）——核心契约

设备类型 0x32、功能 1、METHOD_BUFFERED。非本码 → 0xC00000BB。输出缓冲 <0x10 → 失败。

- **InputBufferLength==0**：从映射页**稳定读**（两 qword 读到一致为止）当前计数器 → 输出，Information=0x10
- **Input ≥0x10**：取输入的 128 位"已知值"与缓存比较：
  - **已知值 != 缓存** → 立即返回缓存计数器（Information=0x10）
  - **已知值 == 缓存** → 组 GENCOUNTER_REQUEST_CONTEXT{+0x10=request, +0x18=输出缓冲}，**转发手工队列挂起**（0x103），等下一次变化
- 输出缓冲经 WdfRequestRetrieveOutputBuffer(0x10) 取得；输入经 …InputBuffer(0x10)

## 变更排空（EvtWorkItem 0x7b20）

取等待锁 → 稳定读 → 与缓存相同则放锁返回；不同则：**更新缓存** → 循环 WdfIoQueueRetrieveNextRequest(手工队列)：取出每个挂起请求，把新计数器写入其输出缓冲，移入局部链表 → 放锁 → 逐个 WdfRequestCompleteWithInformation(SUCCESS, 0x10)。（先放锁后完成，避免锁内完成 IRP。）

## ReleaseHardware（0x7010）

取上下文 → 删除默认队列/接口对象（[+0x2e0]/[+0x520]）→ 若 +0x80：经 devExt+0x78 注销变更通知 → 若 +0x40：调第二注销函数 → **MmUnmapIoSpace(页, 0x10)**。

## 重写策略（KMDF → WDM 直译）

契约全部框架无关：命名 FDO + 符号链接 + 设备接口 + 单个 IOCTL 三分支 + 稳定读协议 + 挂起-排空机制。WDM 等价物：IoCreateDevice(命名) / IoCreateSymbolicLink / IoRegisterDeviceInterface / IRP_MJ_DEVICE_CONTROL / 自旋锁+LIST_ENTRY 挂起队列 / IoQueueWorkItem 排空。**变更通知的传输通道**（hypervisor/VMBus 回调，经 devExt+0x70 注册）无 WDM 等价物——按 GAP 处理（排空机制完整实现，触发源留空）。

## 已知缺口（诚实记录）

- [+0x418] 7 参调用（GUID {e8695f63-…}）与 devExt+0x30/+0x40/+0x70 的来源：通知注册机制，GAP
- 查询输入帧精确布局（仅坐实 'AeiB'/'ADDR' 魔数与 0x24 字节响应）
- 0x1030 的 [+0xbe0] 调用对象（globals+0x20）未完全坐实；事件码 0x80=变更通知为推断
- ZwSetSystemInformation(0xa1) 的类名（疑 SystemVirtualMachineGenerationCounter 相关）
- WDF 偏移→API 名称为语义推断（索引未逐一核对）；FxStub/KMDF 绑定样板按惯例剔除

## 符号地址表（PDB 实证，第 60 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`c0001010 |
| _C_specific_handler | 00000001`c000101d |
| GenCounterAcpiNotification | 00000001`c0001030 |
| GenCounterFastDeviceControl | 00000001`c0001070 |
| GenCounterReadCounter | 00000001`c0001164 |
| FxStubDriverUnloadCommon | 00000001`c0001190 |
| FxDriverEntry | 00000001`c0001290 |
| FxDriverEntryWorker | 00000001`c00012c4 |
| FxStubDriverUnload | 00000001`c0001450 |
| FxStubBindClasses | 00000001`c0001484 |
| FxStubInitTypes | 00000001`c000160c |
| guard_check_icall_nop | 00000001`c00016e0 |
| _GSHandlerCheck | 00000001`c00016f8 |
| _GSHandlerCheckCommon | 00000001`c000171c |
