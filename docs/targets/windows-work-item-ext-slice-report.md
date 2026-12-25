# Windows Work Item 扩展切片报告（R14：`IoQueueWorkItemEx` / `ExQueueWorkItem`）

- 分支：`kimi/windows-workitem-ext-r14`（worktree `C:\Users\scree\Desktop\os-kimi-win-r14`）
- 基线：`86e65a4bbea57c09695aa1842be14a7713f2244f`（`windows-integration-r2` @ R13 合并后）
- Commit 结构：预备代码/测试/证据 commit `200123c90539d635dae58c214043b4216e2d5961` + 后续证据 commit（补入 `work-item-embedded` 限时放行补跑 9/9 PASS 证据与报告更新；未 amend/改写前一 commit）。最终分支 tip 哈希见交付信 `20261225-kimi-to-deepseek-020.md`。
- 交付性质：在既有“单 runner 受控串行 drain”模型上补齐官方回调 ABI 与 QueueType 契约不同的两个扩展 work item 接口，以及池化 `WORK_QUEUE_ITEM` 支持。本切片不是 Windows 内核、真实 SMP worker thread pool、StorAHCI 或任意微软驱动完美兼容的声明。
- 目标 NT 版本标签：profile `nt_io_device_10_0_26100_9974`；`10.0.26100.9974` 目标 PDB 布局仍为 **UNVERIFIED**（本切片未引入新的 PDB 相关结构布局假设，`WORK_QUEUE_ITEM` 布局取自公开 WDK `wdm.h` 与 x64 自然对齐）。

## 1. 官方契约核对（WDK 头文件 + Microsoft Learn）

核对来源：
- 本地公开 WDK 缓存 `wdk-10.0.26100.6584/km/wdm.h`（与目标 26100 系列同族公开 WDK 头文件）。
- Microsoft Learn 在线页面（2026-12-25 抓取确认）：
  - `IoQueueWorkItemEx`：`https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-ioqueueworkitemex`（`ms.date` `2018-04-30T00:00:00Z`）
  - `IO_WORKITEM_ROUTINE_EX`：`https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nc-wdm-io_workitem_routine_ex`（`ms.date` `2023-01-09T00:00:00Z`）
  - `ExQueueWorkItem`：`https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-exqueueworkitem`（`ms.date` `2022-12-12T00:00:00Z`）
  - `ExInitializeWorkItem`：`https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-exinitializeworkitem`（`ms.date` `2022-12-12T00:00:00Z`）
  - `IoTryQueueWorkItem`（官方现网页已 404，仅存 previous-versions 存档）：`https://learn.microsoft.com/en-us/previous-versions/windows/hardware/kernel/dn683917(v=vs.85)`

### 1.1 原型、参数个数、IRQL、QueueType 与生命周期差异表

