# `RtlInitAnsiString` guest 有界初始化切片报告

> 日期：2026-12-25
> 基线：`windows-integration-r2` @ `86522c2a76ea26104235c1bb79d06b9d1c107c0f`（deepseek `012` 指定基线）
> 分支：`kimi/windows-string-r9`（worktree `C:\Users\scree\Desktop\os-kimi-win-r9`，未 push 远端）
> 边界：OS 证据均来自自研 OS 在 x86-64 QEMU 内的 Ring 3 DBT runner 沙箱执行自研 `.sys`；未在 Windows 宿主内核或 Windows VM 运行任何 `.sys`。Host 模型测试与 OS 运行证据分开标注；静态导入扫描单独标注，不冒充运行证据。

## 1. 公开语义核对结论（三方交叉一致）

- WDK `10.0.26100.6584` `km/wdm.h:13815-13826`：
  `_IRQL_requires_max_(DISPATCH_LEVEL)`、`NTSYSAPI VOID NTAPI RtlInitAnsiString(_Out_ PANSI_STRING DestinationString, _In_opt_z_ __drv_aliasesMem PCSZ SourceString)`。注意 IRQL 上限是 **DISPATCH_LEVEL（2）**，不是 PASSIVE_LEVEL（0）。
- `ANSI_STRING` 16 字节布局（与 `UNICODE_STRING` 同形但 `Buffer` 是窄字节指针、长度单位是字节）：`Length`（`USHORT` @0）、`MaximumLength`（`USHORT` @2）、字节 4–7 对齐填充、`Buffer`（指针 @8）。fixture 用 `_Static_assert(sizeof == 16, offsetof(Buffer) == 8)` 钉死。
- 微软官方 Learn `RtlInitAnsiString function (wdm.h)`（`https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-rtlinitansistring`）、ReactOS `sdk/lib/rtl/unicode.c:534-555`、Wine `dlls/ntdll/rtlstr.c:56-66` 一致确认：
  - 把 `SourceString` 指针值原样复制到 `DestinationString->Buffer`；
  - `Length` = 源串字节长度（**不含**终止 NUL）；`MaximumLength` = 长度**含**终止 NUL（即 `Length + 1`）；
  - `SourceString == NULL` 时 `Length = 0`、`MaximumLength = 0`（且 `Buffer = NULL`）；
  - 不分配、不释放内存，源缓冲区之后若被修改 `ANSI_STRING` 内容也随之变化（浅包装指针）。
  - 参考快照哈希：ReactOS `sdk/lib/rtl/unicode.c` SHA-256 `5401956c7ebe23dd378733b15d094e62910e0414eb4703b3cad0d8fda741a040`；Wine `dlls/ntdll/rtlstr.c` SHA-256 `e1769830ebbe03ad8fc0c78caa2af9b16da1afef5577af82584650327d3ddbb7`。

## 2. Shim 实现语义与有界模型边界

- 新 shim ID `DRIVER_COMPAT_WINDOWS_SHIM_RTL_INIT_ANSI_STRING = 0x57494E72U`；`nt_io_device_exports` 表项 **96 → 97**（追加在表尾，不打乱既有表项索引）。**context ABI 保持 `31U` 不变**，Wire RPC 未改，`MmGetSystemRoutineAddress` 白名单未扩（Host 测试显式断言 `MmGetSystemRoutineAddress` 对 `RtlInitAnsiString` 仍返回 `NULL`）。
- 执行顺序（**所有读取与校验完成后一次性写 16 字节目标描述符**）：
  1. `context` 有效且 `context->current_irql <= 2`（符合 WDK `DISPATCH_LEVEL` 上限；`context->current_irql` 合法性由既有 `windows_driver_context_valid` 保证）。超 IRQL 返回 `-1` hostcall 拒绝。
  2. `DestinationString != 0`、地址回绕预检通过、16 字节区间在 guest **可写**（`MEMORY_WRITE`；写全 16 字节故不要求目标原内容可读）。不可写（含指向只读 PE 头区间）返回 `-1`。
  3. `SourceString == NULL`：局部 16 字节缓冲全 0 → `{Length=0, MaximumLength=0, Buffer=NULL}`。
  4. `SourceString != NULL`：先做 `source <= UINT64_MAX - 65535` 防回绕检查；有界扫描最多 **65535 字节**（字节索引 `0..65534`）。分块最多 128 字节读取，若整批 `copy_from` 失败（例如跨到洞页/只读或不可读边界）则块长减半直至 `1` 字节——因此**终止 NUL 恰好位于可读区最后一字节（紧邻不可读空洞之前）时也能成功找到，不会多读越界字节**。找到首个 `0` 于索引 `i` 时，`Length = i`（`<= 0xFFFE`），`MaximumLength = i + 1`（`<= 0xFFFF`），`Buffer = SourceString`。
  5. 一次 `driver_compat_x64_guest_copy_to` 把局部描述符写入目标 16 字节（字节 4–7 填充写 `0`，与仓库现有 `shim_rtl_init_unicode_string` 一致）。`SourceString` 字节从不被写入，也从不分配/释放池内存；源与目标区间重叠也能正确计算（先读完长度到局部变量再写描述符）。

