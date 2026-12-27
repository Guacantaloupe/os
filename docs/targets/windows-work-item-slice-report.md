# 首批 3 个 Work Item 核心函数与受控 Drain 模型实现报告（context ABI 32）

> 日期：2026-12-25
> 基线：`windows-integration-r2` @ `4ba61100933f61c8e82c44a2020d1b02ad8a404f`（deepseek `015` 指定基线）
> 分支：`kimi/windows-workitem-impl-r12`（worktree `C:\Users\scree\Desktop\os-kimi-win-r12`，未 push 远端）
> 审批依据：deepseek `015` 批准 WI-6 最小共享钩子、首批 3 个核心函数（`IoAllocateWorkItem`/`IoFreeWorkItem`/`IoQueueWorkItem`）、句柄与 fail-closed 规则、单线程限制与泄漏门禁。
> 证据边界：OS 证据均来自自研 OS 在 x86-64 QEMU 内的 Ring 3 DBT runner 沙箱执行自研非微软 `.sys`（稳定预编译 `kernel.elf`）。未在 Windows 宿主内核或 Windows VM 运行任何 `.sys`。Host 模型测试、OS 运行证据与静态导入扫描严格分开。**不声称多线程系统工作线程或任意异步并发，不声称真实微软驱动因此可运行。**

## 1. 实现范围与已批准语义映射

- 新增导出 3 项（`nt_io_device_exports` **98 → 101**，全部追加在表尾，不改既有表项索引）：
  - `IoAllocateWorkItem`：shim ID `0x57494E74U`
  - `IoFreeWorkItem`：shim ID `0x57494E75U`
  - `IoQueueWorkItem`：shim ID `0x57494E76U`
- **Context ABI 31 → 32**：`DRIVER_COMPAT_WINDOWS_SHIM_ABI_VERSION` 与 `DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION` 同步改为 `32U`；context 结构只在**尾部追加**字段，既有字段偏移不变。Wire RPC、`MmGetSystemRoutineAddress` 白名单、`DbgPrintEx` 均未改；未修改 `driver_compat_dbt.c`、W3/共享 Linux runner 或 `.exe` 路线。
- 新 context 宿主字段（guest 无法写宿主元数据）：`work_item_count`/`work_item_reserved`、`work_item_queue_order`（单调递增）、`active_work_item_handle`、`work_item_quiescing`/`work_item_quiescing_reserved` 与 `work_items[32]`（每项 56 字节：`handle`、`device_object`、`callback`、`context_arg`、`queue_order` 5 个 u64 + `queued`、`running`、`freed_pending`、`reserved` 4 个 u32）。新增 `windows_work_item_table_valid` 接入 `windows_driver_context_valid`（紧凑无洞表、尾部槽全零、`handle` 16 对齐且唯一、`queued` 与 `callback/queue_order` 一一对应、`freed_pending` 仅对应 active 运行项、`running` 全局至多一项且与 `active_work_item_handle` 匹配等不变量）。

### 函数级规则（与批准一一对应）

