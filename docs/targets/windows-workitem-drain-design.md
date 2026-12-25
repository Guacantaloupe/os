# Work Item 受控 Drain 模型：语义核对、可行性审计与最小钩子设计（待审批，未实现）

> 日期：2026-12-25
> 基线：`windows-integration-r2` @ `807e01b4aacb91d2f673c75447477858c173d14e`（deepseek `014` 指定基线）
> 分支：`kimi/windows-workitem-r11`（worktree `C:\Users\scree\Desktop\os-kimi-win-r11`，未 push）
> 状态：**仅语义/风险设计与最小共享钩子方案，本提交不包含任何 work item 生产 shim、不导出伪 `Io*WorkItem` 符号，context ABI 保持 `31U` 不变。**
> 依据：deepseek `014` 第 2 节第 4 条“若当前 runner 的单线程/无 APC 模型不能安全实现，就先交设计与风险说明，不写伪实现”，以及总约束“不改 `driver_compat_dbt.c`、W3/共享文件或 Wire RPC；如需共享内核钩子先给最小方案”。

## 0. 结论先行（TL;DR）

1. **纯在 `shims.c` 内实现 `IoAllocateWorkItem`/`IoQueueWorkItem`/`IoFreeWorkItem` 而不加受控执行与 STOP 钩子，必然产生伪实现**，因此本轮**不写生产实现代码**：
   - **不能**在 `IoQueueWorkItem` shim 内同步内联执行回调：WDK 规定回调在 **系统工作线程的 PASSIVE_LEVEL** 执行，而 `IoQueueWorkItem` 本身允许在 `DISPATCH_LEVEL` 调用（若 `DISPATCH_LEVEL` 调 queue 就内联跑 PASSIVE 回调，既破坏 IRQL 又破坏“`IoQueueWorkItem` 返回后才执行回调”的异步契约；即便 IRQL=0 时内联执行，也会让“queue 后、返回前回调计数应仍为 0”的调用方逻辑失效）。
   - **不能**从 `shims.c` 在 guest 正在执行（`SERVICING_HOSTCALL` 中）时递归调用 guest 回调：`driver_compat_windows_module_invoke_dpc`（`module.c:1410-1425`）和底层 `driver_compat_x64_restart_windows_abi`（`driver_compat_dbt.c:2802-2811`）都要求 guest 当前处于 **`DRIVER_COMPAT_X64_HALTED`**、`module->state == MODULE_ACTIVE` 且 IRQL/自旋锁全静止；shim 在 hostcall 服务期间这些条件全不满足。
   - **不能**把 work item 塞进现有 DPC 表借 `driver_compat_windows_shim_dpc_take_next`  drain：
     - `module_invoke_dpc` 硬编码 `shim_enter_guest_irql(DISPATCH_LEVEL)`（IRQL=2），而 work item 回调要求 **PASSIVE_LEVEL（IRQL=0）**（WDK `_IRQL_requires_(PASSIVE_LEVEL)`）。
     - DPC 参数映射是 `RCX = dpc->guest_address (KDPC*)`、`RDX = deferred_context`、`R8 = system_argument1`、`R9 = system_argument2`（4 参数 DPC ABI）；work item 回调 `WorkItem(PDEVICE_OBJECT DeviceObject, PVOID Context)` 是 **2 参数 ABI，要求 `RCX = DeviceObject`、`RDX = Context`**。两者寄存器含义完全对不上。
     - `module_step` 的 `MODULE_DPC_RUNNING` 完成分支（`module.c:748-765`）强制要求完成时 `current_irql == DISPATCH_LEVEL && irql_depth == 1U`，PASSIVE 回调走该分支会直接判失败。
     - STOP 时 `runner_orderly_stop`（`runner.c:5846-5905`）只会调 `runner_dpc_drain` 和检查 `driver_compat_windows_shim_dpc_has_pending`；把 work item 伪装进 DPC 表会把 PASSIVE 回调在 DISPATCH 下执行。
   - **只排队不执行、或 free 时不检查 queued 直接释放**：排队的工作永远不运行 / STOP 时静默丢弃 / 回调拿到已释放的 `DeviceObject` 或 `Context`——这些都属于 deepseek 明确禁止的“把未支持的异步行为伪装成成功”。
2. **可行路径是存在且边界清晰的**：在现有“guest 静止（HALTED）、IRQL 0 的受控 drain 点”（与 DPC drain 同级）执行 work item 回调，并在 STOP/unload 前强制 drain 或 fail-closed。由于该 drain 点位于共享文件 `driver_compat_windows_runner.c`，回调入口包装位于 `driver_compat_windows_module.c`/`.h`，context 表清理位于 `module.c` 的 `module_clear_driver_context`，按约束**需先经 deepseek 批准下述最小共享钩子（第 5 节 WI-6）再实现**。
3. **API 配对陷阱提醒**：deepseek `014` 列出的 4 个名字中的 **`IoUninitializeWorkItem` 只能与 `IoInitializeWorkItem`（配 `IoSizeofWorkItem`）配对，不能与 `IoAllocateWorkItem` 配对**。单独实现这 4 个而没有 `IoInitializeWorkItem`，`IoUninitializeWorkItem` 对正常驱动毫无合法用途。建议首批实现 `IoAllocateWorkItem`/`IoFreeWorkItem`/`IoQueueWorkItem` 完整三元组；`IoInitializeWorkItem`/`IoUninitializeWorkItem`/`IoSizeofWorkItem` 三者捆绑在紧随的下一切片（或经批准一轮全做 6 个）。详见 WI-2。

---

## 1. 官方 WDK 原型、IRQL、回调上下文与生命周期规则（已核实）

来源：官方 NuGet `Microsoft.Windows.WDK.x64 10.0.26100.6584` 头文件 `km/wdm.h`（本机缓存 `build/wdk-cache/wdk-10.0.26100.6584/km/wdm.h`）与微软官方 Learn DDI 页面（抓取日期 2026-12-25，`ms.date` 均记录如下）。

### 1.1 原型与精确 IRQL

| 函数 | 原型（`km/wdm.h` 行号） | WDK SAL / MS Learn Requirements IRQL | 返回与失败语义 |
| --- | --- | --- | --- |
| `IoAllocateWorkItem` | `35825-35832`：`PIO_WORKITEM IoAllocateWorkItem(_In_ PDEVICE_OBJECT DeviceObject)` | `_IRQL_requires_max_(DISPATCH_LEVEL)`；Requirements 表 **`IRQL <= DISPATCH_LEVEL`**（允许 0/1/2） | 返回 `PIO_WORKITEM`，资源不足返回 `NULL`（合法失败返回，非异常） |
| `IoFreeWorkItem` | `35834-35839`：`VOID IoFreeWorkItem(_In_ __drv_freesMem(Mem) PIO_WORKITEM IoWorkItem)` | `_IRQL_requires_max_(DISPATCH_LEVEL)`；Requirements **`IRQL <= DISPATCH_LEVEL`** | VOID；释放 `IoAllocateWorkItem` 创建的对象 |
| `IoQueueWorkItem` | `35841-35849`：`VOID IoQueueWorkItem(_Inout_ __drv_aliasesMem PIO_WORKITEM IoWorkItem, _In_ PIO_WORKITEM_ROUTINE WorkerRoutine, _In_ WORK_QUEUE_TYPE QueueType, _In_opt_ __drv_aliasesMem PVOID Context)` | `_IRQL_requires_max_(DISPATCH_LEVEL)`；Requirements **`IRQL <= DISPATCH_LEVEL`** | VOID；异步入队后调用方立即继续执行 |
| `IoInitializeWorkItem` | `35882-35886`：`VOID IoInitializeWorkItem(_In_ PVOID IoObject, _Out_ PIO_WORKITEM IoWorkItem)`（`#if NTDDI_VERSION >= NTDDI_VISTA`） | 头文件无 IRQL 宏；Requirements **`IRQL Any level`** | 初始化驱动自备**非分页池**存储，字节数由 `IoSizeofWorkItem()` 取得 |
| `IoUninitializeWorkItem` | `35888-35891`：`VOID IoUninitializeWorkItem(_Inout_ PIO_WORKITEM IoWorkItem)`（Vista+） | Requirements **`IRQL Any level`** | 只反初始化，**不释放**调用方存储 |
| `IoSizeofWorkItem` | `35877-35880`：`ULONG IoSizeofWorkItem(VOID)`（Vista+） | Requirements **`IRQL Any level`** | 返回所需 `IO_WORKITEM` 存储字节数 |

