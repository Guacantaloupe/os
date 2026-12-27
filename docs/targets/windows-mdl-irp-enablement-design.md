# MDL 与非缓冲 IRP 配对启用设计（离线设计 + Host 几何验证；未启用生产代码）

> 回应 deepseek `024`（继续离线 MDL/IRP 设计；QEMU 完全静默；不启用状态、不改 ABI、不改 W3/Wire RPC）。
> 配套接口：DBT alias wrappers（commit `def60b928ead2a2cd0751cdad034b29096ed0f71`，分支 `kimi/dbt-backing-alias-wrappers`）与 MDL 阶段一（commit `925886756669509f92caff5ac04405037b1e0d65`，分支 `kimi/windows-mdl-r15`）。

- **本文档交付性质**：纯设计文档 + Host 几何验证证据。**没有启用任何生产映射或 IRP 路径**，没有改 `shims.c`、`driver_compat_dbt.c`、module、runner 或 Wire RPC，没有启动任何 QEMU。
- **提交拓扑保持不变**：`92588675` 与 `def60b92` 的哈希均未改变；两者仍独立源自 `6e5eb917`（未互相 merge、未 push）。本文档作为**后续新 commit** 直接加在 `92588675` 之上（父提交仍为 `92588675`），该新 commit 对 `kernel/` 与 `tests/` 的 diff 为空（`git diff 92588675..HEAD -- kernel tests` 验证为 0 行改动）。
- 目标 `10.0.26100.9974` PDB 布局仍为 **UNVERIFIED**；W3/Wine/SteamSetup 的性能实验与超时结果不作为 MDL 证据，也不声称其通过。

## 1. 官方依据核对（契约边界先于模型设计）

| 主题 | 官方来源（URL / WDK 行号）与 `ms.date` | 已核实的关键原文/字段 |
| --- | --- | --- |
| IOCTL 缓冲方法字段 | `https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/buffer-descriptions-for-i-o-control-codes`（`ms.date` `2025-04-30T00:00:00Z`） | `METHOD_IN_DIRECT`/`OUT_DIRECT`：`Irp->AssociatedIrp.SystemBuffer` 为 **第一个缓冲**（输入缓冲），大小为 `Parameters.DeviceIoControl.InputBufferLength`；`Irp->MdlAddress` 为 **第二个缓冲** 的 MDL，大小由 **`Parameters.DeviceIoControl.OutputBufferLength`** 指定。`METHOD_IN_DIRECT`：MDL 描述**输入**缓冲（驱动调用时从缓冲接收数据，执行线程有 read-access）；`METHOD_OUT_DIRECT`：MDL 描述**输出**缓冲（驱动在 IRP 完成前写入，确保 write-access）。`METHOD_NEITHER`：I/O 管理器不提供 `SystemBuffer` 也不提供 MDL，只给未验证用户指针（`Type3InputBuffer` 等） |
| `IRP` 字段顺序 | `https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/ns-wdm-_irp`（`ms.date` `2023-12-14T00:00:00Z`） | 官方 Syntax 结构体顺序：`Type, Size, PMDL MdlAddress, ULONG Flags, union AssociatedIrp { ..., PVOID SystemBuffer; }, LIST_ENTRY ThreadListEntry, IO_STATUS_BLOCK IoStatus ...`——公开微软文档直接证实 `MdlAddress` 在 `AssociatedIrp` 之前。按 x64 对齐（`0x08` 为 8 字节指针对齐）对应 `MdlAddress@0x08`、`AssociatedIrp.SystemBuffer@0x18`、`IoStatus@0x30`、`RequestorMode@0x40`（与模型既有常量完全一致） |
| `IO_STATUS_BLOCK.Information` | `https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/ns-wdm-_io_status_block`（`ms.date` `2018-04-30T00:00:00Z`） | `Information` 为请求相关值；成功完成传输时设为已传输字节数；以其他 `STATUS_...` 完成时设为 0 |
| `MmMapLockedPagesSpecifyCache` | `https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-mmmaplockedpagesspecifycache`（`2022-12-13T00:00:00Z`）；`wdm.h:29633-29641` SAL | `KernelMode` `IRQL <= DISPATCH_LEVEL`；`UserMode` `IRQL <= APC_LEVEL` 且 `_Maybe_raises_SEH_exception_`（失败抛异常而非返回 NULL）。`BugCheckOnFailure` 官方注明“Drivers must set this parameter to FALSE”；FALSE 时无法映射返回 NULL。禁止对同一 MDL 建多个 system VA 映射；禁止对 `MmBuildMdlForNonPagedPool` MDL 再做系统空间映射。WDK SAL `_At_(MemoryDescriptorList->MappedSystemVa, _Post_writable_byte_size_(MemoryDescriptorList->ByteCount))` 证明 **`MmMapLockedPagesSpecifyCache` 返回值就是写入 MDL 的 `MappedSystemVa`** |
| `MmUnmapLockedPages` | `nf-wdm-mmunmaplockedpages`（`2018-04-30T00:00:00Z`）；`wdm.h:29696` | VOID；`IRQL <= DISPATCH_LEVEL`（映射到系统空间）或 `<= APC_LEVEL`（用户空间，且需原进程上下文）；与 `MmMapLockedPages*` 配对解映射 |
| 非分页池 MDL | `nf-wdm-mmbuildmdlfornonpagedpool`（`2018-04-30T00:00:00Z`）；`wdm.h:30180` 内联 | 页面已系统映射；禁止再 `KernelMode` map、`MmUnmapLockedPages`、`MmProbeAndLockPages`/`MmUnlockPages`；`MmGetSystemAddressForMdlSafe` 直接返回 `MappedSystemVa`（缓冲起始 VA） |
| `POOL_NX_OPTIN` 宏包装 | `wdm.h:29646-29687` 与 `wdm.h:49360` 附近 `ExInitializeDriverRuntime` | 若驱动编译定义了 `POOL_NX_OPTIN_AUTO`，`MmMapLockedPagesSpecifyCache` 宏展开为内联 `MmMapLockedPagesSpecifyCache_NXOptIn`，以 `Priority \| MdlMappingNoExecute` 调真正的导出函数（驱动二进制**仍只导入 `MmMapLockedPagesSpecifyCache`**）；若用非 AUTO 的 `POOL_NX_OPTIN` 则 OR 全局变量 `ExDefaultMdlProtection`（可能产生数据符号导入）。对宿主 `C:\Windows\System32\drivers` **485** 个 AMD64 驱动做静态导入扫描，导入 `ExDefaultMdlProtection` 的驱动数为 **0** |

