# Windows MDL 组设计/风险补充与第一阶段报告（对齐 `windows-next-shims-risk-audit.md` §4）

- 分支：`kimi/windows-mdl-r15`（worktree `C:\Users\scree\Desktop\os-kimi-win-r15`）
- 基线：`6e5eb91703ac7b733979f861163df1184eba69dd`（`windows-integration-r2` @ R14 合并后）
- 对应上游任务：deepseek `022`（MDL 组：先设计/风险评估，再按可行范围分步实现；QEMU 完全静默直到明确 `all-clear`）
- 前置文档：`docs/targets/windows-next-shims-risk-audit.md` §4（`MmMapLockedPagesSpecifyCache` 与 MDL）
- **当前验证边界（务必先读）**：
  - 本阶段**一次 QEMU 都没有启动**（全程保持 QEMU 静默）。下文 Host 证据来自宿主进程内模型调用与**仓库自带 DBT 解释器**执行自研非微软 fixture 代码，**不是 OS QEMU 运行证据**。
  - OS QEMU 客户端、配置与 8 门禁脚本（1 正 + 7 负）已编写完成，通过了 PowerShell AST 解析与客户端 Ring 3 交叉编译链接检查，但**尚未在 OS 内运行**，等 deepseek 明确 `all-clear` 后再执行并单独追加证据 commit。
  - 目标 NT `10.0.26100.9974` PDB/RSDS 布局仍为 **UNVERIFIED**（MDL 48B 字段偏移取自公开 WDK `km/wdm.h`，`_IRP.MdlAddress@0x08` 与仓库既有 `SystemBuffer@0x18`/`ThreadListEntry@0x20`/`IoStatus@0x30` 自洽并与仓库移植参考测量旁证一致）。
  - 不声称通用 MDL 映射、用户进程 MDL、DMA from MDL、非缓冲 I/O 或任意真实驱动完美兼容。

## 1. 与风险审计 §4 的对齐结论（为什么这样切分）

`windows-next-shims-risk-audit.md` §4 的核心警告是：
- “驱动拿到返回地址后会**直接读写**映射区……不能只返回一个临时缓冲区地址”；
- 必须维护 `MappedSystemVa`/`MdlFlags`、`ByteCount`/`ByteOffset` 边界、`MmUnmapLockedPages` 精确配对与生命周期；
- 建议 MDL 与非缓冲 IOCTL 绑定成组做，避免孤立映射 API。

本轮核对 Microsoft Learn 官方原文后发现一个决定架构的事实：**`MmBuildMdlForNonPagedPool` 构建的非分页池 MDL，其页面已经在系统地址空间中映射好了**，因此官方把对它再做内核态映射/解映射列为**非法操作**：

1. `MmBuildMdlForNonPagedPool` Remarks（Learn `nf-wdm-mmbuildmdlfornonpagedpool`）：
   - “Because the pages described by the MDL are already nonpageable and are already mapped to the system address space, drivers must not … create additional system-address-space mappings by using `MmMapLockedPagesSpecifyCache`.”
   - “Similarly, drivers must not … release the existing system-address-space mapping by using `MmUnmapLockedPages`. If a driver performs any of these illegal operations … the resulting behavior is undefined.”
   - “Passing an MDL built by `MmBuildMdlForNonPagedPool` to `MmGetSystemAddressForMdlSafe` … simply returns the starting virtual address of the buffer”。
2. `MmMapLockedPagesSpecifyCache` Remarks（Learn `nf-wdm-mmmaplockedpagesspecifycache`）再次强调：
   - “A driver must not try to create more than one system-address-space mapping for an MDL … a driver must not try to map this MDL into the system address space again by using `MmMapLockedPagesSpecifyCache` (although creating user-address-space mappings is allowed).”
   - 并指出 “Almost all drivers should use `KernelMode`” 访问 `MmGetSystemAddressForMdlSafe`；对非分页池 MDL 内核态访问应直接用内联 `MmGetSystemAddressForMdlSafe` / `MappedSystemVa`。
3. WDK `km/wdm.h:30180` 内联 `MmGetSystemAddressForMdlSafe` 体：
   - `if (Mdl->MdlFlags & (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL)) return Mdl->MappedSystemVa; else return MmMapLockedPagesSpecifyCache(Mdl, KernelMode, MmCached, NULL, FALSE, Priority);`

由此得出两条互不混淆的结论：

- **非分页池 MDL 闭环是真实且自洽的，不需要调用 `MmMapLockedPagesSpecifyCache`**：
  - 驱动自己用 `ExAllocatePool*` 分配非分页池缓冲（模型已有，真实池块在 guest 内存中）；
  - `IoAllocateMdl` 创建描述该缓冲的 48B MDL；
  - `MmBuildMdlForNonPagedPool` 置 `MDL_SOURCE_IS_NONPAGED_POOL` 并把 `MappedSystemVa` 设为 **`StartVa + ByteOffset`（即原 `VirtualAddress` 精确地址，含非页对齐偏移）**；
  - 驱动内联 `MmGetSystemAddressForMdlSafe` 直接返回 `MappedSystemVa`（**同一个 guest 池块 backing，无任何拷贝**），驱动读写它就是读写原池块（Host 测试和真实 guest fixture 代码都已用“通过返回指针写、原缓冲读立即一致”实测证明）；
  - 用完后 `IoFreeMdl` 只释放 MDL 自身池块，原缓冲池块继续存活、可继续读写、最终由驱动 `ExFreePool`。
- **通用 `MmMapLockedPagesSpecifyCache` 真实映射（新系统 VA 映射非 nonpaged-pool 锁定页、或 `UserMode` 映射到用户 VA）在本沙箱当前公开 API 下存在硬阻塞**（见 §6）：
  - 若为了“支持”它而调 `driver_compat_x64_guest_heap_alloc_alias_at` 返回新分配缓冲，再靠拷贝同步内容——返回的就不是 MDL 描述的页面，违反风险审计与 deepseek“不要写伪 MDL”的硬要求；
  - 若直接返回原 `VirtualAddress` 同时置 `MDL_MAPPED_TO_SYSTEM_VA`，又会与真实 Windows“新映射地址与原系统地址不同/映射状态与解映射配对”契约不符，并在 `MmUnmapLockedPages` 时无法正确解除映射而不破坏原池块。
  - 因此本轮对 `MmMapLockedPagesSpecifyCache` / `MmUnmapLockedPages` 采用**严格 fail-closed 导出**（官方失败形状，绝不返回伪映射地址或伪造解映射成功），并把所需的最小 DBT 共享别名钩子清单作为后续提案报告（§6）。**非缓冲 IRP/IOCTL 路径本轮不开放**（保持现有 `METHOD_BUFFERED` 与 SystemBuffer 路径不变）。