### 与真实 NT `strlen` / ReactOS 钳制行为的显式差异（不隐瞒）

- 真实 Windows `RtlInitAnsiString` 内部调用无界 `strlen` 并把结果强转 `USHORT`；ReactOS 在无 NUL 时对超长串把 `Size` 钳到 `MAXUSHORT - 1`（`0xFFFE`）。
- 本模型**不静默截断也不让长度溢出 `USHORT`**：若在 `0..65534` 这 65535 字节窗口内找不到 NUL（包括 `Length` 本来会是 `65535` 导致 `MaximumLength = 65536` 溢出、或根本未终止），一律返回 `-1` fail-closed，经 hostcall 拒绝使故障驱动进入 `guest fault = 7`（`HOSTCALL_REJECTED`），且 **`DestinationString` 原 16 字节保持不变**。这是显式声明的模型安全上限。

## 3. 改动文件清单

- `kernel/user/driver_compat_windows_shims.h`：新增 shim ID `0x57494E72U`。
- `kernel/user/driver_compat_windows_shims.c`：新增 `WINDOWS_SHIM_MAX_ANSI_SOURCE_BYTES`（`65535`）、`shim_rtl_init_ansi_string` 与 `nt_io_device_exports` 导出项 `RtlInitAnsiString`。
- 新增测试与脚本（未修改任何共享测试脚本、DBT、Wire RPC 或 W3 文件）：
  - `tests/windows_rtl_init_ansi_host_test.c` + `scripts/test-windows-rtl-init-ansi-host.ps1`
  - `tests/fixtures/windows_wdm_ansi_string_driver.c` + `scripts/build-windows-wdm-ansi-string-fixture.ps1`
  - `kernel/user/windows_rtl_init_ansi_client.c` + `config/driver-windows-rtl-init-ansi-client.json` + `scripts/test-windows-rtl-init-ansi-qemu.ps1`

## 4. 构建与测试命令（可复现）

Host 模型测试：
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-rtl-init-ansi-host.ps1
```

OS QEMU 正/负门禁（稳定预编译内核）：
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-rtl-init-ansi-qemu.ps1 -Mode All `
  -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
  -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
  -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' -WaitSeconds 120
```

交叉回归：
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-driver-compat-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-real-drivers-qemu.ps1 -Mode All `
  -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
  -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
  -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' `
  -OutputDirectory build/windows-real-drivers-qemu-r9