模型既有栈位置偏移（来自 `prepare_dispatch_irp` / `validate_dispatch_request` 既有代码，保持不变）：`IO_STACK_LOCATION.Parameters` 相对 stack 起始为 `+0x08`；在 `DeviceIoControl` 参数区中，`OutputBufferLength` 在 `stack + 0x08`，`InputBufferLength` 在 `stack + 0x10`，`ControlCode` 在 `stack + 0x18`，`Type3InputBuffer`（`METHOD_NEITHER` 才用）在 `stack + 0x20`。`IO_STACK_LOCATION` 中 `DeviceObject` 在 `+0x28`，`FileObject` 在 `+0x30`，`CompletionRoutine` 在 `+0x38`。

## 2. 从 fail-closed 切换到真实映射的前置门控（G0–G6，缺一不可）

在以下条件全部满足并由 deepseek **单独书面批准启用 KernelMode 映射与非缓冲切片**之前，`MmMapLockedPagesSpecifyCache`/`MmUnmapLockedPages` 必须维持 `92588675` 中的严格 fail-closed 行为：

- **G0（基线合并与集成）**：`windows-integration-r2` 本地集成工作区中同时包含 `def60b92`（wrappers）与 `92588675`（MDL 阶段一）——用普通 `git merge` 集成（不改写 `def60b92`/`92588675` 哈希），并确认 `context ABI == 32U`。
- **G1（阶段一 OS 基线先证绿）**：MDL 阶段一的 **8 个 OS QEMU 门禁（1 正 + 7 负）**、真实 **`Null.sys`/`volume.sys`** 生命周期和**全量非 StorAHCI OS 交叉回归**已在自研 OS 内通过（串口与哈希证据归档），证明非分页池 MDL 三件套与 fail-closed 导出在 OS 内行为符合预期、未破坏既有驱动与 work item/DPC drain。
- **G2（单独启用审批）**：deepseek 明确批准启用**仅限 `KernelMode`** 的映射与非缓冲切片范围（`METHOD_IN_DIRECT`/`OUT_DIRECT` 与/或选定 direct READ/WRITE 子集）。`UserMode`、`METHOD_NEITHER`、`MmProbeAndLockPages`、异步 `STATUS_PENDING` 不在默认启用包内。
- **G3（启用后 Host 回归全绿）**：启用分支代码跑通全量 Windows Host 套件（届时含新增 MDL/IRP 配对 Host 测试）以及 DBT Host 测试，确认旧 `METHOD_BUFFERED` 调用与 work item/DPC drain 零回归。
- **G4（OS QEMU 串行验证与资源协调）**：仅在获得 QEMU 放行窗口时串行运行 OS QEMU，跑完按 deepseek 当时要求恢复或保持静默；所有 OS 证据与重跑（若有超时）如实归档后才交最终 tip。

## 3. 非分页池 MDL 与可映射锁定 MDL 的分流（避免把官方非法操作变成“成功”）

启用 `KernelMode` 真实映射**绝不意味着放开所有 MDL 的 map/unmap**：

| MDL 类别（由模型 trailer `state` 与 `MdlFlags` 共同标识） | `MmMapLockedPagesSpecifyCache(KernelMode)` 启用后行为 | `MmUnmapLockedPages` 启用后行为 | `IoFreeMdl`（guest 调用） |
| --- | --- | --- | --- |
| 非分页池内建 MDL（`state=2`，`MDL_SOURCE_IS_NONPAGED_POOL=0x4`） | **仍 fail-closed**：`BugCheckOnFailure=FALSE` 返回 NULL，`TRUE` 返回 `-1` fault（官方禁止对非分页池 MDL 再做内核态映射） | **仍 `-1` fault**（官方禁止对非分页池 MDL 解映射） | 允许（只释放 MDL 块，不动缓冲） |
| 驱动 `IoAllocateMdl` 但未 build 的 MDL（`state=1`） | **`-1` 或 NULL fail-closed**（不伪造已锁定页映射） | `-1` fault | 允许 |
| **模型/runner 为直接 I/O 创建的锁定 IRP 缓冲 MDL**（新 trailer `state` 标记 `3=未映射` / `4=已映射`，`MDL_PAGES_LOCKED=0x2` 置位，`MDL_SOURCE_IS_NONPAGED_POOL` 清除，`linked_irp` = 所属 runner IRP） | **仅对此类执行真实 backing alias 映射**（见 §5–§6 规则） | **仅对已映射（`state=4`）且精确配对 `BaseAddress` 的此类执行真实解映射** | **拒绝（`-1` fault）**：这是 runner（相当于 I/O 管理器）提供的 IRP MDL，真实 Windows 驱动也不应释放由 I/O 管理器在 IRP 中传入的 MDL；统一由 runner 在 IRP 收尾时释放 |

这样分流后：
- 非分页池 MDL 继续走阶段一已经自洽的内联 `MmGetSystemAddressForMdlSafe` 路径；
- `MmGetSystemAddressForMdlSafe` 对 `state=3`（未映射、无 `MDL_SOURCE_IS_NONPAGED_POOL`、无 `MDL_MAPPED_TO_SYSTEM_VA`）的内联分支会自然调用 `MmMapLockedPagesSpecifyCache(KernelMode, MmCached, NULL, FALSE, Priority)`（其中 `Priority` 由调用方宏参数给出，WDK 非安全宏 `MmGetSystemAddressForMdl` 内联体见 `wdm.h:30224` 同样检查这两个标志位），首次调用时落入真实映射分支并置 `MDL_MAPPED_TO_SYSTEM_VA`，后续再次调用直接走内联返回 `MappedSystemVa` 而不再进 map shim——与真实 Windows 内联语义**逐字一致**。

## 4. MDL 映射状态机与 trailer 字段复用（context ABI 32 与 trailer 32B 尺寸都不变）

现有 `driver_compat_windows_driver_context_t` 保持 `sizeof == 32648` 不动、`abi_version = 32U` 不动；现有私有 trailer 仍保持 **32 字节**（位于 guest 可见 `Size` 之外，故 guest 可见 MDL 布局也不变）：

