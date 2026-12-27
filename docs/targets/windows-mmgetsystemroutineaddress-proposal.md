# `MmGetSystemRoutineAddress` 最小解析模型设计提案（先审后做，未实现）

> 日期：2026-12-25
> 基线：`40e818cc9d4303d1bf0dd62001955390c160d761`（`windows-integration-r2`）
> 状态：**设计提案，等待 deepseek 审查批准后再实现**。本轮不在 ETW 提交或本分支中实现 `MmGetSystemRoutineAddress`（deepseek `008` 明确要求“提案先审后做，不在 ETW 同一提交里实现”）。

## 1. 公开接口契约与审计动机

- 官方 WDK `10.0.26100.6584` `km/wdm.h:14041-14049`：
  - `_IRQL_requires_max_(PASSIVE_LEVEL)`、`PVOID NTAPI MmGetSystemRoutineAddress(_In_ PUNICODE_STRING SystemRoutineName)`。
  - 返回值是**函数指针或 NULL**，不是 NTSTATUS。
- WDK 同一位置（`wdm.h:14069-14074`）的官方注释示例正是用它做可选 API 探测与回退：
  - 探测 `RtlQueryRegistryValuesEx`；若返回 NULL 则回退到旧 API。我们的 `nt_io_device_exports` 当前**不含** `RtlQueryRegistryValuesEx`（已用 `profile_export_names` 核实）——这是一个“必须返回 NULL 让驱动走回退”的典型例子。
- 在加入 ETW 四函数后，对本机 485 个 AMD64 Native `.sys` 的静态导入扫描显示：`MmGetSystemRoutineAddress` 以 **301** 个驱动缺失量成为**排名第 1** 的未注册 ntoskrnl 导入（归档扫描见 R5 报告 `driver-import-scan-after-etw.json`）。它同时也是风险较高的 API：返回非 NULL 后驱动通常立即把返回值当作可执行函数指针调用，因此绝不能返回伪造地址。

## 2. 本项目 DBT 沙箱的特殊约束（为什么不能随便返回地址）

1. `MmGetSystemRoutineAddress` 返回的指针会被 guest 用 `call reg` / `jmp reg` **间接调用**。DBT 沙箱只接受已验证指令边界（或已注册的 hostcall thunk 地址，见 `driver_compat_dbt.c:1476` 附近对 `hostcall_thunk_start` 的专门判定）；把宿主 C 函数地址或未注册 guest 地址返回给 guest 只会导致 `BAD_BRANCH` guest fault，属于伪造崩溃而非兼容。
2. 在 DBT 中，导入 shim 的可调用 guest 入口是加载期生成的 **7 字节 hostcall thunk**（`DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE = 7`）：
   - `pe.c` 的 `windows_pe_resolve_import`（`driver_compat_windows_pe.c:271-282`）把非重复 `shim_id` 追加到 `hostcall_ids[]`，对应 guest thunk 地址为 **`image_size + thunk_index * 7`**。
   - `driver_compat_x64_init_mapped_internal`（`driver_compat_dbt.c:2479-2580` 附近）计算 `code_size = image_size + hostcall_count * 7`，设置 `hostcall_thunk_start = image_size`，为每个 thunk 写入 hostcall 指令并标记 boundary，且 **`heap_base = (code_size + 15) & ~15`** —— guest 堆起点自动随 thunk 数量后移，不会与预分配 thunk 重叠。
   - `init_mapped` 要求 `hostcall_ids[]` 内 **`shim_id` 互不重复**（`dbt.c:2528` 附近检查重复并报 `BAD_IMAGE`），且 `hostcall_count` 不能超过 `DRIVER_COMPAT_X64_HOSTCALL_MAX`（256）。
3. 因此：
   - 若某 `shim_id` 已经被驱动静态导入，`hostcall_ids` 中已有它的 thunk，运行时只需找到其索引并返回 `hostcall_thunk_start + index * 7`。
   - 若驱动**没有静态导入**它（动态探测的核心场景），加载完成后才临时创建 thunk 会破坏已固定的堆/边界布局。**正确做法是在加载期（`pe_prepare` / `module_load` 组装 `hostcall_ids` 之后、`init_mapped_with_storage` 之前）为预先批准的少量可选 API 白名单预分配 hostcall thunk**（按 `shim_id` 去重追加），使它们在 DBT 初始化时就获得合法 thunk 字节、verified boundary 和堆后移额度。

