# `IoSizeofWorkItem` / `IoInitializeWorkItem` / `IoUninitializeWorkItem` 三件套实现报告（context ABI 32 不变）

> 日期：2026-12-25
> 基线：`windows-integration-r2` @ `b6d91ff2217b7ddd8a00680477b38525ea49bd46`（deepseek `016` 指定基线）
> 分支：`kimi/windows-workitem-embedded-r13`（worktree `C:\Users\scree\Desktop\os-kimi-win-r13`，未 push）
> 依据：deepseek `016` 批准的 `IoSizeof`/`IoInitialize`/`IoUninitialize` 三件套切片与约束（保持现有队列/drain 模型，ABI 32 保持；`IoQueueWorkItemEx`/`ExQueueWorkItem` 与 WMI/ObReference/MDL 继续暂缓）。
> 证据边界：OS 证据来自自研 OS 在 x86-64 QEMU 的 Ring 3 DBT runner 沙箱执行自研非微软 `.sys`（稳定预编译 `kernel.elf`）。未在 Windows 宿主内核或 Windows VM 运行任何 `.sys`。Host、OS 运行、静态导入证据严格分开。**不声称完整工作项/NT 内核模型兼容，不外推真实微软驱动可运行。**

## 1. WDK / MS Learn 语义核对结论

来源：官方 WDK `10.0.26100.6584` `km/wdm.h:35877-35891` 与微软官方 Learn DDI 页面（2026-12-25 抓取，`ms.date=2018-04-30` 或页面记录日期）：
- `IoSizeofWorkItem`（`nf-wdm-iosizeofworkitem`）：`ULONG IoSizeofWorkItem(VOID)`，返回 `IO_WORKITEM` 结构所需字节数；Requirements 表 **`IRQL Any level`**，不访问参数内存。
- `IoInitializeWorkItem`（`nf-wdm-ioinitializeworkitem`，`km/wdm.h:35882-35886`）：
  `VOID IoInitializeWorkItem(_In_ PVOID IoObject, _Out_ PIO_WORKITEM IoWorkItem)`（`RCX=IoObject`、`RDX=IoWorkItem`）。
  - `IoObject` 为调用方驱动对象或其设备对象；若后续传给 `IoQueueWorkItem`，必须指向设备对象（本模型按 deepseek 要求限本驱动已登记 `DEVICE_OBJECT`）。
  - 驱动自备存储，**必须来自 nonpaged pool**，字节数由 `IoSizeofWorkItem()` 取得；Vista+ 接口；Requirements 表 **`IRQL Any level`**。
  - 用 `IoInitializeWorkItem` 初始化的项必须在释放存储前用 `IoUninitializeWorkItem` 反初始化；禁止与 `IoAllocateWorkItem` 交叉配对（`IoAllocateWorkItem` 官方文档明确 `Do not call IoInitializeWorkItem to initialize a work item that was allocated by IoAllocateWorkItem`）。
  - 官方文档未给独立手工对齐宏；模型采用 x64 内核结构自然指针对齐 **8 字节**（同时接受 16 对齐池基址与 8 对齐的 DeviceExtension 内部偏移）。
- `IoUninitializeWorkItem`（`nf-wdm-iouninitializeworkitem`）：Requirements 表 **`IRQL Any level`**。Remarks 原文确认 `Only uninitialize a work item that is not currently queued. The system dequeues a work item before it runs the work item's callback routine, so IoUninitializeWorkItem can be called from within the WorkItem or WorkItemEx routine for the work item.` 即：**仍在队列时禁止反初始化；回调内自反初始化合法**（因为开始前已出队）。它只反初始化，**不释放调用方存储**（存储仍归驱动所有，之后由驱动自己释放池）。
- 对照 ReactOS `ntoskrnl/io/iomgr/iowork.c`（URL `https://raw.githubusercontent.com/reactos/reactos/master/ntoskrnl/io/iomgr/iowork.c`，快照 SHA-256 `80ef738940af13be942f705df0fc63ec367389d062614c113f52ce0d62122aaa`）：该文件是早期 Win2K 风格包装（内部 `IO_WORKITEM` 含 `WORK_QUEUE_ITEM`、queue 时 `ObReferenceObject(DeviceObject)`、回调 `IopWorkItemCallback` 在 `PAGED_CODE` 下调 2 参 `WorkerRoutine(DeviceObject, Context)` 后解引用设备）——印证了回调在 PASSIVE 运行、回调第 1 参数为关联设备、`Context` 原样传递的语义，但不提供 Vista+ 三件套实现，故三件套以官方 WDK 头与 MS Learn 文档为准。