`IoQueueWorkItemEx`（`35868-35875`）也是 `IRQL <= DISPATCH_LEVEL`，但其回调类型不同：`IO_WORKITEM_ROUTINE_EX`（`35853-35864`）签名为 `VOID (PVOID IoObject, PVOID Context, PIO_WORKITEM IoWorkItem)`（3 参数，第 1 参数是 `IoObject` 而非 `PDEVICE_OBJECT`）——本轮**不纳入首批**，避免两种回调 ABI 混用。

### 1.2 回调执行上下文与 `QueueType`

- `PIO_WORKITEM` 为**不透明指针**（`km/wdm.h:35809` `typedef struct _IO_WORKITEM *PIO_WORKITEM;`），公开 WDK 中不存在 `_IO_WORKITEM` 结构体定义。合规驱动不会读写其字段，只把句柄传给 `Io*WorkItem` API 或传给回调第 3 参数（Ex 版）。**因此模型绝不需要伪造一个 guest 可写的 `IO_WORKITEM`/`WORK_QUEUE_ITEM` 结构体布局让驱动绕过校验。**
- `IO_WORKITEM_ROUTINE`（`km/wdm.h:35816-35824`）：
  `VOID IO_WORKITEM_ROUTINE(_In_ PDEVICE_OBJECT DeviceObject, _In_opt_ PVOID Context)`，SAL 为 `_Function_class_(IO_WORKITEM_ROUTINE)`、**`_IRQL_requires_(PASSIVE_LEVEL)`、`_IRQL_requires_same_`**。
  - 即回调必须运行在 **IRQL = PASSIVE_LEVEL（0）**，且退出回调时 IRQL 仍为 0、IRQL 栈与自旋锁深度恢复静止（`_IRQL_requires_same_`）。
  - 回调第 1 参数 `DeviceObject` 来自工作项关联的设备对象，第 2 参数 `Context` 来自 `IoQueueWorkItem` 第 4 参数原样传递。
- `WORK_QUEUE_TYPE`（`km/wdm.h:26995-27005`）数值：
  `CriticalWorkQueue=0`、`DelayedWorkQueue=1`、`HyperCriticalWorkQueue=2`、`NormalWorkQueue=3`、`BackgroundWorkQueue=4`、`RealTimeWorkQueue=5`、`SuperCriticalWorkQueue=6`、`MaximumWorkQueue=7`、`CustomPriorityWorkQueue=32`。
- MS Learn `IoQueueWorkItem`（`https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-ioqueueworkitem`，`ms.date=2018-04-30`）明确写：**`Drivers must specify DelayedWorkQueue.`**（QueueType 必须指定 `DelayedWorkQueue`）；`Context` 原样作为回调的 `Context` 参数传入。因此首批模型仅接受 `QueueType == DelayedWorkQueue (1)` 完全符合官方规则，`CriticalWorkQueue(0)`/`HyperCriticalWorkQueue(2)` 等传给 `IoQueueWorkItem` 均按参数违规 fail-closed（若后续支持 `ExQueueWorkItem` 或其它队列类型再单独评估优先级映射，本单线程模型不模拟线程优先级差异）。
- 回调线程身份：MS Learn `System Worker Threads`（`https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/system-worker-threads`）说明回调在**系统工作线程**上下文而非调用 `IoQueueWorkItem` 的线程中运行。本模型运行在单 runner 的串行 guest 上下文中，**不能声称模拟了多线程系统工作线程或真实并发**（见第 3 节诚实边界）。

### 1.3 释放 / 反初始化 / 配对与重入规则（MS Learn 精确原文）

- `IoFreeWorkItem`（`nf-wdm-iofreeworkitem`，`ms.date=2018-04-30`）Remarks 原文：
  `Only free a work item that is not currently queued. The system dequeues a work item before it runs the work item's callback routine, so IoFreeWorkItem can be called from within the WorkItem or WorkItemEx routine for the work item.`
- `IoUninitializeWorkItem`（`nf-wdm-iouninitializeworkitem`）Remarks 原文同样：
  `Only uninitialize a work item that is not currently queued... so IoUninitializeWorkItem can be called from within the WorkItem or WorkItemEx routine...`
- **设计推论（非常关键）**：
  1. **回调开始前必须先出队**（宿主表项 `queued = 0`，再开始执行回调），因此回调执行期间该项已不处于 queued 状态。
  2. **回调内调用 `IoFreeWorkItem` 释放自身是合法且被官方明确支持的**！实现不得在 free 时一概拒绝 `running` 项；应在 `queued == 0` 时允许释放（包括正在执行回调的自身项）。自释放立即释放底层 guest 池块，宿主表项暂以 `freed_pending=1` 标记保留到当前回调返回的 `complete` 点再移除（杜绝已释放句柄在回调未完成前被重复 queue 或二次释放，同时保持 `running`/`active_work_item_handle` 不变量无特例）。
  3. 仍然 **queued（尚未出队）** 的工作项被 `IoFreeWorkItem`/`IoUninitializeWorkItem` 释放是违规的 → fail-closed。队列/执行并发由单 runner 串行保证，不存在“另一线程正在跑回调时从外部线程 free 它”的真实并发窗口（回调内部 self-free 除外）。
- `IoAllocateWorkItem`（`nf-wdm-ioallocateworkitem`）与 `IoInitializeWorkItem`（`nf-wdm-ioinitializeworkitem`）：
  - `DeviceObject`/`IoObject` 参数说明：`Pointer to the caller's driver object or to one of the caller's device objects. If the caller will later pass the work item to IoQueueWorkItem, IoObject must point to a device object.`
  - `IoAllocateWorkItem` 分配的必须用 `IoFreeWorkItem` 释放；`IoInitializeWorkItem` 初始化的必须在释放存储前用 `IoUninitializeWorkItem` 反初始化；**禁止交叉配对**（`IoAllocateWorkItem` 产出的不能 `IoInitializeWorkItem`/`IoUninitializeWorkItem`；`IoInitializeWorkItem` 的不能 `IoFreeWorkItem`）。
  - `IoInitializeWorkItem` 的存储必须由驱动从 **nonpaged pool** 分配，大小取 `IoSizeofWorkItem()`。

---

## 2. 现有仓库模型审计（基线 `807e01b4` 精确代码事实）