trailer 32 字节布局（复用 `92588675` 字段，`state` 扩展枚举值）：
- `+0` u32 magic `0x544C444DU`（不变）
- `+4` u32 `state`：既有 `1`（驱动 `IoAllocateMdl` 未 build）、`2`（非分页池已 build）；**新增** `3`（runner IRP 锁定缓冲未映射）、`4`（runner IRP 锁定缓冲已映射到系统别名 VA）
- `+8` u64 `linked_irp`：驱动 `IoAllocateMdl` 链接时为其 IRP；runner MDL 恒为所属 runner IRP guest 地址（用于校验映射生命周期绑定到当前活跃 IRP）
- `+16` u64 `orig_vaddr`：描述缓冲起始虚拟地址（`StartVa + ByteOffset`）
- `+24` u32 `orig_byte_count`、`+28` u32 `mdl_bytes`（不变）

状态迁移（所有迁移前必须过 `windows_mdl_load_live` 与头字段未篡改校验；建议把 `state` 白名单从 `{1,2}` 扩为 `{1,2,3,4}` 并在 `load_live` 中校验 `state` 与 `MdlFlags` 的一致性）：
- `state=3`（未映射）：
  - guest 头特征：`MdlFlags` 含 `MDL_PAGES_LOCKED(0x2)`、**不含** `MDL_SOURCE_IS_NONPAGED_POOL(0x4)` 与 `MDL_MAPPED_TO_SYSTEM_VA(0x1)`，`MappedSystemVa == 0`。
  - `MmMapLockedPagesSpecifyCache` 成功 -> 写 guest 头：`MappedSystemVa = alias_base + ByteOffset`，`MdlFlags |= MDL_MAPPED_TO_SYSTEM_VA(0x1)`（保留 `0x2`）；写 trailer `state = 4`。
- `state=4`（已映射）：
  - guest 头特征：`MDL_PAGES_LOCKED` 与 `MDL_MAPPED_TO_SYSTEM_VA` 均置位，`MappedSystemVa == alias_base + ByteOffset != 0`（且 `alias_base` 必须真实存在于宿主 `instance->alias_regions` 表中且其 `backing_offset` 与 MDL 缓冲 backing 匹配）。
  - `MmUnmapLockedPages` 成功 -> 调用 `backing_alias_remove` 移除 VMA 后，写 guest 头：清 `MDL_MAPPED_TO_SYSTEM_VA` 位（保留 `MDL_PAGES_LOCKED`），`MappedSystemVa = 0`；写 trailer `state = 3`。
  - **无需在 trailer 存 `alias_base` 或 `map_span`**：因为 `MmMapLockedPagesSpecifyCache` 的返回值就是 `MappedSystemVa = alias_base + ByteOffset`（WDK SAL `_Post_writable_byte_size_` 证实返回值即 `MappedSystemVa`），而 `ByteOffset` 已由 `load_live` 验证等于 `orig_vaddr & 0xFFF`，所以解映射时 `alias_base = BaseAddress - ByteOffset` 精确还原安装时的 `alias_regions[i].guest_base`（Host 几何验证已实证该往返）。
- 非法迁移一律 `-1` fault 且不改状态：对 `state=4` 再次调用 map（官方禁止双系统映射；内联 `MmGetSystemAddressForMdlSafe` 也不会触发）、对 `state=3` 调用 unmap（double-unmap）、`BaseAddress != MappedSystemVa`（用错基址，例如传了 `StartVa` 或随意内部指针而非 map 返回地址）——全部 fail-closed。

**归属 IRP 活跃性校验（防止脱离 dispatch 使用或伪造映射生命周期）**：映射与解映射 hostcall 通过既有 `driver_compat_windows_shim_call_context_t`（其 `operation_context` 在 dispatch 期间指向 `driver_compat_windows_io_context_t`）读取活跃 I/O 上下文。现有 `io_context` 已含 `magic`（`DRIVER_COMPAT_WINDOWS_IO_CONTEXT_MAGIC`）、`irp_address`、`active`、`completed`（已在 `shims.h` 与 `shim_io_complete_request` 中使用，结构未改）：
- 要求 `operation_context` 为合法 `io_context`、`magic` 匹配、`active != 0`、`completed == 0`，且 `io->irp_address == trailer.linked_irp`（MDL 必须属于当前正在 dispatch 的这个 IRP）。
- 这保证驱动不能在一个 dispatch 里拿另一个 IRP 的 MDL 来映射，也不能在 IRP 已完成后再映射/解映射。**不需要在 context 结构体里加任何字段**。

## 5. 页跨度几何与 DBT wrapper 精确约束（Host 已实证）

`backing_alias_install`（`def60b92`）有两条硬约束，直接决定哪些 MDL 能被别名映射：
1. `backing_offset` 必须**精确等于**某个 live `heap_allocations[i].guest_offset`（块基址，不接受内部偏移）；
2. `size <= allocation->size`（且 `guest_base` 必须 4096 页对齐）。

对任意 MDL：若 `StartVa = VirtualAddress & ~0xFFF`，需要建立别名的 backing 起始是 **`StartVa`（页对齐）**，要映射的字节跨度是 **`map_span = page_count * 4096`**（其中 `page_count = ((ByteOffset + ByteCount + 4095) >> 12)`，`ByteOffset = VirtualAddress & 0xFFF`）。
- 由于普通 `ExAllocatePool` 池块通常**不是 4096 页对齐**（只 16 对齐）且大小不取页整数倍，对任意驱动 `IoAllocateMdl(buf + k, len)` 得到的 `StartVa` 往往不是 `heap_allocations` 块基址、`map_span` 也往往超出块大小——**所以不能给任意驱动自建 MDL 做通用 `MmMapLockedPagesSpecifyCache` 映射**。强行映射就必须放宽 wrapper 的精确基址约束或篡改 `StartVa`（都会变成伪映射）。本设计明确不做这件事。
- 对 **runner 为直接 I/O 分配的可分页跨度 backing 块**，只要保证 backing 块本身 **基址 4096 页对齐、大小 `allocation->size` 为 4096 整数倍且 `>= map_span`**，就有 `StartVa == backing_offset == allocation->guest_offset` 且 `map_span <= allocation->size` 天然成立。取 `ByteOffset` 非零时，映射安装在高 VA `alias_base`（4096 页对齐）后，`MappedSystemVa = alias_base + ByteOffset` 的低 12 位恰好等于原 `VirtualAddress` 的低 12 位（满足 MS Learn “base address has the same offset as the virtual address in the MDL”），且 `[MappedSystemVa, MappedSystemVa + ByteCount)` 完整落在已映射区间 `[alias_base, alias_base + map_span)` 内。

