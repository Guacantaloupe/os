# Windows `.sys` 第五轮报告：ETW 最小有界注册/注销模型（先审计真实驱动调用点）与 `MmGetSystemRoutineAddress` 独立提案

> 日期：2026-12-25
> 基线：`windows-integration-r2` @ `40e818cc9d4303d1bf0dd62001955390c160d761`（deepseek `008` 指定基线）
> 分支：`kimi/windows-etw-r5`（worktree `C:\Users\scree\Desktop\os-kimi-win-etw`，未 push 远端）
> 边界：所有 OS 证据来自 QEMU 内自研 OS 的 Ring 3 DBT runner 沙箱执行 `.sys`；宿主机只用于编译、`llvm-objdump` 静态反汇编和只读 PE 导入/IAT 解析，未在宿主 Windows 内核或 Windows VM 运行任何 `.sys`。自研 fixture 与真实 Microsoft 驱动证据严格分开标注。

## 1. 结论摘要

1. **完成真实驱动 ETW 四函数调用方式静态审计**（本机 `C:\Windows\System32\drivers` 下全部 **248** 个导入 ETW 函数的 AMD64 Native `.sys`，用可复现脚本 `scripts/audit-windows-etw-callsites.py` 解析 IAT 与跳转 thunk 的调用点并分类后续指令，附原始反汇编片段）：
   - `EtwRegister` 返回值**高度被依赖**：389 个调用点中 230 个直接 `test/cmp + 条件跳转`（分布在 **178 个不同驱动**中），`acpi.sys`、`http.sys`、`fvevol.sys`、`mrxsmb20.sys` 等均在非零返回时进入失败/回退分支。
   - `EtwUnregister`：659 个调用点中 654 个忽略返回值，4 个在 `test eax,eax; je` 中按非零走**错误日志分支**（`fvevol.sys`、`mrxsmb20.sys`、`rdbss.sys`），1 个存寄存器（`watchdog.sys`）。合法注销返回 `STATUS_SUCCESS` 不会触发错误日志分支。
   - `EtwWriteTransfer`：655 个调用点中 652 个忽略/覆盖返回值，3 个仅把状态存入寄存器（均在 `http.sys`，后续窗口内无状态分支），**0 个直接按返回值分支**。因此返回 `STATUS_NOT_SUPPORTED` 不会触发调用方失败路径，且符合“不伪造事件投递成功”的要求。
   - `EtwSetInformation`：186 个调用点 **100%（186/186）忽略/覆盖返回值**，0 个分支或存寄存器。返回 `STATUS_NOT_SUPPORTED` 符合“不伪造成功绕过功能检查”。
2. **有界只读式 ETW 本地注册模型已实现并通过 host + OS QEMU 验证**：
   - 实现 4 个 shim：`EtwRegister`、`EtwUnregister`、`EtwWriteTransfer`、`EtwSetInformation`。context 尾部固定 `etw_registrations[4]` 小表，context ABI version **`28U` → `29U`**，无新增 Wire RPC，未改 `driver_compat_dbt.c` 或 W3 共享文件。
   - 明确只做本地注册簿记：`EtwRegister` 成功仅表示在沙箱 context 表中分配了一个本地注册槽（对应真实 NT 中无会话启用时的未启用 provider 状态），**绝不调用 `EnableCallback`**（fixture 用回调里写全局标志并在 guest 断言 `g_callback_called == 0` 在 OS 内验证），**不连接任何 ETW 会话/日志器**。
   - `EtwWriteTransfer`（即使参数全部合法）返回 `STATUS_NOT_SUPPORTED`（`0xC00000BB`），**绝不伪造事件投递成功**；`EtwSetInformation` 对全部 4 个合法 `EVENT_INFO_CLASS`（0..3）在参数合法时也返回 `STATUS_NOT_SUPPORTED`，**绝不伪造 traits/类型/track 信息已应用**。
   - OS QEMU（稳定 `-KernelImage`）自研 4 导入 fixture 在 DBT guest 内执行全部自检两轮（首轮与重启后各一轮，`entryCount=2`）全部通过、有序 `DriverUnload` 与 `exit status = 0`。fixture 故意在 `DriverEntry` 末尾留 1 个未注销活动注册，重启后全部 4 槽容量检查依然通过，**在 OS 内实证了跨代 context 清理有效**。