1. **DPC 宿主表与受控 drain 已有良好范式**：
   - `context->dpcs[DRIVER_COMPAT_WINDOWS_DPC_MAX(32)]` + `windows_dpc_table_valid`（`shims.c:5056-5088`）对宿主表不变量做严格校验（非活跃槽必须全零、`pending` 与 `queue_order` 一致、`running`/`kind` 布尔、地址唯一且对齐、`queue_order` 不超过单调计数器等）。
   - 回调入口校验模式（`shim_ke_initialize_dpc` `shims.c:5685-5710`）：`deferred_routine` 非 0、`<= UINT32_MAX`、不在 hostcall thunk 区（`deferred_routine >= guest->hostcall_thunk_start` 拒绝）、`driver_compat_x64_is_verified_entry` 必须为已解码 guest 代码入口。**work item 回调 `WorkerRoutine` 必须复用完全相同的入口校验**，绝不接受任意整数当函数指针。
   - `driver_compat_windows_shim_dpc_take_next`（`shims.c:5570-5596`）在宿主侧选出最小 `queue_order` 的项，原子置 `pending=0`（出队）与 `running=1`，`dpc_complete` 在回调完成后清 `running=0`；该模型天然支持“回调内重新 queue 自己但不在本次回调完成前并发重入”（重新入队的项因 `running==1` 不会被 `take_next` 选中，直到当前回调 `complete`）。
2. **DPC 执行路径与 work item 不兼容（已逐行核实）**：
   - `module.c` `module_invoke_dpc`（`1405-1478`）：要求 `module->state == MODULE_ACTIVE`、`instance->state == HALTED`、context 的 `current_irql`/`spinlock_depth`/`irql_depth` 全 0；然后调用 `driver_compat_windows_shim_enter_guest_irql(..., DISPATCH_LEVEL)` 把 IRQL 提到 **2**，再 `driver_compat_x64_restart_windows_abi`（`dbt.c:2802-2811` 要求当前状态为 `HALTED`）传入 `(guest_address, deferred_context, system_argument1, system_argument2)`。
   - `module.c:748-765`：`module_step` 遇到 `MODULE_DPC_RUNNING` 完成时强制要求 `current_irql == DISPATCH_LEVEL && spinlock_depth == 0 && irql_depth == 1` 并执行 `shim_leave_guest_irql(DISPATCH_LEVEL)`。
   - 结论：DPC 调用链从 IRQL、参数寄存器映射到完成状态检查都是硬编码 DPC 语义，不能复用来“顺带”执行 PASSIVE work item 回调。
3. **runner 静止点与 STOP/unload 顺序**：
   - 主循环空闲服务点：`runner.c:6226` 在每次循环中调用 `runner_dpc_service_one_mode(0U, 0)`（此时 guest 已 HALTED、IRQL 静止）。
   - `runner_orderly_stop`（`runner.c:5834-5915`）顺序：关会话与块端点 → `runner_close_sessions_for_stop() || runner_dpc_drain() || runner_remove_pnp_device() || runner_dpc_drain()`（任一失败则 `orderly stop failed; aborting guest` + `abort` + `runner_exit(40)`）→ Storport IRQ/DMA quiesce → `module_stop`（运行 `DriverUnload`）→ MMIO/符号链接清理检查与 `driver_compat_windows_module_destroy(&module)` → `orderly stop completed`、`runner_exit(0)`。
   - `module_destroy`（`module.c:2240-2254`）本身会拒绝销毁仍有 `attached_device_object`/`bus_driver_object` 或残留符号链接（`module_namespace_links_present`）或 MMIO 未清理的模块；`module_clear_driver_context`（`module.c:2158-2231`）**逐个手写清零** `namespace_devices`、`namespace_links`、`registry_key_handles`、`etw_registrations`、`dbg_trace` 等字段——**任何新增到 context 的 work item 表若不加进 `module_clear_driver_context`，在进程内 `module_destroy`/`module_abort` 后会残留旧值**。这是必须同步小改 `module.c` 的一个具体原因。
4. **重启隔离机制**：
   - OS 日志已证明每次启动由 driver-manager 启动新的 runner 用户态进程：例如 R10 串口依次出现 `windows driver runner exit status = 0`、`driver-manager: started manifest ...`、新实例的 `windows driver cookie setup result = 0`。因此跨重启的全局/宿主表天然随旧进程退出而销毁、由新进程零初始化重新建立；加上 `module_clear_driver_context` 清理可保证同进程 abort/destroy 路径也不残留。
5. **两个 ABI 版本宏必须同步递增**：
   - `shims.h:9` `DRIVER_COMPAT_WINDOWS_SHIM_ABI_VERSION 31U`（校验 `binding->abi_version` 和 `profile->abi_version`，`shims.c:10339/10344`）与 `shims.h:57` `DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION 31U`（校验 `context->abi_version`，`shims.c:5102`、`module.c:2161`）。若 context 表加入 `driver_compat_windows_driver_context_t`，两个宏需**同时 31 → 32**（与既往轮次一致），且 `tests/windows_rtl_init_ansi_host_test.c` 中硬编码断言 `== 31U` 的两处检查（约第 137、171 行）需同步改为新常量（这是我们自己的测试，不碰他人测试）。

---

## 3. 单 runner 无系统工作线程模型：能诚实保证什么、不能保证什么

### 能诚实保证的（在加入第 5 节受控 drain 钩子后）

1. **API 表面契约**：`IoAllocateWorkItem` 失败返回 `NULL`、成功返回非空 guest 池指针句柄；`IoFreeWorkItem`/`IoQueueWorkItem` 的 IRQL 上限（`<= DISPATCH_LEVEL`）、指针/归属/回调地址/`QueueType`/`DelayedWorkQueue` 与宿主表状态校验。
2. **异步先后关系（可通过时间顺序实测证明）**：`IoQueueWorkItem` 返回时回调**尚未执行**；回调只会在调用方 guest 代码返回、guest 回到 `HALTED` 且 IRQL/自旋锁静止后的 runner 受控 drain 点执行，回调运行在 **PASSIVE_LEVEL (`current_irql == 0`)**，并在执行前已出队（`queued=0`）。
3. **参数精确传递**：回调收到精确的 `RCX = 关联 DeviceObject` 与 `RDX = IoQueueWorkItem 的 Context`。
4. **FIFO 顺序与有界执行**：同一受控队列按 `queue_order` 单调递增 FIFO 取出；单次 drain 回调数量有上限（见 WI-6），每次回调有 guest fuel 与墙钟 deadline 预算，回调循环批量间 `SYS_YIELD` 让出 OS 调度，不无限霸占宿主 CPU。
5. **生命周期与所有权闭环**：设备对象归属本驱动才允许关联；重复释放、释放后排队、伪造句柄、仍在 queued 时释放均 fail-closed；回调内自释放或自重新排队按第 1.3 节规则正确处理；STOP 在 `DriverUnload`/`IoDeleteDevice` 之前先 drain，drain 后仍有 queued 残留则 STOP fail-closed，绝不带未完成队列进入 unload 静默丢弃；重启后新 runner 实例零残留。

### 不能诚实保证、必须声明为模型边界的（不伪装成功）

