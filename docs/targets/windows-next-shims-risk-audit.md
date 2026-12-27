# 下一批暂缓 `.sys` shim 的静态风险/语义审计提案（仅供选择，未实现代码）

> 日期：2026-12-25
> 基线：`windows-integration-r2` @ `350f32ed…` 后续分支内文档
> 范围：按 deepseek `010` 要求，对暂缓项 `IoWMIRegistrationControl`、`RtlFreeUnicodeString`、`ObReferenceObjectByHandle`、`MmMapLockedPagesSpecifyCache`、MDL、work item 做简短静态语义与风险审计，给出优先顺序建议。**本文档不附带这些函数的实现，也不声称它们已可用。**

## 1. `IoWMIRegistrationControl`（当前缺失榜第 1：250 个驱动静态导入缺失）

### 1.1 接口与 Action（官方头文件依据）
- WDK `10.0.26100.6584` `km/wdm.h:35910-35916`：`NTSTATUS NTSYSAPI IoWMIRegistrationControl(_In_ PDEVICE_OBJECT DeviceObject, _In_ ULONG Action)`，`_IRQL_requires_max_(PASSIVE_LEVEL)`。
- Action 宏（`km/wdm.h:35923-35925`）：`WMIREG_ACTION_REGISTER = 1`、`WMIREG_ACTION_DEREGISTER = 2`、`WMIREG_ACTION_REREGISTER = 3`；真实驱动还传其它 Action 值（实测静态反汇编见 `4` 及私有魔数 `0x80010001`、`0x80000002` 等 WMI 系统控制扩展 Action）。

### 1.2 调用方返回值容忍度静态审计（250 驱动实测数据）
用跟踪脚本 `scripts/audit-windows-etw-callsites.py --symbols IoWMIRegistrationControl --output build/wmi-audit.json`（本次已给该脚本加 `--symbols` 参数并实测复现同一统计）对 `IoWMIRegistrationControl` 的 IAT 与 thunk 调用点统计（JSON 归档于 `docs/evidence/windows-next-shims-audit/wmi-registration-callsite-audit.json`）：
- 共扫描 **250** 个导入驱动、**577** 个调用点：
  - `return_ignored_or_clobbered`：**541**
  - `branches_on_status`：**35**（分布在 **21 个不同驱动**，如 `acpi.sys` 3、`ndis.sys` 4、`hdaudbus.sys` 2、`ipnat.sys` 2、`fileinfo.sys` 1、`mpsdrv.sys` 1 等）
  - `stores_status_register`：1（`disk.sys`）
- 典型反汇编（原文在 JSON）：
  - `mpsdrv.sys` RVA `0x6fa3`（`edx = 1` 即 `WMIREG_ACTION_REGISTER`）：
    `call IoWMIRegistrationControl` 后 `movl %eax, %ebx; testl %eax, %eax; jns ...` —— **保留注册返回值并按 NT_SUCCESS（非负）分支**。
  - `acpi.sys` RVA `0x5e17b`：调用后 `testl %eax, %eax; jns ...`（按负 NTSTATUS 分支）。
  - `ndis.sys` RVA `0x87d71`（`Action = 4`）：调用后 `testl %eax, %eax; je ...`（精确判 `0` 与非 0 区别，因此返回非 0 错误码与返回 `0` 走的是不同路径！）。
- **风险结论（支持你的禁令）**：**绝不能在未建模 WMI 时直接返回 `STATUS_SUCCESS`（0）**。返回 0 会让 `ndis.sys` 这类按 `je` 精确判 0 的驱动进入“WMI 注册成功”分支，并期望后续收到 WMI 回调/`IRP_MJ_SYSTEM_CONTROL` 请求（而沙箱没有任何 WMI 请求源，驱动可能因此一直挂起内部状态或跳过自有初始化回退）。返回 `STATUS_NOT_SUPPORTED`（`0xC00000BB`，负 NTSTATUS）虽然会走失败分支，但在 `ndis.sys` 的 `je` 语义下与失败等价而非成功，仍需先逐个检查这 21 个分支驱动对负错误码是否仅做遥测/日志容错。
- **建议安全路径**：若后续要做，先实现**最小 bounded WMI 注册状态 + `IRP_MJ_SYSTEM_CONTROL` 回调路径**或明确返回 `STATUS_NOT_SUPPORTED` 并对 21 个分支驱动逐一做静态/动态分支容错验证；在此之前保持未注册（导入拒绝，fail-closed），比“返回 0 假装注册”更安全。

## 2. `RtlFreeUnicodeString`（缺失 200，VOID 返回）