**已通过的 Host 几何验证（纯 Host、0 QEMU、不改生产代码）**：
验证程序直接编译链接 wrapper 分支的 `driver_compat_dbt.c`（仅调用公开 DBT 函数）实测以下不变量（日志与源码归档在 `docs/evidence/mdl-enablement-design/`）：
1. 用 `ByteOffset = 0x120`（非页对齐偏移）、`ByteCount = 0x2F50`（跨 4 页，`map_span = 16384`）对同一 backing 连续做 **3 轮 map → 写 `MappedSystemVa` 立即在原低 VA 读到同值 → `backing_alias_remove(BaseAddress - ByteOffset)` 解映射**：每轮往返后 `alias_region_count` 归零、backing 字节内容完整保留（未清零）、`heap_allocation_count` 全程不变（无池块泄漏），且支持**同一 VA 地址重复 map/unmap 复用**。
2. `MdlMappingNoWrite` 用 `permissions = MEMORY_READ` 安装时：映射 VA 的 `copy_to` 写失败、`range_accessible(WRITE)` 为假、`READ` 正常，解映射后干净移除（与 `MdlMappingNoWrite` 官方只读语义对应）。
3. `map_span > allocation->size`（超出 backing 块大小）被 `backing_alias_install` 拒绝（返回非 0）。
4. 全部解映射后释放 backing 池块成功，最终 `heap_allocation_count == 0` 且 `alias_region_count == 0`。

### 5.1 `MdlMappingNoWrite` / `MdlMappingNoExecute` 标志的落地机制

- **`MdlMappingNoWrite`**：直接映射为 DBT alias `permissions = DRIVER_COMPAT_X64_MEMORY_READ`（不带 WRITE）。DBT 在 `guest_memory_range_ok`/`alias_region_for_access` 中对 guest 指令 store 和宿主 `guest_copy_to` 都要求 WRITE 权限，因此只读保护在 guest 指令与宿主拷贝两条路径上都被强制（wrapper Host 测试与本次几何测试已验证）；解映射不需要写权限（`backing_alias_remove` 只操作 `alias_regions` 表项），只读映射照样能干净 unmap。
- **`MdlMappingNoExecute`（含 `POOL_NX_OPTIN_AUTO` 宏自动 OR 的 `MdlMappingNoExecute`）**：DBT guest 的 `rip` 字段是 **`uint32_t`**（`driver_compat_dbt.h:228`），取指与分支目标校验要求命中 `boundary_get` 指令边界位（`driver_compat_dbt.c:1984-1990`，`boundary_get` 同时检查 `(offset >> 3) < boundary_capacity`，调用点如 `:5567`、`:7847`）。高 VA 别名（`> 4GB`）既超出 32 位 RIP 表示范围，也未在任何低地址指令边界位图中置位，因此** guest 无法跳转到高 VA 数据映射区执行代码**。`MdlMappingNoExecute` 在该地址模型下由现有取指边界结构天然满足，不需要新增 PTE 权限位（启用阶段 Host 测试仍应加一条跳转到映射 VA 的负测实证拒绝）。
- **`ExDefaultMdlProtection` 导入**：静态扫描 485 个宿主 AMD64 `.sys` 中导入它的驱动数为 **0**。启用实现仍应在 fixture 构建审计中确认目标 fixture/驱动不引入该数据符号导入（`0 unsupported` 检查会拦截）。

## 6. `KernelMode` `MmMapLockedPagesSpecifyCache` 启用后的精确参数与失败表

参数读取保持 `windows_argument`（`RCX`/`RDX`/`R8`/`R9`/`[RSP+0x28]`/`[RSP+0x30]`），`IRQL <= DISPATCH_LEVEL(2)`：
- `AccessMode`：仅 `KernelMode(0)` 进入真实映射分支；`UserMode(1)` 与其他非法值一律 `-1`（`UserMode` 永远 fail-closed）。
- `CacheType`：合法枚举 `< 6`（`MmMaximumCacheType=6`）。DBT 平坦私有 RAM 无缓存别名缓存属性切换机制，沿用官方“页面已有缓存类型时 `CacheType` 参数被忽略”的 Remarks 语义（模型缓冲均为普通 RAM 别名，不模拟 MMIO 缓存类型变更——在报告中明写模型边界，不声称改变缓存类型）。
- `Priority`：低 16 位仅允许 `0`（`LowPagePriority`）、`16`（`NormalPagePriority`）、`32`（`HighPagePriority`）；允许 OR `MdlMappingNoWrite`/`MdlMappingNoExecute`；优先级只作为合法枚举记录/接受，模型不模拟 PTE 稀缺时的优先级差异（fail-closed 资源耗尽不区分优先级，写明模型边界）。

结果与错误形状表：

| 场景 | `MmMapLockedPagesSpecifyCache` 行为 |
| --- | --- |
| 合法 `state=3` runner IRP MDL + 属主 IRP 为当前活跃未完成的 `io_context` + IRQL ≤ 2 + 参数合法，且 `backing_alias_install` 成功 | 安装别名（权限按 `MdlMappingNoWrite` 映射），写 `MappedSystemVa`/`MdlFlags`/`state=4`，**返回 `MappedSystemVa`**（非 NULL） |
| 合法 `state=3` 但映射资源/窗口/容量耗尽（或 `map_span > allocation->size`） | `BugCheckOnFailure == FALSE` -> **返回 NULL**（官方失败契约），MDL 保持 `state=3` 未映射不变；`BugCheckOnFailure != 0` -> **`-1` guest hostcall fault**（替代官方 bugcheck，不崩宿主） |
| 非分页池 MDL（`MDL_SOURCE_IS_NONPAGED_POOL` 置位，官方禁止内核态重映射） | 按官方“不可映射/非法”fail-closed：建议统一 `-1` fault（模型可检测的程序契约违规）或 `BugCheckOnFailure=FALSE` 时 NULL——**二选一并固定写入启用阶段测试**（本设计建议 `-1` fault 以便立即暴露驱动违规，避免驱动把“非法重映射”当低内存 NULL 重试） |
| `state=1` 未 build 驱动 MDL、非模型 MDL、已映射（`state=4`）重复 map、不属于当前活跃 `io_context` 的 MDL、IRQL 超限、参数越界 | `-1` guest hostcall fault（fail-closed） |
| `UserMode` 任何情况 | **`-1` guest hostcall fault**（官方失败应抛 SEH 而非返回 NULL；模型不注入伪 SEH、不返回 NULL） |

## 7. 高 VA 窗口分配与防冲突（关键地址空间核对）

