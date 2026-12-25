# Windows `.sys` 第四轮报告：只读内核注册表切片、`__C_specific_handler` fail-closed 与 StorAHCI 脚本 PS 5.1 修复

> 日期：2026-12-25
> 基线：`windows-integration-r2` @ `29085f4d8a95426c000f6285d423286c66df368f`（deepseek `007` 指定的新正式基线）
> 分支：`kimi/windows-registry-r4`（worktree `C:\Users\scree\Desktop\os-kimi-win-reg`，未 push 远端）
> 边界说明：`.sys` 均在自研 OS 的 x86-64 QEMU 启动环境中由 Ring 3 DBT runner 沙箱解释执行；未在 Windows 宿主内核或 Windows VM 中运行任何 `.sys`。宿主机仅做编译、只读 PE 头/导入解析和 `llvm-objdump` 静态反汇编。自研 fixture 证据与真实 Microsoft 驱动证据在报告中严格分开标注。

## 1. 结论摘要

1. **只读内核注册表最小切片已实现并通过 host 模型与 OS QEMU 验收**：
   - 新增 `ZwOpenKey` / `ZwQueryValueKey` / `ZwClose` 三个 `ntoskrnl.exe` shim，仅只读；不做写入、删除或枚举。
   - context 尾部追加固定 `registry_key_handles[8]` 表，context ABI version **`27U` → `28U`**；`windows_driver_context_valid` 接入句柄表不变量校验，`module_clear_driver_context` 在模块销毁/中止时清零句柄表。未新增任何 Wire RPC 字段（`windows_driver_io.h` 枚举 1..8 未动），未改 `syscall.c`/`main.c`/W3/lwext4。
   - OS 证据使用自研 3 导入 fixture `wdm_reg.sys`（明确**非第三方微软驱动**）：在 DBT guest 内实际执行两轮完整 `DriverEntry` 自检（含正/负约 20 项断言）、`DriverUnload`、exit 0、manager 重启再次执行全部自检成功。同时重跑真实 `Null.sys` 和 `volume.sys` 在 context ABI 28 下均 OS QEMU PASS。
2. **`__C_specific_handler` fail-closed 注册已作为独立提交完成**（`076e5d4e`）：
   - 允许 PE 导入解析通过 `__C_specific_handler`；其 handler 返回 `-1`（hostcall 拒绝），DBT 将 guest 置为 `DRIVER_COMPAT_X64_FAULT_HOSTCALL_REJECTED` 故障态，**不返回 `EXCEPTION_DISPOSITION`（0/1），不恢复 guest 继续执行**。
   - 有**独立 host 测试** `tests/windows_c_specific_handler_host_test.c`（配 `scripts/test-windows-c-specific-handler-host.ps1`）断言导入可解析、hostcall 返回非零、`state == FAULTED`、`fault == HOSTCALL_REJECTED` 且 `RAX` canary 不变。
3. **`test-windows-storahci-isolated-qemu.ps1` PowerShell 5.1 ParserError 已修复并在 Windows PowerShell 5.1 实测通过**：
   - 根因是脚本中 `2046U`/`3U`/`7U`/`1U` 后缀字面量（PowerShell 7 专属语法）导致 PS 5.1 解析失败。
   - 改为等价普通整数算术（`$bitmapOffset = (3 * 1024) + ...` = `3327`，`$mask = 64`）；其余 `-notin`、`[Type]::new()`、`ArgumentList` 回退在 PS 5.1 均可工作。
   - 按 deepseek 政策新增显式 `-Allow10248LayeredTest` 开关（仅匹配 `10.0.26100.10248` 版本时跳过 `.9974` 哈希钉死并打印醒目 WARNING 和哈希），默认严格 `.9974` 版本+哈希门禁保持不变。
   - PS 5.1 实测（归档 `ps51-storahci-verification.log`）：AST 解析 `parse_error_count=0`；默认严格模式在 `.10248` 驱动上干净抛出版本拒绝、进程退出码 `1`、**0 个新测试运行目录创建**（在打包和 QEMU 之前 fail-closed 退出）。`.10248` opt-in 未进入 QEMU（见未验证项）。