## 2. 官方契约核对表（WDK 10.0.26100.6584 `km/wdm.h` + Microsoft Learn）

| API | WDK 位置 / 原型参数（Win64 寄存器） | 官方 IRQL | MS Learn URL 与 `ms.date` | 官方关键语义要点 |
| --- | --- | --- | --- | --- |
| `IoAllocateMdl` | `wdm.h:33535`；`RCX`=VirtualAddress, `RDX`=Length(ULONG), `R8`=SecondaryBuffer(BOOLEAN 低 8 位), `R9`=ChargeQuota(BOOLEAN 低 8 位), 第 5 参 Irp 在 `[RSP+0x28]` | `<= DISPATCH_LEVEL` | `https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-ioallocatemdl`（`ms.date` `2018-04-30T00:00:00Z`） | 失败返回 NULL；`ChargeQuota` 驱动必须传 FALSE；`Irp` 为 NULL 时 `SecondaryBuffer` 必须为 FALSE；`SecondaryBuffer=FALSE` 更新 `Irp->MdlAddress` 指向新 MDL，`TRUE` 追加到 `Irp->MdlAddress` 链尾；只描述缓冲不读写缓冲内容 |
| `IoFreeMdl` | `nf-wdm-iofreemdl`（VOID，`RCX`=Mdl） | `<= DISPATCH_LEVEL` | `nf-wdm-iofreemdl`（`2018-04-30T00:00:00Z`） | 显式释放；**只释放指定 MDL，链上其他 MDL 必须各自单独 `IoFreeMdl`**；已锁定的物理页需先解锁（驱动责任）；非分页池内建 MDL 可直接 `IoFreeMdl` |
| `MmBuildMdlForNonPagedPool` | `wdm.h:29421`（VOID，`RCX`=Mdl） | `<= DISPATCH_LEVEL`（`_IRQL_requires_max_(DISPATCH_LEVEL)`） | `nf-wdm-mmbuildmdlfornonpagedpool`（`2018-04-30T00:00:00Z`） | 输入缓冲须在非分页系统内存/已锁物理内存（不可内核栈）；更新底层物理页；不置 `MDL_PAGES_LOCKED`；对非分页池 MDL 禁止再 lock/map system VA/unmap/unlock；`MmGetSystemAddressForMdlSafe` 返回缓冲起始 VA |
| `MmMapLockedPagesSpecifyCache` | `wdm.h:29633`；`RCX`=Mdl, `RDX`=AccessMode(KernelMode=0/UserMode=1), `R8`=CacheType, `R9`=RequestedAddress, `[RSP+0x28]`=BugCheckOnFailure, `[RSP+0x30]`=Priority | KernelMode `<= DISPATCH_LEVEL`；UserMode `<= APC_LEVEL` 且 `_Maybe_raises_SEH_exception_` | `nf-wdm-mmmaplockedpagesspecifycache`（`2022-12-13T00:00:00Z`） | 失败时 `KernelMode` 且 `BugCheckOnFailure=FALSE` 返回 NULL（`BugCheckOnFailure=TRUE` 则 bugcheck，官方又注明“Drivers must set this parameter to FALSE”）；`UserMode` 失败**抛 SEH 异常而非返回 NULL**；`UserMode` 映射总是不可执行；`Priority` 可 OR `MdlMappingNoWrite`/`MdlMappingNoExecute`；`CacheType` 在页面已有缓存类型时忽略；禁止对 MDL 建多个 system VA 映射 |
| `MmUnmapLockedPages` | `wdm.h:29696`（VOID；`RCX`=BaseAddress, `RDX`=Mdl） | 映射到系统空间 `<= DISPATCH_LEVEL`，否则 `<= APC_LEVEL`（用户映射还须原进程上下文） | `nf-wdm-mmunmaplockedpages`（`2018-04-30T00:00:00Z`） | 与 `MmMapLockedPages*` 映射配对解映射；非分页池 MDL 官方禁止调用 |

WDK 枚举/常量值核对（避免常见记错）：
- `MEMORY_CACHING_TYPE`（`wdm.h:24671-24680`）：`MmNonCached=0`、`MmCached=1`（`MmCached = TRUE`！不是 0）、`MmWriteCombined = MmFrameBufferCached = 2`、`MmHardwareCoherentCached=3`、`MmNonCachedUnordered=4`、`MmUSWCCached=5`、`MmMaximumCacheType=6`。模型校验 `CacheType < 6`。
- `MM_PAGE_PRIORITY`（`wdm.h:29607-29611`）：`LowPagePriority=0`、`NormalPagePriority=16`、`HighPagePriority=32`（不是 0/1/2！）。标志位：`MdlMappingNoWrite=0x80000000`、`MdlMappingNoExecute=0x40000000`、`MdlMappingWithGuardPtes=0x20000000`（模型只允许 `0x80000000|0x40000000` 两个标志位，`GuardPtes` 与未知位拒绝）。
- `KPROCESSOR_MODE`：`KernelMode=0`、`UserMode=1`（其余枚举值拒绝）。
- `MDL` `MdlFlags`（`wdm.h:18616-18634`）：`MDL_MAPPED_TO_SYSTEM_VA=0x0001`、`MDL_PAGES_LOCKED=0x0002`、`MDL_SOURCE_IS_NONPAGED_POOL=0x0004`、`MDL_ALLOCATED_FIXED_SIZE=0x0008`、`MDL_PARTIAL=0x0010`。

