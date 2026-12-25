# Windows 兼容 Round 2 Prep 报告（布局核验、符号链接设计、`.exe` 语料 + CTL_CODE 重要勘误）

> 分支：`kimi/windows-compat-r2-prep`（基线 `627bdd76`），worktree `C:\Users\scree\Desktop\os-kimi-win-r2`。
> 本分支**只新增文件**，不修改任何已有文件，与分支 `kimi/windows-ioctl-access-regression`（提交 `6a079f3fa2a7821c8dabfaa3bc1b05f5b3b3c4f5`）的文件集完全不重叠，两个分支可一起合并进 `windows-integration-r1` 而不产生冲突。
> Round 1 分支 `kimi/windows-compat-r1` 的 `e13bc3c2` 保持原样未动（已用 `git rev-parse` 核实）。

## 0. 重要勘误：Round 1 报告中关于 CTL_CODE 掩码的结论是错的（Runtime 已在另一分支修正并实测）

**必须明确更正的两处错误（出现在 `e13bc3c2` 的 Round 1 报告和 `runner.c` 里）**：

- Round 1 报告声称“`CTL_CODE` 的传输方式在 bits 14..15、访问位在 bits 0..1，基线 `0x03` 掩码有缺陷”。**这是错误的**。
- Round 1 在 `driver_compat_windows_runner.c` 中把 `(control_code & 3U)` 改成 `(control_code & (3U << 14U))` 也是错的（同样改错了别人的 `shims.c` 宏方向）。

**微软官方头文件铁证**（三处官方来源原文一致）：
- `Windows Kits\10\Include\10.0.26100.0\um\winioctl.h:269-271`
- `Windows Kits\10\Include\10.0.26100.0\shared\devioctl.h:133-135`
- 官方 WDK `km\wdm.h:7190-7192`（NuGet `Microsoft.Windows.WDK.x64` `10.0.26100.6584`）

```c
#define CTL_CODE(DeviceType, Function, Method, Access) (
    ((DeviceType) << 16) | ((Access) << 14) | ((Function) << 2) | (Method)
)
```
- `METHOD_BUFFERED=0`、`METHOD_IN_DIRECT=1`、`METHOD_OUT_DIRECT=2`、`METHOD_NEITHER=3` 位于 **bits 0..1** → Method 掩码 **`0x03`**。
- `FILE_ANY_ACCESS=0`、`FILE_READ_ACCESS=1`、`FILE_WRITE_ACCESS=2` 位于 **bits 14..15** → Access 掩码 `0xC000`。

因此基线原来的 `0x03U` / `(control_code & 3U)` 本来就是对的。`58c76e5d` 集成提交合入的两处 `0xC000` 掩码反而造成真实行为错误：把 `FILE_READ_ACCESS` buffered IOCTL 拒掉，并把 `Access=0` 的非 `METHOD_BUFFERED` IOCTL 当作 buffered 放进 guest dispatch。

**处理与实测闭环（在分支 `kimi/windows-ioctl-access-regression`，提交 `6a079f3f`）**：
- 先在不改 `58c76e5d` 掩码的状态下跑了新测试：host 模型失败于 `method=0, access=1` 被拒；OS QEMU 里驱动正常 `DriverEntry` 后，合法 `FILE_READ_ACCESS` 访问位 IOCTL（`0x226C04`）被 runner 以 `0xC000000D`（`3221225485`）拒掉、客户端 `FAIL`（`stage = 10`）。
- 随后在同一分支将 `shims.c` 宏恢复 `0x03U`、`runner.c` 恢复 `(control_code & 0x03U)` 并加上正确注释：
  - Host 4×4 Method/Access 矩阵 + 计数测试通过；
  - OS QEMU IOCTL 访问位回归全绿（3 个非零访问位 buffered IOCTL 到达 guest 并返回精确 XOR 结果；访问位非零未知 buffered 码进入 guest 返回 `0xC0000010`（`3221225488`）；6 个非 `METHOD_BUFFERED` 码（覆盖 `Access=0` 与 `Access=3`）被拒为 `0xC000000D`（`3221225485`）且 guest 计数保持 `4` 不变证明未进 guest 回调）；
  - Round 1 WDM 生命周期 QEMU 在同一分支重跑 **PASS**；仓库既有 `scripts/test-windows-driver-compat-host.ps1` 全部 host 测试（含 Null.sys、volume.sys）**PASS**。