| 项 | `IoQueueWorkItem`（R12 已有） | `IoQueueWorkItemEx`（本轮新增） | `ExQueueWorkItem`（本轮新增） |
| --- | --- | --- | --- |
| WDK 声明位置 | `wdm.h` Io 段 | `wdm.h:35868-35875` | `wdm.h:27058` 附近 |
| 函数签名 | `VOID(PIO_WORKITEM, PIO_WORKITEM_ROUTINE, WORK_QUEUE_TYPE, PVOID)` | `VOID(PIO_WORKITEM, PIO_WORKITEM_ROUTINE_EX, WORK_QUEUE_TYPE, PVOID)` | `VOID(PWORK_QUEUE_ITEM, WORK_QUEUE_TYPE)` |
| Win64 寄存器 | `RCX`=句柄, `RDX`=Routine, `R8`=QueueType, `R9`=Context | `RCX`=句柄, `RDX`=Routine, `R8`=QueueType, `R9`=Context | `RCX`=WorkItem 指针, `RDX`=QueueType |
| 允许调用方 IRQL | `<= DISPATCH_LEVEL` | `<= DISPATCH_LEVEL`（模型校验 `current_irql <= 2`） | `<= DISPATCH_LEVEL`（模型校验 `current_irql <= 2`） |
| QueueType | 仅 `DelayedWorkQueue(1)` | **必须 `DelayedWorkQueue(1)`**（Learn 原文 “Drivers must specify DelayedWorkQueue.”） | `CriticalWorkQueue(0)` 或 `DelayedWorkQueue(1)`；`HyperCriticalWorkQueue(2)` 系统保留；其余枚举值拒绝 |
| 句柄 / 存储来源 | `IoAllocateWorkItem`（池块）或 `IoInitializeWorkItem`（调用方内嵌存储） | **仅** `IoAllocateWorkItem` 或 `IoInitializeWorkItem` 产物（同 origin 0/1，不得为 Ex WQI） | 调用方 `WORK_QUEUE_ITEM`（本模型要求 32B、8 对齐、落在驱动 live 非分页池块内，排除静态 `.data`/`.bss`、DEVICE_OBJECT/DRIVER_OBJECT 头、其他已登记工作项跨度） |
| 回调 C 类型 | `IO_WORKITEM_ROUTINE`（2 参） | `IO_WORKITEM_ROUTINE_EX`（3 参，`wdm.h:35853-35864`） | `WORKER_THREAD_ROUTINE`（1 参，`wdm.h:27007-27016`） |
| 回调寄存器 | `RCX=DeviceObject`, `RDX=Context` | `RCX=IoObject`（allocate 时的 DeviceObject 或 initialize 时的 IoObject）, `RDX=Context`（queue 传入）, `R8=IoWorkItem`（句柄本身） | `RCX=Parameter`（来自 `WORK_QUEUE_ITEM.Parameter`，偏移 `0x18`） |
| 回调 IRQL | `PASSIVE_LEVEL` | `PASSIVE_LEVEL`（模型串行 `current_irql==0` 调用，驱动内 `KeGetCurrentIrql()==0` 验证） | `PASSIVE_LEVEL`（Learn 原文 “in the context of a system thread at IRQL PASSIVE_LEVEL”） |
| 初始化方式 | `IoAllocateWorkItem` / `IoInitializeWorkItem` | 同左 | `ExInitializeWorkItem`（WDK `wdm.h:27025-27036` 为 `CFORCEINLINE`，内联写 `WorkerRoutine`、`Parameter`、`Flink=NULL`，故驱动通常**不导入** `ExInitializeWorkItem`） |
| 释放/反注册配对 | `IoFreeWorkItem` / `IoUninitializeWorkItem` | 同左（origin 不变） | 无 `ExFreeWorkItem` API；Learn 明确由**回调在不再需要时用 `ExFreePool`/`ExFreePoolWithTag` 释放存储**；模型宿主表项在回调结束且未自重新排队时自动移除 |

`WORK_QUEUE_ITEM` x64 布局（`wdm.h:27018-27022`）：
- `LIST_ENTRY List`：`Flink @ 0x00`、`Blink @ 0x08`
- `PWORKER_THREAD_ROUTINE WorkerRoutine`：`@ 0x10`（16）
- `PVOID Parameter`：`@ 0x18`（24）
- 总大小 **32 字节**（8 字节对齐）。

## 2. 模型设计与改动面

### 2.1 `kind` 编码与表项跨度（context ABI 32 不变）

`driver_compat_windows_work_item_entry_t.kind`（`uint32_t`）编码：
- 低 8 位为 origin：`0 = IoAllocateWorkItem`（16 对齐池基址）、`1 = IoInitializeWorkItem`（8 对齐内嵌存储）、`2 = ExQueueWorkItem` 的 `WORK_QUEUE_ITEM`（32B 跨度，`device_object == 0`）。
- `0x100` 位（`WINDOWS_WI_EX_KIND_FLAG`）表示该 Io 项本次以 `IoQueueWorkItemEx` 的 3 参回调风味排队。
- `windows_work_item_table_valid` 白名单合法值：`{0, 1, 2, 0x100, 0x101}`。
- 重叠判定使用 `windows_work_item_span_bytes(kind)`（origin 2 为 32B，其余为 64B）：因此紧邻 32 字节间隔的 `WORK_QUEUE_ITEM` 数组元素不会误判重叠，而 64B 内嵌 Io 工作项重叠仍被拒绝。
- `IoFreeWorkItem` 检查 `origin == 0`（因此池项以 Ex 风味排队/完成后释放依然合法）；`IoUninitializeWorkItem` 检查 `origin == 1`；普通 `IoQueueWorkItem` 拒绝 `origin == 2` 并在排队成功时清 `0x100` 位复位为普通 2 参风味；`IoQueueWorkItemEx` 拒绝 `origin == 2`、要求 `device_object` 仍归本驱动，并置 `origin | 0x100`。

**结构尺寸与 ABI 证明**：`work_items` 数组仍在 `driver_compat_windows_driver_context_t` 内，`sizeof(driver_compat_windows_work_item_entry_t) == 56` 不变，context 版本号保持 **`32U`**，Wire RPC、上下文偏移、消息格式零改动。Host 测试对 `sizeof==56` 与 ABI 31 拒绝、ABI 32 接受均有断言。

### 2.2 内部 C 接口签名扩展（非 ABI、非共享内核钩子）