交叉参考（非契约替代，仅一致性核对）：ReactOS 公开源码 `ntoskrnl/mm/ARM3/mdlsup.c` 与 `ntoskrnl/io/iomgr/iomdl.c` 与上述官方契约一致：`MmBuildMdlForNonPagedPool` 设 `Process=NULL`、`MappedSystemVa=StartVa+ByteOffset`、`MdlFlags |= MDL_SOURCE_IS_NONPAGED_POOL`（不置 `MDL_PAGES_LOCKED`），其 kmtest（`MmMdl.c`）实测确认构建前后 `MDL_PAGES_LOCKED` 均为 0、构建后 `MDL_SOURCE_IS_NONPAGED_POOL` 非 0，随后直接 `IoFreeMdl` 而无需 `MmUnmapLockedPages`。

## 3. 48 字节 `MDL` 头布局与模型字段值

x64 布局（WDK `km/wdm.h:18601-18613`，`ns-wdm-_mdl` `ms.date` `2022-08-15T00:00:00Z`）：

| 字段 | 偏移 | 类型/大小 | `IoAllocateMdl` 初始值 | `MmBuildMdlForNonPagedPool` 后 |
| --- | --- | --- | --- | --- |
| `Next` | `0` | 8B 指针 | `NULL`（链入 IRP 时按链更新） | 不变 |
| `Size` | `8` | `CSHORT`（2B） | `48 + page_count*8`（MDL 头 + PFN 数组字节数，不含模型私有 trailer） | 不变 |
| `MdlFlags` | `10` | `CSHORT`（2B） | `0`（池分配 MDL 路径；非 lookaside） | `0x0004`（`MDL_SOURCE_IS_NONPAGED_POOL`）；`MDL_PAGES_LOCKED`/`MDL_MAPPED_TO_SYSTEM_VA` 保持 0 |
| `Process` | `16` | 8B 指针 | `NULL` | `NULL` |
| `MappedSystemVa` | `24` | 8B 指针 | `NULL` | **`StartVa + ByteOffset`（= 原 `VirtualAddress`）** |
| `StartVa` | `32` | 8B 指针 | `VirtualAddress & ~0xFFF` | 不变 |
| `ByteCount` | `40` | `ULONG`（4B） | `Length` | 不变 |
| `ByteOffset` | `44` | `ULONG`（4B） | `VirtualAddress & 0xFFF` | 不变 |
| PFN 数组 | `48` 起 | `page_count` 个 8B 项 | 全 0 | 保持全 0（见下方 PFN 边界说明） |

- `page_count = ((VirtualAddress & 0xFFF) + Length + 4095) >> 12`（按实际字节偏移跨页计算，池块不假设 4096 页对齐，只要求 16 字节堆对齐）。
- **PFN 数组边界**：扁平 DBT guest 私有 RAM 没有 Windows PFN 数据库/物理页帧概念。模型不把伪造数字当成物理 PFN 写入，PFN 数组保持 0；因此**不支持基于 `MmGetMdlPfnArray` 的物理 DMA 寻址**，这一点在报告与未验证项中明示（非分页池 `MmGetSystemAddressForMdlSafe` 访问路径完全不读 PFN 数组）。
- **IRP 链接偏移**：`IRP.MdlAddress` 在 `0x08`（PMDL），`AssociatedIrp` union（含 `SystemBuffer`）在 `0x18`（`WINDOWS_IRP_SYSTEM_BUFFER_OFFSET` 既有值），两者互不覆盖；IRP `Type`（`6`）在 `0x00`。模型只在 `Irp` 非 NULL 时校验其 `Type==6`、8 字节对齐、`0xD0` 字节 guest 可读写，并仅读写 `Irp+0x08` 与 MDL `Next` 字段。链长度上限 **32**，每次遍历都有界且每个节点都必须是本模型 `IoAllocateMdl` 创建的 live MDL 池块，绝不跟随未验证 guest 指针写到任意地址。

## 4. 所有权追踪与生命周期安全（context ABI 32 与结构尺寸完全不变）

- **不在 `driver_compat_windows_driver_context_t` 增加任何字段**：context 结构尺寸保持 **`32648` 字节**，两个 ABI 宏 `DRIVER_COMPAT_WINDOWS_SHIM_ABI_VERSION` / `DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION` 均保持 **`32U`**，Host 测试以编译期/运行期断言固定 `sizeof==32648`。
- **MDL 池块识别**：用专用池 tag `WINDOWS_MDL_POOL_TAG = 0x544C4449U`（'IDLT'）通过 `driver_compat_x64_guest_heap_alloc_tagged` 分配，基址必须精确匹配宿主侧 `heap_allocations[i]`（16 对齐）。`heap_allocations` 在宿主 `driver_compat_x64_instance_t` 内、不受 guest 写入篡改；已释放或 `ExFreePool` 释放的块不在表中，因此天然防 double-free。
- **私有 32 字节 trailer 放在 guest 可见 `Size` 范围之外**：块大小 `alloc_size = ((mdl_bytes + 15) & ~15) + 32`（16 的倍数，与 `heap_allocations.size` 精确相等）。trailer 位于 `block_size - 32`，含 magic `0x544C444DU`、state（1=已分配未 build，2=已 build 非分页池）、`linked_irp`、原始 `orig_vaddr`、`orig_byte_count`、`mdl_bytes`。
  - `windows_mdl_load_live` 在每次 `IoFreeMdl`/`MmBuildMdlForNonPagedPool`/`MmMapLockedPagesSpecifyCache`/`MmUnmapLockedPages` 前校验：heap 基址+tag 匹配、块尺寸与 trailer 偏移自洽、magic/state 合法、`Size == trailer.mdl_bytes`、`ByteCount`/`StartVa`/`ByteOffset` 与 trailer 原值一致、`Process == 0`。驱动若破坏这些字段（越界写或篡改 MDL 头）会立即 fail-closed（Host 测试专门篡改了 `ByteCount` 验证拒绝，恢复原值后正常释放）。