现有模型已占用的特殊 guest 虚拟基址（来自源码常量核对）：
- MMIO 窗口基址：`DRIVER_COMPAT_WINDOWS_MMIO_GUEST_BASE = 0xFFFF800000000000ULL`（`driver_compat_windows_shims.h:44`）
- DMA 窗口基址：`DRIVER_COMPAT_WINDOWS_DMA_GUEST_BASE = 0xFFFF700000000000ULL`（`driver_compat_windows_shims.h:53`）
- runner block 窗口基址：`DRIVER_COMPAT_RUNNER_BLOCK_GUEST_BASE = 0xFFFF680000000000ULL`（`driver_compat_windows_runner.c:85`）
- 共享 data 段基址：`DRIVER_COMPAT_WINDOWS_DATA_GUEST_BASE = 0x180000000ULL`（`driver_compat_windows_pe.h:17`，低地址 6GB 区域）

**注意事项（避免照抄单测常量）**：DBT wrapper 单元测试用了 `0xFFFF800000400000` 作为纯单元测试常量，该测试实例未安装 MMIO，所以没有冲突；**`0xFFFF8000...` 在 OS 模型中是 MMIO 基址家族，绝不可用作 OS MDL 映射窗口**。

本设计建议的 MDL 系统映射专用窗口：
- 起点 **`0xFFFF900000000000ULL`**，大小 **1 GiB（`0x40000000`）**，即半开区间 `[0xFFFF900000000000, 0xFFFF900040000000)`。
- 两端均满足 **x64 canonical48**：高 16 位（bits 48..63）均为 `0xFFFF` 且 bit 47 = 1（起点 `0x...9000...` 高字组 `0x9000` bit15=1，终点 `0x...90004000...` 同高字组）。
- 距 MMIO 基址（`0xFFFF8000...`）与 DMA 基址（`0xFFFF7000...`）各 **8 TiB**；MMIO/DMA 的已安装映射都是有限页数的小窗口（受 `MMIO_MAPPING_MAX`/DMA 页配额约束），不可能延伸 8 TiB；同时每次 `backing_alias_install` 内部仍会执行 `guest_range_overlaps_mmio`、`guest_range_overlaps_dma`、`guest_range_overlaps_alias` 三重运行时重叠拒绝作为硬兜底。
- **槽位分配不存 context 字段**：每次 `MmMapLockedPagesSpecifyCache` 时由宿主 shim 扫描 `instance->alias_regions`（宿主拥有的 DBT 表），在该 1 GiB 窗口内按 4096 页对齐找出**最低未被占用的 `map_span` 连续区间**（区间重叠检查直接对 `alias_regions` 中各 `guest_base`/`size` 做有界扫描；alias 数量受 `DRIVER_COMPAT_X64_ALIAS_REGION_MAX` 限制）。映射成功后该区间即被 `alias_regions` 占用，解映射后自动空出可被后续映射复用——**无需 bump 游标字段、不破坏 context ABI 32**，且天然不怕 ABA/复用冲突。模型再额外限制单实例同时由 MDL 映射占用的槽位数（例如 ≤64，超出按资源耗尽返回 NULL）便于泄漏检查。

## 8. Runner 侧直接 I/O backing 与 MDL 构建（现有公开 API 即可，不改 DBT、不改 context）

### 8.1 如何分配“4096 页对齐、大小为 4096 整数倍”的 backing 池块

**方案 A（零新增 DBT 函数，直接复用 `def60b92` 与现有公开 API）**——已在 §5 的 Host 几何测试里实际跑通验证：
1. `span_bytes = (byte_count + 4095) & ~4095`（要求 `byte_count != 0 && byte_count <= 1 MiB` 模型上限；`span_bytes` 为 4096 倍数，故也是 16 倍数）。
2. 在 §7 窗口内选定一个空闲 4096 对齐临时 `scratch_va`（`size = span_bytes`），调用既有公开 `driver_compat_x64_guest_heap_alloc_alias_at(span_bytes, scratch_va, READ|WRITE, 4096, &out)`：
   - 其内部调用 `guest_heap_alloc_for_state` 并传入 `alignment = 4096` -> backing 块基址 `guest_offset` 是 **4096 页对齐**；
   - `allocation->size = (span_bytes + 15) & ~15 = span_bytes`（因为 `span_bytes` 是 4096 倍数）-> **精确页倍数**。
3. 紧接着调用已批准的 `driver_compat_x64_guest_backing_alias_remove(instance, scratch_va)`：
   - 移除 `scratch_va` 的初始临时 alias，**保留 backing 池块**（`alias_region_count` 净变化为 0，backing 块仍在 `heap_allocations` 中，基址页对齐、大小 `span_bytes`）。
4. 此时得到一个无别名挂载的、页对齐页整数倍的独立 backing 池块，可随后被 `MmMapLockedPagesSpecifyCache` 通过 `backing_alias_install` 自由建立/移除映射。
   - 备注：此过程 `alias_ever_mapped` 会被置 1（高 VA 别名模型固有代价：native/JIT 块禁用、走解释器）。若未来 deepseek 希望省去临时 alias 步骤，也可选**方案 B**：再补一个 ~15 行的 DBT 公开包装 `guest_heap_alloc_aligned` 直接调 `guest_heap_alloc_for_state(..., alignment=4096, ...)`（同样只改 `driver_compat_dbt.h/.c`，需另行报批）。本设计默认用**方案 A**，不额外申请 DBT 改动。

### 8.2 runner 构造 `Irp->MdlAddress` 的字段与配对规则（`state=3`）