`driver_compat_windows_module_invoke_work_item` 由 5 参改为 6 参：
- 旧：`(module, routine, device_object, context_arg, fuel)`
- 新：`(module, routine, arg1, arg2, arg3, fuel)`，内部 `driver_compat_x64_restart_windows_abi` 收到 `(arg1, arg2, arg3, 0U, fuel)`，即 `RCX=arg1, RDX=arg2, R8=arg3`；去掉了原先 `device_object` 非零且 `<=UINT32_MAX` 的参数限制（`ExQueueWorkItem` 的 `Parameter` 允许为 0 或任意 64 位指针/token）。`routine` 必须已验证非 thunk、`module` 非 quiescent、`current_irql/spinlock/irql_depth` 为 0 等校验保持不变。
- 调用映射在 `runner_work_item_service_one`（`kernel/user/driver_compat_windows_runner.c`）：
  - `kind == 2` -> `(item.context_arg, 0, 0)`（`Parameter` 放 `RCX`）
  - `item.kind & 0x100` -> `(item.device_object, item.context_arg, item.handle)`（`RCX=IoObject, RDX=Context, R8=IoWorkItem`）
  - 其他 -> `(item.device_object, item.context_arg, 0)`（R12 原 2 参行为）
- 受影响文件清单（精确 3 处生产代码 + 2 处既有 Host 测试调用点）：
  - `kernel/user/driver_compat_windows_module.h`（声明 + 注释）
  - `kernel/user/driver_compat_windows_module.c`（实现）
  - `kernel/user/driver_compat_windows_runner.c`（唯一生产调用点）
  - `tests/windows_work_item_host_test.c`、`tests/windows_embedded_work_item_host_test.c`（各把原调用补第 5 个参数 `0U`，逻辑断言未改，原样 PASS）
- **未触碰共享内核钩子**：无 `kernel/src/` 改动，无 `driver_compat_dbt.c` 改动，无 Wire RPC / context ABI 改动。

### 2.3 `ExQueueWorkItem` 表项登记与自动回收

- `shim_ex_queue_work_item`：
  - IRQL `<= 2`、非 quiescing，`QueueType`（低 32 位）仅允许 0 或 1。
  - 若句柄（即 `WorkItem` 地址）已在表内：要求 `kind == 2` 且非 `queued`/`freed_pending`（同家族重复 queue 拒绝；跨家族如 `IoAllocateWorkItem` 句柄已在表内则直接拒绝）。
  - 新句柄走 `windows_work_item_ex_wqi_storage_valid`：8 对齐、32B guest 可读可写、完整落在 `heap_allocations` 某一 live 池块内、不与 `DEVICE_OBJECT` 头（池块前 `WINDOWS_DEVICE_OBJECT_SIZE` 字节）或 `DRIVER_OBJECT` 头或其他工作项跨度重叠（自重新排队时 `skip_index` 跳过自身）。
  - 从 guest 读 32B `WORK_QUEUE_ITEM`，取 `WorkerRoutine`（`+16`）与 `Parameter`（`+24`）；`WorkerRoutine` 必须非空、非 hostcall thunk、且 `driver_compat_x64_is_verified_entry` 通过。
  - 写入 `kind=2, device_object=0, callback=routine, context_arg=parameter, queue_order=++counter, queued=1`；不篡改 guest 的 `List.Flink/Blink` 字节（runner 用自己的表队列顺序而不改写调用方链表字段）。
- `shim_work_item_complete`：移除条件扩展为 `freed_pending || (kind == 2 && queued == 0)`。
  - kind 2 回调正常返回且未自重新排队 -> 宿主表项自动移除（避免无显式反注册 API 的 kind 2 永久占用表项导致泄漏门禁误报）。
  - kind 2 回调内调用 `ExQueueWorkItem(self, ...)` 自重新排队 -> `queued==1`，`complete` 保留表项并仅清 `running=0`，下轮 drain 重新读取的回调/Parameter 已在 queue 时更新（Host 测试覆盖了自重新排队改 Parameter 的场景）。
  - 调用方池内存的释放完全由驱动回调自己通过 `ExFreePool`（OS 池 shim）完成；`complete` **从不**触碰 guest 池内存，因此不会双释放（Host 测试用真实 guest `ExFreePool` 自释放回调验证，正门禁 OS 测试也通过 `g_ex_pool_free_count` 与驱动卸载后 `orderly stop completed` 无池泄漏证明）。
  - 调用方若排队后驱动卸载前回调一直未跑：STOP 路径先 drain/quiesce 再执行 `DriverUnload`，fixture 在 `DriverUnload` 中释放所有仍存活的池 WQI 块（已自释放的槽位已清零或记录计数避免重复释放——见 §3 生命周期说明）。

### 2.4 `IoTryQueueWorkItem` 本轮暂缓（先交设计/理由）