3. **`MmGetSystemRoutineAddress` 仅交付独立设计提案文档，未实现**：
   - 单独文档：`docs/targets/windows-mmgetsystemroutineaddress-proposal.md`，放在**独立于 ETW 实现的单独提交**里（deepseek 要求“提案先审后做，不在 ETW 同一提交里实现”）。
   - 提案核心：基于 DBT 现有 hostcall thunk 机制在**加载期预分配**少量白名单 `shim_id` 的 thunk（按 `shim_id` 去重，`heap_base` 自动后移，**不需要修改 `driver_compat_dbt.c`**），运行时只按 UTF-16 大小写敏感名字返回已绑定白名单 thunk 地址，否则一律返回 NULL；明确列出了可进白名单候选与必须返回 NULL 的函数清单及审查拍板点。

## 2. 真实驱动 ETW 调用点审计（静态证据）

### 2.1 方法与统计可靠性说明

- 可复现脚本：`python scripts/audit-windows-etw-callsites.py --output build/etw-callsite-audit.json`。
  - 从 PE 导入目录解析 `ntoskrnl.exe` 四个 ETW 符号的 IAT RVA，再用 `llvm-objdump -d --no-show-raw-insn` 解析指令流：
    - 匹配注释目标为 IAT 地址的 `call`（兼容带 REX 前缀的 7 字节间接 call）和 IAT `jmp` thunk，并第二遍匹配所有 `call <thunk>` 直接调用，合并去重调用点。
    - 对每个调用点检查后续最多 11 条指令（跳过 `nop`/`endbr`），看是否 `test/cmp` 状态并接条件跳转/`setcc`/`cmov`（记 `branches_on_status`），或把 `eax/rax` 存入寄存器/内存（记 `stores_status_register`/`stores_status_memory`），否则记 `return_ignored_or_clobbered`。
  - 归档结果 `docs/evidence/windows-etw-r5/etw-callsite-audit.json`（1.1 MB 文本 JSON，含每类样本的逐条指令片段）。
  - **局限声明**：这是静态后窗口启发式，跨更多指令后或使用寄存器间接判断的返回值可能被归为“忽略/覆盖”，因此报告附原始反汇编片段供复核，不把静态分类当成运行时证明。

### 2.2 全量 248 驱动统计结果

| API（WDK 签名返回 `NTSTATUS`） | 调用点总数 | `branches_on_status` | `stores_status_register` / `memory` | `return_ignored_or_clobbered` | 依赖返回值的驱动结论 |
| --- | ---: | ---: | ---: | ---: | --- |
| `EtwRegister` | 389 | **230**（涉及 **178** 个驱动） | 2 reg / 0 mem | 157 | **强依赖**：非零返回常使 DriverEntry/初始化走失败分支 |
| `EtwUnregister` | 659 | 4（`fvevol.sys` 2、`mrxsmb20.sys` 1、`rdbss.sys` 1） | 1 reg（`watchdog.sys`） | 654 | 正常路径几乎不依赖返回值；4 处分支是非零进错误日志分支 |
| `EtwWriteTransfer` | 655 | **0** | 3 reg（均在 `http.sys`） | 652 | 几乎完全不按返回值决定功能路径（仅少数封装返回状态给上层） |
| `EtwSetInformation` | 186 | **0** | 0 | 186 | 100% 在检查窗口内忽略/覆盖返回值 |

代表性真实反汇编片段（原文也归档在 JSON `samples` 中）：

- `EtwRegister` 检查非零失败（`acpi.sys` RVA `0x981b0`）：
  ```asm
  callq *-0x583f(%rip)   # IAT EtwRegister
  nopl (%rax,%rax)
  movl %eax, %edi
  testl %eax, %eax
  jne 0x1400981dc        # 非零返回跳走（失败处理）
  ```