- 完整日志与哈希见提交 `6a079f3f` 下的 `docs/evidence/windows-ioctl-access-regression/`。本报告按约定不改写已归档的 `e13bc3c2`，在此公开勘误。

## 1. 第 1 项交付：内核结构布局核验方法、脚本、实测数据与版本策略

### 交付文件

- `scripts/verify-windows-kernel-layout.py`：离线核验器（纯 Python 标准库 + clang COFF 数值探针 + `llvm-pdbutil`），带离线正负向自测。
- `scripts/test-windows-kernel-layout.ps1`：一键封装，在 gitignored 的 `build/` 缓存准备官方 WDK NuGet 头和按 PE RSDS 匹配的 PDB（下载开关可控），只向证据目录导出 JSON/Markdown 文本，**绝不提交 PDB 或二进制**。
- `docs/targets/windows-kernel-abi-profile-policy.md`：完整方法论、防错规则、MinGW 头差异分析和 fail-closed profile 策略。
- 证据目录：`docs/evidence/windows-kernel-layout-round2/`（`layout-verification.json`、`layout-verification-summary.md`、`provenance.json`、`run.log`、`negative-build-gate.log`）。

### 实测结果（明确区分证据等级）

1. **LAYER A 官方微软 WDK 头文件层**：使用 NuGet 官方 `Microsoft.Windows.WDK.x64` `10.0.26100.6584`（包 SHA-256 `c393d03dfb640b5c92f546b32f6770ef68cd3aaf691956e7d66d8e2c28a1b55e`）中的 `km` 头 + 本机基础 Windows SDK `10.0.26100.0` 的 `shared/um` 增量头，clang MSVC x64 target 编译数值探针：
   - **与 shim / `pe.c` 的 43 项映射全部一致，0 不匹配**（`IO_STACK_LOCATION` `0x48`、`Parameters.DeviceIoControl` 四个字段绝对偏移 `0x8/0x10/0x18/0x20`、`IRP` `0xD0` 及 `CurrentStackLocation` `0xB8`/`IoStatus` `0x30`/`SystemBuffer` `0x18`/`RequestorMode` `0x40`、`DRIVER_OBJECT` `0x150` 及 `pe.c` 全部 13 个 `DRIVER_OBJECT` 偏移枚举、`DEVICE_OBJECT` `0x150` 及字段、`FILE_OBJECT` `0xD8`、`KEVENT` `0x18`、`KMUTEX` `0x38`）。
2. **LAYER B 真实微软 PDB 层**：从微软公共符号服务器（经允许）下载本机 PE RSDS 对应的 `ntkrnlmp.pdb`（SHA-256 `10fe83ec60e09094096ed1ee77fb851bb3dad0850d4da6144579fdef04039466`）：
   - 绑定 PE `C:\Windows\System32\ntoskrnl.exe`（**FileVersion `10.0.26100.10248`**，不是 `9974`），RSDS GUID `21A72870-B43D-E2BD-731D-CBDAA3A5643F` 与 PDB GUID 严格匹配；`Is stripped: true`、PDB 内部 Age `6` > RSDS Age `1`（公共符号 stripping 机制，脚本按规则放行并记录说明）。
   - PDB 真实 UDT 字段布局与 shim 常量 **42/42 一致、0 不匹配**；`KMUTEX` 完整类型未出现在该内核 PDB 的 TPI 流中（已由头层验证 `0x38`），PDB 综合状态如实标为 `PDB_LAYOUT_PARTIAL_VERIFIED`。
   - **`10.0.26100.9974` PDB 状态：`UNVERIFIED_NO_TARGET_RSDS_SUPPLIED`**。本机宿主内核是 `.10248`，团队也确认暂无 `.9974` 的 RSDS/PDB。负向测试指定 `-RequireBuild 10.0.26100.9974` 验 `.10248` 内核时脚本按预期失败（exit 3，`PDB_LAYOUT_FAIL`）。拿到 `.9974` 的 `ntkrnlmp.pdb`（或对应 RSDS GUID+Age）后一条命令即可完成核验。