- **池释放交叉保护**：`shim_ex_free_pool` 与 `shim_ex_free_pool_with_tag` 新增 `windows_mdl_is_pool_block` 检查——若指针是 `IoAllocateMdl` 的 MDL 池块基址则拒绝（返回 `-1` hostcall 拒绝），防止驱动误用 `ExFreePool`/`ExFreePoolWithTag` 释放 MDL 块（`ExFreePoolWithTag` 传 0 tag 也会触发保护）。`IoFreeMdl` 只用 `guest_heap_free_tagged(..., WINDOWS_MDL_POOL_TAG)` 释放自身块。
- **`IoFreeMdl` 链处理**：若 trailer 记录了 `linked_irp`，在当前 `Irp->MdlAddress` 链中查找并安全解链（中间节点改 `prev->Next`，头节点改 `Irp->MdlAddress`）；若早已因头替换脱离 IRP 链则直接释放（不写任何野指针）。从不释放 `Next` 链上其他 MDL，从不触碰 `VirtualAddress` 指向的缓冲池块。
- **返回/失败形状约定**（统一且写入测试）：
  - `IoAllocateMdl` 返回 `NULL`（shim 返回 0、`*return_value=0`）：`Length > 1MiB`（模型有界分配上限，对齐现有 `WINDOWS_IO_BUFFER_LIMIT`）或池分配耗尽。返回 `-1`（guest hostcall 拒绝/fault）：IRQL `> DISPATCH_LEVEL(2)`、`Length == 0`、`vaddr+Length` 溢出、`SecondaryBuffer` 非 0/1、`ChargeQuota != 0`、`SecondaryBuffer=TRUE` 但 `Irp==NULL` 或链头为 NULL、链含非模型 MDL 节点/环/超 32 节点、`Irp` 非合法 `Type=6` 对象。
  - `MmBuildMdlForNonPagedPool` / `IoFreeMdl`（VOID）违规一律 `-1`（guest hostcall 拒绝，在 OS runner 中表现为 `windows driver guest fault = 7`，绝不伪报成功或静默忽略）。
  - `MmMapLockedPagesSpecifyCache` 先校验 MDL 存活、AccessMode（0/1）、对应 IRQL 上限（KernelMode ≤2，UserMode ≤1 APC_LEVEL）、CacheType（<6）、Priority 位掩码；之后对未支持的映射一律 fail-closed：
    - `KernelMode` 且 `BugCheckOnFailure == FALSE` -> 正常 hostcall 返回 **`NULL`**（与官方“无法映射且 `BugCheckOnFailure=FALSE` 时返回 NULL”完全一致，驱动可按正常 NULL 分支处理；MDL 字段保持不动）。此路径已在真实 guest C 代码（6 参数含栈上传参）中验证。
    - `KernelMode` 且 `BugCheckOnFailure != 0`（官方应 bugcheck）或 `UserMode`（官方失败应抛 SEH 而非返回 NULL）-> 返回 **`-1`** 触发 guest hostcall fault（在沙箱内中止该 guest 驱动路径，绝不崩溃宿主、绝不向不期望 NULL 的 UserMode 调用方返回 NULL、绝不返回伪 VA）。
  - `MmUnmapLockedPages`：模型未创建任何可解映射的映射，且非分页池 MDL 调用它本身被官方禁止 -> 校验 MDL 存活与 IRQL 后一律返回 `-1`（fail-closed），不返回伪成功、不释放或修改底层缓冲。

## 5. 非缓冲 `IRP_MJ_READ`/`WRITE`/`DEVICE_CONTROL` 的就绪与配对分析（本轮未开放）

现有模型代码事实（`driver_compat_windows_shims.c` 与 `module.c` 未在本轮改动）：
- `driver_compat_windows_shim_prepare_dispatch_irp` 对 `DEVICE_CONTROL` 强制 `(control_code & METHOD_MASK) == METHOD_BUFFERED(0)`，`IRP_MJ_READ`/`WRITE` 仅把缓冲地址写入 `AssociatedIrp.SystemBuffer`（`0x18`），`MdlAddress`（`0x08`）保持 0；`UserMode` 请求方模式为 `1`，单 stack（`StackCount=1`），完成必须同步（`STATUS_PENDING` 在 `IofCompleteRequest` 中被拒绝）。
- `driver_compat_windows_shim_validate_dispatch_request`（endpoint 同步 I/O 入口）同样只接受 `METHOD_BUFFERED` 且要求 `SystemBuffer` 与 IRP/栈/`FILE_OBJECT`/`DEVICE_OBJECT`/`DRIVER_OBJECT` 互不重叠、可读写，`information` 上限为输出长度。`FILE_OBJECT`/`DEVICE_OBJECT` Flags 模型只设 `DO_DEVICE_INITIALIZING`（创建后清除）与 `DO_EXCLUSIVE`，未开放 `DO_DIRECT_IO` 设备标志流程。
- `IoCallDriver`（`shim_io_call_driver`）当前只允许 PnP Start/Remove 向下一层 PDO 同步转发，不支持跨驱动非缓冲 I/O 转发；`IoBuildDeviceIoControlRequest`（静态缺失 140）、`IoBuildSynchronousFsdRequest` 等 IRP 构建 API 未导出。

**配对要求（未来开放非缓冲时的设计约束，当前均保持关闭）**：
- 真实非缓冲/直接 I/O 下用户缓冲的页是由 I/O 管理器通过 `MmProbeAndLockPages` 锁定并以 `Irp->MdlAddress`（`0x08`）传入的 MDL 描述，`MdlFlags` 带 `MDL_PAGES_LOCKED` 而非 `MDL_SOURCE_IS_NONPAGED_POOL`。驱动拿到后通常调用 `MmGetSystemAddressForMdlSafe`（其内联会落入 `MmMapLockedPagesSpecifyCache(KernelMode, ...)` 分支）再访问 `MappedSystemVa`。
- 因此若本轮为了让直接 I/O 跑通而把 `Irp->MdlAddress` 伪装成 `MDL_SOURCE_IS_NONPAGED_POOL` 或把 `MdlAddress` 指向 `SystemBuffer` 堆拷贝，就是在伪造用户页锁定/映射状态，属于伪 MDL，违背 deepseek `022` 第 2 条。本轮刻意不这样做，保持现有非缓冲入口 fail-closed，并把通用映射与锁页所需基础列为前置阻塞（§6）。

## 6. 通用 MDL 映射的具体阻塞与最小共享钩子清单（本轮仅报告，未改 `driver_compat_dbt.c`）