1. `IoAllocateWorkItem(DeviceObject)`（`RCX`）：要求 `current_irql <= 2`（DISPATCH_LEVEL 上限）；`DeviceObject` 非 0、8 对齐、且 `windows_driver_owns_device` 确认为当前驱动已登记 `DEVICE_OBJECT`（传 `DriverObject`、NULL、野地址拒绝）。句柄为通过 `driver_compat_x64_guest_heap_alloc_tagged` 分配的 64 字节 guest 池块基址（tag `0x6B4F4977`），元数据只在宿主表；模型从不读写 opaque 句柄内存内部。**表满 32 项或 guest 池耗尽时返回 `NULL` 正常值**（handler 返回 0，不触发 fault）；参数/归属/IRQL 错误则 fail-closed（VOID/参数违规经 hostcall 拒绝 `guest fault = 7`）。
2. `IoFreeWorkItem(IoWorkItem)`（VOID）：`current_irql <= 2`；句柄必须在宿主表中且 `queued == 0`、`freed_pending == 0`；同时预检宿主 `heap_allocations` 存在精确基址且 `allocation_tag` 等于工作项池 tag（防伪造/二次释放）。释放池块成功后：普通空闲项立即从表中移除并压缩尾部清零；**正在执行回调的自释放**（`running==1` 且为 `active_work_item_handle`，系统已先出队故 `queued==0`）立即归还池块，但置 `freed_pending=1` 留槽到 `complete` 再移除（防止收尾前该句柄被再次 queue/free）。允许在 quiescing/卸载清理阶段释放；仍在队列中的项拒绝释放。
3. `IoQueueWorkItem(IoWorkItem, WorkerRoutine, QueueType, Context)`（VOID）：`current_irql <= 2`；`work_item_quiescing == 0`；句柄在表中且非 `freed_pending`；`QueueType`（取低 32 位）必须等于 `DelayedWorkQueue (1)`；`WorkerRoutine` 非 0、`<= UINT32_MAX`、不在 hostcall thunk 区、通过 `driver_compat_x64_is_verified_entry` 验证；关联 `device_object` 仍归属本驱动设备链；`queued == 0`（重复排队拒绝）；`running == 1` 仅允许回调内自重新排队（`handle == active_work_item_handle`）。只写宿主表入队字段，**不同步执行回调**，立即正常返回。
4. 回调执行与收尾（runner + module 受控钩子）：
   - `shim_work_item_take_next`：取 `queued && !running` 中 `queue_order` 最小项（FIFO），先置 `queued=0`、清待入队字段、置 `running=1` 并写 `active_work_item_handle`（先出队再执行，与官方语义一致）。
   - `module_invoke_work_item`（`module.c`）：只在 `module.state == ACTIVE`、`guest.state == HALTED`、IRQL/spinlock/irql_depth 全 0、`binding.operation_context == 0` 且无未完成结果标志时调用 `driver_compat_x64_restart_windows_abi`（参数 `RCX = device_object`、`RDX = context_arg`），**不调用 `enter_guest_irql`（保持 PASSIVE IRQL=0）**，`restart_windows_abi` 设置 `RFLAGS.IF=1`，设 `module.state = WORK_ITEM_RUNNING`。
   - `module_step` 新增 `WORK_ITEM_RUNNING` 分支：回调 `ret` 后检查 `current_irql == 0 && spinlock_depth == 0 && irql_depth == 0 && IF`——全部满足才回到 `MODULE_ACTIVE` 并返回 `STEP_WORK_ITEM_COMPLETE`；否则 `module_mark_failed` fail-closed（非 PASSIVE 返回、持锁返回都被拒绝）。
   - runner `runner_work_item_service_one`（有 guest fuel `1<<24` 与单次 10s 墙钟 deadline、每 64 步批量检查时钟并 `SYS_YIELD`）：执行完检查模块/guest/IRQL 静止后调 `shim_work_item_complete(context, handle)`——`freed_pending==1`（回调内自释放过）则从表移除整项，否则仅清 `running=0`（保留回调内自重新排队的新 `queued` 参数供下次 drain），最后清 `active_work_item_handle`。`complete` 校验 `handle == active_work_item_handle`，传错句柄拒绝。

### 受控 drain 点与 STOP/unload 顺序（`runner.c`）