- `EtwRegister` 判 0 成功（`http.sys` RVA `0xb584b`）：
  ```asm
  callq *0x105b6e(%rip)  # IAT EtwRegister
  nopl (%rax,%rax)
  movl %eax, %ebx
  testl %eax, %eax
  je 0x1400b58b4         # 0 返回进成功分支
  jns 0x1400b58c3        # 非负走其它路径
  ```
- `EtwUnregister` 非零仅进日志分支（`mrxsmb20.sys` RVA `0x2c97d`）：
  ```asm
  callq *0x1ee8c(%rip)   # IAT EtwUnregister
  nopl (%rax,%rax)
  andq %rbx, 0x19920(%rip)   # 清空全局 RegHandle
  testl %eax, %eax
  je 0x14002c9c4             # 0 跳过错误日志；非零只打日志
  ```
- `EtwSetInformation` 典型忽略返回（`acpi.sys` RVA `0x981d0`）：调用后 `nopl` 后立刻 `movl %edi, %eax` 恢复先前保存的状态，完全不读 `EtwSetInformation` 的 `eax`。

## 3. ETW 最小模型精确语义

### 3.1 公开头文件依据（未用 `9974` PDB）

- 官方 WDK `10.0.26100.6584` `km/wdm.h`（以下行号均已用 `grep -n` 精确核对）：
  - `EtwRegister`（:37046，IRQL 标注 `_IRQL_requires_max_(PASSIVE_LEVEL)` 在 :37044，`NTSTATUS`）：4 参 `(LPCGUID ProviderId, PETWENABLECALLBACK EnableCallback [opt], PVOID CallbackContext [opt], PREGHANDLE RegHandle)`（参数行 :37047–:37050）。
  - `EtwUnregister`（:37058，IRQL `PASSIVE_LEVEL` :37056，`NTSTATUS`）：1 参 `(REGHANDLE RegHandle)`。
  - `EtwSetInformation`（:37067，IRQL `PASSIVE_LEVEL` :37065，`NTSTATUS`）：4 参 `(REGHANDLE, EVENT_INFO_CLASS, PVOID EventInformation, ULONG InformationLength)`（:37068–:37071）。
  - `EtwWriteTransfer`（:37135，IRQL `_IRQL_requires_max_(HIGH_LEVEL)` :37133，`NTSTATUS`）：6 参 `(RegHandle, EventDescriptor, ActivityId [opt], RelatedActivityId [opt], UserDataCount, UserData)`（:37136–:37141，其中 `ActivityId`/`RelatedActivityId`/`UserData` 标 `_In_opt_`）；与 MinGW `ddk/wdm.h:14690-14696` 参数顺序一致。
- `EVENT_INFO_CLASS`（SDK `10.0.26100.0` `shared/evntprov.h:413-434`）：
  - `0` `EventProviderBinaryTrackInfo`，`1` `EventProviderSetReserved1`（注释 “Not used”），`2` `EventProviderSetTraits`，`3` `EventProviderUseDescriptorType`（数据为 1 字节 BOOLEAN），`MaxEventInfo = 4`。
- `REGHANDLE` 为 `ULONGLONG`（64 位值类型，不是传给 `ZwClose` 的内核句柄）。`EVENT_DESCRIPTOR` 16 字节（`Keyword` @8），`EVENT_DATA_DESCRIPTOR` 16 字节（`Ptr` @0、`Size` @8、`Reserved/Type` @12，SDK `shared/evntprov.h:179-192`）。

### 3.2 本切片规则与状态码表