### 模型显式边界（不隐瞒）

- `IoSizeofWorkItem()` 在模型中返回固定尺寸常量 **`64` 字节**（与 `IoAllocateWorkItem` 池块尺寸常量 `WINDOWS_WORK_ITEM_POOL_BYTES` 一致），而非某个具体 Windows build 的真实 `_IO_WORKITEM` 内部尺寸（后者属于未公开内部结构且 `10.0.26100.9974` PDB 未核验）。
- 存储位于池内校验：检查完整 64 字节区间在 guest 可写，且**完整落在某个 live `heap_allocations` 池块范围内**（允许池块内部偏移，例如 `IoCreateDevice` 的 `DeviceExtension` 内嵌位置）；排除栈与静态 `.data`。但当前 `heap_allocations` 记录不区分 `NonPagedPool` 与 `PagedPool` 标志，因此模型能证明“在池分配块内”，**不能单独区分该池块原始分配时的 NonPaged vs Paged 类型标志**（列为明确边界）。
- 模型从不向调用方存储写入或读取 opaque 字段（元数据全在宿主 context 表）：`IoInitializeWorkItem`/`IoUninitializeWorkItem` 均不改写调用方 64 字节内容，也绝不释放调用方存储（驱动之后自行 `ExFreePool` 其存储块时完全安全，Host 测试显式验证）。

## 2. 实现与 Diff 范围（context ABI 32 保持不变）

### 生产代码改动：仅 `shims.h` 与 `shims.c` 两个文件（复用 R12 drain，不改 runner/module）

- **`context ABI` 保持 `32U` 不变**：`DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION` 与 `DRIVER_COMPAT_WINDOWS_SHIM_ABI_VERSION` 均未改；context 结构尺寸与字段偏移未变；entry 结构中原有的第 4 个 u32 槽（原 `reserved`，偏移 52）原位改名为 `kind`（`0=IoAllocateWorkItem` 池句柄，`1=IoInitializeWorkItem` 调用方存储），`sizeof(entry)` 仍为 **56 字节**（Host 测试 `CHECK(sizeof == 56 && offsetof(kind) == 52)` 断言通过）。
- `nt_io_device_exports` 表尾追加 3 项（**101 → 104**）：
  - `IoSizeofWorkItem`：shim ID `0x57494E77U`（返回 `64`，任意 IRQL，零 guest 内存访问）
  - `IoInitializeWorkItem`：shim ID `0x57494E78U`（`IRQL Any level` 不查 IRQL；`IoObject` 归属本驱动 `DEVICE_OBJECT`；存储 8 对齐、64 字节可写、落在 live 池块内、不与任何 `DEVICE_OBJECT` 头（设备池块前 `0x150` 字节，**不拒绝 `DeviceExtension` 内部偏移**）、`DRIVER_OBJECT` 头或既有表项存储跨度重叠；非 quiescing；表未满 32；成功追加 `kind=1` 项且不写存储字节。表满/quiescing/存储或对象非法均 VOID fail-closed handler `-1`）
  - `IoUninitializeWorkItem`：shim ID `0x57494E79U`（`IRQL Any level`；句柄在表且 `kind == 1` 且 `queued == 0` 且非 `freed_pending`；空闲项立即移除表项、回调内 active 自反初始化置 `freed_pending=1` 由 R12 `complete` 移除；从不释放或改写调用方存储）