未导出 `IoTryQueueWorkItem`（shim 表导出数 104 → **106**，不含它），理由：
1. **官方语义是系统级资源与立即执行保证，而非单纯 queue**：官方 previous-versions 存档（`https://learn.microsoft.com/en-us/previous-versions/windows/hardware/kernel/dn683917(v=vs.85)`，`IoTryQueueWorkItem` 现代 Learn URL 已 404）明确：返回 `TRUE` 仅当“系统能够利用当前已分配的资源与线程保证 work item 立即开始执行”（`TRUE` 表示 work item 已被排队且**保证立即开始**——调用方据此在分页写出等关键前向进展路径上不必再走慢速回退；若返回 `FALSE` 则未排队，调用方须自行回退）。
2. 当前模型是**单 runner 协作式 drain**：只有 runner 空闲循环或在安全点 drain 时回调才会执行，不存在一组独立预分配的系统 worker 线程资源可以诚实地对 guest 承诺“调用返回前已开始执行”。若在 `IoTryQueueWorkItem` 里仅做 `IoQueueWorkItemEx` 然后恒返回 `TRUE`，会对依赖立即执行保证的驱动撒谎；若恒返回 `FALSE` 又迫使调用方走非预期回退分支。
3. 官方原型（`wdm.h:35899` 附近）与 `IoQueueWorkItemEx` 一样使用 `PIO_WORKITEM_ROUTINE_EX`（3 参回调），故未来实现时的 ABI 映射可直接复用本轮 `kind | 0x100` 机制。要诚实支持需先具备“独立后台执行线程/即刻抢占调度点 + 明确资源配额与回退策略”，建议待多线程 runner 或调度器钩子单独立项。静态导入扫描显示仅 **9** 个真实 `.sys` 因缺 `IoTryQueueWorkItem` 无法清零缺失（远低于 `ExQueueWorkItem` 的 90 和 `IoQueueWorkItemEx` 的 68），本轮暂缓性价比高、范围可控。

## 3. Fixture 与测试设计

Fixture：`tests/fixtures/windows_wdm_ext_work_item_driver.c`（自研非微软 PE32+ x64 `.sys`），由 `scripts/build-windows-wdm-ext-wi-fixture.ps1` 用 MinGW gcc + `lld-link` 编译 1 个正变体 `wdm_extwi.sys` 与 10 个负变体 `wdm_extwi_neg1..10.sys`。导入 13 个 `ntoskrnl.exe` 符号，0 未支持导入。

- 驱动设备扩展 256B：`+16` 为 64B `IoInitializeWorkItem` 存储 `g_ext_wi`，`+128` 为 32B `WORK_QUEUE_ITEM` 槽位 `g_wqi_ext`；`g_pool_wi` 来自 `IoAllocateWorkItem(g_dev)`。
- `EXT_IOCTL = 0x00224E00`（缓冲输入 16B、输出 80B）：
  - `op=1` 查询回调计数、IRQL、3 参 Io Ex 参数 `a1/a2/a3`、句柄地址、Ex `Parameter` 等（magic `0x45575449 @ +72`）。
  - `op=2` 池项 `IoQueueWorkItemEx(cb_io_ex, 1, in_ctx)`；`op=3` 内嵌项 `IoQueueWorkItemEx`；返回排队前后 `g_io_ex_count`（客户端断言相等，证明**未内联**执行）。
  - `op=4` `ExAllocatePool2` 分配 64B 池块放 `WORK_QUEUE_ITEM`，`WorkerRoutine=cb_ex_wqi`、`Parameter=0x50000000+n`，`ExQueueWorkItem` 的 QueueType 取输入低 32 位（客户端分别传 0 与 1）。
  - `op=5` 分配池 WQI 并以 `Parameter=自身池块地址` 排队 `cb_ex_wqi_self_free_pool`（官方池 WQI 回调自释放模式）。
- 生命周期配对：`op=4` 分配的池块记录在 `g_wqi_pool_ptrs[0..g_wqi_pool_n)` 中，由 `DriverUnload` 统一 `ExFreePool`；`op=5` 的池块**不进入该数组**，由回调内 `ExFreePool(Parameter)` 自释放。两类池块集合不相交，`DriverUnload` 不会触碰已自释放块，无 double-free。

## 4. 运行证据与结果（自研 OS x86-64 QEMU Ring 3 DBT runner）

> 以下 OS 证据全部来自自研 OS 内核启动后在自研 OS Ring 3 DBT runner 中执行 `.sys`；宿主仅用于交叉编译 `.sys`/runner 和发起 QEMU。无 Windows/Linux VM 内核执行驱动，无宿主机内核代跑。