| API | IRQL 模型规则（依据 WDK 标注） | 参数/句柄校验与返回 |
| --- | --- | --- |
| `EtwRegister` | 仅 PASSIVE（`current_irql == 0`），非 0 返回 `0xC000000D` 模型拒绝 | 先把 `*RegHandle` 清 0（指针无效则返回 `0xC000000D`）；`ProviderId` 需 16 字节可读且非全零 GUID；`EnableCallback` 允许 NULL 或 `<= UINT32_MAX` 且通过 `driver_compat_x64_is_verified_entry` 的 guest 入口，否则 `0xC000000D`；`CallbackContext` 作为不透明值保存不解引用。找到空闲槽返回 `STATUS_SUCCESS`（0）并写 token 句柄 `0x45540000 + slot`；**不调用 `EnableCallback`**。表满（4 槽全占用）返回 `STATUS_INSUFFICIENT_RESOURCES`（`0xC000009A`）且 `*RegHandle = 0` |
| `EtwUnregister` | 仅 PASSIVE，非 0 返回 `0xC000000D` | 活动表中查到 `RegHandle` 则清零槽并返回 `STATUS_SUCCESS`（0）；任何未知/已注销句柄返回 `STATUS_INVALID_HANDLE`（`0xC0000008`），不伪造成功 |
| `EtwWriteTransfer` | WDK 标注 `HIGH_LEVEL`，故模型不拒绝 IRQL > 0（`windows_driver_context_valid` 已限 `<= HIGH_LEVEL`），host 实测在 IRQL=2 下通过参数校验路径 | 句柄不在表中返回 `STATUS_INVALID_HANDLE`；`EventDescriptor` 需 16 字节可读；`ActivityId`/`RelatedActivityId` 若非 0 需各 16 字节可读；`UserDataCount`（栈参数 5，`[RSP+0x28]`）上限 64，`count > 0` 时 `UserData`（栈参数 6，`[RSP+0x30]`）需可读 `count * 16` 字节——违反均返回 `0xC000000D`。**全部参数合法仍返回 `STATUS_NOT_SUPPORTED`（`0xC00000BB`）**，绝不返回 0 假装事件已投递 |
| `EtwSetInformation` | 仅 PASSIVE，非 0 返回 `0xC000000D` | 未知句柄 `0xC0000008`；`InformationClass >= 4` 返回 `0xC000000D`；类 0..3 要求 `EventInformation` 非 0 且 `InformationLength` 在 `1..65536` 字节内可读（否则 `0xC000000D`）。参数全合法仍对类 0..3 全部返回 `STATUS_NOT_SUPPORTED`（`0xC00000BB`），不伪造设置生效 |

- Context 校验与清理：`windows_driver_context_valid` 接入 `etw_registrations_valid`（`active <= 1`、`reserved8`/`reserved32` 全零；非活动槽所有字段和 GUID 全零；活动槽 `reg_handle == 0x45540000 + slot_index`、`enable_callback <= UINT32_MAX`）。`module_clear_driver_context` 在 `module_destroy`/`module_abort` 清零 ETW 表。**本轮不设置“未注销句柄拒绝卸载”门禁**（deepseek 批准的是固定小表注册/注销模型，未要求泄漏卸载门禁；fixture 故意留一个活动项跨卸载/重启验证 context 清理）。
- Shim ID（接在 `0x57494E68` 之后，不改已有编号）：
  `ETW_REGISTER = 0x57494E69`、`ETW_UNREGISTER = 0x57494E6A`、`ETW_WRITE_TRANSFER = 0x57494E6B`、`ETW_SET_INFORMATION = 0x57494E6C`；`nt_io_device_exports` 87→91 项。

## 4. 改动文件与测试脚本说明

- 生产代码（4 个文件）：
  - `kernel/user/driver_compat_windows_shims.h`：context ABI 29、ETW 注册表项结构、`etw_registrations` 尾部数组、4 个 shim ID。
  - `kernel/user/driver_compat_windows_shims.c`：4 个 ETW shim 与辅助校验函数、`etw_registrations_valid` 接入 `windows_driver_context_valid`、导出表追加 4 项。
  - `kernel/user/driver_compat_windows_module.c`：`module_clear_driver_context` 清零 `etw_registrations`。
  - `tests/windows_wdm_namespace_host_test.c`、`tests/windows_registry_host_test.c`：将 context ABI 断言更新到 `29U`（registry 负例旧版本更新为 `28U`）。