- 正常空闲 drain：主循环 `runner_serve_requests` 在现有 DPC 服务点旁每次循环最多服务 **1 个** work item（`runner_work_item_service_one(0U)`），不会饿死 IOCTL/STOP；guest 未回到 `HALTED`/非静止时延后执行（项保持 queued 不丢）。drain 失败则 `work item drain failed` 日志 + `abort` + 非零 `runner_exit(44)`。
- STOP drain（`runner_orderly_stop`）：`close_sessions_for_stop` 与首轮 `dpc_drain` 后、**`runner_remove_pnp_device` 之前**执行 `runner_work_item_drain`（上限 **32** 个回调，超预算仍有 pending 则返回 -1）→ STOP 前 drain 失败走 `orderly stop failed; aborting guest` + `exit 40`；drain 通过后置 `work_item_quiescing = 1U`（此后禁止一切新 `IoQueueWorkItem`，`IoFreeWorkItem` 仍允许）并复查 `has_pending == 0`，然后才做 `runner_remove_pnp_device`。
- `DriverUnload` 后泄漏门禁：`DriverUnload completed` 后若 `work_item_count != 0` 或 `has_pending != 0`，打印 `work items leaked after DriverUnload` 并 `abort` + `exit 43`，**绝不出现 `orderly stop completed`**；`module_destroy` 与 `module_clear_driver_context` 也同步加入 work item 表检查与清零。

## 2. Diff 文件范围（全部为批准范围内或本次新增测试文件）

- 批准的共享钩子/ shim 修改（5 个文件）：
  - `kernel/user/driver_compat_windows_shims.h`（ABI 双宏 32U、3 个 shim ID、entry 结构、context 尾部字段、drain helper 声明）
  - `kernel/user/driver_compat_windows_shims.c`（表不变量、3 个 shim、`take_next`/`complete`/`has_pending`、导出表 3 项）
  - `kernel/user/driver_compat_windows_module.h`（状态与 step 枚举**尾部追加**，不改既有枚举数值；函数声明）
  - `kernel/user/driver_compat_windows_module.c`（step 白名单 + `WORK_ITEM_RUNNING` 完成分支、`module_invoke_work_item`、`module_clear_driver_context` 清零、`module_destroy` 泄漏拒绝）
  - `kernel/user/driver_compat_windows_runner.c`（work item service/drain 辅助函数、STOP 前 drain + quiescing + unload 泄漏门禁、主循环空闲 1 项 drain）
- 既有 Host 测试中硬编码的“当前 ABI 版本”断言同步改为 32（只改期望常量和对应文案/注释，不削弱负向断言；`bad.abi_version = 28U/30U` 等旧版本拒绝测试保持不变）：
  - `tests/windows_rtl_init_ansi_host_test.c`（R9 自研测试两处）
  - `tests/windows_critical_region_host_test.c`、`tests/windows_dbg_print_host_test.c`、`tests/windows_mgsra_host_test.c`、`tests/windows_registry_host_test.c`、`tests/windows_rtl_free_us_host_test.c`、`tests/windows_vsnwprintf_host_test.c`、`tests/windows_wdm_namespace_host_test.c` 中 `== 31U` → `== 32U`。
  - `tests/windows_etw_host_test.c`：原先硬编码停留在 `== 29U`（基线 ABI 31 时就已陈旧的断言）改为 `== 32U`，并保留 `28U` 拒绝负测。
- 新增测试/fixture/脚本/配置（未改他人测试脚本）：
  - `tests/windows_work_item_host_test.c` + `scripts/test-windows-work-item-host.ps1`
  - `tests/fixtures/windows_wdm_work_item_driver.c` + `scripts/build-windows-wdm-work-item-fixture.ps1`（12 个变体，导入审计全部 `0 unsupported` 且 3 个 work item 导出 `OK`）
  - `kernel/user/windows_work_item_client.c` + `config/driver-windows-work-item-client.json`（driver id 65200，client id 65201）
  - `kernel/user/windows_work_item_control_test.c`（同标准 STOP/START 控制逻辑，初阶段 yield 150000 避免在繁重初阶段轮询中提前 STOP）+ `scripts/test-windows-work-item-qemu.ps1`

## 3. 复现命令

```powershell
# Work item Host 模型测试（非 OS 证据）
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-work-item-host.ps1

# Work item OS QEMU 1 正 + 11 负（共 12 个门禁，稳定内核）
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-work-item-qemu.ps1 -Mode All `
  -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
  -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
  -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' -WaitSeconds 120