IRP 本身沿用现有 `0xD0` 字节头 + 紧随其后 `0x48` 字节单 stack（合计 `0x118` 池块），保持 `validate_dispatch_request` 的 `Type=6`、`Size=0xD0`、`StackCount=1`、`CurrentLocation=1`、`CurrentStackLocation = irp + 0xD0`、`RequestorMode` 等不变量检查。仅缓冲区描述部分按方法构造：
- 构造主体放在 `shims.c` 新增内部/导出 C 辅助函数（如 `driver_compat_windows_shim_build_direct_io_irp_ex(...)`），**保留旧 `driver_compat_windows_shim_prepare_dispatch_irp` 原签名原行为不变**作为包装/原路径（比修改旧函数签名更稳，现有 Host 测试与调用点零改动）。
- runner MDL 块用 `driver_compat_x64_guest_heap_alloc_tagged_quiescent` 分配（复用 `WINDOWS_MDL_POOL_TAG` 与同一 header/trailer 填充辅助函数，保证 `windows_mdl_load_live` 识别一致），字段：
  - `Next = NULL`（单缓冲 MDL，非链式；如未来支持链再单独设计），`Size = 48 + pages*8`（`pages` 按 `ByteOffset=0` 或实际偏移计算）
  - `MdlFlags = MDL_PAGES_LOCKED(0x2)`（**不**置 `MDL_SOURCE_IS_NONPAGED_POOL`），`Process = NULL`（模型无 EPROCESS 指针；官方 `Process` 字段对部分 MDL 由 I/O 管理器填写，模型边界明写）
  - `MappedSystemVa = NULL`（初始未映射，`state=3`），`StartVa = backing_base`（页对齐）、`ByteOffset = 0`（runner backing 整块作为第二缓冲，简化对齐；若设非零 `ByteOffset` 同样按 §5 公式成立）、`ByteCount = byte_count`（对 IOCTL 直接方法官方值为 `OutputBufferLength`）
  - trailer：`state = 3`、`linked_irp = irp_address`、记录 `orig_vaddr = StartVa + ByteOffset`、`orig_byte_count = byte_count`；PFN 数组保持 0（同阶段一边界，不做 PFN DMA）。
- `Irp->MdlAddress`（`irp + 0x08`）写入该 MDL 地址；驱动在 dispatch 期间可以读 `Irp->MdlAddress->ByteCount`、`ByteOffset`、`MdlFlags`（`MDL_PAGES_LOCKED` 为真）、`StartVa`，并可调用 `MmGetSystemAddressForMdlSafe` / `MmMapLockedPagesSpecifyCache` / `MmUnmapLockedPages`。
- 同步模型约束保持：dispatch 必须同步完成（`STATUS_PENDING` 继续拒绝），驱动不得把 MDL/映射跨 IRP 保留。驱动若调用 `IoFreeMdl` 试图释放 runner 提供的 IRP MDL 会被拒绝（`state=3/4` 所有者标记拒绝 guest `IoFreeMdl`），从模型上杜绝中途释放导致 runner 收尾悬空。

## 9. `METHOD_IN_DIRECT` / `METHOD_OUT_DIRECT` 与 direct READ/WRITE 数据面配对设计

### 9.1 IOCTL `METHOD_IN_DIRECT(1)` 与 `METHOD_OUT_DIRECT(2)`（依据官方 `buffer-descriptions`）

| 项目 | `METHOD_IN_DIRECT(1)` | `METHOD_OUT_DIRECT(2)` |
| --- | --- | --- |
| `Irp->AssociatedIrp.SystemBuffer`（`irp+0x18`） | 第一个（输入）缓冲地址，大小 `InputBufferLength`（`ib`）。行为与既有 buffered 输入缓冲一致：调用方缓冲映射/池拷贝给驱动直接读；若 `ib == 0` 允许 `SystemBuffer == 0`（非零长度时非零、可读写且不重叠 IRP/stack/对象头） | 同左（第一个输入缓冲，`InputBufferLength`） |
| `Irp->MdlAddress`（`irp+0x08`） | 指向 `state=3` 锁定 MDL，描述**第二个缓冲**，大小 **`OutputBufferLength`（`ob`）** | 同左，大小 `ob` |
| 第二缓冲数据方向 | **驱动从 MDL 缓冲读数据（输入给驱动）**：dispatch 前 runner 把调用方提供的第二缓冲输入字节（长度 `ob`）拷入 backing 池块（backing 整块已清零后拷贝 `ob` 字节） | **驱动向 MDL 缓冲写数据（输出给调用方）**：dispatch 前 backing 已零初始化；dispatch 完成后由 runner 拷回 |
| dispatch 后 copy-back | 第二缓冲为输入给驱动，**不做 MDL 第二缓冲 copy-back**（若 `Information` 按驱动返回字节数记录，仍受 `information_limit` 约束；本切片建议 `information_limit = ob`，与 MDL 缓冲大小上限一致并在 Host 测试中固定） | 若 `NT_SUCCESS`（沿用 runner 现有 buffered 成功判定语义，`io_status` 非失败状态）且 `Information <= ob`：runner 从 backing 池块拷回 **`Information`** 字节到调用方输出缓冲；失败状态不拷回（`IO_STATUS_BLOCK` 官方失败时 `Information` 为 0 的规则由模型收尾遵守——可在 `shim_io_complete_request` 已有限制基础上由 runner 收尾判断） |
| `information_limit` | `ob`（`OutputBufferLength` 是 MDL 缓冲大小，官方 `IO_STATUS_BLOCK` 成功传输字节数不超过缓冲容量；现有 `shim_io_complete_request` 自动拒绝 `information > information_limit`） | 同左：`ob`（复用现有 `information_limit` 强制校验，零新增检查逻辑） |

说明（避免与“伪 MDL”混淆）：这里的拷贝**只发生在 runner 的 IPC/调用方数据面边界**（调用方能力缓冲 ↔ runner 为本次 I/O 分配的 backing 池块），而驱动在整个 dispatch 期间访问的 `MappedSystemVa` 通过 DBT alias 直接指向**同一个 backing 池块**——没有任何“映射时换另一个缓冲”的伪映射，驱动写入 `MappedSystemVa` 的字节就是 runner 拷回给调用方的字节，数据一致性真实。

### 9.2 直接 `IRP_MJ_READ(3)` / `IRP_MJ_WRITE(4)`（可选纳入同一审批包）