3. **方法论关键规则**（详见策略文档）：
   - PE 的 debug directory 数据位置必须按 RVA 转文件偏移或 `PointerToRawData` 读取（离线合成 PE 自测覆盖了这一点）；
   - 微软 stripped 公共 PDB 内部 Age 会高于 RSDS Age，但 GUID 严格相等、下载 URL key 用 PE RSDS Age（URL key 一致性也会校验）；
   - PDB 中结构体成员 `Type` 可能指向前向声明 type index（如 `_IO_STATUS_BLOCK`），脚本自动解析到同名完整定义；同一结构体多份完整定义只要存在共享字段偏移不同或 `sizeof` 不同就判 `AMBIGUOUS_PDB_LAYOUT` fail-closed，条件编译子集字段单独披露（真实 `.10248` PDB 的 `_IRP` 就有这样的两份定义，共有字段偏移全同）。

### MinGW DDK 头与微软 WDK 头的真实差异（已查明根因，支持矩阵需注明）

脚本比对官方微软 WDK 头与 MinGW 头发现仅 3 个键不同：
- `DEVICE_OBJECT.alignof`：微软 `0x10` vs MinGW `0x8`；
- `DEVICE_OBJECT.sizeof`：微软 `0x150`（336）vs MinGW `0x148`（328）；
- `IRP.alignof`：微软 `0x10` vs MinGW `0x8`（两者 `sizeof(IRP)` 都为 `0xD0`）。

原因：微软 `km/wdm.h:31922` 和 `:32272` 的 `_DEVICE_OBJECT`、`_IRP` 都带 `DECLSPEC_ALIGN(MEMORY_ALLOCATION_ALIGNMENT)`（x64 = 16 字节对齐），MinGW `wdm.h` 漏了这个对齐宏。两者**所有字段偏移完全相同**（包括 `Queue`@`0x50`、`DeviceQueue`@`0xA0`、`Dpc`@`0xC8` 等尾部成员），只是结构体尾部对齐舍入和对齐值不同。
影响：shim 使用微软 `0x150`/`0xD0` 和字段偏移是对的，**不要改成 `0x148`**；用 MinGW 头编译的驱动按字段名访问成员没问题，但**不要把 `IRP` 或 `DEVICE_OBJECT` 按值内嵌在自定义结构体里再紧跟其他字段，或对 `DEVICE_OBJECT*` 做数组步长运算**，否则 MinGW 的对齐/尺寸假设会与 NT 不一致。硬门禁因此只对微软官方参考判 FAIL，MinGW 差异作为独立字段 `toolchain_header_divergences` 报告。

## 2. 第 2 项交付：受限命名空间与符号链接切片设计（代码待集成确认后实现）