4. **真实驱动静态导入缺口显著下降，但没有新驱动因此自动达到 OS 可运行**：
   - 新增 4 个导出后（`ZwOpenKey`、`ZwQueryValueKey`、`ZwClose`、`__C_specific_handler`），原 Top-10 缺失符号中的 4 个（`ZwClose` 312、`ZwQueryValueKey` 238、`ZwOpenKey` 226、`__C_specific_handler` 193）从缺失榜消除。
   - `smclib.sys` 缺失导入从 5 降到 **4**（`IoAllocateErrorLogEntry`、`IoStartPacket`、`IoWriteErrorLogEntry`、`_vsnwprintf`）；`WdBoot.sys` 静态导入仍 1/1（但 PE/DBT 代码区间边界不变，仍需 `.pdata` 切片）。
   - 更新后的 Top 缺失符号变为 `MmGetSystemRoutineAddress`(301)、`IoWMIRegistrationControl`(250)、`EtwRegister`(243)、`EtwUnregister`(231)、`EtwWriteTransfer`(218)、`RtlFreeUnicodeString`(200)、`ObReferenceObjectByHandle`(190)、`MmMapLockedPagesSpecifyCache`(183)、`DbgPrintEx`(180) 等（完整 JSON 归档 `driver-import-scan-after-r4.json`）。
5. **`.10248` StorAHCI / StorNVMe 静态分层审计（本轮未做 OS QEMU）**：
   - `.10248` `storahci.sys`（`888bb409…6e1`）：24/24 导入静态注册；`StorPortInitialize` 调用点 RVA `0x1625d`，结构 `Size=0xd0`，`FeatureSupport = 0x000112FE`（`orl $0x112fe` 在 RVA `0x161b0`），**完全在公开掩码 `0x0003FFFF` 内**。它与 StorNVMe 不同，不被 `FeatureSupport` 特性掩码挡住；其实际阻塞在 Storport 硬件/块设备测试环境（需 `-StorAhciQemuTest` 内核的 block-device-id 2 读钩子、DMA/IOVA 映射及非 WIP `lwext4.a` 内核构建）。
   - `.10248` `stornvme.sys`（`18d7cfe6…200`）：25/25 导入静态注册；`FeatureSupport` 仍 `0xC003B1B8`（`orl` 在 RVA `0x12d9c`），bit 30/31 超出 `0x0003FFFF`，保持 fail-closed 拒绝（不放宽掩码）。

## 2. 只读注册表模型精确语义

### 2.1 沙箱键值数据库（只读常量表，非全局 NT CM）

当前模型不模拟 Windows 配置管理器（CM）或全局 hive；`ZwOpenKey` 只在下表内解析存在的键路径，其它路径一律返回 `STATUS_OBJECT_NAME_NOT_FOUND`（绝不把不存在的键伪造为存在）：

| 键路径（ASCII 比较大小写折叠） | 内置只读值 |
| --- | --- |
| `\Registry\Machine\Software\KimiWdmSandbox` | `DwordValue`：`REG_DWORD` `0x12345678`；`StringValue`：`REG_SZ` `L"RegistrySlice"`（含终止 NUL 共 28 字节）；`QwordValue`：`REG_QWORD` `0x1122334455667788` |
| `\Registry\Machine\Software\KimiWdmSandbox\EmptyKey` | 无值（用于在“存在的键”上测值不存在负例） |

### 2.2 公开头文件依据（未使用 `9974` PDB 猜测布局）

- 函数原型（官方 WDK `10.0.26100.6584` `km/wdm.h`）：
  - `ZwOpenKey` 3 参数（`km/wdm.h:45601-45608`）：`PHANDLE KeyHandle`, `ACCESS_MASK DesiredAccess`, `POBJECT_ATTRIBUTES ObjectAttributes`。
  - `ZwQueryValueKey` 6 参数（`km/wdm.h:45751-45760`）：第 5、6 参数（`Length`, `ResultLength`）经 `windows_argument(guest, 4U/5U, ...)` 按 x64 ABI 从 guest 栈 `[RSP+0x28]`/`[RSP+0x30]` 读取。
  - `ZwClose` 1 参数（`km/wdm.h:45404-45408`）。