### 4.1 专用 Host 测试（模型级，不冒充 OS 运行证据）

命令：
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-work-item-ext-host.ps1
```

覆盖 6 组 PASS：
1. `IoQueueWorkItemEx` 3 参寄存器（`RCX=IoObject, RDX=Context, R8=IoWorkItem`）与 origin 保持（池项 Ex 后可 `IoFreeWorkItem`、内嵌项 Ex 后可 `IoUninitializeWorkItem`）。
2. `ExQueueWorkItem` 1 参 `RCX=Parameter`（64 位 token 与 `NULL=0`）、QueueType 0/1、kind 2 完成自动移除。
3. 真实 guest 代码回调内调用 `ExFreePool` 自释放池存储 + 宿主表项自动移除（无双释放）。
4. QueueType 规则（Io 仅 1；Ex 仅 0/1）、坏回调（含 `WORK_QUEUE_ITEM` 内坏 `WorkerRoutine` 字段与 hostcall thunk 地址）、四方向跨家族混用拒绝。
5. 32B 间距数组 vs 64B 内嵌跨度重叠判定、越界/非池/设备头重叠存储拒绝。
6. 自重新排队重读 struct 更新 Parameter 与完成移除、Ex→plain 风味复位、`kind` 白名单拒绝、ABI 31 拒绝。

### 4.2 R14 OS QEMU 正/负门禁（11 组）

命令：
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-ext-work-item-qemu.ps1 `
  -Mode All -WaitSeconds 240 `
  -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
  -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
  -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf'
```
（`KernelImage` 为稳定内核基线 ELF；runner ELF 每次由 `package-windows-driver-compat.py` 用本 worktree 当前源码重新编译链接。）

正门禁内容（ID `65260`，`KimiExtWI`）：
- `IoQueueWorkItemEx` boot 排队未内联、`PASSIVE_LEVEL`（IRQL=0）drain，3 参 `RCX/RDX/R8` 逐一核对。
- IOCTL `op=2`（池项 Ex）与 `op=3`（内嵌项 Ex）：返回时回调未跑，drain 后 Context/IoWorkItem 句柄/IoObject/IRQL 精确匹配。
- `ExQueueWorkItem`：Critical(0) 与 Delayed(1) 均跑通，1 参回调 `RCX=Parameter`、IRQL=0。
- 池 WQI 回调内自 `ExFreePool`：回调计数、自释放计数、`Parameter` 回读、IRQL 验证，随后控制客户端 STOP → `DriverUnload` → `orderly stop completed`（exit status 0，无工作项/池泄漏）→ 自动重启 manifest `65260` → 新实例完整重跑 a–e 全部通过 → 控制客户端与数据客户端双双 `PASS`。
- 非法 IOCTL 返回 `0xC0000010`（十进制 `3221225488`）。

负门禁内容（ID `65270`–`65279`）：
- `1`（`neg1`）：`IoQueueWorkItemEx` QueueType=0 → DriverEntry 阶段 hostcall fault `7`，runner `exit status = 9`。
- `2`（`neg2`）：`ExQueueWorkItem` QueueType=2（HyperCritical 保留）→ DriverEntry fault 7。
- `3`（`neg3`）：同 WQI 未执行前重复 `ExQueueWorkItem` → fault 7。
- `4`（`neg4`）：`IoQueueWorkItemEx` 传未验证坏回调 `0x100000000` → fault 7。
- `5`（`neg5`）：`WORK_QUEUE_ITEM.WorkerRoutine` 字段为坏地址 `0x12345` → fault 7。
- `6`（`neg6`）：对 kind 2 Ex WQI 调普通 `IoQueueWorkItem` → fault 7。
- `7`（`neg7`）：静态 `.data` 非池 `WORK_QUEUE_ITEM` → fault 7。
- `8`（`neg8`）：对 kind 2 Ex WQI 调 `IoQueueWorkItemEx` → fault 7。
- `9`（`neg9`）：在 `IoAllocateWorkItem` 句柄上伪造合法 `WorkerRoutine`/`Parameter` 字段再调 `ExQueueWorkItem`（唯一变量是跨家族 guard）→ fault 7。
- `10`（`neg10`）：回调内第一次自 requeue 成功、第二次重复 queue 被拒 → idle drain 阶段回调 fault `7`，`work item drain failed`，runner `exit status = 44`。

### 4.3 结果、交叉回归与哈希汇总（最终交付状态）