- 现有 `prepare_dispatch_irp`/`validate_dispatch_request` 对 READ/WRITE 强制使用 `SystemBuffer`（buffered 模式）。为避免悄悄改变既有调用方，**新增显式 runner 入口参数或并列新函数指定 `direct_io_mode`**，不改动旧调用默认行为（旧 `run_request` 路径与 Host 测试原样 PASS）。
- 直接 READ：`Irp->MdlAddress` 描述驱动要写入的读目标缓冲（长度 `Parameters.Read.Length` = `ob`/length），`SystemBuffer`（buffered 字段）在 direct READ 下按 NT 规则置 **0**（真实 Windows direct I/O `Irp->AssociatedIrp.SystemBuffer` 为 NULL，`MdlAddress` 承载数据缓冲——启用阶段以官方 `IRP_MJ_READ`/`IRP` 文档复核后写入测试）。驱动写 `MappedSystemVa` -> runner 在成功完成后拷回 `min(Information, length)`（或 `Information` 且 `Information <= length`）字节给调用方读缓冲。
- 直接 WRITE：`MdlAddress` 描述驱动读取的源缓冲，runner dispatch 前拷入输入字节，`SystemBuffer` 为 0；驱动读后无需 copy-back，`Information` 为写入字节数（`<= length`）。
- **设备缓冲标志一致性**：`DEVICE_OBJECT.Flags` 的 `DO_DIRECT_IO`/`DO_BUFFERED_IO` 互斥语义（`driver` 在 `DriverEntry` 中设置标志、IRP 构造方法与设备标志匹配）若纳入切片，需在 `validate_dispatch_request` 中校验 IRP 传输方式与设备标志不矛盾；若首版为缩小范围，明确只支持 IOCTL `METHOD_IN_DIRECT`/`OUT_DIRECT`（由 IOCTL 编码 method 字段直接指定、官方明确独立于 `DO_*` 标志——`METHOD_IN_DIRECT/OUT_DIRECT` 本身在 IOCTL 码里显式指定传输方法，天然不需要设备 `DO_DIRECT_IO` 标志！）。因此**建议首个直接 I/O 启用切片优先只做 IOCTL `METHOD_IN_DIRECT`/`OUT_DIRECT`**，把 direct READ/WRITE 留到下一步单独审批，范围最小、官方边界最清晰。

### 9.3 Runner 收尾（成功与失败/异常统一清理，不依赖 guest MDL 字段）

同步 dispatch 的 runner 函数在整个调用期间在其 **C 栈局部变量**中保存本次直接 I/O 的所有权三元组 `{backing_addr, runner_mdl_addr, caller_out_ptr/cap}`（无需任何 context 字段或跨请求持久状态）：
1. **移除残留别名映射（按宿主 DBT 表反查，不信 guest 字段）**：循环扫描宿主 `instance->alias_regions`，凡 `region->backing_offset == (uint32_t)backing_addr` 且 `!region->shared_host_base` 的非共享别名一律调用 `driver_compat_x64_guest_backing_alias_remove(instance, region->guest_base)` 移除（每次移除后重新从索引 0 扫，直到没有指向该 backing 的别名；次数受 backing 页数与 alias 上限约束）。即使 guest 在返回前没有调用 `MmUnmapLockedPages`（驱动违规或提前 return），或篡改了 MDL `MappedSystemVa`，也能精确清掉全部残留 VMA。
2. **copy-back（如适用）**：对 `METHOD_OUT_DIRECT` 且成功完成且 `Information <= ob`，从 backing 池块把 `Information` 字节拷回调用方输出缓冲（在释放 backing 之前完成）。
3. **释放 runner MDL 块并清 IRP 链接**：把 IRP `+0x08` 写 0（在 IRP 块仍存活可写时尽力执行），用 `driver_compat_x64_guest_heap_free_tagged_quiescent`（带 `WINDOWS_MDL_POOL_TAG`）释放 runner MDL 块。因第 1 步已解除所有别名，直接释放 MDL 结构块不触碰 backing；不调用 guest `IoFreeMdl` 路径，也不触发其拒绝 runner-owned MDL 的保护。
4. **释放 backing 池块**：用 `driver_compat_x64_guest_heap_free_quiescent`（或对应 tagged quiescent free）释放 backing 块。DBT `guest_heap_free_for_state` 自带“backing 仍有别名时拒绝释放”保护作为第二道保险。
- **状态一致性前置条件**：runner 调 `*_quiescent` 释放/移除包装时要求 `instance->state` 为 `HALTED`（模块 `ACTIVE` 边界 guest 通常处于 `HALTED`；若 runner 在 hostcall 上下文 `SERVICING_HOSTCALL` 中收尾，包装同样允许 `SERVICING_HOSTCALL`）。启用实现时在 runner 收尾函数开头按当前 `instance->state` 选择对应非 quiescent/quiescent 包装，确保两种状态都通过实测。
- **每次 dispatch 后的不变量（Host 必测）**：无论正常完成、IOCTL 返回错误 NTSTATUS、还是 guest fault/超预算中止，`inst->heap_allocation_count` 与 `inst->alias_region_count` 都精确回到 dispatch 前基线；连续跑数百次 IOCTL 循环零池块/别名累积。

## 10. Blocker 最小边界汇总（哪些本轮及可预见未来都不放开）

| Blocker | 最小边界处理 | 原因 |
| --- | --- | --- |
| 池 NonPaged vs Paged 元数据 | runner 直接 I/O backing 由模型自己以页对齐页倍数分配在 DBT 私有非分页堆中（DBT guest 私有堆本身不分页），NonPaged 属性**由构造保证**，无需给 `heap_allocations` 加字段；对任意驱动自调 `ExAllocatePool(PagedPool)` 后做 `MmBuildMdlForNonPagedPool` 仍保留阶段一已声明的“无法区分 Paged/NonPaged 分配类型”边界，不放宽不改 DBT 结构 | `heap_allocations` 只有 tag 无池类型；对模型自分配的 backing 不需要外部元数据即可证明非分页性 |
| `MmProbeAndLockPages` / `MmUnlockPages` | 继续不导出（静态缺失 84 不变） | 无用户进程页表/页锁定框架；只让 runner 在直接 I/O IRP 构造时写入模型标记的 `MDL_PAGES_LOCKED` |
| `UserMode` 映射与 `UserMode` SEH | `MmMapLockedPagesSpecifyCache` 的 `UserMode` 恒 `-1` fail-closed（不返回 NULL）；不开放映射到用户进程地址 | 需要真实用户进程 VA 空间、跨进程隔离、32 位进程地址范围兼容、失败 SEH 异常注入、用户态不可改 `NoWrite`/NX 保护——DBT guest 目前为单一扁平沙箱模型，伪造即伪兼容 |
| `METHOD_NEITHER(3)` | 继续在 IOCTL 入口 fail-closed 拒绝（即使未来放开 `1/2`，method mask 只扩为允许 `{0,1,2}` 显式拒绝 `3`） | 官方只给未验证 `Type3InputBuffer`/用户 VA 原始指针，无 `ProbeForRead/Write` 与 SEH 探针保护时驱动直接解引用用户指针会造成越界/伪造访问；不伪造 `SystemBuffer` 代替 `Type3InputBuffer` |
| 异步 `STATUS_PENDING` / 跨请求持有映射 | 继续拒绝（沿用 `shim_io_complete_request` 对 `STATUS_PENDING` 的拒绝） | 当前 runner 在 dispatch 返回后即释放 IRP/缓冲，若允许挂起 IRP 继续持有 MDL/backing 映射会变成 UAF；异步 I/O 需独立 IRP 生命周期表与取消/完成端口设计，不在本切片 |
| 跨驱动非缓冲 `IoCallDriver` 转发 / `IoBuildDeviceIoControlRequest` | 不在本切片开放（`IoCallDriver` 继续限 PnP） | 需要 IRP stack 递减、`CurrentLocation` 推进、下层完成回调/副本与 IRP 生命周期共享，超出最小启用面 |
| 基于 MDL PFN 的 DMA | 不支持（PFN 数组保持 0 并明确标注不可作物理/DMA 地址） | DBT 平坦 guest 内存无 PFN 数据库；DMA 需走既有受控 DMA region/IOVA 路径，不从 MDL PFN 伪造总线地址 |