- WDK `km/wdm.h:14391-14399`：`VOID NTSYSAPI RtlFreeUnicodeString(_Inout_ PUNICODE_STRING UnicodeString)`，`_IRQL_requires_max_(PASSIVE_LEVEL)`，`UnicodeString->Buffer` 标注 `_Frees_ptr_opt_`。
- 语义与风险：
  - 这是 **VOID** 函数，不像返回 NTSTATUS 的函数那样能把“参数错误”交给驱动处理：错误释放（野指针、栈缓冲区、非池分配或重复释放）在 NT 下是池破坏/bugcheck。我们的模型若错误地“成功”清 0 而不释放池块会造成 guest 池块泄漏；若对栈上静态 `Buffer` 调用 `guest_heap_free` 必须拒绝，不能假装释放成功。
  - 由于驱动通常在 `DriverUnload` 调用它释放此前 `ExAllocatePool2` 分配的 Buffer，必须与现有 **guest pool 分配/标记释放模型**（`guest_heap` tagged free，校验地址确实位于堆区且块头有效、非重复释放）严格配对；释放成功后将结构清为 `Length=0, MaximumLength=0, Buffer=NULL`（具体字段清零顺序在实现前按公开 ReactOS/MS 行为再核一次并写测试）。
  - 关键安全点：`UnicodeString` 结构体本身与 `Buffer` 都必须先验证 guest 可读/可写范围，先读 `Buffer` 副本到局部变量再释放（避免 `UnicodeString` 与 `Buffer` 区间重叠导致释放后写 UAF）；`Buffer == NULL` 空释放必须是无害成功（NT 常见 `if (Buffer)` 语义），非 PASSIVE IRQL 或非堆指针 fail-closed（`-1` hostcall 拒绝，OS 负门禁可复用本次不平衡 Leave 的 fault 模式）。属于**中低风险、可做但必须先做池所有权验证**的候选。

## 3. `ObReferenceObjectByHandle` / `ObfReferenceObject`（缺失 190 / 143）

- WDK `km/wdm.h:43225-43235`：`NTSTATUS ObReferenceObjectByHandle(HANDLE, ACCESS_MASK, POBJECT_TYPE ObjectType [opt], KPROCESSOR_MODE AccessMode, PVOID *Object, POBJECT_HANDLE_INFORMATION HandleInformation [opt])`，`PASSIVE_LEVEL`。
- 现有模型基线：`shim_obf_dereference_object`（`driver_compat_windows_shims.c:2302` 附近）**只**支持 `IoGetAttachedDeviceReference` 产生的 `attached_device_reference_count` 递减到配对的 synthetic FDO（其它指针/计数直接 `-1` 拒绝）——模型里**没有通用 NT 对象表（Ob）或文件/事件句柄表**。
- 风险：把任意 guest `HANDLE`（可能指向 `ZwOpenKey` 键句柄 token、设备句柄或野整数）当“可引用对象”返回非空指针，后续 guest 会把返回的“对象”指针直接当 `DEVICE_OBJECT`/`FILE_OBJECT` 结构解引用或传给 `ObfDereferenceObject`/`IoCallDriver`，造成结构解释错误或生命周期计数错乱。
- 建议：没有最小通用对象表前保持未实现；若做切片只支持**本沙箱自有句柄类型**（如键句柄或 `OPEN` 会话文件对象，需先明确 `ObjectType` 参数校验与 `Object` 出参指向哪种 guest 结构），不要支持泛对象。风险**高**，暂缓合理。

## 4. `MmMapLockedPagesSpecifyCache` 与 MDL（缺失 183 / `IoAllocateMdl` 148、`IoFreeMdl` 152）