按 deepseek `022` 硬约束，本轮**未修改 `driver_compat_dbt.c`**、未修改共享内核钩子、未改 `Wire RPC`。若要进入下一阶段实现**真实** `MmMapLockedPagesSpecifyCache(KernelMode)`（以及直接 I/O 的用户缓冲映射），最小且足够的改动面如下（需先报 deepseek 批准后再动）：

### 阻塞 A（核心）：不能把“既有 guest 池块的 backing”在另一个 guest VA 上建立/撤销第二别名映射

核查 DBT 现有公开 API（`driver_compat_dbt.h`）证明：
- `driver_compat_x64_guest_heap_alloc_alias_at(size, guest_base, ...)`：总是**新分配一个独立 backing 池块**并在 `guest_base` 建别名，不能绑定到 MDL 已描述的既有池块；`guest_heap_alloc_alias*` 系列同理（`alias_address = alias_base + backing_address`）。
- `driver_compat_x64_guest_heap_free_alias(guest_base)`：内部走 `guest_heap_free_for_state`，会把别名映射与 backing 池块**一起移除、清零并从 `heap_allocations` 删除**——若用于 `MmUnmapLockedPages` 会把调用方的原池缓冲也释放掉，造成池破坏。
- `driver_compat_x64_shared_data_region_install(..., host_base, ...)`：显式调用 `host_buffer_overlaps_instance` 拒绝任何指向 `instance` 内部或 `external_guest_memory` 内部的 `host_base`——因此不能把现有 guest 堆池块的宿主地址传进去当共享 backing。它的定位是跨实例共享宿主 capability 内存段，不是单实例内池内存双映射。
- 内部静态函数 `guest_heap_alias_install(instance, guest_base, backing_offset, size, permissions)` 与 `guest_heap_alias_remove(instance, alias_index)`（`driver_compat_dbt.c:3580`、`:3625` 附近）**已经具备**把任意 live `heap_allocations` 的 `backing_offset` 映射到高 guest VA 并从映射表移除（不动 backing）的能力（前者检查 canonical 高地址、`guest_base > guest_memory_size`、不与 MMIO/DMA/其他 alias 重叠、`heap_allocations` 中确有该 `backing_offset`、权限合法），但二者是 `static`，外部 shim 无法调用。此外 `guest_heap_free_for_state` 已有“若某池块存在 backing 别名则拒绝单独释放 backing”的保护（`if (alias->backing_offset == guest_address) return -1`），说明 DBT 底层设计本就支持这种别名生命周期，只是没导出公开 API。

**最小共享钩子提案（2 个文件、2 个新公开包装函数、零现有函数签名/结构尺寸变更，合计约 45–60 行 C）**：
1. `kernel/user/driver_compat_dbt.h`：声明
   `int driver_compat_x64_guest_backing_alias_install(const driver_compat_x64_instance_t *instance, uint32_t backing_offset, uint64_t guest_base, uint32_t size, uint8_t permissions);`
2. `kernel/user/driver_compat_dbt.c`：实现该包装——校验 `state` 为 `SERVICING_HOSTCALL` 或 `HALTED`，确认 `backing_offset` 精确等于某个 `heap_allocations[i].guest_offset` 且 `size <= allocation->size`（页/8 对齐按 Windows 页要求校验 `guest_base` 4096 页对齐），然后直接调用既有 `guest_heap_alias_install`（复用全部 canonical/重叠/MMIO/DMA/alias 表上限检查）。
3. `driver_compat_dbt.h` + `.c` 同样新增：
   `int driver_compat_x64_guest_backing_alias_remove(const driver_compat_x64_instance_t *instance, uint64_t guest_base);`
   实现——在 `state` 允许条件下查找 `alias_regions[i].guest_base == guest_base && !shared_host_base`，调用既有 `guest_heap_alias_remove` 仅移除 `alias_regions` 项，**不清零、不释放 backing 池块**。
4. **副作用评估（必须让 deepseek 知情）**：DBT 既有设计一旦置 `alias_ever_mapped = 1`，该 `image_generation` 的 native/JIT 块会保持禁用（`driver_compat_dbt.h:270` 注释：*Once used, native blocks stay disabled for this image generation*），后续 guest 执行走解释器路径以保证高 VA 别名一致性转换。已在 `guest_memory_read/write` 与 `copy_from/copy_to` 中验证支持 `alias_region_for_access` 转换。解除映射后，若 guest 再解引用旧映射 VA，DBT 地址可访问性检查会失败并触发沙箱内 guest 内存 fault（自然 fail-closed，无宿主内存风险）。

有了 A 之后，未来才能在不改 context ABI 的情况下实现真实 `KernelMode` 新映射（申请高 guest 系统别名 VA、绑定 MDL backing、写 `MappedSystemVa` 与 `MDL_MAPPED_TO_SYSTEM_VA`、建立映射台账与 `MmUnmapLockedPages` 精确配对），以及直接 I/O `Irp->MdlAddress` 非分页池别名模型。

### 阻塞 B：池块 NonPaged vs Paged 类型元数据未记录

`driver_compat_x64_heap_allocation_t` 只有 `{guest_offset, size, allocation_tag}`（`allocation_tag` 是驱动 tag 或 0，不含池类型）。`ExAllocatePool2`/`ExAllocatePoolWithTag`/`ExAllocatePool` 当前都接受 NonPaged 与 Paged 分配，但 `heap_allocations` 不记录块类型。因此本轮 `MmBuildMdlForNonPagedPool` 能严格证明“缓冲位于单个 live 非 MDL 池块内且不在设备/驱动对象头内”，但**不能证明池块一定是 NonPagedPool**（与 R13/R14 报告中被 deepseek 接受的“池 NonPaged/Paged 类型标志未细分”边界完全一致）。若后续要严格拒绝 PagedPool 缓冲建非分页 MDL，需扩展池类型记录（改 DBT 分配元数据或 Windows 侧池台账，前者同样需改 `driver_compat_dbt.h/.c`）。

### 阻塞 C：用户进程 VA 上下文与 guest SEH 异常注入（`UserMode` 与 `MmProbeAndLockPages`）