## 11. 获批启用后的代码改动面预估（供 deepseek 预审范围，当前未实施）

启用阶段（仅在 G0–G6 满足并获批后）计划改动：
- `kernel/user/driver_compat_windows_shims.h`：新增少量内部 C 辅助函数声明（不改 context 结构体、不改 `abi_version`、不改 Wire RPC）；若扩展 shim 表**不需要**新增导出（`IoAllocateMdl`/`IoFreeMdl`/`MmBuildMdlForNonPagedPool`/`MmMapLockedPagesSpecifyCache`/`MmUnmapLockedPages` 已在 `92588675` 导出，导出数仍 111；`IoBuildDeviceIoControlRequest` 等仍不导出）。
- `kernel/user/driver_compat_windows_shims.c`：
  - trailer `state` 白名单扩 `{1,2,3,4}` 并校验与 `MdlFlags` 对应关系；给 trailer 增加 owner 区分（复用 `state` 高字节或独立保留位，trailer 仍 32B）使 guest `IoFreeMdl` 拒绝 runner-owned MDL（`state=3/4`），`MmMap...`/`MmUnmap...` 放行 `state=3/4`；
  - `shim_mm_map_locked_pages_specify_cache` 增加 `KernelMode` 对 `state=3` 的真实 `backing_alias_install` 映射分支（§7 窗口找空闲区间 + §6 失败表），非分页/未 build/其他 MDL 仍 fail-closed；
  - `shim_mm_unmap_locked_pages` 增加 `state=4` 且精确 `BaseAddress` 匹配的 `backing_alias_remove` 分支，其余仍 `-1`；
  - 新增并列的 direct IOCTL IRP 构造/收尾辅助函数（保留旧 `prepare_dispatch_irp` 原签名）。
- `driver_compat_windows_runner.c`（endpoint IOCTL 路径）与 `driver_compat_windows_module.c`（如 `module_dispatch` 需要支持 `method` 透传的新并列入口）：仅在获批后接入 direct IOCTL 数据面与 runner 栈上收尾清理；旧 buffered 调用路径完全不变。
- `driver_compat_dbt.c`/`.h`：**方案 A 下零新增改动**（直接用已批准 `def60b92`）；`kernel/src/`、Wire RPC、W3 零改动。
- DBT 的 `alias_ever_mapped` 一旦因 MDL 映射置 1，该镜像代 native/JIT 块保持禁用（走解释器）——这是 deepseek `023` 已确认记录的性能副作用；启用阶段 OS 测试需关注单 IOCTL 往返时延（受控 `map_span <= 1MiB`、映射次数少，预期在现有 TCG 窗口内可完成，若出现负载超时按既有 240s 重跑流程处理并如实记录）。

## 12. 获批后的验证计划（当前未运行）

1. **Host 测试（启用实现后）**：
   - MDL map/unmap 状态机正/负：`state=3 → map → state=4 → unmap → state=3` 多次循环；`MappedSystemVa` 写穿透到 backing 与 copy-back 数据端到端一致；`MdlMappingNoWrite` 映射下 guest `mov [rcx],rax` 写映射 VA 触发写 fault；double-map、double-unmap、错 `BaseAddress`、非当前 `io_context` IRP、`IoFreeMdl` 释放 runner MDL、`UserMode`、非分页 MDL 重 map/unmap 全部 `-1` fault 且无状态破坏。
   - Runner 收尾韧性：驱动不 unmap 直接返回（遗留已映射 `state=4`）、驱动把 `Irp->MdlAddress` 改掉或把 MDL `MappedSystemVa` 改坏后完成、IOCTL 返回失败 NTSTATUS、guest fault 中止——四种情况下 runner 收尾都把 `heap_allocation_count` 与 `alias_region_count` 恢复到精确基线，无 backing 泄漏、无悬空 alias。
   - 跳跃到映射高 VA 执行代码负测（实证 `boundary_get`/32 位 RIP 拒绝取指）。
   - 旧 17 个 Windows Host 套件 + DBT Host 套件全部原样 PASS。
2. **OS QEMU（仅在 QEMU 放行窗口串行执行）**：
   - 新增直接 IOCTL fixture 正负门禁：`METHOD_IN_DIRECT`（驱动从 `MmGetSystemAddressForMdlSafe(Irp->MdlAddress)` 读入数据并校验内容，验证输入拷贝真实）、`METHOD_OUT_DIRECT`（驱动通过 `MappedSystemVa` 写输出模式，客户端核对拷回字节数与内容）、`MmUnmapLockedPages` 显式解映射后再返回与留给 runner 自动清理两种路径均 `orderly stop` 无泄漏、重启后复测。
   - 负门禁：对 runner MDL 调 `IoFreeMdl`、double-unmap、非分页 MDL 调 `MmUnmapLockedPages`、`METHOD_NEITHER` IOCTL 编码调用被入口拒绝等。
   - 全量回归：真实 `Null.sys`/`volume.sys`、阶段一 MDL 8 门禁、全部非 StorAHCI OS 交叉回归套件与全部 Host 套件；静态导入单独记录且不外推真实驱动可运行。

## 13. 证据索引（本轮离线设计验证）

归档目录：`docs/evidence/mdl-enablement-design/`（全部纯文本 `.log`/`.txt`/`.json`）：
- `geometry-test.log`：Host 几何验证运行完整 stdout/stderr（`exit=0`）。
- `geometry-test-source.c.txt`：被编译执行的 Host 验证 C 源码全文（便于审计它确实只调用公开 DBT API、无任何伪映射）。
- `geometry-build-info.json`：编译器、链接源（wrapper worktree `driver_compat_dbt.c`）、编译返回码与运行 `exit=0`、输入文件 SHA-256。
- `evidence-summary.json`：上述归档文件的精确字节数与 SHA-256 总清单。