- `KEY_VALUE_PARTIAL_INFORMATION`（`km/wdm.h:8638-8643`）：`TitleIndex` 偏移 `0`、`Type` 偏移 `4`、`DataLength` 偏移 `8`、`Data` 偏移 `12`（固定头 12 字节）；`KeyValuePartialInformation = 2`（`km/wdm.h:8663-8667`）。
- `KEY_QUERY_VALUE = 0x1`（`winnt.h:24849` / `wdm.h:8395`），`KEY_READ = 0x20019`；`OBJ_CASE_INSENSITIVE = 0x40`（SDK `10.0.26100.0` `shared/ntdef.h:1840`）。
- `REG_SZ = 1`、`REG_DWORD = 4`、`REG_QWORD = 11`（`winnt.h:24998/25002/25010`）。
- NTSTATUS（SDK `10.0.26100.0` `shared/ntstatus.h`）：`0` 成功；`STATUS_INVALID_HANDLE = 0xC0000008`（:2139）；`STATUS_INVALID_PARAMETER = 0xC000000D`（:2184）；`STATUS_BUFFER_TOO_SMALL = 0xC0000023`（:2401）；`STATUS_ACCESS_DENIED = 0xC0000022`（winnt 段）；`STATUS_OBJECT_NAME_INVALID = 0xC0000033`（:2550）；`STATUS_OBJECT_NAME_NOT_FOUND = 0xC0000034`（:2559）；`STATUS_INSUFFICIENT_RESOURCES = 0xC000009A`（:3502）；`STATUS_NOT_SUPPORTED = 0xC00000BB`（模型不支持相对根打开）。

### 2.3 参数、缓冲区、句柄与 IRQL 规则（host 和 fixture 均已测）

- **IRQL**：三者要求 `context->current_irql == 0`（PASSIVE_LEVEL），非 0 返回 `STATUS_INVALID_PARAMETER` 模型拒绝（host 测了 `ZwOpenKey` IRQL 负例）。
- **`ZwOpenKey`**：
  - `KeyHandle` 指针非 0 且 guest 8 字节可写，进入后先写 `0`（失败时 `*KeyHandle == NULL`）。非法指针返回 `STATUS_INVALID_PARAMETER` 而不崩宿主 hostcall。
  - `ObjectAttributes` 48 字节可读、`Length == 0x30`；`Attributes` 仅允许 `0` 或 `OBJ_CASE_INSENSITIVE`；`SecurityDescriptor`/`SecurityQualityOfService` 必须为 `0`（否则 `STATUS_INVALID_PARAMETER`）。
  - `RootDirectory == 0` 为唯一支持的打开方式；非 0 时若句柄不在本沙箱键句柄表返回 `STATUS_INVALID_HANDLE`，若是有效沙箱键句柄返回 `STATUS_NOT_SUPPORTED`（相对打开未建模）。
  - `DesiredAccess` 必须含 `KEY_QUERY_VALUE`（bit 0），否则 `STATUS_ACCESS_DENIED`。
  - 路径 `UNICODE_STRING`：`Length` 非 0 且偶数、`Buffer` 非 0 且 2 字节对齐、范围可读；字符限可打印 ASCII `0x20..0x7E`，长度上限 128 UTF-16 单元（超长/非 ASCII 返回 `STATUS_OBJECT_NAME_INVALID`，奇数长度/空指针/越界返回 `STATUS_INVALID_PARAMETER`）。
  - 路径语法：必须以 `\Registry\`（大小写折叠）开头且至少一个子键分量、不得以 `\` 结尾、不允许连续 `\\`，否则 `STATUS_OBJECT_NAME_INVALID`。未命中沙箱表返回 `STATUS_OBJECT_NAME_NOT_FOUND`。
  - 句柄上限：每 context 固定 8 个活动键句柄（句柄值 `(slot_index + 1) * 4`），满时返回 `STATUS_INSUFFICIENT_RESOURCES` 且 `*KeyHandle = 0`。context 校验强制：非活动槽全零；活动槽 `handle == (index+1)*4`、`key_index` 在表内、`reserved*` 全零。
- **`ZwQueryValueKey`**：
  - 进入先验证 `ResultLength` 可写并写 `0`（非法 `ResultLength` 返回 `STATUS_INVALID_PARAMETER`）；先查句柄（非本沙箱句柄返回 `STATUS_INVALID_HANDLE`），再查 `KeyValueInformationClass`（仅支持 `2`，其它 `STATUS_INVALID_PARAMETER`）。
  - `ValueName` 允许 `Length == 0` 的默认空值名（沙箱键未定义默认值，因此返回 `0xC0000034`），非空长度偶数/对齐/可读规则同键名（≤128 单元、可打印 ASCII）；值不存在返回 `STATUS_OBJECT_NAME_NOT_FOUND`。
  - 所需总字节数 `needed = 12 + DataLength`。**原子小缓冲策略（模型明确规定）**：若 `Length < needed`，写 `*ResultLength = needed`、**不写入 `KeyValueInformation` 的任何字节**、返回 `STATUS_BUFFER_TOO_SMALL`（测试验证小缓冲所有字节保持不变）；若 `Length >= needed`，校验 `info_buf` 非 0、`needed` 字节 guest 可写且与 `result_length_addr` 区间不重叠（重叠返回 `STATUS_INVALID_PARAMETER`），写入 12 字节头 + 值数据，写 `*ResultLength = needed`，返回 `STATUS_SUCCESS`。调用者传超大 `Length` 也只写 `needed` 字节。
- **`ZwClose`**：
  - 仅按值查找本沙箱活动键句柄表，从不把句柄当 guest 指针解引用。命中则清零槽并返回 `STATUS_SUCCESS`；任何其它句柄（含 `0`、伪指针、已关闭句柄、重复关闭）返回 `STATUS_INVALID_HANDLE`。
  - 键句柄为模块 context 沙箱资源，在模块销毁/中止的 `module_clear_driver_context` 中统一清零；`module_destroy` 不以未关键句柄为拒绝门禁（本轮批准范围只有固定键句柄表，未新增加载卸载门禁）。

## 3. 改动与提交结构

分支 `kimi/windows-registry-r4` 包含 3 个独立提交：
1. `076e5d4e`：`Add fail-closed __C_specific_handler import shim`（shims.h/.c + 独立 host 测试与脚本）。
2. 注册表切片提交：`shims.h`（ABI 28、`registry_key_handles` 尾部数组、shim ID `0x57494E66`..`0x57494E68`）、`shims.c`（3 个 shim、`registry_key_handles_valid` 接入 `windows_driver_context_valid`、导出表 84→87 项）、`module.c`（`module_clear_driver_context` 清零句柄表）、`tests/windows_wdm_namespace_host_test.c`（`dctx.abi_version == 28U`）、`tests/windows_registry_host_test.c` + `scripts/test-windows-registry-host.ps1`、`tests/fixtures/windows_wdm_registry_driver.c` + `scripts/build-windows-wdm-registry-fixture.ps1` + `scripts/test-windows-registry-qemu.ps1`，以及对应证据目录。
3. StorAHCI 脚本 PS 5.1 修复与 R4 报告提交：`scripts/test-windows-storahci-isolated-qemu.ps1`（PS 5.1 整数写法 + `-Allow10248LayeredTest`）、`ps51-storahci-verification.log`、`stor-10248-static-audit.txt`、本报告。

## 4. 测试命令与证据

### 4.1 Host 模型证据（非 OS 运行证据）

在 worktree 根目录执行：
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-c-specific-handler-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-registry-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-wdm-namespace-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-driver-compat-host.ps1
```
全部 PASS（`exit=0`），日志在 `docs/evidence/windows-registry-r4/`：
- `c-specific-handler-host.log`：独立 host 断言通过，且 `smclib.sys` 审计显示 `18 imports; 14 registered; 4 unsupported`（`__C_specific_handler` 为 `OK`）。
- `registry-host-model.log`：6 组 `PASS HOST ...`（context ABI 28 与句柄表不变量、3 种类型值正读、Open 路径/长度/属性/RootDirectory/访问位/IRQL 负例、QueryValue 句柄/class/值/小缓冲不写入/重叠/奇长度负例、Close 外部句柄/双重关闭与 8 句柄上限/槽位复用、模块销毁清理句柄表）。
- `namespace-host-abi28.log`：既有命名空间 host 模型在 ABI 28 下 PASS（含 ABI 27 拒绝断言）。
- `full-windows-host-suite.log`：全量 `test-windows-driver-compat-host.ps1` PASS（`exit=0`）。
- `driver-import-scan-after-r4.json`：485 驱动扫描更新结果。