`MmMapLockedPagesSpecifyCache(UserMode)` 官方要求映射到**当前进程的用户地址空间**（驱动运行于 32 位调用进程上下文时甚至映射到 32 位地址范围）、`IRQL <= APC_LEVEL`、失败**抛 SEH 异常**且用户态不能修改 `MdlMappingNoWrite`/NX 保护。当前 DBT guest 只有一个扁平内核态内存模型（guest Ring 3 执行驱动代码，没有独立的用户进程页表/地址空间上下文，也没有从 hostcall 向 guest `__try/__except` 注入访问违例异常的机制；`_C_specific_handler` 现有 shim 与本机制不同层级）。因此 `UserMode` 本轮恒 fail-closed，不建议伪造平坦“用户 VA”。`MmProbeAndLockPages`（静态缺失 84）同理未导出，避免锁定不存在的用户页。

## 7. 实现与改动文件清单（生产代码仅 2 文件）

- `kernel/user/driver_compat_windows_shims.h`：新增 5 个 shim ID `0x57494E7C`–`0x57494E80`。
- `kernel/user/driver_compat_windows_shims.c`：
  - 新增 MDL/IRP 偏移与 flag/尺寸常量；
  - 新增 `IoAllocateMdl` / `IoFreeMdl` / `MmBuildMdlForNonPagedPool` / `MmMapLockedPagesSpecifyCache`（fail-closed）/ `MmUnmapLockedPages`（fail-closed）5 个 handler 与模型辅助函数；
  - `shim_ex_free_pool` / `shim_ex_free_pool_with_tag` 增加 MDL 池块拒绝释放保护（其余既有逻辑零改动）；
  - `nt_io_device_exports` 表尾追加 5 项（`106` -> **`111`**，`audit-windows-driver-imports.py` 静态导出解析确认）。
- **零改动确认**：`driver_compat_dbt.c`/`.h`、`driver_compat_windows_module.c`/`.h`、`driver_compat_windows_runner.c`、`driver_compat_dbt` 任何钩子、`kernel/src/` 共享内核代码、context 结构体与 Wire RPC 均未改动。现有 work item/DPC drain、dispatch IRP 路径完全未触碰。
- 测试与脚本（新增）：
  - `tests/fixtures/windows_mdl_driver.c` + `scripts/build-windows-mdl-fixture.ps1`（1 正 `wdm_mdl.sys` + 7 负 `wdm_mdl_neg1..7.sys`，MinGW + `lld-link`，11 个导入全部 `0 unsupported`）。
  - `tests/windows_mdl_host_test.c` + `scripts/test-windows-mdl-host.ps1`。
  - OS QEMU 预备文件（**已写未跑，待 `all-clear`**）：`config/driver-windows-mdl-client.json`（客户端 ID `65281` -> 驱动端点 `65280`）、`kernel/user/windows_mdl_client.c`、`kernel/user/windows_mdl_control_test.c`、`scripts/test-windows-mdl-qemu.ps1`（1 正 `KimiMdl`/65280 + 7 负 `KimiMdlN1..N7`/65290–65296，默认 `-WaitSeconds 240`）。客户端与控端已通过 `--target=x86_64-unknown-none ... -Werror` clang 编译 + `ld.lld` 链接检查，QEMU 脚本通过 AST 检查。

## 8. Host 与静态导入证据（非 OS QEMU 运行证据）

### 8.1 专用 Host 测试覆盖（`scripts/test-windows-mdl-host.ps1` PASS，`exit=0`）

输出共 8 组直接/真实 guest PASS 行 + 7 个负 fixture 真实 guest fault 行：
1. **真实 guest DriverEntry 非分页构建与内联系统地址**：自研 C fixture 在 DBT 中执行 `ExAllocatePool2`（12288B）→ `IoAllocateMdl(g_buf+0x30, 0x1F00, 0, 0, NULL)` → 48B 头校验（动态 ByteOffset/Size/StartVa）→ `MmBuildMdlForNonPagedPool` → `MdlFlags==4`、`MappedSystemVa==g_buf+0x30` → 内联 `MmGetSystemAddressForMdlSafe` 返回原地址 → 通过返回指针写两字节在原池缓冲 `g_buf` 对应位置立即读到（证明同一 backing、非拷贝）→ `module` 进入 `ACTIVE`、`entry_status==0`。
2. **真实 guest IOCTL 4 轮全循环 + `IoFreeMdl` 后缓冲存活**：通过 `driver_compat_windows_module_dispatch` 跑真实 guest IOCTL `op=2` 共 4 轮（每轮新分配 MDL→build→inline sys VA（含 `NormalPagePriority=16` 参数）→别名写→直接读原缓冲→`IoFreeMdl`→确认原缓冲内容仍在且继续写 `0x99` 成功）；Host 侧核对每次释放的 MDL 地址已不在 `heap_allocations` 而 `g_buf` 仍在。非法 IOCTL 返回 `0xC0000010`（十进制 3221225488）。
3. **真实 guest 6 参 `MmMapLockedPagesSpecifyCache(KernelMode, MmCached, NULL, BugCheckOnFailure=FALSE, LowPagePriority=0)`**：在 guest C 中经栈传第 5/6 参数调用，干净返回 `NULL`（不触发 guest fault），且 `g_m1` 的 `MdlFlags=4`、`MappedSystemVa` 完全不变。
4. **`IoAllocateMdl` 参数与 `Irp->MdlAddress` 链管理**：头 48B 偏移与 `Size` 精确；`Length==0`/`ChargeQuota=1`/`SecondaryBuffer=2`/`SecondaryBuffer` 无 IRP/IRQL=3 均 `-1` 拒绝；超 1MiB 上限返回 NULL 且不分配块；`SecondaryBuffer=FALSE` 置头、`TRUE` 追加尾；`SecondaryBuffer=TRUE` 对空链/坏 IRP 拒绝且不分配；`IoFreeMdl` 中间/头/尾解链正确且不动其他 MDL；double-free、普通池缓冲 free、MDL 内部偏移 free、用 `ExFreePool`/`ExFreePoolWithTag` 跨家族 free 全部 `-1` 且目标块完好。
5. **`MmBuildMdlForNonPagedPool` 语义与存储拒绝**：构建后 `MappedSystemVa` 精确等于原 `VirtualAddress`（含非页对齐偏移）；二次 build、坏 MDL 地址、非池地址（`0x2000` 映像区）、已释放池块地址、重叠 `DRIVER_OBJECT` 头均 `-1` 拒绝；篡改 `ByteCount` 被检测拒绝，恢复原值后正常释放。
6. **`MmMapLockedPagesSpecifyCache` fail-closed 与栈参数槽位精度**：
   - 用不同值组合验证第 5 参确实从 `[RSP+0x28]` 读（`BugCheckOnFailure=1` 返回 `-1`）、第 6 参确实从 `[RSP+0x30]` 读（`Priority` 含 `GuardPtes=0x20000000` 非法位即使 `BugCheckOnFailure=0` 也返回 `-1`，而合法 `NoWrite`/`NoExecute|Normal|High` 组合正常返回 NULL）；
   - IRQL 规则：KernelMode 在 IRQL=0/2 返回 NULL、IRQL=3 fault；UserMode 在 IRQL=0/1/2 全部 `-1` fault（绝不返回 NULL 给 UserMode 调用方）；
   - 非法 `AccessMode=2`、`CacheType>=6`（含 6 和 `0xFFFFFFFF`）、坏 MDL/非 MDL 指针均 `-1`；所有测试后 MDL 字段保持不变。