## 3. 提议的最小模型（白名单严格默认拒绝）

### 3.1 加载期预分配（唯一需要触碰的加载期共享点）

- 在 Windows 模块加载侧（`driver_compat_windows_module_load` 调用 `pe_load` 前后或 `pe_prepare` 尾部，具体位置由 DBT/loader owner 审查确认最小 diff）把**显式白名单的 `shim_id`** 追加进 `hostcall_ids`（复用现有按 `shim_id` 查重循环，避免与静态导入 thunk 重复）。
- 白名单容量上限提议固定为 **4 个可选例程**（本轮提案先批准 2 个也可）；追加前检查 `hostcall_count + 白名单数 <= DRIVER_COMPAT_X64_HOSTCALL_MAX` 及 `image_size + hostcall_count*7 <= DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX`，超界 fail-closed 拒绝加载。
- **不修改 `driver_compat_dbt.c`**：完全复用现有 thunk 生成、boundary 设置和 heap_base 计算。

### 3.2 运行时 `MmGetSystemRoutineAddress` shim 行为

1. 检查 `binding`/`context` 有效且 `current_irql == 0`（遵循 WDK `_IRQL_requires_max_(PASSIVE_LEVEL)` 标注；非 PASSIVE 时保守返回 `NULL`）。
2. 校验 `SystemRoutineName` 指针非 0、`UNICODE_STRING`（16 字节）可读、`Length` 非 0 且偶数、`Length <= 128 * 2`、`Buffer` 非 0 且 2 字节对齐且 `Length` 字节可读。任一不满足返回 `NULL`（本 API 返回指针不返回 NTSTATUS，参数错误不触发宿主 hostcall 崩溃，返回 `-1` 仅保留给内部 invariant 损坏）。
3. 用 **UTF-16 精确大小写敏感匹配**（按 NT 导出符号惯例；审查时请确认本地是否采用与 NT 相同的 case-sensitive 规则）比对白名单名字（只匹配白名单中的条目）。
4. 命中白名单后，在当前 `guest->hostcall_ids[0 .. hostcall_count-1]` 中查找对应 `shim_id`：
   - 找到索引 `k` 且 `guest->hostcall_thunk_start != 0`：返回 **`guest->hostcall_thunk_start + (uint64_t)k * 7`**（合法 guest thunk 地址）。
   - 未找到或 `hostcall_thunk_start == 0`（不应发生，因加载期已预分配）：返回 `NULL`。
5. **任何不在白名单内的名字一律返回 `NULL`**（默认拒绝）。不返回宿主地址、不返回数据导入地址、不拼接假地址、不修改 IAT。

### 3.3 哪些可进白名单，哪些必须返回 NULL

判定标准：只有同时满足 (a) 属于 `ntoskrnl.exe` 导出范围（`MmGetSystemRoutineAddress` 不返回 `storport.sys`/第三方模块导出）、(b) shim 已完整建模而非占位/空操作/`STATUS_NOT_SUPPORTED`、(c) 驱动看到非 NULL 后调用它时模型语义足够真实、(d) 参数与返回都是普通标量/指针（RAX 返回，无 sret 隐藏指针、无可变参、无 SEH 展开依赖），才允许列入白名单。