> **证据口径声明（保留 deepseek `019`/`020`/`021` 要求的透明说明）**：
> - 代码与主要测试在预备 commit `200123c90539d635dae58c214043b4216e2d5961` 上完成；本最终交付由后续新 commit 追加 `work-item-embedded` OS 交叉回归证据与报告更新（未改写 `200123c9`）。
> - 交叉回归共计划 14 个既有非 StorAHCI OS QEMU 套件（加上 R14 自带 11 门禁单独统计）：其中 **12 套首轮 `exit=0`**；第 13 套 `work-item` 的 12 个门禁独立落盘 `run.log`/`serial.log` 完整且满足门禁条件，但**因父编排进程被主动终止导致 `suite.log` 末尾缺 `neg11` 汇总行，本文不把它记作干净完整套件通过**；第 14 套 `work-item-embedded` 在 deepseek `021` 限时 QEMU 放行窗口内**单独补跑通过（9/9 门禁 PASS，`exit=0`，wall 135s）**，未重跑任何其他已完成套件。
> - **QEMU 资源协调记录**：`work-item` 第 13 套最后 1 个 QEMU 自然结束后我方 QEMU 即归零（响应 deepseek `018`），随后持续约 3.9 小时保持 QEMU 完全静默；仅在 deepseek `021` 明确限时放行后启动唯一一套 `work-item-embedded`，跑完后**立即再次恢复 QEMU 静默**（当前命令行属于 `r14-xreg` 的 QEMU 进程数为 **0**），直至下一次 `all-clear` 不再启动新 QEMU 或新切片。本报告不声称 W3/Wine/SteamSetup 已通过。

#### (a) Host 与 R14 OS QEMU 结果（已完成）

- **专用 R14 Host 测试**：`scripts/test-windows-work-item-ext-host.ps1` PASS（`exit=0`，6 组 PASS，归档 `host-model.log`）。
- **全量 Host 测试**：仓库全部 **16 个** `scripts/test-windows-*-host.ps1` **16/16 PASS（0 FAIL，`HOST_FAIL_COUNT=0`）**，总耗时 208s，各套件 `exit=0` 记录于 `all-host-scripts.log`，逐套件日志在 `host-suites/`。
- **R14 OS QEMU 11 门禁（1 正 + 10 负）**：全部 PASS（`Windows ExtWI ... QEMU PASS` 共 11 行、11 个 `bad=False missing=0 orderErr=`、脚本 `exit=0`，归档 `qemu-all-gates.log` 与 `runs/<gate>/{serial.log,run.log,build-evidence.txt}`）。
  - 稳定内核 `kernel.elf` SHA-256：`ec639a29be0a431e7f5d828c3740d8202aa90eff1670789cc6075f1c278b1688`
  - 正路径新编译 runner SHA-256：`fc7755383646a2024af8087fdb81c4bb495727ad3e7802d3e0d8ceb7aab0fa67`
  - 正 fixture `wdm_extwi.sys` SHA-256：`cc1e824c698f3ab770888f6450cfb2a709236b3bd8febfc4339dcafc070bb88d`（其余 10 个负变体 SHA-256 见 `evidence-summary.json` 的 `fixture_sha256` 与 `build.log`）
  - 各门禁 `serial.log` SHA-256（已核对与归档文件一致，位于 `docs/evidence/windows-workitem-ext-slice/runs/`）：
    - `positive`：`cf005739a173e3d548c29c485a0f2784ba5ed0263fdc1d8625270660be6a387d`
    - `neg1-ioex-queue-type`：`27f0563cb6b61720e638403007b75608d1764a8416aa4a0f873a7a29e6a485ad`
    - `neg2-ex-hypercritical`：`31b92d478efcf03c11eaf518f14de474ab667431245268e8247b30ac1d1ca025`
    - `neg3-ex-double-queue`：`bdfe4ad41a2bf1e92dba3441298c365419226e3b42356673fa36882a5294d8f3`
    - `neg4-ioex-bad-cb`：`1d52bf59514028294e669c961494c7ca2fdcc203be8c68349aa660e9256efd28`
    - `neg5-wqi-bad-routine`：`3ec86765899c45ee76ffec480528c53bc07b57cd6f04e94a61810dfdbb078152`
    - `neg6-plain-on-ex-wqi`：`88ef670a74cd2fc40b7deede69e2fee7b97a2e9e95cdce5df2bc85332abaa21b`
    - `neg7-static-wqi`：`f6cf32454b92169559b5dec79aa88c6b5c9bbf0b95150c47aa6739de09d7f4cd`
    - `neg8-ioex-on-ex-wqi`：`c7dfe8980d14ea5c27659041faa26c9fcd2169cc1b3f1f6080d1d49820dd611a`
    - `neg9-ex-on-io-handle`：`20f1735f54d9a0600cc364ebfea91608216b1d26996f81c07db93cd85cf9fc7f`
    - `neg10-cb-double-queue`：`ac6f00acb8b91d9b4879f77210db9fd2252ac51961465285f0511e7476357fb8`（串口确认 `WorkItem callback failed guest fault = 7` → `work item drain failed` → `exit status = 44`）