7. **`MmUnmapLockedPages` 恒 fail-closed 与释放所有权**：对非分页池 MDL（正确/错误 BaseAddress）、未构建/非 MDL 指针均 `-1`，MDL 与缓冲字节不变；非分页池 MDL 随后无需 unmap 直接 `IoFreeMdl` 成功且缓冲池块仍存活、可再 `ExFreePool`。
8. **真实 guest `DriverUnload` 配对清理与零 MDL 泄漏**：调用 `driver_compat_windows_module_stop` 跑完 `DriverUnload`（`IoFreeMdl(g_m1)` → `ExFreePool(g_buf)` → `IoDeleteDevice`）后 `module->state == STOPPED`、`fault == NONE`，带 MDL tag 的池块数从 1 降为 **0**，`g_buf` 池块也已释放。

负向 7 个变体（`wdm_mdl_neg1..7.sys`）全部各自加载到独立 DBT `module` 真实执行 `DriverEntry`，均断言进入 `DRIVER_COMPAT_WINDOWS_MODULE_FAILED`（从未到达 `MODULE_ACTIVE`）且 `instance->fault == DRIVER_COMPAT_X64_FAULT_HOSTCALL_REJECTED`（**值 = 7**）：
- `neg1`：`ChargeQuota=TRUE`；`neg2`：`SecondaryBuffer=TRUE` 无 `Irp`；`neg3`：静态 `.data` 非池缓冲 build；`neg4`：对普通池缓冲调 `IoFreeMdl`；`neg5`：对非分页池 MDL 调 `MmUnmapLockedPages`；`neg6`：`MmMapLockedPagesSpecifyCache` 带 `BugCheckOnFailure=TRUE`；`neg7`：`MmMapLockedPagesSpecifyCache` `UserMode`。

### 8.2 全量 Host 回归结果

全部 **17** 个 `scripts/test-windows-*-host.ps1`（原有 16 个 + 本轮新增 `test-windows-mdl-host.ps1`）**17/17 PASS（0 FAIL，`HOST_FAIL_COUNT=0`，总 wall 204s）**，包含 `test-windows-driver-compat-host.ps1`（导出表/shim ID 不变量）、全部 work item 套件（R12/R13/R14）、`ioctl-access`（验证既有缓冲 IOCTL/READ/WRITE 未受改动影响）、`wdm-lifecycle` 等。逐套件 `exit=0` 汇总归档于 `docs/evidence/windows-mdl-phase1/all-host-scripts.log`，各套件完整日志在 `host-suites/`，MDL 专用完整输出在 `host-model.log`（`PASS` 行与 `ALL HOST MDL model checks passed` 均在其中）。OS 客户端/控端纯宿主交叉编译链接与 QEMU 脚本 AST 检查记录见 `os-client-compile-check.log`。

证据目录：`docs/evidence/windows-mdl-phase1/`，共 **24 个纯文本 `.log`/`.json` 文件**（无 `.sys`/`.elf`/PDB 二进制），逐文件字节数与 SHA-256 在 `evidence-summary.json`（该文件自身 SHA-256 为 `fa3fed8f117c7f48177ccc211168c65455791b262fb36271c653377d46d496d7`）。

### 8.3 Fixture SHA-256（宿主编译产物，未在 OS QEMU 运行）

- `wdm_mdl.sys`：`77ccdebe49a38197ae58b39311ae0465a4017997cb3333da86f6103c76b677eb`
- `wdm_mdl_neg1.sys`：`421d0134bcccf4e9df5d78dfd9a60f10d2082be40fb37e4600dafc1e68a2bd49`
- `wdm_mdl_neg2.sys`：`b6e719ba592044573b35296f2554a74b4ff06d4ca098f2cec01f75eafb510db3`
- `wdm_mdl_neg3.sys`：`0f2ccb5dd1ce11955f03cd46605e4c6f65be35a19481ba5c1d2d71546be63eb9`
- `wdm_mdl_neg4.sys`：`2b97393be433276ba73d9572c5bd63d18837162e109c5f81d24aca770e0dfb14`
- `wdm_mdl_neg5.sys`：`5472b6106aca6a3b313cc4b75e5047fc4fb99267f499701e306205d7a5011c88`
- `wdm_mdl_neg6.sys`：`454cb4ec04d0f4b2c9ab050670ddbb4daeee6e8c7f090ca98387663aba37cce9`
- `wdm_mdl_neg7.sys`：`7bb6dd41c1032265f71101e047cb7f4ac6e40d4db921e601c40071a57926ed6b`

### 8.4 静态导入变化（仅 PE 导入表静态覆盖，非运行证据）

扫描宿主 `C:\Windows\System32\drivers` 下 **485** 个可解析 AMD64 原生 `.sys`（仅用仓库 PE 解析器读导入表，绝不加载执行）：