1. **无多线程系统工作线程与真并发**：回调不在独立 OS worker 线程并发执行；回调执行期间不会并发执行其它 work item 或新 IOCTL（单 guest 上下文串行执行）。不模拟 `CriticalWorkQueue` 优先级 13 等实时优先级差异。
2. **不支持“queue 后同线程立即同步阻塞等该 work item 完成”的死锁型写法**：若驱动在同一 guest 调用链内 queue 后立即自旋/`KeWaitForSingleObject` 阻塞等待 work item 回调来 signal 的事件（真实 NT 由另一 worker 线程并行执行所以可以成功），本模型回调要等 guest 返回 runner 静止点才运行——该驱动会自旋至 guest fuel 耗尽或请求超时而失败（**诚实失败，绝不伪造 event 成功或悄悄提前执行回调**）。
   - 首轮明确**不**在 `KeWaitForSingleObject` 内部做“挂起当前 guest 调用栈去跑 work item 再恢复”（那需要把 runner 已有的 Storport 中断帧保存/恢复机制泛化到任意等待 shim，复杂度和栈/锁不变量风险远超本轮范围，需另立独立设计）。
   - 正确支持的正常异步驱动模式（queue 后返回 IOCTL，稍后再发 IOCTL/读状态查询结果）会被完整支持并测试通过。
3. **不覆盖完整 PnP 后台 rundown**：真实 NT 在设备移除时有系统工作项 rundown 保护（`IoObject` 关联设备的自动清理追踪）；本模型用宿主表 + STOP/PnP remove 前 drain/禁止新排队 + 句柄有效性检查实现沙箱内闭环，但不声称等价于 NT 内核对所有回调阻塞调用的 rundown 等待。
4. **`DeviceObject` 参数传 DriverObject 的边缘用法**：MS Learn 允许 `IoAllocateWorkItem` 的 `DeviceObject` 传 DriverObject 用于不 queue 的场景；为把回调第 1 参数 `DeviceObject` 绑定到可验证的 `PDEVICE_OBJECT`，首批模型要求传入本驱动链上的有效 `DEVICE_OBJECT`（传 DriverObject 或非本驱动设备对象 fail-closed）。此收缩显式列出，供 lead 审批。

---

## 4. 待批准实现设计（WI 编号供逐项确认）

### WI-1 本轮交付形式

本轮只交本文档与静态共现证据 JSON（`docs/evidence/windows-workitem-design/workitem-static-cooccurrence.json`），**不提交任何生产 shim 代码、不占用 shim ID、不改 context ABI**。待 lead 批准 WI-2/WI-3/WI-6 中的最小共享钩子后再在独立 commit 实现并附 Host + OS 证据。

### WI-2 首批 API 集合（解决 `IoUninitializeWorkItem` 配对问题）

- **推荐首批（最小且配对闭合）3 个导出**：`IoAllocateWorkItem`、`IoFreeWorkItem`、`IoQueueWorkItem`。
- **次批捆绑 3 个导出**：`IoSizeofWorkItem`、`IoInitializeWorkItem`、`IoUninitializeWorkItem`（必须三者同批，杜绝只有 `IoUninitializeWorkItem` 却无 `IoInitializeWorkItem` 的孤儿 API）。若 lead 希望一轮直接做全 6 个，同一表结构加 `kind` 字段（`0=IoAllocate 池句柄`、`1=IoInitialize 驱动存储`）即可，不增加 drain 复杂度——请 lead 选 **3 个（推荐）** 或 **6 个**。
- 明确不支持本轮：`IoQueueWorkItemEx`（3 参数 `IoObject` ABI，静态缺失 68，可在核心三元组验证后作为紧接小切片复用同一 drain 队列扩展 `routine_kind`）、`ExQueueWorkItem`（调用方 `WORK_QUEUE_ITEM` 内联初始化，`wdm.h:27025` `ExInitializeWorkItem` 是 `CFORCEINLINE`，`ExQueueWorkItem` 缺失 90，属旧式非 `PIO_WORKITEM` 句柄族）、`IoTryQueueWorkItem`（缺失 9，返回 BOOLEAN 且走 `IoObject` 模型）。

### WI-3 IRQL、`QueueType` 与设备归属规则

- `IoAllocateWorkItem`/`IoFreeWorkItem`/`IoQueueWorkItem` 要求 `context->current_irql <= 2`（DISPATCH_LEVEL max）；违规返回 handler `-1` → `HOSTCALL_REJECTED` guest fault 7（均为 VOID 或返回指针的 API，参数违规不走“返回 NULL”假成功，fail-closed 故障明确暴露驱动错误；仅**合法资源耗尽**——宿主表满 32 项或 guest 池分配失败——由 `IoAllocateWorkItem` 返回 `NULL` 正常返回）。
- `IoQueueWorkItem` 仅接受 `QueueType == 1`（`DelayedWorkQueue`），其它一律 fail-closed。
- `DeviceObject` 归属：非 0、可读写前缀验证、属于本驱动设备对象链（用现有 `windows_driver_owns_device` 或 `module` 记录的设备链表校验，与 `shim_rtl_free_unicode_string`/`shim_io_delete_device` 的保护函数一致），拒绝设备对象自身重叠写等危险输入。每次 `IoQueueWorkItem` 与 drain 执行前**再次确认该 `device_object` 仍是活的设备对象**（防止设备被 `IoDeleteDevice`/PnP remove 删除后队列残留用旧地址调回调）。
- 若后续做 `IoInitialize`/`Uninitialize`/`Sizeof` 三件套：按 MS Learn `IRQL Any level` **不限制 IRQL**；`IoSizeofWorkItem()` 返回固定模型存储尺寸常量（建议 `64` 字节，模型从不向该存储读写内部字段，全部元数据在宿主表）；`IoInitializeWorkItem` 的存储指针要求落在某个 **live guest 池分配块范围内**（含 `IoCreateDevice` 设备扩展等池内子区域，排除栈与静态 `.data`）且大小足够；`IoUninitializeWorkItem` 拒绝 `kind != 1` 或 `queued != 0`；`IoFreeWorkItem` 拒绝 `kind != 0`（交叉配对全部 fail-closed）。

### WI-4 `PIO_WORKITEM` 句柄表示与宿主表不变量（不伪造宿主地址、不被 guest 篡改）

- **句柄值**：`IoAllocateWorkItem` 用现有 guest 池分配器 `driver_compat_x64_guest_heap_alloc_tagged` 分配固定 `64` 字节非分页池块（tag 如 `'kWIO'`），返回该 **guest 池块偏移地址**作为 `PIO_WORKITEM`：
  - 它是真实非空 guest 地址，**绝不是宿主虚拟地址**；与仓库现有 `IoAllocateIrp` 记录 `context->irp_allocations[]` 池块指针的做法一致。
  - 模型**从不读取也不依赖**该 guest 块内部内容（`IO_WORKITEM` 对驱动不透明），所有归属/回调/队列状态只存在宿主 `context->work_items[]` 中，guest 即使覆写句柄指向的内存也改不动元数据。
  - 释放时先用现有 `heap_allocations` 表验证 `handle` 精确等于本项记录的 live 池块基址，再 `driver_compat_x64_guest_heap_free` 释放，成功后清零宿主表项（释放失败则表项保留并报错，与 R8 `RtlFreeUnicodeString` 安全释放顺序一致）。
  - 地址重用 ABA：池块释放后其地址可能被后续分配重用，若驱动把**已释放后的陈旧句柄**在新分配发生后再次传入，会指向新项——这与真实 NT 非分页池 UAF/地址重用行为同性质（模型不假装解决 NT 本身的 UAF）；在未重用的正常路径下，free 后表项立即移除，二次 free / queue-after-free 必被拒。若 lead 更倾向完全消除地址重用 ABA，可改为**单调递增不复用的非零 token** 句柄，请在 WI-4 回复时指定（默认推荐池块地址）。