| 分类 | 具体项 | 理由 |
| --- | --- | --- |
| **建议首批白名单（供审查批准）** | `RtlGetVersion`（对应已注册的 `shim_rtl_get_version`） | 已在 `nt_io_device_exports` 完整注册并建模（写版本信息结构），签名简单、无 SEH/指针回调，非 NULL 结果与驱动调用预期一致 |
| **可选第二批（需单独批准，不随首批默认加）** | 如 `KeGetCurrentIrql`（`shim_ke_get_current_irql` 等只读 IRQL 查询，若确认返回与 context IRQL 精确一致） | 0 参数标量返回、语义完整；首批建议先只放 1–2 个把加载期预分配链路验证透，后续逐个评审扩表 |
| **必须返回 NULL（明确列举的典型例子）** | `RtlQueryRegistryValuesEx` | WDK 官方示例用的版本探测目标；当前 profile **未注册**，返回 NULL 让驱动回退到已注册/其它路径（注意 `RtlQueryRegistryValues` 本身当前也未在 `nt_io_device_exports` 中，驱动回退路径能否继续取决于其它导入，提案不承诺回退链一定成功） |
| **必须返回 NULL** | `EtwWriteTransfer`、`EtwSetInformation` | 本轮 ETW 最小模型对它们明确返回 `STATUS_NOT_SUPPORTED`；若动态查找返回非 NULL，会让做能力探测的驱动误以为事件投递/信息设置可用，违反“不能伪造成功/不伪造投递”原则 |
| **必须返回 NULL** | `ZwSetValueKey`、`ZwCreateKey`、未注册 `Zw*` 注册表写函数，以及 `PsCreateSystemThread`、`IoAllocateMdl`、`IoConnectInterrupt`、`IoWMIRegistrationControl`、`KeDelayExecutionThread` 等所有未注册函数 | 未实现或超出模型能力；返回 NULL 是唯一诚实结果 |
| **必须返回 NULL** | `KeBugCheckEx`、`__C_specific_handler` | fail-closed hostcall trap（调用即中止 guest），无普通可调用语义，不应通过动态查找暴露给驱动 |
| **必须返回 NULL** | `StorPort*`、`Wdf*`、任何非 `ntoskrnl.exe` 模块 shim；以及 `MmGetSystemRoutineAddress` 自身 | 超出 `ntoskrnl`/`hal` 内核例程查找范围；自身查找放入 v1 白名单外避免自引用边界问题 |

## 4. 测试与验证计划（批准后才执行）

- **Host 模型测试**：
  - 白名单名字（含正确大小写）返回非 0 guest thunk 地址；该地址通过 `driver_compat_x64_is_verified_entry` 校验，且在 guest 中用间接 `call` 执行时正确进入对应 `shim_id` hostcall（例如 `RtlGetVersion` 返回实际版本结构内容，证明 thunk 绑定的是正确的 shim 而不是偏移错误）。
  - 已静态导入同一 `shim_id` 与未静态导入同一 `shim_id` 两种情况都解析到同一有效 thunk（验证预分配去重）。
  - 大小写不同的名字返回 NULL；所有 NULL 名单项（`RtlQueryRegistryValuesEx`、`EtwWriteTransfer`、`KeBugCheckEx`、随机未知字符串、含非 ASCII/奇长度/空 `Length`/空 `Buffer`/越界 `UNICODE_STRING` 参数）返回 NULL。
  - 非 PASSIVE IRQL 调用返回 NULL。
- **OS QEMU 验证（稳定 `-KernelImage`）**：
  - 自研 fixture（明确标注非第三方驱动）静态只导入 `MmGetSystemRoutineAddress`，在 `DriverEntry` 中动态解析白名单函数并间接调用检查返回结果、动态解析 `RtlQueryRegistryValuesEx`/`EtwWriteTransfer` 检查得到 NULL 后走回退分支；正负都过才返回 `STATUS_SUCCESS`。
  - 既有 Null/volume 生命周期与全量 host 回归确认 context ABI（若预分配需要改 context 记录白名单映射则按 ABI 30 递增并申报，否则不碰 context 结构）与堆布局无回归。
- **真实驱动影响评估**：只写“导入可解析驱动数变化”，不把动态查找成功写成真实驱动已运行通过。

## 5. 需要 deepseek 审查拍板的 3 个点

1. 是否批准“加载期把白名单 `shim_id` 去重追加进 `hostcall_ids`（不改 `driver_compat_dbt.c`、不动 context ABI 若无需记录额外状态）”这一预分配方案及预分配落点文件（`module.c`/`pe.c` 小改）。
2. 首批白名单是否同意仅含 `RtlGetVersion`（或加上 `KeGetCurrentIrql`），其余全部默认 NULL。
3. 名字比较确认采用 UTF-16 **大小写敏感**精确匹配（符合 NT 导出符号惯例）。