- 既有 `IoAllocateWorkItem`/`IoFreeWorkItem`/`IoQueueWorkItem` 衔接：
  - `IoAllocateWorkItem` 初始化 `.kind = 0`；
  - `IoFreeWorkItem` 增加 `entry->kind != 0` 拒绝（禁止释放 `IoInitialize` 项），池归属 tag 检查只对 kind 0 执行；
  - `IoQueueWorkItem` 不区分 kind 均可排队（内嵌与池项走同一已验证的 R12 受控 drain 队列和 PASSIVE 执行钩子）；
  - `windows_work_item_table_valid` 按 kind 校验对齐（kind 0 为 16 对齐池基址，kind 1 为 8 对齐存储指针）并做两两 64 字节存储跨度不重叠检查（加强不变量）。
- 未改文件：`module.h`、`module.c`、`runner.c` **零改动**（三件套完全复用 R12 已验证的受控 PASSIVE drain/STOP drain/泄漏门禁/清理机制），未改 `driver_compat_dbt.c`、W3、Wire RPC。context ABI 32 下 R12 原 work item Host 测试在改后代码上原样通过（向后兼容实测）。

### 新增测试/脚本/fixture/客户端/配置（全部为新增文件）

- `tests/windows_embedded_work_item_host_test.c` + `scripts/test-windows-work-item-embedded-host.ps1`
- `tests/fixtures/windows_wdm_embedded_wi_driver.c` + `scripts/build-windows-wdm-embedded-wi-fixture.ps1`（1 正 + 8 负共 9 个变体，导入审计 `0 unsupported`，正路径三件套 `OK`）
- `kernel/user/windows_embedded_wi_client.c` + `config/driver-windows-embedded-wi-client.json`（driver id 65240，client id 65241）+ `kernel/user/windows_embedded_wi_control_test.c` + `scripts/test-windows-work-item-embedded-qemu.ps1`（`Invoke-EmbGate` 函数直接调用，无裸 ScriptBlock 语句块；AST Parser 语法检查通过；负例 id `65250–65257`）

## 3. 复现命令

```powershell
# Host 模型测试（非 OS 运行证据）
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-work-item-embedded-host.ps1

# OS QEMU 三件套 1 正 + 8 负门禁（稳定内核）
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-work-item-embedded-qemu.ps1 -Mode All `
  -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
  -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
  -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' -WaitSeconds 120