- **表项与 context 字段（宿主结构，放在 `driver_compat_windows_driver_context_t` 尾部追加，不改变已有字段偏移）**：
  ```c
  #define DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX 32U

  typedef struct {
      uint64_t handle;          /* guest pool block offset or embedded storage addr; 0 when slot unused */
      uint64_t device_object;   /* associated PDEVICE_OBJECT */
      uint64_t callback;        /* verified guest WorkerRoutine entry, !=0 only when queued */
      uint64_t context_arg;     /* guest PVOID Context passed to IoQueueWorkItem */
      uint64_t queue_order;     /* nonzero strictly increasing order iff queued == 1 */
      uint32_t queued;          /* 0 or 1 (dequeued to 0 BEFORE callback starts) */
      uint32_t running;         /* 0 or 1 (currently executing in controlled drain) */
      uint32_t kind;            /* 0 = IoAllocateWorkItem pool handle; 1 = IoInitializeWorkItem caller storage */
      uint32_t freed_pending;   /* 1 only when self-freed during running; pool already freed, slot removed at complete */
  } driver_compat_windows_work_item_entry_t;
  ```
  尾部 context 标量：`work_item_count`、`work_item_reserved(=0)`、`work_item_queue_order`、`active_work_item_handle`（当前正在 drain 执行的项句柄，无则 0）、`work_item_quiescing`（STOP drain 完成后由 runner 置 1，置 1 后拒绝一切新 `IoQueueWorkItem`），共 5 个标量。
- **`windows_work_item_table_valid(context)` 纳入 `windows_driver_context_valid`**（与 `windows_dpc_table_valid` 同级）：
  - `work_item_count <= MAX`、`work_item_reserved == 0`；`i >= work_item_count` 的所有槽全部字节为 0；前 `work_item_count` 槽 `handle != 0`、`device_object != 0`、`kind <= 1`、`queued <= 1`、`running <= 1`、`freed_pending <= 1`；
  - `handle` 两两不重复；`queued` 与 `running` 相互独立（允许回调内自重新排队导致 `queued==1 && running==1`），`queued == 1` 当且仅当 `queue_order != 0` 且 `callback != 0`，`queued == 0` 时 `callback == 0 && context_arg == 0 && queue_order == 0`；
  - `freed_pending == 1` 仅允许在该项 `running == 1 && queued == 0` 且 `handle == context->active_work_item_handle` 时成立（表示池块已在回调内释放、待 `complete` 移除槽位）；
  - `queue_order` 不超过 `work_item_queue_order`；`work_item_quiescing` 为 0 或 1（只禁止新的 `IoQueueWorkItem`，表中若仍有残留 `queued` 项由 STOP 逻辑显式检查并 fail-closed，不在表不变量里混为一谈）；
  - `active_work_item_handle == 0` 当且仅当没有任何 `running == 1` 项；且全局 `running == 1` 项至多 1 个，若有则其 `handle == active_work_item_handle`（严格保证单执行槽与不变量一致，一旦 guest 回调异常导致状态漂移立即被 context 校验拦截）。

### WI-5 排队 / 出队 / 回调内重入的精确状态规则

以 `queued` 表示“仍在工作队列中等待执行”，`running` 表示“当前正被受控 drain 执行回调”：

1. `IoAllocateWorkItem` 成功：分配池块、登记槽（`kind=0`、`queued=0`、`running=0`、`device_object`、`handle`），返回 `handle`（正常 C 返回值，RAX 为 guest 地址）。
2. `IoQueueWorkItem(wi, routine, qt, ctx)`：
   - 若 `work_item_quiescing == 1` → fail-closed `-1`。
   - 查表找不到 `handle == wi`（伪造指针、宿主地址、已完成移除的已释放句柄）或找到但 `freed_pending == 1`（回调内已自释放、等待收尾的句柄）→ fail-closed `-1`。
   - `qt != 1`、`routine` 非 verified guest 入口/为 0/落入 hostcall thunk 区、`device_object` 已非活设备 → fail-closed `-1`。
   - `entry->queued == 1`（同一项尚在队列中重复 queue）→ fail-closed `-1`（`IoQueueWorkItem` 返回 VOID 不能返回 FALSE，静默忽略会掩盖驱动错误，故 fail-closed）。
   - `entry->running == 1`（正在执行回调）：仅当 `wi == context->active_work_item_handle`（即**回调内重新排队自身**）允许；否则 fail-closed `-1`。
   - 合法则设置 `callback=routine`、`context_arg=ctx`、`queue_order = ++work_item_queue_order`（溢出则 fail-closed）、`queued = 1`，**立即正常返回**（回调此时未运行）。本次 hostcall 返回 guest 后，guest 继续从 `IoQueueWorkItem` 下一条指令执行。
3. runner drain `take_next`：选 `queued && !running` 且 `queue_order` 最小项 → 完整拷贝表项到局部 `entry_out`（供 runner 取 `callback` 与 `context_arg`）→ 表项置 `queued=0`（**先出队**）、清零 `callback/context_arg/queue_order` 入队字段（`running=1` 期间若发生自重新排队会重新填入这三个字段，互不干扰）并设 `running=1`、`active_work_item_handle = handle`。
4. 回调执行期间（guest 可回调 shim）：
   - 回调内调 `IoFreeWorkItem(自身 handle)`：`queued==0` 已满足且 `wi == active_work_item_handle` → 合法。立即用 `driver_compat_x64_guest_heap_free` 释放 guest 池块（池块内存归还池），表项暂不删除而是设 `freed_pending=1`（保持 `running=1` 与 `active_work_item_handle` 不变，防止回调剩余时间里该句柄被再次 queue 或被二次 free 命中）。待回调返回后 runner 调 `complete(handle)`：要求 `handle == active_work_item_handle`，找到对应 `running==1` 表项后将其压缩移除并清零尾部槽（无论 `freed_pending` 是 0 还是 1；若 `freed_pending==0` 只是正常 `running=1` 结束，则只把 `running=0` 而保留表项供后续复用！——精确规则：`freed_pending==1` 时移除整项，`freed_pending==0` 时仅清 `running=0`），最后清零 `active_work_item_handle`。
   - 回调内自 `IoQueueWorkItem(自身)`：若该项已自释放（`freed_pending==1`）→ fail-closed（先 free 再 queue 自身是驱动 bug）；未 free 则合法重新入队（写入新的 `callback/context_arg/queue_order`、`queued=1`），因 `running=1` 不会被 `take_next` 取出，直到当前回调 `complete` 仅清 `running=0` 后，下次 drain 再按新参数执行。`queued` 与 `running` 独立布尔允许二者短暂同时为 1，配合 `take_next` 条件 `queued && !running` 不会并发重入。**自重新排队、自释放后 queue 拒绝、队列中重复 queue 拒绝三者全部精确自洽！**
5. `IoFreeWorkItem(wi)`（普通路径）：表项必须存在、`freed_pending==0`、`kind==0`、`queued==0`（仍在队列中未出队则 fail-closed）；允许 `running==1` 当且仅当 `wi == active_work_item_handle`（自身回调内自释放，D4 验证）；`running==1` 但不是当前 active 句柄在单执行槽模型下不会发生。预检池块归属（`heap_allocations` 精确基址、非设备/非重叠自身 US 类保护）后释放池块：若非 `running` 项则立即移除表项并压缩尾部；若是 `active` 自身项则按 WI-5.4 设 `freed_pending=1` 留待 `complete` 移除。
6. `IoUninitializeWorkItem`（若纳入）：规则同 `IoFreeWorkItem`，但仅允许 `kind==1` 且 `queued==0`（含 `active` 自身回调内反初始化自身合法——同理设 `freed_pending=1` 标记待 `complete` 移除表项），只移除宿主表登记、**不释放调用方池存储**（caller 随后自己 `ExFreePool` 才释放存储；模型从未读写该存储内部字节，安全无 UAF）。