| `ntoskrnl.exe` 符号 | 改动前缺失驱动数 | 改动后缺失驱动数 | 实现性质 |
| --- | --- | --- | --- |
| `IoAllocateMdl` | 148 | 0 | 真实实现（池内 MDL + 48B 头 + PFN 数组空间 + IRP 链模型） |
| `IoFreeMdl` | 152 | 0 | 真实实现（池块所有权/解链/交叉释放保护） |
| `MmBuildMdlForNonPagedPool` | 115 | 0 | 真实实现（非分页池 MDL 系统映射语义，`MappedSystemVa=原VA`；NonPaged/Paged 池类型元数据边界见 §6-B） |
| `MmMapLockedPagesSpecifyCache` | 183 | 0 | **fail-closed 导出**：`KernelMode`+`BugCheckOnFailure=FALSE` 返回 NULL，其余映射请求触发 guest fault；**不是真实映射** |
| `MmUnmapLockedPages` | 78 | 0 | **fail-closed 导出**：一律拒绝（guest fault）；**不是真实解映射** |

- `ntoskrnl` profile 导出数 **106 → 111**。
- 静态零缺失名单仍为 4 项（`WdBoot.sys`、`hwpolicy.sys`、`null.sys`、`volume.sys`），未变。
- Top 缺失榜变化：移除 183 的 `MmMapLockedPagesSpecifyCache` 后，静态缺失前列变为 `IoWMIRegistrationControl`(250)、`ObReferenceObjectByHandle`(190)、`ObfReferenceObject`(143)、`IoBuildDeviceIoControlRequest`(140)、`ZwSetValueKey`(140) 等（其中 `ObReferenceObjectByHandle` 排在 MDL 之后按 deepseek `022` 继续暂缓）。
- 其他相关未导出符号：`MmProbeAndLockPages` 仍缺 **84**、`IoBuildDeviceIoControlRequest` 仍缺 **140**。
- **重要口径声明**：`MmMapLockedPagesSpecifyCache` 183→0 与 `MmUnmapLockedPages` 78→0 **只是导入绑定可解析，不代表这 183/78 个驱动里的映射调用能在 OS 内成功**；依赖它们做真实内核态/用户态映射的驱动在运行到映射调用时会得到 NULL 或 guest fault 7。OS 内已跑通生命周期的真实微软驱动仍只有此前的 `Null.sys` 与 `volume.sys`（本轮未在 OS 内重跑任何微软驱动——QEMU 静默）。

## 9. 待 `all-clear` 后的 OS QEMU 执行计划（脚本已就绪，当前未运行）

待 deepseek 明确 `all-clear` 后，在 worktree 根目录执行（`OutputDirectory` 传 worktree 相对路径）：
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-mdl-qemu.ps1 `
  -Mode All -SkipHostPreflight -WaitSeconds 240 `
  -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
  -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
  -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' `
  -OutputDirectory 'build/r15-mdl-qemu'
```
- **共 8 个门禁（1 正 + 7 负）**：
  - 正门禁（ID `65280`，`KimiMdl`）：客户端核对 boot 构建自检（`MappedSystemVa==原VA`、IRQL=0、`MdlFlags=4`、`Size` 动态匹配）、4 轮 IOCTL 内 alloc→build→inline sys VA→别名写→`IoFreeMdl` 且缓冲继续存活、`op=3` 6 参 `KernelMode` map 返回 NULL 且 MDL 不变、非法 IOCTL `0xC0000010`；随后控制端 STOP → `DriverUnload`（释放剩余 MDL/池/设备）→ `orderly stop completed`（`exit status = 0`）→ 自动重启 manifest `65280` → 新实例重跑全过 → 数据与控制双客户端 PASS、`M9-OK`/`M10`。
  - 负门禁 1..7（ID `65290`–`65296`）：均在 `DriverEntry` 触发预期 hostcall fault，要求按序出现 `DriverEntry execution failed` → `windows driver guest fault = 7` → `windows driver entry NTSTATUS = 0` → `windows driver runner exit status = 9`，且含 `M9-OK`/`M10`，不含 `KERNEL PANIC`、`orderly stop completed`、`DriverEntry completed`。Host 测试已证明这 7 个路径在 DBT 中 fault 值恰为 7。
- 另需按 deepseek 指令跑真实 `Null`/`volume` 与全部 Windows OS 交叉回归（届时串行、必要时对负载超时单独 240s 重跑并双录日志），完成后再交最终 OS 证据 commit。

## 10. 明确未验证/不支持范围汇总

1. **OS 内运行证据缺失（当前阶段刻意未跑 QEMU）**：本切片 OS QEMU 门禁、真实 `Null`/`volume` OS 回归与全部 OS 交叉回归均**未运行**，等待 `all-clear`；目前仅有 Host 模型/DBT 证据。不声称 W3/Wine/SteamSetup 通过。
2. `MmMapLockedPagesSpecifyCache`/`MmUnmapLockedPages` **未实现真实映射/解映射**（fail-closed）；`UserMode` AccessMode、多系统 VA 映射、用户进程映射全部不支持。
3. `MmProbeAndLockPages`/`MmUnlockPages`/`IoBuildPartialMdl`/`MmAllocatePagesForMdl*`/`IoBuildDeviceIoControlRequest`/`IoBuildSynchronousFsdRequest` 未导出；非缓冲 `IRP_MJ_READ`/`WRITE` 与 `METHOD_IN_DIRECT`/`OUT_DIRECT`/`METHOD_NEITHER` IOCTL 保持关闭；`IoCallDriver` 仍限 PnP 转发。
4. PFN 数组在模型中保持 0（扁平 DBT guest 无物理 PFN 数据库），不支持基于 MDL PFN 数组的 DMA/总线地址计算。
5. 池 NonPaged vs Paged 类型元数据未区分（与 R13/R14 已知边界一致），`MmBuildMdlForNonPagedPool` 依赖池块 live 与头部保护约束但不单独验证 NonPaged 分配类型；MDL 池块本身由模型分配在池区（模型不细分其 NonPaged 属性但驱动可正常用 MDL 语义访问）。
6. 目标 `10.0.26100.9974` PDB 仍 `UNVERIFIED`；MDL 块有界上限 `Length <= 1MiB`（Windows 官方上限大得多，模型为安全有界模型）；IRP MDL 链上限 32；未实现 lookaside MDL 列表（统一池分配，`MdlFlags` 初始 0）。`IoWMIRegistrationControl` 与 `ObReferenceObjectByHandle` 按 `022` 排在 MDL 之后，未实现。