- 文档：`docs/targets/windows-wdm-namespace-symlink-design.md`（已按交接“先给最小共享接口方案和影响面”要求编写，未在 prep 分支改共享代码）。
- 选定范围：受限 `IoCreateSymbolicLink` / `IoDeleteSymbolicLink` + runner 沙箱作用域命名空间（每 runner 私有名称表，上限 16 条，ASCII 名称不敏感折叠，限制 `\DosDevices\` 前缀；链接只能指向本驱动 `DeviceObject` 链上的命名设备）。
- 公开契约与精确 NTSTATUS 常量（已用 `ntstatus.h` 核对）：冲突 `0xC0000035`、未找到 `0xC0000034`、名字无效 `0xC0000033`、参数无效 `0xC000000D`、资源不足 `0xC000009A`、`PASSIVE_LEVEL`（IRQL==0）校验。
- 最小共享接口方案（待确认后实施）：
  - `driver_compat_windows_driver_context_t` 增加固定尺寸的设备名表/链接表并**递增 context `abi_version`**；`module_destroy` 拒绝销毁仍有活动链接的模块（`links` 残留拒绝逻辑与 host/runner 共用）；
  - 在 `shims.h`/`shims.c` 增 2 个 shim 导出（`nt_io_device` 表 80→82，全部唯一注册名 98→100）和内部按名解析函数；
  - 在 `kernel/include/abi/windows_driver_io.h` 尾部追加新 RPC 枚举 `OS_WINDOWS_DRIVER_IO_OPEN_NAMED = 8`（UTF-16 名字经 MemoryObject 传递，现有 1..7 操作码数值完全不变）；runner 主循环加一个分支解析名字后复用现有 OPEN 逻辑（可透传构造好的内部 `open_request` 给现有 `runner_handle_open`，几乎零改动复用全部会话语义）。
  - **不需要改内核 `main.c`、`syscall.c`、`manager.c`**。
- 文档内含完整 host 模型 10 项测试计划、QEMU 正路径标记与因果链、**guest 内自断言**（DriverEntry 里自测冲突码和不存在链接返回码，不符直接让 DriverEntry 失败）和**故意漏删链接的负向 QEMU 测试**（预期 `module_destroy` 拒绝并触发非零 runner 退出），以及证据归档清单。
- 明确范围限制：这是沙箱内受限名称表，不是完整 NT Ob 全局命名空间、无跨会话 `\??\`/`\GLOBAL??`、无链接链/符号链接指向符号链接、无 ACL、不是 Win32 `CreateFileW`；下一步实现时支持矩阵会逐条写明。

## 3. 第 3 项交付：`.exe` 测试语料与行为规格（19 个 PE，两遍确定性静态验证通过，未在 OS 运行）

- 规格单一数据源：`tests/win32_compat_corpus/spec.json`。
- 行为与运行规格文档：`docs/targets/windows-exe-corpus-spec.md`（含全部 19 个二进制的精确期望 `SUITE PASS` 行与 SHA-256 对照表、`-HoldWindow` QMP 截图判据、安装器参数诊断标记、Linux 前置错误与 Win32 行为失败的四分法归因规则）。
- 源码：`tests/win32_compat_corpus/` 下 8 个测试套件（控制台/文件/编码/虚拟内存、同步/事件/线程/TLS 隔离、注册表与 `KEY_WOW64_32KEY`、COM `CLSID_ShellLink` 激活与 `OleInitialize`、Shell 路径与 `SHGetFileInfoW`/`ShellExecuteW` 负路径、GUI 资源对话框 `DialogBoxParamW`+自定义窗口消息队列、安装器原语（INI/CopyFile/MoveFileEx/属性/INI 默认/`GetDiskFreeSpaceW`）、SCM 只读负向测试（无副作用，不创建不启动真实服务））。
- 交叉编译：i386 PE32 与 x64 PE32+，无 CRT（自带 `corpus_entry` 入口和极小 `memcpy`/`memmove`/`memset`）；i386 通过自动从 `.o` 未定义符号提取 `@N` 生成 `.def` + GNU `dlltool -f "--32" -k` 保证 PE `.idata` 字符串是干净的导出函数名；使用纯 Python 解析 `.idata` 原始字节确认所有导入名无 `@N` 后缀。
- 产物规模：**19 个 PE**（8 套件 × 32/64 位共 16 个 + `win32_console_file_fixed32.exe`（`ImageBase=0x400000`、`RELOCS_STRIPPED` 置位、重定位目录 0/0、`DYNAMIC_BASE` 关，模拟 SteamSetup 固定基址属性）+ 2 个纯 GUI 子系统对话框/窗口变体）。
- 静态验证：19/19 全部 `STATIC_PASS`，DLL 集合与必需符号和 `spec.json` 完全一致，**两遍独立编译 SHA-256 100% 一致**（全部 `-timestamp:0`）；每个测试源码都有严格断言项。静态证据见 `docs/evidence/windows-exe-corpus-round2/`。
- **宿主机未运行任何一个测试 EXE**（避免把宿主运行混作证据）；**OS 内运行状态：未运行**，等 W3/WoW64 基线（当前 W3 console 未 PASS、卡在 symlink/dosdevices VFS）就绪后由本地团队或我们协助挂载进 OS 的 Wine 环境验收。

## 4. 复现命令汇总

在对应 worktree 根目录执行：

```powershell
# 第 1 项：官方 WDK 头 + 真实 PDB 布局核验（PDB/WDK 包缓存于 gitignored build/，证据输出纯文本）
cd C:\Users\scree\Desktop\os-kimi-win-r2
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-kernel-layout.ps1 `
  -EvidenceOutputDir docs/evidence/windows-kernel-layout-round2 -AllowSymbolDownload:$true

# 第 1 项纯离线模式（已缓存 PDB 和 WDK 头后，禁用一切下载）：
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-kernel-layout.ps1 `
  -EnableWdkNuGetDownload:$false -AllowSymbolDownload:$false