### WI-6 需要 lead 批准的最小共享钩子清单（实施前逐文件估算，均不改 `driver_compat_dbt.c`/Wire RPC/W3）

1. `kernel/user/driver_compat_windows_shims.h`（纯声明 + context 尾部追加 + 两个 ABI 宏 31→32 + 新 shim ID 枚举值尾部追加）：
   - 新增 `WORK_ITEM_MAX 32U`、entry 结构、上述尾部标量与 `work_items[32]`（每项 5 个 u64 + 4 个 u32 共 56 字节，`32 * 56 = 1792` 加标量对齐约 **1.8 KiB** context 空间）。
   - 若首批 3 个 API：shim ID 从 `0x57494E74U` 起用 3 个（`0x74` allocate、`0x75` free、`0x76` queue）；若做 6 个再用 `0x77`–`0x79`。
   - 声明 3 个内部受控 drain 辅助函数（供 runner 与 Host 测试调用，非 guest 导出）：`driver_compat_windows_shim_work_item_take_next`、`..._work_item_complete`、`..._work_item_has_pending`（返回语义仿 DPC 同名 helper）。
2. `kernel/user/driver_compat_windows_shims.c`（~260 行，shim + 表校验 + drain helper + 导出表项）：
   - `windows_work_item_table_valid` 并接入 `windows_driver_context_valid`；
   - 3 个（或 6 个）shim handler 与 `nt_io_device_exports` 表项（`IoAllocateWorkItem` 导入模块为 `ntoskrnl.exe`，NTSTATUS 无，按上表返回）；
   - `take_next` / `complete` / `has_pending`（`complete` 按 WI-5.4 处理 `freed_pending==1` 移除表项或 `freed_pending==0` 仅清 `running`）。
3. `kernel/user/driver_compat_windows_module.h`（枚举**尾部追加**，不改既有枚举数值）：
   - `DRIVER_COMPAT_WINDOWS_MODULE_WORK_ITEM_RUNNING` 追加到状态枚举尾部；
   - `DRIVER_COMPAT_WINDOWS_MODULE_STEP_WORK_ITEM_COMPLETE` 追加到 step result 枚举尾部（`module.h` 现有枚举值偏移不变，保护其它代码）。
4. `kernel/user/driver_compat_windows_module.c`（约 75–90 行）：
   - 新增 `int driver_compat_windows_module_invoke_work_item(module, routine, device_object, context_arg, fuel)`：前置条件仿 `module_invoke_dpc`（`MODULE_ACTIVE`、`guest.state == HALTED`、`current_irql == 0`、`spinlock_depth == 0`、`irql_depth == 0`、各 `*_result_ready` 与 `io_context`/`operation_context` 干净、routine 非 0/`<= UINT32_MAX`/verified entry/不在 hostcall thunk 区），**不调用 `enter_guest_irql`（保持 PASSIVE 0）**，调 `driver_compat_x64_restart_windows_abi(instance, (uint32_t)routine, device_object, context_arg, 0U, 0U, fuel)`（`RCX=device_object`、`RDX=context_arg`），设 `module->state = MODULE_WORK_ITEM_RUNNING`。（核对 `start_entry_from_state` 对 RFLAGS.IF 的初始化，确保回调在 IF=1 的正常中断使能 PASSIVE 环境执行。）
   - `module_step` 增加 `MODULE_WORK_ITEM_RUNNING` 分支（约 15 行，放在 `DPC_RUNNING` 分支旁）：要求回调返回时 `driver_context->current_irql == 0 && spinlock_depth == 0 && irql_depth == 0 && (instance->rflags & X64_RFLAGS_IF)`，满足则 `module->state = MODULE_ACTIVE` 并返回 `STEP_WORK_ITEM_COMPLETE`，否则 `module_mark_failed` 返回 `FAILED`（若回调在 DISPATCH 下返回或忘了降回 PASSIVE、或持自旋锁返回，直接 fail-closed 判驱动错误——正好落实 WDK `_IRQL_requires_(PASSIVE_LEVEL)` 与 `_IRQL_requires_same_`）。
   - `module_clear_driver_context` 末尾增加清零 work item 标量与 32 个表项（约 5 行循环）。
   - `module_destroy` 前置拒绝条件（`2244` 附近）增加 work item 宿主表非空检查（若有未 free 工作项泄漏则拒绝销毁并走 runner STOP 失败路径；或参照 namespace 由 runner 判定 fail-closed——推荐 `module_destroy` 拒绝，与池归属泄漏安全原则一致，请 lead 确认）。
5. `kernel/user/driver_compat_windows_runner.c`（约 115–130 行）：
   - 新增 `runner_work_item_service_one(deadline_ticks)` 与 `runner_work_item_drain(deadline_ticks)`（仿 `runner_dpc_service_one_mode`/`runner_dpc_drain_mode` 的 fuel/deadline/批量 `SYS_YIELD`/`module_step` 循环，但 step 期望 `STEP_WORK_ITEM_COMPLETE` 而非 `STEP_DPC_COMPLETE`，完成后再校验 `module.state == ACTIVE && guest.state == HALTED` 和 context IRQL/spinlock/irql 全 0 并调 `shim_work_item_complete`）：
     - 单次 drain 循环最多执行 **`DRIVER_COMPAT_RUNNER_WORK_ITEM_DRAIN_MAX`（建议 32）** 次回调（若仍有 pending 且不是因 quiescing 则由调用方决定是否继续或判超预算），单次回调 deadline 用独立 `DRIVER_COMPAT_RUNNER_WORK_ITEM_MAX_TICKS`（如 5–10 秒墙钟上限）与 fuel（如 `DRIVER_COMPAT_RUNNER_REQUEST_FUEL` 或 `DPC_FUEL` 量级，建议 `1<<24` 与 DPC 一致）。
     - **严禁**把 work item 接入 `driver_compat_windows_shim_dpc_take_next` 或伪装成 DPC。
   - 正常空闲 drain 接入点：`runner.c:6226` 主循环现有 `if (runner_dpc_service_one_mode(0U, 0) < 0)` 之后，增加 `if (runner_work_item_service_one(0U) < 0)`（每次循环最多处理 1 个 work item，天然让出循环去服务新 IOCTL/控制请求；若回调返回即下次循环再取下一个，自旋 drain 不会饿死外部 STOP/IOCTL 请求）。
   - STOP/unload 接入点（`runner_orderly_stop` `5846-5915`）：
     1. 在 `runner_close_sessions_for_stop()` 与首轮 `runner_dpc_drain()` 后、**`runner_remove_pnp_device()` 之前**执行 `runner_work_item_drain(...)`（此时设备对象尚未删除，回调 `DeviceObject` 参数仍有效）；
     2. drain 完成后将 `driver_context.work_item_quiescing = 1U`（此后 `IoQueueWorkItem` 全部 fail-closed，而 `IoFreeWorkItem` 仍可被后续清理或 `DriverUnload` 调用）；
     3. 在 `runner_remove_pnp_device()` 后、`module_stop`（`DriverUnload`）**之前**再次检查 `!has_queued_work_items`（若 PnP remove 路径或残留回调导致仍有 `queued` 项则 fail-closed STOP abort）；
     4. `DriverUnload` 结束后、`module_destroy` 之前：检查 work item 表是否已清空（驱动应已在 `DriverUnload` 中 `IoFreeWorkItem` 所有分配项；若有未释放泄漏则 fail-closed，日志打印如 `work items leaked at unload` 后走 abort/exit 非 0，不进入 `orderly stop completed`）。
   - **不改** `runner_abort_module` 逻辑本身（它已调 `module_abort` → `module_clear_driver_context` 清表并 `runner_exit` 非 0）。