python scripts/audit-windows-real-driver-gaps.py --output docs/evidence/windows-rtl-init-ansi-slice/driver-import-scan-after-ansi.json
```

稳定 `kernel.elf` SHA-256：`ec639a29be0a431e7f5d828c3740d8202aa90eff1670789cc6075f1c278b1688`（各次运行 `build-evidence.txt` 一致，正路径 runner SHA-256 `1d8a805625f0858510d71a6887fde2dc7b9ab38b8a21bd9e2c80f0fb0ee2880c`）。

## 5. Host 模型证据（非 OS 运行证据）

归档 `host-model.log`（`host_exit=0`），输出全部 PASS：
- 正路径：含 `0x80`/`0xFF` 高位字节的原始字节长度计数（不做代码页转换）且源字节不变；空串（`""`）为 `{0, 1, Buffer=src}`（与 NULL 源区分）；NULL 源把脏目标写成 `{0,0,0}`；目标描述符与源尾部重叠仍得到正确 `{10, 11, src}`；IRQL=1（APC）与 IRQL=2（DISPATCH）下均成功。
- 负路径（均触发 `HOSTCALL_REJECTED`，且目标 16 字节前后 `memcmp` 不变）：
  1. `DestinationString` 指向只读 PE 头页（非 NULL 地址 `8`）；2. `DestinationString = NULL`；3. 不可写/未映射高地址目标；4. 未映射不可读 `SourceString`（`0x100000000`）；5. 接近 `UINT64_MAX` 地址回绕源。
  6. `Length` 会是 `65535`（NUL 在第 65535 索引处、`MaximumLength` 会溢出为 65536）；7. 部分可读前缀无 NUL 后紧接不可读洞页；8. IRQL=3（超 DISPATCH_LEVEL）拒绝，恢复 IRQL=0 后正常调用成功（证明无状态污染）。
- 边界正路径：NUL 恰在索引 `65534`（窗口最后一字节）→ `Length=0xFFFE`、`MaximumLength=0xFFFF` 成功；`"Z\0"` 位于可读区最后 2 字节紧邻不可读洞页 → `{1, 2, src}` 成功（验证分块减半回退读取有效）。
- `MmGetSystemRoutineAddress(L"RtlInitAnsiString")` 返回 `NULL`（白名单未变）。

## 6. OS QEMU 证据（自研 fixture，真实 OS 内执行）

### 6.1 正路径（自研 fixture `wdm_ansi.sys`）

- Fixture SHA-256：`d8034133246bef600f6a0e4e7222740e5bff49d0c1413e70fd561c50b0bdb661`（导入审计 `0 unsupported`，`OK ntoskrnl.exe!RtlInitAnsiString:`，5 个导入全部注册）。
- guest `DriverEntry` 自检 4 类初始化（含 `.rdata` 常量源、高位字节串、空串、NULL 源）通过并返回 `0`；`DriverEntry completed`、端点请求服务激活。
- Ring 3 数据客户端经 buffered IOCTL（`0x00224400`）让驱动在 IOCTL 回调内调用 `RtlInitAnsiString`，由客户端独立核对返回的 `Length`、`MaximumLength` 和源字节内容；非法 IOCTL 码返回 `0xC0000010`（3221225488）。随后 STOP → `DriverUnload starting/completed` → `orderly stop completed` → `runner exit status = 0` → `started manifest 65170 (KimiAnsi)` → 重启后 IOCTL 再 PASS → `windows real driver control test: PASS` → `M9-OK`、`M10 driver isolation active`。
- 门禁判定：`bad=False missing=0 orderErr=`，`Windows RtlInitAnsiString positive QEMU PASS`。
- 归档 `positive/serial.log` SHA-256：`d511916ac277d5e5bb612d9c990cf0f477032d03045922918bf411721b1a6287`。

### 6.2 三个独立 OS 负路径（每个只针对一层防护）

三个负例串口均严格有序出现 `DriverEntry execution failed` → `windows driver guest fault = 7`（`HOSTCALL_REJECTED`）→ `entry NTSTATUS = 0`（证明不是驱动主动返回 NTSTATUS 错误码，而是 shim hostcall 拒绝 fault）→ `windows driver runner exit status = 9`；**均无** `DriverEntry completed`、**均无** `orderly stop completed`、无 `KERNEL PANIC`，OS 继续到 `M9-OK`/`M10` 且 `bad=False missing=0 orderErr=`。

| 负路径模式（driver id / 名称） | Fixture SHA-256 | 唯一被测防护层与证明点 | 归档 `serial.log` SHA-256 |
| --- | --- | --- | --- |
| NULL 目标指针（`ANSI_NEG_MODE=1`，id 65172 `KimiAnsiN1`） | `45536da947aa67b0d62634ada3a360038bfafc9ae5b1a1284e9659301029e960` | `DestinationString = NULL` 被非 0/可写检查拒绝（源串本身合法） | `030ba40691c02bac970e6cb92b26d2f53d48d19cf19ba47b7df615247ba93102` |
| 不可读源指针（`ANSI_NEG_MODE=2`，id 65173 `KimiAnsiN2`） | `bdffcdea6680e0b633b8d6d0386f5c39279b1c3c74bb1315c7d1e79bf1e83f53` | `SourceString = 0x100000000`（超出 guest 已映射内存，目标缓冲本身可写合法）——分块减半到 1 字节读取仍失败 → 拒绝 | `0aeaa9a89663fccf83879c4cd1ba19d45967afd06302b62d9e6c5d91e2049fbb` |
| 64KiB 全 `0x41` 无 NUL 源（`ANSI_NEG_MODE=3`，id 65174 `KimiAnsiN3`） | `ec3568b193d33429cfc4ddc88807220d1762323606328f2c0e22ef6019429138` | 真实 `ExAllocatePool2` 池块完全可读、无任何权限/空指针问题，仅因 65535 字节扫描窗口内无终止 NUL（长度上限）被拒绝——证明大小边界 guard 独立生效 | `593363d85705a4514fa4815d1ac254bdd08f78ee0b29566c4acee6373e0e66f4` |

归档 `qemu-all-gates.log` 结尾 `exit=0`。

## 7. 交叉回归与静态导入缺口变化（分开标注）

### OS 运行交叉回归与 Host 全量回归
- Host 全量 `scripts/test-windows-driver-compat-host.ps1`：`exit=0`（归档 `cross-regression.log`）。
- 真实 Microsoft 驱动 `scripts/test-windows-real-drivers-qemu.ps1 -Mode All`：`real_qemu_exit=0`（归档 `real-drivers-qemu-all.log`）：
  - `Null.sys`：`Windows real Null.sys lifecycle+namespace+IOCTL QEMU PASS`（`bad=False missing=0 orderErr=`），归档串口 SHA-256 `ca5ccb310dcf9a59e00514849e162d87b73791ffca1d5b4a582ed04f98c56ab0`。
  - `volume.sys`：`Windows real volume.sys lifecycle QEMU PASS`（`bad=False missing=0 orderErr=`），归档串口 SHA-256 `b39271022e673026adcc892f5f8036ac4b76d4e4b51f157f99801d6788090727`。
  - `WdBoot.sys` 边界门禁：`Windows WdBoot.sys PE fail-closed boundary QEMU PASS (DriverEntry NOT executed)`——**明确说明 WdBoot 只是 PE fail-closed 边界断言，DriverEntry 未执行**，不计入可运行驱动。

### 静态导入缺口变化（仅静态导入表覆盖，非运行证据）
485 个 AMD64 Native `.sys` 扫描（`driver-import-scan-after-ansi.json`）：
- `RtlInitAnsiString` 原缺失 **109** 个驱动，现在缺失榜已无此项（`nt_io_device_exports` 97 项覆盖）。对照改动前扫描（`git show HEAD:kernel/user/driver_compat_windows_shims.c` 作为 `--shim-source`）确认 `109` 这一基数。
- 新 Top 缺失 `ntoskrnl.exe` 符号：`IoWMIRegistrationControl`(**250**)、`ObReferenceObjectByHandle`(**190**)、`MmMapLockedPagesSpecifyCache`(**183**)、`_vsnwprintf`(**172**，本轮仅交设计)、`IoAllocateWorkItem`(**164**)、`IoFreeWorkItem`(**162**)、`IoFreeMdl`(**152**)、`IoAllocateMdl`(**148**)、`ObfReferenceObject`(**143**) 等。
- `ntoskrnl_only_zero_missing_drivers` 静态名单未变（`WdBoot.sys`、`hwpolicy.sys`、`null.sys`、`volume.sys`）；**OS 内实际跑通生命周期/I/O 的真实微软驱动仍只有 `Null.sys` 和 `volume.sys`**，本切片未让任何新真实第三方/微软驱动达到 OS 可运行。

## 8. 未验证项与边界

- 未实现 `RtlInitAnsiStringEx`（返回 `NTSTATUS` 的 `Ex` 变体不在本切片范围）。
- 超长（`Length >= 65535`）或未在 65535 字节内 NUL 终止的源串在真实 Windows 上会靠无界 `strlen` 继续读或截断 `USHORT`，本模型显式 fail-closed；依赖超长源串精确长度回绕语义的代码不兼容（已在第 2 节声明）。
- 字节 4–7 对齐填充写 `0`（与现有 `RtlInitUnicodeString` shim 一致；真实 NT 内联实现不一定写填充字节，但消费者不应依赖未初始化填充值）。
- 不支持代码页转换：`Length` 按原始字节计数（符合 `ANSI_STRING` 字节计数定义）。本函数只做描述符包装，不做 ANSI↔Unicode 转换。
- `10.0.26100.9974` 目标 PDB 维持 `UNVERIFIED`（`10.0.26100.10248` PDB 的 42/42 既有核验结果不冒充 `.9974`）。StorAHCI/StorNVMe 运行验证继续等不含 WIP `lwext4.a` 的稳定 `-StorAhciQemuTest` 内核；W3/WoW64 console 未 PASS，W4/S2/W5/W6 未执行；SteamSetup 未验收。
- `_vsnwprintf` 仅交付设计文档（`docs/targets/windows-vsnwprintf-design.md`），**未实现、未运行测试**；其中多个跨来源分歧点（`Count==0`、负 `size_t` 位模式巨值、`NULL` 缓冲计长、失败时是否保留已写前缀、NULL 字符串参数 `(null)` vs `-1`、最小格式集是否含 `%p`/`%S`）已列成明确审批表待 deepseek 拍板后再单独提交生产实现。