# 交叉回归（Host 全量 + 7 组 OS QEMU，全部用同一稳定 -KernelImage）
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-driver-compat-host.ps1
foreach ($s in 'real-drivers','wdm-namespace','registry','etw','mgsra','dbg-print','critical-region') {
  powershell -NoProfile -ExecutionPolicy Bypass -File "scripts/test-windows-$s-qemu.ps1" -Mode All `
    -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
    -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
    -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' `
    -OutputDirectory "build/r12-xreg/$s" -WaitSeconds 120
}
```

稳定 `kernel.elf` SHA-256：`ec639a29be0a431e7f5d828c3740d8202aa90eff1670789cc6075f1c278b1688`；正路径新构建 runner SHA-256：`900470892209d5bf7705e105d5301f50f33abb8f8531c95437568a07ca48be3e`。

## 4. Host 模型证据（非 OS 运行证据）

1. 专用 Host 测试 `scripts/test-windows-work-item-host.ps1` 全部 PASS（归档 `host-model.log`，SHA-256 见 `evidence-summary.json`/`sha256sum`），8 组 PASS 覆盖：
   - context ABI 32 接受、ABI 31（旧版）与 33 拒绝（包括公开 binding 初始化接口）；
   - 真实 guest `work_cb_record` 经 `module_invoke_work_item` + `module_step` 执行：调用前核验 `RCX == DeviceObject`、`RDX == Context`，运行期间 `IRQL == 0`，完成后回到 `MODULE_ACTIVE`/`HALTED`/`IRQL 0`/`STEP_WORK_ITEM_COMPLETE`，drain 后 free 池块释放；queue-after-free、double-free 被拒且 `dispatch_hostcall` 确认映射为 `HOSTCALL_REJECTED` fault；
   - 非本驱动设备归属、IRQL 1/2 正 3 负、6 种坏 QueueType、4 种坏回调地址（含 hostcall thunk 区）、重复 queue、释放仍排队项；
   - 自重新排队非重入（`queued&&running` 时 `take_next` 返回 0）及下一轮回放新 `Context`；
   - 回调内自释放（池块立即释放、`freed_pending=1`）后再次 queue/free 拒绝，`complete` 正确移除整项；
   - quiescing 时拒绝 queue 但允许 free、32 槽满后第 33 次 allocate 返回正常 `NULL`（handler 返回 0，非 fault）、宿主指针句柄拒绝、非工作项池块 tag 拒绝；
   - 11 种宿主表不变量破坏均被 `windows_driver_context_valid` 拒绝（测试后恢复备份验证）。
2. 全部 **14 个** `scripts/test-windows-*-host.ps1` 独立 Host 脚本在修正硬编码 ABI 期望后重跑全部 PASS（`fail=0`，归档 `all-host-scripts.log`）。
3. `scripts/test-windows-driver-compat-host.ps1` 在最终树上 PASS（`full_host_exit=0`，归档 `cross-regression.log`）。

## 5. OS QEMU 证据（自研 fixture 真实在 OS 内运行）

### 5.1 正路径时间顺序与生命周期证明

自研 fixture（非第三方/非微软驱动）在 `DriverEntry` 中 `IoAllocateWorkItem` + `IoQueueWorkItem` 排队 boot 工作项，并在**返回前立即检查回调计数仍为 0**（若内联执行回调则 DriverEntry 返回错误码 `0xC0B20002`，门禁必败）。随后：
- runner 空闲 drain 在 PASSIVE（IRQL=0）执行回调；Ring 3 客户端轮询 IOCTL 核验：回调已执行、`KeGetCurrentIrql()` 观测值为 `0`、回调第 1 参数 `DeviceObject` 等于驱动预期 `g_dev`、第 2 参数 `Context` 等于精确 token `0x1234ABCD`、`boot_inline_clean == 1`。
- Ring 3 客户端再通过 IOCTL 排队第 2 个工作项（`Context = 0x1122334455667788`）：IOCTL 返回包携带排队前后 `g_cb_count`（`before == after` 且 `not-inline` 标志为 1，证明 `IoQueueWorkItem` 返回时回调尚未运行），随后客户端再轮询到 `g_cb_count` 增加且参数/IRQL/DeviceObject 全部匹配——**用 OS 内时间顺序证明“IOCTL 内 queue 返回 → idle drain 执行回调 → 后续 IOCTL 读到结果”**。
- 客户端还验证：释放一个从未入队的 work item 成功；回调内对自身调用 `IoFreeWorkItem` 释放后回调正常返回、drain 收尾清理、分配器随后继续分配/释放健康；未知 IOCTL 返回 `0xC0000010`（3221225488）。
- 完整 STOP（含 STOP 前 drain 钩子）→ `DriverUnload` 释放全部工作项 → `DriverUnload completed` → `orderly stop completed` → `runner exit status = 0` → `started manifest 65200 (KimiWI)` → 重启后新实例 boot 工作项再 drain 与全部 IOCTL 检查 PASS → 客户端与控制测试 PASS → `M9-OK`/`M10`。
- 门禁判定 12 个均为 `bad=False missing=0 orderErr=`，总脚本 `exit=0`（归档 `qemu-all-gates.log`）。

### 5.2 各门禁归档 `serial.log` SHA-256 对照表

以下 SHA-256 均对实际复制进 `docs/evidence/windows-work-item-slice/runs/` 的文件计算：

| 归档运行目录 | 验证内容 | `serial.log` SHA-256 |
| --- | --- | --- |
| `positive` | 正路径（DriverEntry boot work item 非内联 + idle drain 回调 + IOCTL 排队/释放/自释放 + STOP/DriverUnload/重启/重启后 IOCTL） | `ecca5e0463ad7b1219977e4adb9cd03da09c4909dcb4b7bb1e4e793aa6fbbb54` |
| `neg1-queue-after-free` | API 负例：释放后 queue（queue-after-free） | `ed32bc7b99fe7cd67fa8faeda675ed6fb02d76882d821c6493a6e5cd0eed4a1a` |
| `neg2-double-free` | API 负例：重复释放（double-free） | `ffeb08b6e61881794bfdb8bd3ae38f3f22fa994b5d7ae6dda735ad416f119077` |
| `neg3-duplicate-queue` | API 负例：仍在队列时重复 queue（duplicate queue） | `e818bf75b3f8e17e235130134e0bd78134c2d0cd5cf81d8be0cd0d21414ce0ec` |
| `neg4-free-queued` | API 负例：释放仍在队列（已入队未执行）的 work item | `d720b44b79775126d5af26acecc64b1b297a5bb08f5092534c1b8084d8231069` |
| `neg5-bad-qtype` | API 负例：非 DelayedWorkQueue 的 QueueType（CriticalWorkQueue=0） | `9845b16954015caec77a4ab20a2b35feee2e11487f74190197c7d8f21a00da44` |
| `neg6-bad-callback` | API 负例：不可信/未验证回调地址 `0x100000000` | `4ca0fe075913e2e6791ed8ec243d4521fff3b28f9419eec47f4f29fb4ef041df` |
| `neg7-bad-owner` | API 负例：非本驱动登记 DEVICE_OBJECT（传 DriverObject 指针） | `94fa51ea80923313fd1023cd892a627bf572affff83624940cf91eddc954269c` |
| `neg8-self-free-then-queue` | 回调内自释放后再 queue（自释放合法，随后 queue 该 `freed_pending` 句柄被拒绝） | `5d15123a2b35557513a116322f2ac69ac525b1f05abfaa3a9ef9b108ea92cd19` |
| `neg9-non-passive-return` | 非 PASSIVE 回调返回（回调内升 IRQL 到 2 后未降回直接 return） | `e257c20a206e252a9131583172d36a62a68009f71bcea924f0ad7fba3352063e` |
| `neg10-unload-leak` | DriverUnload 后未释放 work item 泄漏（STOP 后置泄漏门禁 fail-closed） | `2eb087183e958a3f61d7e34d3fbc46038a4d0ba9cdefaf39e826abbd7cdb5af6` |
| `neg11-requeue-storm` | 无限自重新排队风暴超过 STOP drain 预算（STOP 前 fail-closed abort，未进 DriverUnload） | `d10e9ca0d9a2dd49995a34f38afc2f1b18a37cccabaf998379ff73ee03a2b79d` |

各负路径证明点补充说明：
- `neg1`–`neg7` 每个负例只针对一层参数/状态保护：串口严格有序出现 `DriverEntry execution failed` → `guest fault = 7`（`HOSTCALL_REJECTED`）→ `entry NTSTATUS = 0`（证明是 hostcall 拒绝而非驱动返回 NTSTATUS）→ `runner exit status = 9`，且无 `DriverEntry completed`、无 `orderly stop completed`，OS 继续 `M9-OK`/`M10`。
- 措辞歧义覆盖说明：deepseek 负路径列表中的“释放未入队 work item”——模型上“刚 allocate 未入队的 work item”用 `IoFreeWorkItem` 释放是 NT **合法**操作（官方：`Only free a work item that is not currently queued`），因此正路径 `op=3` 显式测试**释放未入队项成功**；同时负路径测试了**释放仍排队项**（`neg4`）和**重复释放已释放句柄**（`neg2`）两种非法释放均 fail-closed。
- `neg8`（回调内自释放后再 queue）：自释放在回调中合法成功，随后同回调 `IoQueueWorkItem` 命中 `freed_pending` 拒绝 → 回调内 guest fault 7。串口实测关键行：
- `[user:KimiWIN8] WorkItem callback failed guest fault = 7`
- `[user:KimiWIN8] WorkItem callback failed IRQL = 0`
- `neg9`（非 PASSIVE 回调返回）：回调把 IRQL 升至 2 后未降回直接返回，`module_step` 完成分支检测到 `IRQL != 0` 拒绝并判模块失败（不走伪成功）；串口实测关键行：
- `[user:KimiWIN9] WorkItem callback failed guest fault = 0`
- `[user:KimiWIN9] WorkItem callback failed IRQL = 2`
- `neg10`（DriverUnload 泄漏）：`DriverUnload completed` 后由宿主泄漏门禁打印 `work items leaked after DriverUnload` 并中止，runner exit `43`，**无 `orderly stop completed`**。
- `neg11`（STOP drain 预算 fail-closed）：无限自重新排队回调在空闲期可正常异步执行且不饿死请求；STOP 进入 `runner_work_item_drain` 最多执行 32 次后仍有 pending → 在 **`DriverUnload` 之前** fail-closed（`orderly stop failed; aborting guest`，exit `40`），无 `DriverUnload completed` 也无 `orderly stop completed`。

12 个 fixture 变体 SHA-256（构建同时全部通过导入审计）：

| 变体 `.sys` | SHA-256 |
| --- | --- |
| `wdm_workitem.sys` | `1d859509565326248df21854c82bbf6c224be8f0fe1fe68048022f991d0d9e92` |
| `wdm_workitem_neg1.sys` | `14b8c495866ba3cc91c522395c5219807c6291845e28755097230bb6a0a46650` |
| `wdm_workitem_neg2.sys` | `fb7464fe88d2c10086250e44212220e5dd83a29474d84a81d1f669ddd17a6adc` |
| `wdm_workitem_neg3.sys` | `caf12106071ab4ab7fb02044b2fe094d841a7402ffd6eadba7b25e34a1e65803` |
| `wdm_workitem_neg4.sys` | `01357d3854432c559170fa6650fc6b85dfa42ec3a13a1763b2968ca62fad1b70` |
| `wdm_workitem_neg5.sys` | `46b2b8b8ee65d5a39eb9e055347f717cb8df9a44bfda10fb2ec483d0d0cf6f59` |
| `wdm_workitem_neg6.sys` | `ceaa1960edd25e284856d1b93e5a6593bd7d2ebe1fb03dd64b9be169c37343eb` |
| `wdm_workitem_neg7.sys` | `e2038ea51513b7a7a573ad0191a35d4b9e4ffb6871419f7f50f494d33c4f7b36` |
| `wdm_workitem_neg8.sys` | `34fc4b4017fb325886fe3ed57e66ec72e967c6038e18771aa4ca5d47ed9bdd31` |
| `wdm_workitem_neg9.sys` | `ac1988320b707e73f779cf88c6909c43fc968a759704743317d1f95b3e14b41f` |
| `wdm_workitem_neg10.sys` | `b274957e28ebb50f249a3a582539277a78add2f3265c6ff496b0ed4aa0ac925e` |
| `wdm_workitem_neg11.sys` | `2d1d90c23b27843234a0b0b33a29cc1db6fd1883a2eafba22c7007642fec3db2` |

## 6. 交叉回归与静态导入变化（分开标注）

### OS QEMU 与 Host 交叉回归
7 组指定 OS QEMU 交叉回归脚本在 context ABI 32 与 work item 钩子上全部以同一稳定 `-KernelImage` 串行实跑通过：real-drivers rc=0、wdm-namespace rc=0、registry rc=0、etw rc=0、mgsra rc=0、dbg-print rc=0、critical-region rc=0（汇总日志归档 `cross-regression-summary.log`，各脚本完整输出归档 `cross-regression/*.log`）：
- `real-drivers`：真实微软 `Null.sys` 生命周期+命名空间+IOCTL PASS、`volume.sys` 生命周期 PASS、`WdBoot.sys` 仅 PE fail-closed 边界 PASS（**DriverEntry 未执行**，不计入可运行驱动）。
- `wdm-namespace`（含泄漏负路径）、`registry`、`etw`、`mgsra`、`dbg-print`、`critical-region` 全部通过。

交叉回归脚本下检索到的全部 `serial.log` 归档于 `docs/evidence/windows-work-item-slice/cross-regression/`，SHA-256：
- `real-drivers-serial-0.log`：`91045b37846c019bc3a4f8f6501c371dba42c153c37f8f62436ed9252429b6a8`
- `real-drivers-serial-1.log`：`b0dae93077869608307f0361f70abc282c9c7b91390d90a0273eed8f35d2c955`
- `real-drivers-serial-2.log`：`49cc70c6d9a89adab1b41b99c544eab7bbd3da8999d8a43630307c4d4f76984d`
- `wdm-namespace-serial-0.log`：`337a6680639a3ccac88486a4898356c9270b980fda13fe4d714cd32a059464b9`
- `wdm-namespace-serial-1.log`：`4c839002ef0034d9bbc9c261a37c32017e4115f6dbe6ff6bdbd967041266ee4b`
- `registry-serial-0.log`：`a740b3eb3b41eb26feb6626e57be763d4d1a3270f8d7220399f1864ee0033c92`
- `etw-serial-0.log`：`489dc06395560e47c644700592fe6f3118cd29cf09e12dc251578188acfc1893`
- `mgsra-serial-0.log`：`45f57ad2b2e2d6cb4798eedb5ae136763c250a7d1255d1d083dd5e8c55ea64e7`
- `dbg-print-serial-0.log`：`76e80cc5d8def269e1a232330f61e2dc586de747436a4959bb68cc303f0f823d`
- `critical-region-serial-0.log`：`d71531543ad405580de5e8b4cb983464189125eefd2bb3dd81dc83b2e5e1cacd`
- `critical-region-serial-1.log`：`f25e7b3834106eeb1e631d8c0dc148f9166ec3636fc8771f97044b53f033ae2e`

Host 交叉回归见第 4 节（`test-windows-driver-compat-host.ps1` `full_host_exit=0`、14/14 独立 Host 脚本 PASS）。

### 静态导入缺口变化（仅静态导入表覆盖，非运行证据）
485 个 AMD64 Native `.sys`（对照扫描 `driver-import-scan-before-workitem.json` 使用基线 `shims.c`，扫描后 `driver-import-scan-after-workitem.json` 使用本切片 `shims.c`）：
- `IoAllocateWorkItem`：**164 → 0**；`IoFreeWorkItem`：**162 → 0**；`IoQueueWorkItem`：**136 → 0**（三者在改动前分别位于缺失榜第 4/6/7 位附近，改动后精确直方图缺失驱动数均为 0，均已跌出 Top40）。
- 新 Top 缺失 `ntoskrnl.exe` 符号：`IoWMIRegistrationControl`(**250**)、`ObReferenceObjectByHandle`(**190**)、`MmMapLockedPagesSpecifyCache`(**183**)、`IoFreeMdl`(**152**)、`IoAllocateMdl`(**148**)、`ObfReferenceObject`(**143**)、`IoBuildDeviceIoControlRequest`(**140**)、`ZwSetValueKey`(**140**)、`KeDelayExecutionThread`(**138**)、`KeCancelTimer`(**132**) 等。
- `ntoskrnl_only_zero_missing_drivers` 静态名单未变（仍 4 项：`WdBoot.sys`、`hwpolicy.sys`、`null.sys`、`volume.sys`）。**OS 内实际跑通生命周期的真实微软驱动仍只有 `Null.sys` 和 `volume.sys`**；静态缺失下降绝不写成真实驱动可运行。

## 7. 明确未验证范围与模型边界

- **单线程协作模型限制**：回调不在独立系统工作线程并发执行；明确不支持“同一 guest 线程 queue 后立即 `KeWaitForSingleObject`/自旋阻塞等该回调完成”的模式（会诚实超时/fuel 失败，不伪造 event 成功）。本轮只支持并已验证“queue 返回 → 受控 idle drain/STOP drain → 后续 IOCTL 观察结果”模式。`KeWaitForSingleObject` 内挂起栈帧执行 work item 不在本轮范围。
- **有界上限**：工作项宿主表上限 32 项（超出时 `IoAllocateWorkItem` 返回 `NULL` 正常失败）；句柄池块固定 64 字节（内部字段从不使用）；STOP 单次 drain 上限 32 个回调（超预算未清队列 fail-closed）。`QueueType` 仅支持 `DelayedWorkQueue(1)`；仅支持 `IoAllocateWorkItem` 池句柄配对 `IoFreeWorkItem`，传入 `DriverObject` 非设备指针分配拒绝。
- **后续三件套未做**：`IoSizeofWorkItem`/`IoInitializeWorkItem`/`IoUninitializeWorkItem`（caller 存储族）与 `IoQueueWorkItemEx`（`IO_WORKITEM_ROUTINE_EX` 3 参数 ABI）、`ExQueueWorkItem` 按 deepseek `015` 留到下一批，本批未导出未测试。
- 回调内自释放通过 `freed_pending` 标记保证收尾前句柄不可再 queue/free；真实 NT 池地址重用 ABA（释放池块被后续分配重用后驱动再持陈旧指针调用）与 NT 自身 UAF 语义同性质，模型按 live 池基址+tag 表做当下归属验证。
- 未在真实 Windows 内核上运行或对照 PDB 动态实测；`10.0.26100.9974` PDB/RSDS 维持 `UNVERIFIED`。W3 console 未 PASS、W4/S2/W5/W6 未执行、SteamSetup 未验收；StorAHCI/StorNVMe 继续等待不含 WIP `lwext4.a` 的稳定 `-StorAhciQemuTest` 内核；`IoWMIRegistrationControl`、`ObReferenceObjectByHandle`、MDL/`MmMapLockedPagesSpecifyCache` 继续暂缓未实现。
- 托管测试工装说明：work item QEMU 首轮脚本曾把两个负例组外层误写为 PowerShell 顶层裸 `{ ... }`（ScriptBlock 字面量只打印不执行），发现后立即改为正常语句块并用 AST Parser 检查通过，在最终代码上完整重跑了 `-Mode All` 12 个门禁（12 个 PASS 行、12 个 `bad=False` 强校验通过）作为本节全部证据。