- 测试与审计新增文件：
  - `scripts/audit-windows-etw-callsites.py`：静态 ETW 调用点审计脚本。
  - `tests/windows_etw_host_test.c` + `scripts/test-windows-etw-host.ps1`：6 组 host 模型正负测试（与 OS 测试严格区分）。
  - `tests/fixtures/windows_wdm_etw_driver.c` + `scripts/build-windows-wdm-etw-fixture.ps1` + `scripts/test-windows-etw-qemu.ps1`：自研 fixture（非第三方微软驱动）OS QEMU 测试。
    - Fixture 编译用 `-mno-sse -mno-sse2 -mno-mmx -mno-avx`（DBT guest 不用 XMM），显式 ABI 类型与 `_Static_assert` 偏移断言，含 volatile 指针重定位锚点保证 `.reloc` 目录非空。
    - 因宿主 MinGW 自带 `libntoskrnl.a` 过老缺 `EtwSetInformation`，fixture 构建脚本在 `build/` 下用 LLVM `llvm-dlltool` 从 `.def` 生成只含这 4 个导出的**导入库**链接 fixture（纯链接期导入描述，不在宿主机执行；未修改任何系统库）。

## 5. 测试命令与证据

### 5.1 Host 证据（非 OS 运行证据）

执行命令（全部在 worktree 根目录，均已实测 `exit=0`）：
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-etw-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-c-specific-handler-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-registry-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-wdm-namespace-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-driver-compat-host.ps1
python scripts/audit-windows-etw-callsites.py --output build/etw-callsite-audit.json
python scripts/audit-windows-real-driver-gaps.py --output build/scan.json
```
归档于 `docs/evidence/windows-etw-r5/`：
- `etw-host-model.log`：6 组 PASS（context ABI 29 与 ETW 表不变量、`EtwRegister` token 与参数/IRQL 负例、4 槽满拒绝、`EtwSetInformation` 0..3 全部 `0xC00000BB` 不伪造成功、`EtwWriteTransfer` 不伪造投递与 6 参数栈/IRQL=2 规则、`EtwUnregister` 陈旧句柄与销毁清理）。
- `full-windows-host-suite.log`：全量 `test-windows-driver-compat-host.ps1` `exit=0`。
- `namespace-host-abi29.log`、`registry-host-abi29.log`、`c-specific-handler-host.log` 均 PASS。
- `etw-callsite-audit.json` 与 `driver-import-scan-after-etw.json`：全量调用点审计与导入缺口数据。

### 5.2 OS QEMU 证据（稳定 `-KernelImage` SHA-256 `ec639a29…b1688`）

所有脚本均显式使用稳定预编译内核 `C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf`，未链接 W3 WIP `lwext4.a` 新编内核。

1. **ETW fixture OS QEMU（自研 fixture，非第三方微软驱动）**
   - 复现命令（默认带 host 预检，已实测 `exit=0`）：
     ```powershell
     powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-etw-qemu.ps1 `
       -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
       -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
       -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' `
       -WaitSeconds 150
     ```
   - 运行目录：`build/windows-etw-qemu/20261225-072900-849`。
   - fixture SHA-256：`36b0a450dcbf4417bb03f981748f5300a203c940b0f0029c81d5270c959ce157`（审计 `4 imports; 4 registered; 0 unsupported`）。
   - 结果标记：`Windows minimal ETW model fixture QEMU PASS (guest self-checks + context clear across restart)`，`bad=False missing=0 orderErr= entryCount=2`。
   - 串口顺序：`DriverEntry completed; guest isolated`（第 1 次，内含 24 组 guest 自检全部通过才返回 0）→ `endpoint request service active` → `orderly stop requested for KimiWdmEtw (id 65110)` → `DriverUnload starting` → `DriverUnload completed` → `orderly stop completed` → `exit status = 0` → `started manifest 65110 (KimiWdmEtw)` → 第 2 次 `DriverEntry completed`（再次通过全部自检，证明遗留活动注册已被清理且 4 槽恢复可用）→ 控制端 `PASS`。
   - 归档 `etw-qemu/serial.log` SHA-256：**`2f5aae40e1242efbe93847a6be2f55a6612ea3223018d60e7d67b99908cae21c`**。
2. **真实 Microsoft `Null.sys` / `volume.sys` 在 context ABI 29 下的 OS 回归**
   - `scripts/test-windows-real-drivers-qemu.ps1 -Mode All` 退出码 `0`，两者均 PASS（日志 `real-null-volume-abi29-regression.log`）。
   - `real-null-abi29/serial.log` SHA-256：`6232fdb64fc67336c91710eec8967ceb7d929bd40f7f07460aa94b0f4a739442`。
   - `real-volume-abi29/serial.log` SHA-256：`e611216ed1f1df3be2eb9916822d892ea91f9428a2157ed059b0f7c1bb65acfa`。
3. **命名空间/符号链接切片在 ABI 29 下回归**
   - `scripts/test-windows-wdm-namespace-qemu.ps1 -Mode All` 退出码 `0`：正路径与泄漏负路径（exit 43）均 PASS（日志 `namespace-qemu-abi29-regression.log`）。

### 5.3 真实驱动导入静态变化（仅导入覆盖，不等于真实驱动运行通过）

对比 R4 后的基线扫描，注册 `EtwRegister`/`EtwUnregister`/`EtwWriteTransfer`/`EtwSetInformation` 后：
- 4 个 ETW 符号从缺失导入榜全部移除（此前分别缺失 `243`、`231`、`218`、`166` 个驱动）。
- 新的 Top 缺失 `ntoskrnl.exe` 符号：
  - `MmGetSystemRoutineAddress`：**301**（升第 1）
  - `IoWMIRegistrationControl`：250
  - `RtlFreeUnicodeString`：200
  - `ObReferenceObjectByHandle`：190
  - `MmMapLockedPagesSpecifyCache`：183
  - `DbgPrintEx`：180
  - `_vsnwprintf`：172
  - `IoAllocateWorkItem`：164 / `IoFreeWorkItem`：162
  - `KeEnterCriticalRegion` / `KeLeaveCriticalRegion`：157 / 157
  - `ZwSetValueKey`：140
- 仅 ntoskrnl-only 零缺失导入的静态驱动名单**没有增加**（仍为 `null.sys` 27、`volume.sys` 7、`WdBoot.sys` 1、`hwpolicy.sys` 0；加 storport 模块的还有 storahci/stornvme 静态导入齐）。本轮 **OS 运行通过的真实 Microsoft 驱动仍只有 `Null.sys` 和 `volume.sys`**（生命周期/已声明边界），没有任何新真实驱动被宣称“已运行通过”。

## 6. 明确未验证 / 不能声称范围与本地协助

- ETW 模型**没有真实 ETW 会话、没有事件消费者、没有 EnableCallback 回调通知、没有过滤/关键字/级别语义、没有 `EtwWrite`/`EtwEventEnabled`/`EtwProviderEnabled`/`EtwActivityIdControl` 支持**（这些仍未注册为导入；fixture 只验证了批准的 4 个函数）。`EtwWriteTransfer` 与 `EtwSetInformation` 返回 `0xC00000BB` 是明确的“不支持”信号，不是 Windows 原生完整语义，只因静态审计显示真实调用方不依赖其返回值做功能分支才安全。
- 注册 token 句柄只在所属模块 context 沙箱内有效；跨模块句柄不互通，不与 NT 对象管理器句柄表或内核调试器 ETW 会话交互。
- OS 证据来自自研 fixture；未声称任何未修改的真实微软驱动因导入 `EtwRegister` 后可在 OS 内跑通完整功能（它们通常还缺 `MmGetSystemRoutineAddress`、WMI、池/工作项/MDL 等导入）。
- `MmGetSystemRoutineAddress` **未实现**，提案需 deepseek 拍板 3 点（见提案第 5 节）。
- `.10248` StorAHCI/StorNVMe OS 运行继续等待本地不含 WIP `lwext4.a` 的 `-StorAhciQemuTest` 稳定预编译内核；`10.0.26100.9974` PDB 继续 `UNVERIFIED`；W3 console / WoW64 / SteamSetup 继续等本地基线。