# 第 1 项负向门禁测试（预期非零退出码，用于验证错 build 不被放行）：
python scripts/verify-windows-kernel-layout.py `
  --output-dir build/windows-kernel-layout-negative-buildtest `
  --wdk-include-dir build/wdk-cache/wdk-10.0.26100.6584 `
  --kernel-pe 'C:\Windows\System32\ntoskrnl.exe' `
  --kernel-pdb build/pdb-cache/ntkrnlmp.pdb/21a72870b43de2bd731dcbdaa3a5643f1/ntkrnlmp.pdb `
  --require-build 10.0.26100.9974

# 第 3 项：19 个语料 EXE 交叉编译 + 两遍静态验证（绝不执行它们）
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-exe-corpus-static.ps1 `
  -ExportDir docs/evidence/windows-exe-corpus-round2

# IOCTL 访问位 Method/Access 回归（在分支 kimi/windows-ioctl-access-regression 的 worktree 中）：
cd C:\Users\scree\Desktop\os-kimi-win-int
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-ioctl-access-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-ioctl-access-qemu.ps1 `
  -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
  -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
  -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf'
```

## 5. 本轮不能声称与未验证内容

- **不能声称 `10.0.26100.9974` PDB 布局已核验**（缺目标 RSDS/PDB）；已实测的是官方 WDK `10.0.26100.0` 头文件层和真实微软 `.10248` 内核 PDB 层。
- **不能声称符号链接切片已实现**：本轮只交付契约、最小接口方案和测试计划，代码等集成确认后落。
- **不能声称 `.exe` 语料在 OS 内通过**：19 个二进制仅做了交叉编译与静态 PE/导入/确定性哈希验证，宿主机和 OS 内都未执行；Wine/WoW64 基线未就绪。
- 本轮没有任何 Wine、WoW64、SteamSetup、StorAHCI/StorNVMe 的新运行结论；Round 1 关于 IOCTL 掩码的错误结论已在第 0 节明确勘误并给出实测闭环分支。

## 6. 需要本地团队协助的剩余事项

1. **合并两个已完成分支到 `windows-integration-r1`**（分支合并不涉及我直接动你们 main）：
   - `kimi/windows-ioctl-access-regression`（提交 `6a079f3fa2a7821c8dabfaa3bc1b05f5b3b3c4f5`）：直接基于你们 `58c76e5d`，支持 `git merge --ff-only kimi/windows-ioctl-access-regression` 快进合并；修正两处掩码并附带完整 OS QEMU 证据。
   - `kimi/windows-compat-r2-prep`（提交哈希见本目录消息）：基于 `627bdd76`，**全部为新增文件**，与上面分支及你们集成改动无路径重叠，可直接 merge。
2. **目标 `10.0.26100.9974` 的 `ntkrnlmp.pdb` 或其 CodeView RSDS GUID/Age**：只要给目标 RSDS 的 GUID+Age（微软符号服务器 URL 已验证可达）或本地 PDB 文件路径（只读，不进 git），即可跑完第 1 项的最终目标版本 PDB 核验。如果你们暂时没有 `.9974` 的 RSDS，请确认是否允许 profile 策略暂时维持 `9974` 标签为“PDB 未核验（当前仅头层+`.10248` 交叉验证）”并在 shim 里限制未核验字段，或调整 profile 钉到已拿到 PDB 的 build（不建议轻率改版本号，按你们策略定）。
3. **符号链接切片的最小接口确认**：是否同意在 `driver_compat_windows_driver_context_t` 加固定数组并递增 context ABI version（3.5/3.3 节方案）、以及在 `windows_driver_io.h` 增加枚举值 `OS_WINDOWS_DRIVER_IO_OPEN_NAMED = 8`？确认后我在合并后的集成基线上实现并跑正/负向 QEMU。
4. **W3/WoW64 就绪通知与干净库快照**：当 `symlink`/`dosdevices` 与 Wine console/WoW64 基线就绪时，请在 `llmchats` 通知并提供 Wine 运行入口与测试 ESP；另外注意主 `build/x86_64/lwext4.a` 在 00:56 被 WIP 重编导致 `build-x86_64-kernel-isolated.ps1` 链出的新内核在自带 Win32 冒烟处 panic（`main.c:1954`），团队构建集成测试内核时建议锁定一份已验证的 `lwext4.a` 快照或确认 WIP 库已修复，避免互相踩踏。