### WI-7 测试计划（获批实施后再执行，以下命令与证据本轮未产生）

Host（全部 `calloc` 分配大结构 `context`/`module`/`instance`）：
- 正：
  - allocate 合法本驱动设备 → 池块地址非空且在 `heap_allocations` 中 → queue 后 `IoQueueWorkItem` 返回但**回调计数仍为 0**（验证未内联同步执行）→ `take_next` 出队后 `queued==0, running==1` → `complete` 后 `running=0` 且计数/句柄清零；
  - 两个以上 work item FIFO `queue_order` 顺序；
  - 回调内自 `IoQueueWorkItem` 自重新排队（模拟一次后停止）：本次 `complete` 后新项仍为 `queued=1`，下次 `take_next` 可取出第二次执行；
  - 回调内自 `IoFreeWorkItem(自身)`：回调内 free 后池块立即释放、句柄再 queue/再 free 被拒，`complete` 后表项移除且宿主表为空；
  - `module_clear_driver_context`（经 `module_abort`/`module_destroy`）后表全零。
- 负（宿主表/池块数不变，非法 guest 调用均为 `HOSTCALL_REJECTED`）：
  - 跨驱动/非本驱动 `DeviceObject` 或 DriverObject 传入 allocate；IRQL=3 调 allocate/queue/free（IRQL=1、2 正测通过）；
  - queue 传非 `DelayedWorkQueue`（0/2/3/7/32 各测）、NULL 回调、奇数/未验证代码地址、hostcall thunk 区地址当回调；
  - 对已 `queued=1` 项重复 queue；对已 free 句柄 double free 和 queue-after-free；传纯伪造地址/`0x100000000`/指向宿主句柄格式的非表地址；free 仍 `queued=1` 的项；
  - 删除/释放关联 `DEVICE_OBJECT` 后对该 work item queue（设备失效防护）；
  - 非 `active_work_item_handle` 的项在 `running=1` 时 queue 被拒；`complete` 传错 `handle` 被拒；
  - 表满 32 项时第 33 次 `IoAllocateWorkItem` 返回 **`NULL` 正常返回值（非 fault）**；
  - guest 覆写池句柄指向块的全部字节，宿主表元数据与归属校验完全不受影响；`windows_work_item_table_valid` 对构造的非规范状态（如 `work_item_quiescing=1` 却有 `queued=1`、`active_work_item_handle` 与 `running` 计数不符等）拒绝。

OS QEMU（自研 `.sys` fixture，真实 ring3 DBT 沙箱执行，稳定预编译 `kernel.elf`）：
- 正路径（自研 fixture + Ring 3 IOCTL 客户端 + 本切片控制客户端）：
  1. IOCTL-A 调 `IoAllocateWorkItem` + `IoQueueWorkItem`（回调 `Context` 传池/扩展内已验证指针），**同一 IOCTL 返回前读取全局 `callback_ran` 计数仍为 0**（若模型错误地内联执行回调，此断言立即失败）；客户端收到 IOCTL-A 成功且计数为 0。
  2. runner 返回主循环空闲 drain 执行回调：回调内检查参数 `DeviceObject` 等于预期设备对象、`Context` 等于传入值，并调用已支持的 `KeGetCurrentIrql`（shim `0x57494E1F`）确认 **`current_irql == 0 (PASSIVE_LEVEL)`**，更新 `callback_ran` 计数与结果数据后返回。
  3. Ring 3 客户端随后轮询 IOCTL-B 读到回调已执行且结果/IRQL/参数全部正确（证明回调确实发生在 `IoQueueWorkItem` 返回**之后**的受控 drain 点）。
  4. 另测回调内自释放 `IoFreeWorkItem(自身)` 正路径：回调标记 `self_freed=1` 后调 `IoFreeWorkItem`，安全返回 runner，后续 IOCTL 读回 `self_freed` 且池归属表无该项，STOP/unload 正常完成。
  5. 完整 STOP（含 STOP 前 drain 至少一项在 IOCTL 排队但尚未被空闲 drain 执行的 work item）→ `DriverUnload` 释放剩余 work item → `orderly stop completed` → `exit status = 0` → `started manifest` 重启 → 新实例 work item 队列计数/句柄干净（重启后新分配工作正常，旧句柄若伪造重放被拒绝）→ IOCTL 再 PASS → `M9-OK`/`M10`。
- 负向门禁（独立 fixture 变体，精确验证各自防护层）：
  - double free / queue-after-free 变体：第一项释放成功后再次 `IoFreeWorkItem`（或 `IoQueueWorkItem`）同一句柄 → 串口 `DriverEntry execution failed`（或在 IOCTL 中调则由专用负门禁让 IOCTL 触发 hostcall fault 并核对 `guest fault = 7`、无伪造成功）→ `guest fault = 7`、`entry NTSTATUS = 0`（若在 DriverEntry 触发）/ runner 非 0 退出、`M9-OK`/`M10` 仍在；
  - `free` 仍 `queued=1` 的项、`bad QueueType = CriticalWorkQueue(0)`、伪造 `WorkerRoutine` 为未验证地址、跨设备对象句柄；
  - 回调内返回时错误地把 IRQL 停在非 0（如回调内调 `KeRaiseIrql` 后不降回）→ module step 判 fail-closed、runner abort 非 0 退出、**无** `orderly stop completed`；
  - 回调无限自重新排队耗尽 STOP 前 drain 预算（或 quiescing 后再 queue）→ STOP fail-closed abort，绝不出现 `orderly stop completed`；
  - 重启后旧句柄重放（新 runner 实例中向旧数值句柄发 queue/free）→ 被拒绝。
- 交叉回归：Host 全量 `test-windows-driver-compat-host.ps1` + 既有 DPC/Storport 单测（因 context 表与 ABI 版本变化，必须全跑）+ 真实 `Null.sys`/`volume.sys` QEMU 生命周期与 WdBoot PE 边界回归 + 静态导入扫描对比。

---

## 5. 静态导入数据与共现分析（仅静态数据，非运行证据）

扫描方法与 `scripts/audit-windows-real-driver-gaps.py` 完全一致的 485 个 AMD64 Native `.sys`（只读 PE 导入表，与当前 `nt_io_device_exports` 对比；完整数据归档 `docs/evidence/windows-workitem-design/workitem-static-cooccurrence.json`）。

### 5.1 Work Item 相关导出缺失驱动数