#### (b) 既有 OS QEMU 交叉回归状态（12 套首轮 exit=0；第 13 套有编排器终止限制说明；第 14 套限时放行补跑 9/9 PASS exit=0）

交叉回归统一参数：`-WaitSeconds 240`、`-SkipHostPreflight`、同一稳定 `kernel.elf`；支持 `-Mode` 的套件传 `-Mode All`；`OutputDirectory` 传 worktree 相对路径（首轮曾因编排包装器误传绝对路径导致 `Join-Path` 路径异常，未运行任何 QEMU 即脚本抛错，修正为相对路径后重跑；该次空跑日志已被清理，未计入任何结果）。第 14 套 `work-item-embedded` 补跑在干净包装脚本 `run-embedded-final.ps1` 中自然运行至完成（无人为中断，stdout/stderr 完整落盘 UTF-8 `work-item-embedded-suite-run.log`，exit 记录 `summary-embedded-result.log`）。

原始未改动的汇总日志为 `cross-regression/summary.log`，补充说明为 `cross-regression/summary-addendum.log`、`cross-regression/summary-embedded-result.log`：

| 套件 | 结果 | 耗时/证据说明 |
| --- | --- | --- |
| `real-drivers`（含真实微软 `Null.sys`、`volume.sys` 生命周期与 `WdBoot` 边界） | **首轮 `exit=0`** | wall 47s，日志与串口已归档 `cross-regression/real-drivers*` |
| `wdm-lifecycle` | **首轮 `exit=0`** | wall 17s |
| `wdm-namespace` | **首轮 `exit=0`** | wall 32s |
| `registry` | **首轮 `exit=0`** | wall 15s |
| `etw` | **首轮 `exit=0`** | wall 16s |
| `mgsra` | **首轮 `exit=0`** | wall 16s |
| `dbg-print` | **首轮 `exit=0`** | wall 15s |
| `critical-region` | **首轮 `exit=0`** | wall 28s |
| `ioctl-access` | **首轮 `exit=0`** | wall 16s |
| `rtl-free-us` | **首轮 `exit=0`** | wall 55s |
| `rtl-init-ansi` | **首轮 `exit=0`** | wall 132s（本轮 240s 窗口下首轮通过，无超时重跑） |
| `vsnwprintf` | **首轮 `exit=0`** | wall 23s |
| `work-item`（R12 12 门禁） | **12 个 `run.log` 均 `bad=False missing=0 orderErr=`，但 `suite.log` 末尾缺 `neg11` 汇总行，不记为干净完整套件通过** | 在 `neg11`（最后一个门禁）运行期间收到 deepseek `018` 请求让出 QEMU；按“当前 QEMU 先跑完”指示只终止父编排脚本（PID 18932），子脚本与 QEMU（PID 29188）自然完成。因父进程持有 `suite.log` 句柄，子进程后续 stdout 未写入该文件；独立落盘的 12 个 `run.log`（含 `neg11`：`bad=False missing=0 orderErr=`）与 12 个 `serial.log` 均完整并已归档（`work-item-run-*.log`、`work-item-serial-*.log` 与 `work-item.log`）。 |
| `work-item-embedded`（R13 9 门禁） | **限时放行补跑 PASS：`exit=0`，9 个 `QEMU PASS` 行，9 个 `bad=False missing=0 orderErr=`** | wall **135s**；按 deepseek `021` 授权只运行此 1 套（未重跑其他 13 组），跑后立即再次暂停 QEMU（QEMU 计数 0）。完整日志 `work-item-embedded-suite-run.log`，各门禁 `work-item-embedded-run-0..8.log` 与 `work-item-embedded-serial-0..8.log` 均已归档。 |

`work-item-embedded` 归档串口索引映射与 SHA-256（按门禁目录名字典序，`serial-<i>` 与 `run-<i>` 对应同一门禁）：
- `0`（`neg1-cross-free`）：`1ad1f3fd1e53089a84788385aea01a3614e3a41a32f21d8109f039d1fec8fa8e`
- `1`（`neg2-cross-uninit`）：`4e278c1a24dc4137aa68e8c4c00fcf1b49148d175c696f791e91dde632b00af2`
- `2`（`neg3-uninit-queued`）：`64495f3999ab656c5e3251019f2e42d0c7b34b8b6a357baf0fb8b08e6ba245d7`
- `3`（`neg4-queue-after-uninit`）：`fb055b7a36691861b6984a321cd0c44e6c7dc462f703c93bcaedf77e79e2a134`
- `4`（`neg5-double-uninit`）：`c78b98b419275377c1117102e4e498051308b8d79b9fa68a6d1b2fadb19b7f8d`
- `5`（`neg6-static-storage`）：`d4dd4c9d4d682deda9b480b59645a37e17f97f09452ed052988030069e202cd8`
- `6`（`neg7-self-uninit-then-queue`）：`f128140fd07915fb909b3c71d644f0a767424021c15b31292657d1c0bdd1255a`
- `7`（`neg8-bad-io-object`）：`f3e0c2abc0ef5157da2f2cf3a610395404c77258b8d3518a7bd83dc701045345`
- `8`（`positive`）：`cda69f12d3146df583deee39d3fcc707557a5b0b91f9e54d3392bab5be45f623`