### 4.2 OS QEMU 证据

统一使用稳定预编译 `-KernelImage`：
`C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf`
（SHA-256 `ec639a29be0a431e7f5d828c3740d8202aa90eff1670789cc6075f1c278b1688`），`-BaseEsp` 为 `C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null`，`-Firmware` 为 `C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd`。各测试脚本对 `esp` 私有副本替换 `kernel.elf` 并重算全部 Limine 文件哈希。

1. **注册表 fixture OS QEMU（自研 fixture，非第三方微软驱动）**
   - 复现命令（脚本内含默认 host 预检）：
     ```powershell
     powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-registry-qemu.ps1 `
       -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
       -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
       -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' `
       -WaitSeconds 150
     ```
   - 运行目录：`build/windows-registry-qemu/20261225-071529-130`；脚本输出 `Windows read-only registry fixture QEMU PASS (guest self-checks + unload + restart)`，`exit=0`。
   - 关键指标与串口事实：
     - fixture 构建：`Built wdm_reg: SHA-256 87cff956e4394afb3f3911b6c5bee3e1f732287badc20990ad14242d047bb41e (3 imports; 3 registered; 0 unsupported)`。
     - `bad=False missing=0 orderErr= entryCount=2`：`[user:KimiWdmReg]` 的 `windows-driver-compat: DriverEntry completed; guest isolated` 出现 **2 次**（每次进入 guest 都把全部约 20 项 `ZwOpenKey`/`ZwQueryValueKey`/`ZwClose` 正负自检跑通并返回 `STATUS_SUCCESS`）。
     - 顺序命中：`DriverUnload starting` → `DriverUnload completed` → `orderly stop completed` → `windows driver runner exit status = 0` → `driver-manager: started manifest 65090 (KimiWdmReg)` → 第二次 `DriverEntry completed`/`endpoint request service active` → 控制客户端 `windows real driver control test: PASS`。
     - 归档 `docs/evidence/windows-registry-r4/registry-qemu/serial.log` SHA-256：**`0abbf8de6e8d47a4d1e69561595e9dfb95c9dcf2883e45a1e45adc7cf464b5a2`**。
2. **真实 Microsoft `Null.sys` / `volume.sys` 在 context ABI 28 下的 OS 回归**
   - 运行命令：`scripts/test-windows-real-drivers-qemu.ps1 -Mode All`（参数同上，`-SkipHostPreflight`），退出码 `0`，Null 与 volume 均 PASS。
   - 归档 `real-null-abi28/serial.log` SHA-256：`371c469196b3949534ba5f292637c6b7174cba84ece420f6ab5b7d7cab37ebdd`。
   - 归档 `real-volume-abi28/serial.log` SHA-256：`d3014afb09bcba1460fedde60e441349ca432d3b838d402cc38fb31a8515ee88`。

### 4.3 StorAHCI 脚本 PS 5.1 验证证据（宿主机脚本门禁验证，非驱动 OS 运行）

归档 `ps51-storahci-verification.log`：
- `powershell.exe`（Windows PowerShell 5.1）调用 `System.Management.Automation.Language.Parser::ParseFile`：`parse_error_count=0`。
- 位图计算在 PS 5.1 执行结果：`bitmapOffset=3327 mask=64`，`math_ok=True`。
- PS 5.1 运行默认严格脚本（`.10248` `storahci.sys`）输出：`StorAHCI requires the 10.0.26100.9974 profile, got 10.0.26100.10248 (WinBuild.160101.0800)`，进程退出码 `1`，`new_run_dirs_created=0`。

## 5. 明确未验证 / 不能声称的范围

- **沙箱注册表模型不是 Windows CM**：只含第 2.1 节 2 个固定只读键，不含真实系统 hive、`RegistryPath` 服务键自动合成、相对 `RootDirectory` 子路径打开（返回 `STATUS_NOT_SUPPORTED`）、`RegNotify`、安全描述符 ACL 检查、写入/删除/枚举（`ZwSetValueKey`/`ZwCreateKey`/`ZwEnumerateValueKey`/`ZwQueryKey` 等未注册）。句柄生命周期只在本沙箱 context 内跟踪，不是 NT 句柄表（其它类型句柄传给 `ZwClose` 返回 `STATUS_INVALID_HANDLE`）。
- 注册表 OS QEMU 证据来自自研 3 导入 fixture，**没有声称未修改的真实微软/第三方驱动已通过注册表读取完成 DriverEntry**（本轮加入注册表后也没有真实驱动因此新变成 OS 可运行；`smclib.sys` 仍缺 4 个符号且其符号链接路径不在 DriverEntry 内）。
- `__C_specific_handler` 仅验证“导入解析 + fail-closed hostcall 拒绝”，沙箱没有 SEH 展开/异常分发引擎；触发真实异常仍不支持（`.pdata` 代码区间裁剪同样未做，留给与 DBT owner 协调的独立切片）。
- `10.0.26100.9974` PDB/RSDS 仍无来源，继续 `UNVERIFIED`。
- `.10248` `storahci.sys` 虽静态 `FeatureSupport=0x112FE` 在公开掩码内且导入 24/24 注册，但**未在 OS 内运行**：需等本地提供不链接 W3 WIP `lwext4.a` 的 `-StorAhciQemuTest` 稳定预编译内核后再跑；届时可用 `-Allow10248LayeredTest` 并严格标注 `10.0.26100.10248`。`.10248` `stornvme.sys` 继续 fail-closed 于 `FeatureSupport=0xC003B1B8`。
- W3/Wine console 与 32 位 WoW64/SteamSetup OS 基线仍未就绪；`.exe` 路线保持 Wine + WoW64 不变。