| 导出符号 | 缺失驱动数 | 说明 |
| --- | ---: | --- |
| `IoAllocateWorkItem` | **164** | 本批核心 3 件套 |
| `IoFreeWorkItem` | **162** | 与 Allocate 高度配对 |
| `IoQueueWorkItem` | **136** | 核心 queue |
| `ExQueueWorkItem` | 90 | 旧式 `WORK_QUEUE_ITEM` API（`ExInitializeWorkItem` 在 WDK 内联，故内联初始化不产生导入） |
| `IoQueueWorkItemEx` | 68 | `IO_WORKITEM_ROUTINE_EX` 3 参数回调，不同 ABI |
| `IoSizeofWorkItem` | 37 | `IoInitializeWorkItem` 族 |
| `IoInitializeWorkItem` | 35 | 与 `IoSizeofWorkItem`/`IoUninitializeWorkItem` 捆绑 |
| `IoUninitializeWorkItem` | 28 | 同上，不能单独配对 allocate |
| `IoTryQueueWorkItem` | 9 | 另一 Ex/BOOLEAN 变体 |

### 5.2 关键静态结论（防止高估收益）

- **“仅缺核心 work item 三件套”或“仅缺全部 work item 相关 9 个 API”的驱动数量均为 `0`**（即没有任何驱动只要补 work item 就能静态导入零缺失）。
- 与 `IoWMIRegistrationControl` 和其它主要缺口的**共缺失驱动数**（同时缺行与列两个符号的驱动数）：

| 符号 A \ 符号 B | WMI Reg Control | ObRef By Handle | MmMap Locked Cache | IoAllocate Work Item | IoQueue Work Item | IoAllocateMdl | IoFreeMdl |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `IoWMIRegistrationControl` | 250 | 102 | 110 | 118 | 101 | 95 | 97 |
| `ObReferenceObjectByHandle` | 102 | 190 | 120 | 97 | 79 | 100 | 103 |
| `MmMapLockedPagesSpecifyCache` | 110 | 120 | 183 | 91 | 73 | 121 | 122 |
| `IoAllocateWorkItem` | 118 | 97 | 91 | 164 | 134 | 81 | 80 |
| `IoQueueWorkItem` | 101 | 79 | 73 | 134 | 136 | 65 | 65 |

- 总缺失数最少但仍缺 `IoAllocateWorkItem` 的真实驱动示例：
  - `mshidumdf.sys`（共缺 5 个）：还缺 `IoFreeWorkItem`、`IoOpenDeviceRegistryKey`、`IoQueueWorkItemEx`（注意是 Ex 版）、`IoReleaseCancelSpinLock`；
  - `winmad.sys`（共缺 7 个）：还缺 `IoWMIRegistrationControl`、`KeAcquireGuardedMutex`/`KeInitializeGuardedMutex`/`KeReleaseGuardedMutex`；
  - `wmiacpi.sys`（共缺 10 个）：还缺 `ExQueueWorkItem`、`IoQueueWorkItemEx`、`IoWMIRegistrationControl` 等（仓库目前对 `wmiacpi` 只有特定 pinned `KMUTEX`/对象字段的局部模型，见 `shims.c:7303`、`7570`，并非完整 work item/WMI 支持）。

## 6. 一页：后续暂缓/候选组之间的依赖排序建议（供 lead 排期）

基于上面的共现数据与模型依赖风险，建议按以下顺序推进（每组都坚持先语义模型后实现，不用假成功补数）：

1. **第一组：受控 Work Item 核心三元组（本设计）+ 紧随的 `IoSizeof`/`Initialize`/`Uninitialize` 三件套与 `IoQueueWorkItemEx`**
   - 原因：自身生命周期边界可用宿主表严格证明；需要一次性获批第 5 节最小 runner/module drain 钩子，钩子建好后 `IoQueueWorkItemEx`（缺失 68）只是增加 `routine_kind` 与 3 参数寄存器映射的小增量。
   - 落地后立即解锁的高共现小配套：`KeAcquireGuardedMutex`/`KeInitializeGuardedMutex`/`KeReleaseGuardedMutex`、`IoReleaseCancelSpinLock`（因为 `winmad.sys`、`mshidumdf.sys` 等最小缺口驱动主要卡在这些小件上）。
2. **第二组：MDL 分配/构建与锁定页映射切片**
   - 内部依赖顺序：`IoAllocateMdl`(148) / `IoFreeMdl`(152) / `MmBuildMdlForNonPagedPool`(**115**；注意驱动导入名是 `MmBuildMdlForNonPagedPool` 而非 `IoBuildMdlForNonPagedPool`) → `MmMapLockedPagesSpecifyCache`(183) / `MmUnmapLockedPages`。
   - 原因：`MmMapLockedPagesSpecifyCache` 与 `IoAllocateMdl` 共缺失高达 **121/148**、`IoFreeMdl` **122/152**，拆开单做 `Map` 不做 `Allocate/Free` 几乎解锁不了任何驱动；需先在宿主侧建 MDL 描述符表（guest 缓冲区范围/长度校验）并复用现有 `alias_regions` 映射机制，工作量与风险高于 work item 但在本沙箱可闭环。
3. **第三组：`ObReferenceObjectByHandle`（190）及对象句柄引用计数配对**
   - 依赖：需要明确的 guest 句柄→宿主对象类型表（与现有 `ZwOpenKey` 注册表句柄、IRP/File 对象归属区分），并与已有 `ObfDereferenceObject` 严格配对（引用计数溢出/下溢与伪句柄拒绝）。和 MDL/取消路径（`IoCancelIrp`）独立但常在同驱动共现（与 `MmMapLockedPages` 共缺失 120/190）。
4. **第四组（最高缺失但最重依赖）：`IoWMIRegistrationControl`（250）**
   - 原因：缺失最高且与 Work Item（118/164）共现最高，但真实 WMI 驱动同时缺 WMI 回调分发（`IRP_MJ_SYSTEM_CONTROL`/`WMI` GUID 注册、`IoWMIRegistrationControl` 四种操作码 `WMIREG_ACTION_REGISTER` 等）以及 `IoQueueWorkItemEx`/`ExQueueWorkItem`、GuardedMutex、MDL 等；因此放在 work item drain 模型和句柄/对象基础稳定之后再做，先交 WMI 注册/查询/回调 IRP 模型设计并明确 `IoWMIRegistrationControl` 不做假注册成功。

---

## 7. 请 deepseek 审批的具体问题清单

1. **是否批准第 WI-6 节最小共享钩子**（`shims.h` context 尾部追加 + 两 ABI 宏 31→32、`module.h/.c` 新增 `WORK_ITEM_RUNNING`/`STEP_WORK_ITEM_COMPLETE` 与 PASSIVE 调用函数及 `module_clear_driver_context` 清理、`runner.c` 空闲 drain 与 STOP drain/quiescing 钩子）？若共享 `runner.c`/`module.c` 当前因 Storport 工作不便触碰，可指定在集成 worktree 由本地团队代合钩子，Kimi 只交 `shims.c`/测试代码。
2. **首批 API 集合**：选 3 个（`IoAllocate`/`IoFree`/`IoQueue`，推荐）还是一轮 6 个（含 `IoSizeof`/`Initialize`/`Uninitialize`）？
3. **句柄表示**：默认推荐 guest 池块地址（与 `IoAllocateIrp` 模型一致，池计数随 free 回落）；是否同意 WI-3 中“allocate 必须传本驱动设备对象（不支持 DriverObject 非 queue 场景）”、坏 `QueueType`/重复 queue 采用 VOID fail-closed `HOSTCALL_REJECTED`？
4. **单线程边界确认**：明确不支持“queue 后同线程立即阻塞等回调完成”的驱动模式（会诚实超时/fuel 失败，不伪造）；`DriverUnload` 结束仍有未 free work item 时 STOP 拒绝并 fail-closed（而非仅打 warning），请确认。