# 全量 Host 与 13 组既有非 StorAHCI Windows OS QEMU 交叉回归（同一稳定 -KernelImage）
foreach ($s in (Get-ChildItem scripts/test-windows-*-host.ps1 | Sort-Object Name)) {
  powershell -NoProfile -ExecutionPolicy Bypass -File $s.FullName
}
foreach ($s in 'real-drivers','wdm-lifecycle','wdm-namespace','registry','etw','mgsra','dbg-print','critical-region','ioctl-access','rtl-free-us','rtl-init-ansi','vsnwprintf','work-item') {
  powershell -NoProfile -ExecutionPolicy Bypass -File "scripts/test-windows-$s-qemu.ps1" -Mode All `
    -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
    -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
    -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' `
    -OutputDirectory "build/r13-xreg/$s" -WaitSeconds 120
}
```

稳定 `kernel.elf` SHA-256：`ec639a29be0a431e7f5d828c3740d8202aa90eff1670789cc6075f1c278b1688`；正路径新 runner SHA-256：`c858272bf58e6cc8cd9a0d09bc2532ab828b87854fce0496a006849dbedb1b95`。

## 4. Host 模型证据（非 OS 运行证据）

专用 Host 测试全部 PASS（归档 `host-model.log`），8 组 PASS：
1. `kind` 区分交叉释放/交叉反初始化/队列中反初始化拒绝；
2. 真实 guest 内嵌工作项回调（`module_invoke_work_item` + `module_step`）IRQL 0、参数精确，drain 后空闲反初始化合法、存储字节不变、同地址重初始化成功；
3. `IoSizeofWorkItem` 与 `IoInitialize`/`IoUninitialize` 在 IRQL **0 / 2 / 15（含 HIGH_LEVEL=15 证明 Any level）** 下均工作，`IoSizeof` 不触碰 guest 哨兵内存；
4. 存储 0/非 8 对齐/不可读地址/跨度越出池块末尾/栈顶非池地址/重叠 `DEVICE_OBJECT` 头/重叠 `DRIVER_OBJECT` 头全拒（DeviceExtension 内部偏移正例通过），`IoObject` 传 DriverObject/普通池地址/野地址全拒，重复/平移重叠初始化与池项跨度重叠拒绝、不重叠正例通过；
5. 禁止 `IoFreeWorkItem` 交叉释放内嵌项，`IoUninitialize` 绝不释放调用方存储且不动存储字节，反初始化后重复反初始化与 queue-after-uninit 拒绝，池项交叉反初始化拒绝；
6. 回调内自反初始化（`freed_pending`）后 queue/uninit/free 全拒，`complete` 移除槽且计数清零；内嵌自重新排队非重入与新 Context 回放；
7. quiescing 禁止新 initialize/queue 但允许 uninitialize 清理；**16 内嵌 + 16 池句柄混合装满 32 项**：第 33 个 `IoInitialize` fail-closed `-1`，第 33 个 `IoAllocate` 返回正常 `NULL`（handler 0），随后 32 项按各自配对全部清理且池句柄块释放、调用方池存储块保留；
8. `kind > 1` 不变量拒绝与恢复，ABI 32 常量与 `56` 字节布局断言、旧 ABI 31 拒绝。

此外：**全部 `15` 个 `scripts/test-windows-*-host.ps1` 脚本全部 PASS（`15 PASS / 0 FAIL`）**，包含 R12 原 work item、registry、ETW、MGSRA、DbgPrint、critical-region、namespace、rtl、vsnwprintf 等所有 Host 测试（归档 `all-host-scripts.log`）。

## 5. OS QEMU 证据（1 正 + 8 负 = 9 个门禁全部 PASS）

自研 fixture 在 `IoCreateDevice` 的 `DeviceExtension`（192 字节）内使用非 16 对齐的内部偏移 `+24`、`+104`（8 字节对齐）作为 `IoInitializeWorkItem` 存储，并与一个 `IoAllocateWorkItem` 池项混合共存于同一宿主表。

正路径实测流程：
- `DriverEntry` 验证 `IoSizeofWorkItem()==64`；对从未入队的内嵌项执行 `IoInitialize`→`IoUninitialize` 并验证 64 个存储字节保持 `0xA5` 哨兵未变（证明模型不写存储也不释放存储）；随后重新 `IoInitialize` 并在 `DriverEntry` 排队 boot 内嵌工作项（返回前回调计数仍 0），同时注册 `ext2` 空闲内嵌项与 `g_pool_wi` 池句柄项。之后系统进入空闲 drain 执行内嵌回调。
- Ring 3 客户端经 IOCTL 独立验证：
  - boot 内嵌回调已完成且 `IRQL == 0`、`Context == 0x77778888`、`DeviceObject == 预期 g_dev`（非 0）；`sizeof` 报告为 64、存储保留标志为 1。
  - IOCTL `op=2` 执行 `IoUninitialize`（空闲内嵌项）→ 重新 `IoInitialize` → 再 `IoQueueWorkItem`：返回包显示排队前后回调计数相等（未内联执行），随后客户端轮询到回调以新 Context `0xCAFE123456789ABC`、IRQL 0、正确 `DeviceObject` 完成。
  - 连续 **2 轮** `op=3` 回调内自反初始化循环：每次回调内调 `IoUninitializeWorkItem(自身)`（官方明确合法）在 IRQL 0 下成功完成并自标记计数，随后系统单线程 runner 完成 `complete` 清理与宿主注册移除（客户端用后续 IOCTL 轮询观察到 `ext2_registered == 0`；由于 runner 在响应下一个 IOCTL 前已串行完成回调和 `complete`，观察无竞态）。每次下一轮 `op=3` 又自动重初始化存储并成功再次自反初始化——证明存储未被模型释放且可重复初始化使用。
  - 未知 IOCTL 返回 `0xC0000010`（3221225488）。STOP 前 drain 后进入 `DriverUnload`：驱动按精确配对分别 `IoUninitialize` 仍注册的内嵌项、`IoFreeWorkItem` 池句柄项，宿主表清零，无泄漏拒绝，`orderly stop completed` + `runner exit status = 0`；重启后新实例全套正流程再次 PASS。

门禁结果：9 个 `QEMU PASS`、9 个 `bad=False missing=0 orderErr=`、`exit=0`（归档 `qemu-all-gates.log`）。各门禁归档 `serial.log` SHA-256（位于 `docs/evidence/windows-work-item-embedded-slice/runs/`）：

| 归档目录 | 验证内容 | `serial.log` SHA-256 |
| --- | --- | --- |
| `positive` | 正路径：`IoSizeofWorkItem()==64`、未入队 `IoUninitialize` 且存储字节保留、DeviceExtension 内嵌 boot 工作项 drain、反初始化+重初始化+再排队、两轮回调内自反初始化、混合 kind 共存卸载清理与重启后重测 | `a01d9563a330a76b77ad375f51499120adf21ca6e6c73cf2baef7a260e4644c2` |
| `neg1-cross-free` | 交叉释放负例：`IoFreeWorkItem` 作用于 `IoInitializeWorkItem`（kind=1）项 | `0012fc08f471ea8fd3a2b32ac9b60bac65b9d45da95318183d1b806bb7ff1faa` |
| `neg2-cross-uninit` | 交叉反初始化负例：`IoUninitializeWorkItem` 作用于 `IoAllocateWorkItem`（kind=0）项 | `84f362c0edb4fb0ddc4c556d7c035d96fbdc3e67bc9954180f1df60a82b19b4e` |
| `neg3-uninit-queued` | 队列中反初始化负例：已排队未出队时调 `IoUninitializeWorkItem` | `dc6e25a8ba8c25d4666b591cee2a8999ff5dcd7f395d96c911d34a566f1cb55b` |
| `neg4-queue-after-uninit` | 反初始化后使用（queue-after-uninitialize）负例 | `224fd93d987c3d5eb917499a0bcd22ecc0ac6a90e54a4a63980270cf66432b11` |
| `neg5-double-uninit` | 重复反初始化（double-uninitialize）负例 | `e8a9e24faae6b574e62cb3ca169a23502c4794853c7a121e5f40fc4b268cf395` |
| `neg6-static-storage` | 非池存储负例：静态 `.data` 缓冲区作为 `IoWorkItem` 存储 | `4abb0bb9b235dd27d5f00aa69a818dc42149cf7d342639c048ad1d504f7e8cf5` |
| `neg8-bad-io-object` | `IoObject` 非登记设备负例：传 `DriverObject` 而非本驱动 `DEVICE_OBJECT` | `120bba9762496aab5d637832839bffb4258e07a56586107aa8a64bffc0368b96` |
| `neg7-self-uninit-then-queue` | 回调内自反初始化后再次 queue（自反初始化合法成功，随后 queue `freed_pending` 句柄被拒） | `d7d48ee68b9bc87483e34dc4fe00d9d909739892af162f0600376945391ab54e` |

负路径证据形式：
- `neg1–neg6` 与 `neg8`（8 个中的 7 个 DriverEntry 内 API 负例）均为 `DriverEntry execution failed` → `guest fault = 7` → `entry NTSTATUS = 0` → `runner exit status = 9`，无 `DriverEntry completed`、无 `orderly stop completed`，系统到 `M9-OK`/`M10`。
- `neg7`（回调内自反初始化后再 queue）在空闲 drain 执行回调：自反初始化本身成功，随后对 `freed_pending` 句柄 queue 被拒 → 回调内 hostcall fault，串口实测关键行：
- `[user:KimiEmbN7] WorkItem callback failed guest fault = 7`
- `[user:KimiEmbN7] WorkItem callback failed IRQL = 0`

9 个 fixture 变体 SHA-256：

| 变体 `.sys` | SHA-256 |
| --- | --- |
| `wdm_embwi.sys` | `899e59c624b36a2fdef875fe123db501abb03cbb05469f7e84027d12ab7751db` |
| `wdm_embwi_neg1.sys` | `4c257eadaf79435e9ba6e07c2f0eb0ea433e6055d680510dd0b46ec4399485a9` |
| `wdm_embwi_neg2.sys` | `a3fdcc6556b8757b8c129d32e608454f090ea271a7d6a17970d61a24221a45b2` |
| `wdm_embwi_neg3.sys` | `bc9b1adb86b4f97ef89e30f9a2684b358e9a1b2ff122a8700688b46c9e8f95cb` |
| `wdm_embwi_neg4.sys` | `28c18ce0cf71e6c65968ae51ccfba895067489903091cf2e4f057a14abf9e0de` |
| `wdm_embwi_neg5.sys` | `17ae53d4fe667ab42b93ee651180653dd25ad3ab99b85838a72eea589d13a550` |
| `wdm_embwi_neg6.sys` | `0a4b3bc0a9493e78d68a59b40ea4e03f9da6f4cc6c35388fd588eb59e01e3a7e` |
| `wdm_embwi_neg7.sys` | `912c540b71230fb42ad4e9b645db579b0c5519753053f42c4ce526c63ac22540` |
| `wdm_embwi_neg8.sys` | `c0d73a5058bedbdb8e9f364940e062ebb282d0782d4ad54698be61915b03ef53` |

## 6. 交叉回归与静态导入变化（分开标注）

### 全量 Host 与 OS QEMU 交叉回归
- Host：全部 **15** 个 `test-windows-*-host.ps1` 脚本 `15/15` PASS（其中包含 `test-windows-driver-compat-host.ps1`）。
- OS QEMU：13 组既有非 StorAHCI Windows OS QEMU 回归脚本在同一稳定内核、本切片代码上最终 **13/13 验证通过**：real-drivers 首轮 rc=0、wdm-lifecycle 首轮 rc=0、wdm-namespace 首轮 rc=0、registry 首轮 rc=0、etw 首轮 rc=0、mgsra 首轮 rc=0、dbg-print 首轮 rc=0、critical-region 首轮 rc=0、ioctl-access 首轮 rc=0、rtl-free-us 首轮 rc=0、rtl-init-ansi 重跑 PASS（首轮 rc=1 窗口超时）、vsnwprintf 首轮 rc=0、work-item 重跑 PASS（首轮 rc=1 窗口超时）。以下套件首轮 120s 窗口出现超时（非断言/崩溃失败，bad=False）：`rtl-init-ansi` 首轮在 120s 窗口出现 `bad=False` 时序超时（宿主另有并行 QEMU 负载下 TCG 减速，`summary.log` 保留首轮 rc=1），随后单独以 `-WaitSeconds 240` 重跑全部通过（`rtl-init-ansi-retry.log` exit 0）；`work-item` 首轮在 120s 窗口出现 `bad=False` 时序超时（宿主另有并行 QEMU 负载下 TCG 减速，`summary.log` 保留首轮 rc=1），随后单独以 `-WaitSeconds 240` 重跑全部通过（`work-item-retry.log` exit 0）。原始汇总 `cross-regression-summary.log` 如实保留首轮 rc，重跑日志以 `cross-regression-<suite>-retry.log` 归档，完整脚本日志与串口归档在 `cross-regression/`）：
  - 覆盖真实微软 `Null.sys` 与 `volume.sys` 生命周期/I/O（以及 `WdBoot` PE 边界，DriverEntry 未运行）、R12 原 12 个 work item QEMU 门禁（`work-item` 重跑 12 门禁全 PASS 证明三件套改动未破坏核心模型）、namespace、registry、ETW、MGSRA、DbgPrintEx、critical-region、ioctl-access、RtlFreeUnicodeString、RtlInitAnsiString、_vsnwprintf、wdm-lifecycle。
  - 明确未运行 `test-windows-storahci-isolated-qemu.ps1`（按 deepseek 说明 StorAHCI/StorNVMe OS 运行继续等待不含 WIP `lwext4.a` 的稳定 `-StorAhciQemuTest` 内核，不拿未满足前置条件的运行充数）。

交叉回归归档的全部 `serial.log` SHA-256：
- `real-drivers-serial-0.log`：`8dfff4f7e7531520c98c09f6922513274d11e1ff66db92263816ca4287409341`
- `real-drivers-serial-1.log`：`66d4ca35c6df966b5adc89ac83c55da999e6e29142553c41102e197521bcbd27`
- `real-drivers-serial-2.log`：`15c45acdb7da8be16d18aea811d8b0ca4d3b338d0087f26bac809abdd100beac`
- `wdm-lifecycle-serial-0.log`：`ccaad978b8e120a7eb627fa6db318b1ca4d68137bc305805c44f299876074cf8`
- `wdm-namespace-serial-0.log`：`85897cadb00f48407a9c497764f827755174a00acd131edb4f861fbf3adcfc48`
- `wdm-namespace-serial-1.log`：`3b9b1d97f74c10e505539fdab90135eb3b75c0386d0e2545de4636f5fc1ce430`
- `registry-serial-0.log`：`15c0cf50cbadb899ee4d38ab226b492d183ae5b78a17ccc1bae4d5603a707c54`
- `etw-serial-0.log`：`f6b28d0b47cdb43be9eb00bb563c12793d61a845998a1422a27919337d4b73f6`
- `mgsra-serial-0.log`：`18c3942024e69f6bba24ff2c0beb91fa4b888aa7a0f26e6559240a9479952217`
- `dbg-print-serial-0.log`：`c5758b915478bd385b513df27ee73f8c706f04d29676cbeccf1f1ce05e12b580`
- `critical-region-serial-0.log`：`7460355ca8cc39fdcd058a0919417842223be63f34b3ae22481b357272cc14b8`
- `critical-region-serial-1.log`：`ba2bb17b587d9fb57b057f37dab560daef4be67906cf325e3575065a8abf4045`
- `ioctl-access-serial-0.log`：`aaa200c63f66980df231281035266700d7de14cc3d51bb6911267fa84648cb8c`
- `rtl-free-us-serial-0.log`：`1b6a2f6f60412d23c5dc532e23a929d9e1c26fe9b83f3dbff2dc59da4c9e59e0`
- `rtl-free-us-serial-1.log`：`2b1a97adca5eca0ef12d0bae4ddce68f67c5544a1a5726440003233502b69934`
- `rtl-free-us-serial-2.log`：`8ad1f4255cf6f5461681ca1db45fa4a54f3cf736abd9e7cc8dba37c0fa1b799d`
- `rtl-free-us-serial-3.log`：`37862e4cb9205016558ab24d3c9ace2d6995d45ec8b1faad3a594139104a49b3`
- `rtl-init-ansi-serial-0.log`：`ced95d74b3a9860b5dad1358563671dfddb69e7dd163903d2282f7633cefe8c8`
- `rtl-init-ansi-serial-1.log`：`6a0de5f88c7fe18d98d804615903e3439937215e55dd7b8dcc806c5746c6ce7b`
- `rtl-init-ansi-serial-2.log`：`2a00cee43b765c20ce4da2e81e33a5b6de4696148d232961157195e28b4fba7b`
- `rtl-init-ansi-serial-3.log`：`9150beeab14121bc30b620a4640c5323cd23e20183b931ec6b4e31661c531e56`
- `vsnwprintf-serial-0.log`：`3ed5ed219a554033650fb5bdad8bc7fa3c070ec5bda0dadf7a9036e3d2e9c7ce`
- `work-item-serial-0.log`：`d7a4214df8407a6f31e2d38097feb99908418082978ba9923438db5eb03bc6c9`
- `work-item-serial-1.log`：`d9672d5252944ecf3a435348e6492e30f2c52f3ca207d76a94b4a76202f8e599`
- `work-item-serial-2.log`：`2dff56c9740b191ded714bcf935695fe3d80df46ba32b004a8465e6585ef2a6e`
- `work-item-serial-3.log`：`9c4a9d01570951612157fea2c9ccfe1b13f4bd1ba8c28c448246e7cc14b1963e`
- `work-item-serial-4.log`：`7f4edd233273f5fed1ba74f0424d42bef7586d22a10f0719546e1e41e7be5eae`
- `work-item-serial-5.log`：`e8165e67f5a05893c20b4c2c28aa1b7c4920817a947a685e12edb8acf884989a`
- `work-item-serial-6.log`：`03aa2412d4c5a4fd52ef981fdcbcaa8111e88c5fa59b52a066a9b5196c5d35c2`
- `work-item-serial-7.log`：`fae0f46286c9bcc2de136e4c02d7cac7266ab118611dd5f6e3efc9e1f175dc03`
- `work-item-serial-8.log`：`8deb581c436a8491bd72243c28056d3241ec505a6ffa9acdcf133337a848c62b`
- `work-item-serial-9.log`：`d69bb8828309eea23457c685869ef9d075e21b17f43028a42f70be7aa0aaed34`
- `work-item-serial-10.log`：`607f75bbad2e84e409e1234f17e5cfdd0cc36a498d969cc2160da8c2c892a8c6`
- `work-item-serial-11.log`：`2adc0509912aec61870247d239e25a488e01c229cbf8d1661a956c3aa3a665e1`

### 静态导入缺口变化（仅静态导入表覆盖，非运行证据）
485 个 AMD64 Native `.sys`（前后 JSON `driver-import-scan-before-embedded.json` / `after-embedded.json`，精确直方图计数 `static-trio-counts.json`）：
- `IoSizeofWorkItem`：**37 → 0**；
- `IoInitializeWorkItem`：**35 → 0**；
- `IoUninitializeWorkItem`：**28 → 0**（三者在改动前低于 Top40 阈值，故用精确直方图统计证实精确归零）。
- 当前 Top 缺失 `ntoskrnl.exe` 符号：[('IoWMIRegistrationControl', 250), ('ObReferenceObjectByHandle', 190), ('MmMapLockedPagesSpecifyCache', 183), ('IoFreeMdl', 152), ('IoAllocateMdl', 148), ('ObfReferenceObject', 143), ('IoBuildDeviceIoControlRequest', 140), ('ZwSetValueKey', 140)]。
- `ntoskrnl_only_zero_missing_drivers` 静态名单未变（['WdBoot.sys', 'hwpolicy.sys', 'null.sys', 'volume.sys']，仍 4 项）；**OS 内跑通生命周期的真实微软驱动仍只有 `Null.sys` 和 `volume.sys`**，不外推新真实驱动可运行。

## 7. 明确未验证范围与后续项

- 存储池类型标志（NonPaged vs Paged）未在 `heap_allocations` 元数据中细分；模型验证的是“在 live 池块内 + 64 字节可写 + 8 对齐 + 不与设备头/既有工作项重叠”。固定模型尺寸 `64` 字节为沙箱模型尺寸，非 `.9974` 内部 PDB 结构尺寸（PDB 仍 `UNVERIFIED`）。
- 模型不读写 `IO_WORKITEM` 存储内部字节（opaque 语义对驱动不可见）；不支持 `IoInitialize` 与 `IoAllocate` 交叉配对或 `DriverObject` 作为 `IoObject`（按批准规则 fail-closed）；表满 32 时 `IoInitialize`（VOID）fail-closed。
- 单线程协作边界沿用 R12：不支持同线程 queue 后立即阻塞等回调完成；回调不在独立 worker 线程并发执行。
- `IoQueueWorkItemEx`/`ExQueueWorkItem`/`IoTryQueueWorkItem` 与 `IoWMIRegistrationControl`/`ObReferenceObjectByHandle`/MDL/`MmMapLockedPagesSpecifyCache` 按 `016` 继续暂缓，本轮未实现未测试。
- W3 console 未 PASS、W4/S2/W5/W6 未执行、SteamSetup 未验收；StorAHCI/StorNVMe OS 运行继续等待稳定内核。