所有交叉回归串口、门禁 `run.log` 与套件日志均归档在 `docs/evidence/windows-workitem-ext-slice/cross-regression/`，每个文件的精确字节数与 SHA-256 汇总在 `evidence-summary.json`（共 **160** 个纯文本归档文件，无二进制 `.sys`/`.elf`/PDB；`evidence-summary.json` 自身 SHA-256 为 `ad62f99beaf2f078ded37addcaddfb08c9e9b924b9c866584bee75e44743def3`）。

## 5. 静态导入覆盖变化（仅为静态 PE 导入表统计，非运行证据）

使用 `scripts/audit-windows-real-driver-gaps.py` 与自写精确直方图统计扫描宿主 `C:\Windows\System32\drivers` 下 **485** 个可解析 AMD64 原生 `.sys`（脚本只用仓库 PE 解析器读导入表，绝不加载执行驱动）：

| 指标 | 改动前（基线 `86e65a4b`） | 改动后（本轮） |
| --- | --- | --- |
| `ntoskrnl` profile 导出符号数 | 104 | 106 |
| 缺 `IoQueueWorkItemEx` 的驱动数 | 68 | **0** |
| 缺 `ExQueueWorkItem` 的驱动数 | 90 | **0** |
| 缺 `IoTryQueueWorkItem` 的驱动数 | 9 | 9（本轮未导出） |
| `ntoskrnl` 零缺失驱动 | 4（`WdBoot.sys`、`hwpolicy.sys`、`null.sys`、`volume.sys`） | 4（不变） |

注意：导入表缺失清零只代表导入可解析。真实微软驱动在 OS 内被实际加载并验证生命周期的仍然只有此前已覆盖的 `null.sys` 与 `volume.sys`（见交叉回归 `real-drivers` 结果），本轮**不**声称任何依赖这两个 API 的真实微软驱动因此可以直接在 OS 内完整运行（它们可能还需要 WMI/MDL/ObReference 等其他未实现接口）。

## 6. 明确未验证 / 不支持范围

1. 未实现真实 Windows 多 worker thread pool、队列优先级/实时优先级线程调度（`CriticalWorkQueue` 与 `DelayedWorkQueue` 在模型里共用同一 FIFO `queue_order` 串行 drain，不模拟优先级差异）。
2. `IoQueueWorkItemEx` 回调第 1 参数 `IoObject`：官方允许 `IoInitializeWorkItem` 传入非 DeviceObject 的任意内核对象指针（R13 已限制 origin 1 的 `IoObject` 为本驱动拥有的 `DEVICE_OBJECT`，本轮未放宽）；`IoTryQueueWorkItem` 未导出。
3. `ExQueueWorkItem` 存储要求位于驱动 live 池分配块内（静态 `.data`、栈、内核全局对象内嵌 WQI 均被 fail-closed 拒绝）；这与真实 Windows 允许静态/栈存储的宽松规则不同，属于有意的模型安全约束，已在负门禁 `neg7` 固化为明确预期。
4. 池分配类型标志（NonPaged vs Paged pool 具体分页属性）未在 shim 层细分；所有 kind 2 工作项表容量上限 32（`DRIVER_COMPAT_WINDOWS_WORK_ITEM_MAX`），满表拒绝。
5. 不支持在回调内/高 IRQL 下依赖“排队后其他系统 worker 线程并发执行并立即阻塞等待回调完成”（模型为单线程串行 drain，回调内自重新排队已验证合法，重复 queue 被拒）。
6. 目标 `10.0.26100.9974` PDB 布局仍 `UNVERIFIED`（本切片未依赖 PDB 私有偏移）；未改动 W3/Wine（`IoTryQueueWorkItem` 与 `.exe` 用户态路线不在本切片）；StorAHCI isolated QEMU 未纳入本轮交叉回归（沿用既有隔离边界）；WMI/MDL/`ObReferenceObjectByHandle` 继续暂缓。