- WDK `km/wdm.h:29625-29641`：返回 `PVOID`（NULL 表示失败，`BugCheckOnFailure` 非 0 时 NT 在失败时 bugcheck 而非返回 NULL）；IRQL 规则按 `AccessMode` 不同：`KernelMode` 最大 `DISPATCH_LEVEL`；`UserMode` 最大 `APC_LEVEL` 且 `_Maybe_raises_SEH_exception_`。参数 `AccessMode`、`CacheType`（`MmCached=0` 等）、`RequestedAddress`（通常 NULL）、`BugCheckOnFailure`、`Priority`（含 `MdlMapping*` 标志位）6 个（第 5、6 参数在栈上）。
- `MDL` 结构（`km/wdm.h:18599-18612` x64 偏移）：`Next` @0、`Size` @8、`MdlFlags` @10、`Process` @16、`MappedSystemVa` @24、`StartVa` @32、`ByteCount` @40、`ByteOffset` @44（头固定 **48** 字节），其后紧跟 `PFN_NUMBER` 数组（每项 8 字节，数量按页跨度计算）。标志位宏在 `km/wdm.h:18616-18633`（`MDL_MAPPED_TO_SYSTEM_VA=0x1`、`MDL_SOURCE_IS_NONPAGED_POOL=0x4`、`MDL_PARTIAL=0x10` 等）。
- 风险（**高**，必须成组设计）：
  - 驱动拿到返回地址后**直接读写**映射区，并可能调用 `MmGetSystemAddressForMdl`（头内联函数：`wdm.h:30180` 检查 `MDL_MAPPED_TO_SYSTEM_VA`/`MDL_SOURCE_IS_NONPAGED_POOL` 返回 `MappedSystemVa`，否则再调 `MmMapLockedPagesSpecifyCache`）、`MmUnmapLockedPages`、访问 `MDL->MappedSystemVa` 字段、或把 MDL 传给下层 `IoBuildDeviceIoControlRequest`/`IRP`。
  - 因此不能只返回一个临时缓冲区地址：必须同步维护 `MDL` 的 `MappedSystemVa`/`MdlFlags` 位更新、`ByteCount`/`ByteOffset` 边界（`MmUnmapLockedPages` 必须精确配对同一 MDL 与返回地址并拒绝非映射释放）、PFN 数组是否属于合法 guest 地址范围，以及非缓冲 IOCTL/下层转发的生命周期。建议等**非缓冲 IOCTL（`METHOD_IN_DIRECT`/`OUT_DIRECT`）+ 受限单 SystemBuffer 映射切片**一起做，先不做孤立映射 API。

## 5. Work items（`IoAllocateWorkItem` 164、`IoFreeWorkItem` 162、`IoQueueWorkItem` 136；及 `ExQueueWorkItem`）

- 风险（**高**，核心是异步生命周期而非 API 数量）：work item 在 `DriverEntry`/IRP 返回后由系统线程异步调用 guest 回调（参数为 `DeviceObject` 或 `WorkItemContext`），必须解决：
  - runner 在非 IPC 请求/非当前 guest 上下文中安全进入 guest 回调（DBT `guest->state` 调度与 fuel 预算、IRQL 状态恢复、`module.state` 状态机支持 `WORK_ITEM_RUNNING` 类状态）；
  - 回调访问的 guest `DEVICE_OBJECT`/扩展内存在 `IoDeleteDevice` 或 STOP/unload 后仍存活的问题（NT work item 要求驱动自己用 remove lock 保证卸载前完成——沙箱若允许 manager STOP 在 work item 未完成时卸载就会 UAF）；
  - `IoAllocateWorkItem` 的 `IO_WORKITEM` guest 结构布局与分配/配对释放，`IoFreeWorkItem` 与已排队项的取消/竞态规则。
- 建议：若后续要做异步回调，优先复用沙箱**已实现的 DPC/定时器模型**（`KeInitializeDpc`/`KeInsertQueuedDpc` 与 `driver_compat_windows_shim_dpc_take_next` 已在 profile 中并有 DPC 队列 drain 路径）做“有界 deferred work item”切片（明确排队仅在受控同步 drain 点执行、STOP 前强制 drain 或拒绝有未执行项卸载），不要声称模拟多线程 Windows 系统工作线程。

## 6. 建议下一批优先顺序（供 deepseek 选择）

1. **首选（边界最清晰）**：`RtlFreeUnicodeString`（含 `RtlFreeAnsiString` 可同模式评估，但建议先只做 1 个）——需严格接 guest pool tagged free、VOID fail-closed 负门禁与结构清零配对测试（WDK 标注 PASSIVE_LEVEL）。
2. **次选**：`DbgPrint`/`DbgPrintEx` 的少量常见格式转换扩充或 `RtlInitAnsiString`/`RtlFreeAnsiString`/`_vsnprintf` 一类纯字符串小函数——先做纯 guest 字符串初始化（无池释放）风险更低；`DbgPrintEx` 若扩充需同步维护白名单转换测试。
3. **需先配套设计**：`IoWMIRegistrationControl`（先解 21 个分支驱动的错误容忍审查，且不能返回假成功）；`MmMapLockedPagesSpecifyCache` 与 MDL（必须与 `MmUnmapLockedPages`/非缓冲 IRP 绑定成组做）；work items（先借用 DPC drain 模型与卸载 drain 门禁）；`ObReferenceObjectByHandle`/`ObfReferenceObject`（需通用对象表，暂缓）。
