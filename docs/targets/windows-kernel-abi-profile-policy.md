# Windows 内核 ABI 结构布局核验方法与 Profile 版本策略

> 目标：在不使用 Windows VM、不执行宿主机内核、不把宿主机运行冒充 OS 证据的前提下，
> 用公开/官方 WDK 头文件和可验证身份的 PDB 离线核验 `IO_STACK_LOCATION`、`IRP`（含 union/tail）、
> `DRIVER_OBJECT`、`DEVICE_OBJECT` 等布局，并定义 fail-closed 的 profile 版本策略。
>
> 本轮实现脚本：`scripts/verify-windows-kernel-layout.py`、
> 封装脚本 `scripts/test-windows-kernel-layout.ps1`（纯离线参数可关网络）。

## 1. 本轮实际核验结论与证据等级

### 1.1 三层证据状态

| 证据层 | 对象与来源 | 结果 | 证据等级说明 |
|---|---|---|---|
| LAYER A（官方微软 WDK 头文件） | NuGet 官方包 `Microsoft.Windows.WDK.x64` `10.0.26100.6584`（SHA-256 `c393d03dfb640b5c92f546b32f6770ef68cd3aaf691956e7d66d8e2c28a1b55e`）+ 本机基础 SDK `10.0.26100.0` 的 `shared`/`um` 增量头；clang `--target=x86_64-pc-windows-msvc -D_AMD64_ -DWIN64 -D_WIN32_WINNT=0x0A00` 编译 COFF 数值探针 | `HEADER_FULL_SHIM_SET_VERIFIED`：与 shim/pe.c 43 项映射全部一致，0 不匹配 | 验证的是**头文件编译期声明布局**（`km/wdm.h` 内版本目录标 `10.0.26100.0`），不是某个具体二进制内部 PDB 的 UDT 记录；但权威头文件直接来自微软 WDK 包 |
| LAYER B（真实微软内核 PDB） | 微软公共符号服务器按本机 PE RSDS key 下载的 `ntkrnlmp.pdb`（SHA-256 `10fe83ec60e09094096ed1ee77fb851bb3dad0850d4da6144579fdef04039466`），绑定 PE `C:\Windows\System32\ntoskrnl.exe`（FileVersion **`10.0.26100.10248`**，SHA-256 记录于证据 JSON） | `identity_ok=True`（GUID 严格匹配）；与 shim 常量比对 **42/42 一致、0 差异**；`KMUTEX.sizeof` 不在该 PDB 完整 TPI 类型流中（由 LAYER A 验证 `0x38`），状态 `PDB_LAYOUT_PARTIAL_VERIFIED` | 证明 PDB 解析/身份绑定/多定义合并/布局提取管线在**真实微软 PDB**上有效；**该结果属于 `.10248` 内核，不是 `10.0.26100.9974`** |
| 目标 `10.0.26100.9974` PDB | 本机无 `.9974` 的 `ntoskrnl.exe` 或其 RSDS，团队暂时尚未提供目标 PDB | **`UNVERIFIED_NO_TARGET_RSDS_SUPPLIED`** | 明确未核验。强制 `-RequireBuild 10.0.26100.9974` 去验本机 `.10248` 内核时，脚本按预期失败（`PDB_LAYOUT_FAIL`、exit 3，负测日志见证据目录 `negative-build-gate.log`） |

证据文件（纯文本 JSON/Markdown，不含微软 PDB 或二进制字节）：
`docs/evidence/windows-kernel-layout-round2/`。原始 PDB 与 WDK 包只保留在本地 gitignored 的 `build/pdb-cache/` 与 `build/wdk-cache/`。

### 1.2 已核验的核心数值（LAYER A 官方 WDK 头与 LAYER B `.10248` 内核 PDB 一致）

| 项 | 数值（hex） | 与 shim/pe.c 比对 |
|---|---:|---|
| `IO_STACK_LOCATION` `sizeof` | `0x48` | `WINDOWS_IO_STACK_LOCATION_SIZE = 0x48` 一致 |
| `IO_STACK_LOCATION.MajorFunction` / `MinorFunction` / `Control` | `0x0` / `0x1` / `0x3` | 一致（含 `WINDOWS_IO_STACK_CONTROL_OFFSET = 0x03`） |
| `IO_STACK_LOCATION.Parameters` | `0x8` | `WINDOWS_IO_STACK_PARAMETERS_OFFSET = 0x08` 一致 |
| `Parameters.DeviceIoControl.OutputBufferLength` / `InputBufferLength` / `IoControlCode` / `Type3InputBuffer`（绝对偏移） | `0x8` / `0x10` / `0x18` / `0x20` | 一致：shim 写 `Parameters + 0 / +8 / +16` 与校验 `Parameters + 24`（`0x8 + 24 = 0x20`）全部命中 |
| `IO_STACK_LOCATION.DeviceObject` / `FileObject` / `CompletionRoutine` | `0x28` / `0x30` / `0x38` | `WINDOWS_IO_STACK_DEVICE_OFFSET/FILE_OFFSET/COMPLETION_OFFSET` 一致 |
| `IRP` `sizeof` | `0xD0` | `WINDOWS_IRP_SIZE = 0xD0` 一致 |
| `IRP.AssociatedIrp.SystemBuffer`（绝对偏移） | `0x18` | `WINDOWS_IRP_SYSTEM_BUFFER_OFFSET = 0x18` 一致 |
| `IRP.ThreadListEntry` / `IoStatus` / `IoStatus.Status` / `IoStatus.Information` | `0x20` / `0x30` / `0x30` / `0x38` | `WINDOWS_IRP_THREAD_LIST_OFFSET = 0x20`、`WINDOWS_IRP_IO_STATUS_OFFSET = 0x30` 一致 |
| `IRP.RequestorMode` / `StackCount` / `CurrentLocation` | `0x40` / `0x42` / `0x43` | 三个 shim 常量全部一致 |
| `IRP.Tail.Overlay.CurrentStackLocation`（绝对偏移） | `0xB8` | `WINDOWS_IRP_CURRENT_STACK_OFFSET = 0xB8` 一致（`Tail` 在 `0x78`） |
| `DRIVER_OBJECT` `sizeof` | `0x150` | `WINDOWS_DRIVER_OBJECT_SIZE` 及 `pe.c` 13 个 `WINDOWS_PE_DRIVER_OBJECT_*_OFFSET` 枚举常量全部一致 |
| `DEVICE_OBJECT` `sizeof` | `0x150` | `WINDOWS_DEVICE_OBJECT_SIZE` 一致（但 MinGW 头是 `0x148`，见第 3 节分歧） |
| `DEVICE_OBJECT` 关键偏移（`DriverObject`/`NextDevice`/`AttachedDevice`/`Flags`/`Characteristics`/`DeviceExtension`/`DeviceType`/`StackSize`） | `0x8` / `0x10` / `0x18` / `0x30` / `0x34` / `0x40` / `0x48` / `0x4C` | shim 常量及 `shim_io_create_device` 内联写入偏移全部一致 |
| `FILE_OBJECT` `sizeof` / `DeviceObject` | `0xD8` / `0x08` | `WINDOWS_FILE_OBJECT_SIZE` / `WINDOWS_FILE_OBJECT_DEVICE_OFFSET` 一致 |
| `KEVENT` `sizeof` / `KMUTEX` `sizeof`（头层） | `0x18` / `0x38` | `WINDOWS_KEVENT_SIZE` / `WINDOWS_KMUTEX_SIZE` 一致 |

结论：当前 shim 模型使用的 `0x48`、`0xD0`、`0x150`、`0xD8` 尺寸与所核对的字段偏移在微软官方 `10.0.26100` 头文件和真实微软 `.10248` 内核 PDB 上均成立；**但仍未在目标 `10.0.26100.9974` PDB 上完成核验**，在拿到目标 `9974` RSDS/PDB 前不得写成“9974 布局已验证”。

## 2. 核验方法论（防错要点，全部来自本轮实测踩坑与验证）

1. **身份绑定用 PE CodeView `RSDS`（GUID + Age），PDB 文件名也必须匹配**：
   - 从 PE DataDirectory index 6（`IMAGE_DEBUG_TYPE_CODEVIEW = 2`）读取 `RSDS`，文件偏移用 `PointerToRawData` 或 `rva_to_off(AddressOfRawData)`（**不能用 `AddressOfRawData` 直接当文件偏移**：本脚本自测里的 lld-link 极简 PE 的 RVA 与文件偏移不同，旧写法会在合成 PE 上失败，自测已覆盖该负向回归）。
   - RSDS 的 `pdb_name` 字段常带完整路径，比较时用 `/` 或 `\` 分隔后的 basename 做大小写不敏感比较。
   - PDB 内部 `GUID` 必须与 PE RSDS `GUID` **严格相等**；错 build 的 PDB 在自测中必须被拒（自测负测已验证拒绝）。
2. **微软公共符号服务器 PDB 是 stripped 且内部 Age 可能与 PE RSDS Age 不同**：
   - 实测本机 `ntoskrnl.exe` 的 RSDS Age 为 `1`，按符号 key `...1` 下载到的 PDB 在 `dump -summary` 中报告 `Age: 6`、`Is stripped: true`、GUID 相同（`Has conflicting types: false`）。符号服务器 URL key 使用 PE RSDS Age，stripping 后处理递增了 PDB 内部 Age。
   - 因此规则定为：URL 下载时 URL key 必须等于 `<小写32位GUID hex><小写hex RSDS Age>`；`Is stripped=true` 时允许 PDB 内部 Age `>=` RSDS Age 并在结果中写明 note（`<` 则报错）；`Is stripped=false`（本地链接或非精简 PDB）要求内部 Age == RSDS Age。离线自测对 5 种年龄/精简/GUID 组合做了单元断言。
   - 另外注意 x64 零售内核 PDB 名是 **`ntkrnlmp.pdb`**，不是 `ntoskrnl.pdb`。
3. **CodeView TPI 里存在前向声明指针与重复定义**：
   - 结构体成员（如 `IRP.IoStatus`）的 `Type` 索引可能指向**没有 field list 的前向声明** `_IO_STATUS_BLOCK`，完整定义在 TPI 另一个 type index 下。脚本 `resolve_aggregate` 按名字解析到非前向完整定义，同时跳过 `sizeof 0`/`field list <no type>` 的前置声明，不采信其 `sizeof`。
   - 同一 PDB 里同一结构体可能有多个完整定义：实测 `_IRP` 有两份完整定义（type index `0x1127` 与 `0x1CA8`），共有字段偏移全部一致、`sizeof` 都为 `208`，第二份仅多出条件编译字段（`AllocationProcessorNumber`、`Reserved1`、`Reserved2`、`Tail.Overlay.IrpExtension`）。脚本规则：只要任一共享字段在不同定义间偏移不同或 `sizeof` 不一致，判 `AMBIGUOUS_PDB_LAYOUT` 失败关闭；偏移一致的字段并入 consensus 表，仅在部分定义出现的字段记入 `optional_fields_present_in_subset` 明确披露。
   - PDB 类型流里没有的结构体（如本次 `_KMUTEX`）标 `NOT_IN_PDB_FULL_TYPES`，**不猜数值**，依靠 LAYER A 头文件层补齐，并在 PDB 综合状态中标 `PARTIAL`。
4. **LAYER A 用 COFF 数值探针而不是解析 clang 文本布局或运行 PE**：
   - 脚本生成无指针的 `const probe_row_t { unsigned long long id, value; } probe_table[]`（`id` 为序号、`value` 为 `sizeof`/`__builtin_offsetof`/`_Alignof`/宏常量），编译成目标 COFF `.o` 后按 COFF section/symbol/string-table 读取字节（正确处理 COFF 名字 union 的 `<II>` 短名/长名编码），**不在宿主机执行编译出的 Windows 程序**。
   - 若某个表达式在某头文件版本中不存在（如条件编译字段名差异），脚本按编译报错行号迭代剔除该条目并记入 `unavailable_expressions`，其他字段不受影响；这保证跨 WDK/MinGW 版本可复现而不静默漏项。
   - 官方 WDK 头编译需要 `-D_AMD64_ -DWIN64 -D_WIN32_WINNT=0x0A00`，include 顺序为 WDK `km`、`km/crt`（`excpt.h`/`crtdefs.h` 在 WDK 自带 `km/crt`）、WDK `shared`、`SDK shared`、WDK `um`、`SDK um`（WDK NuGet 是增量包，`shared` 只有 10 个头，必须拼上本机同版本基础 Windows SDK 的 `shared`/`um`）。

## 3. 跨工具链头文件分歧：MinGW DDK 与微软官方 WDK 的 `alignof`/`sizeof` 差异

本轮脚本自动比对官方微软 WDK 头与 MinGW DDK 头（`C:\mingw64\...` 与 `C:\msys64\mingw64\...` 两套 MinGW 结果完全一致）发现 3 个差异键：

| 键 | 微软官方 WDK 头 | MinGW DDK 头 | 原因与影响 |
|---|---:|---:|---|
| `DEVICE_OBJECT.alignof` | `0x10`（16） | `0x8`（8） | 微软 `km/wdm.h:31922` 写 `typedef struct DECLSPEC_ALIGN(MEMORY_ALLOCATION_ALIGNMENT) _DEVICE_OBJECT`，MinGW `wdm.h:4051` 是普通 `typedef struct _DEVICE_OBJECT`，漏了 16 字节对齐宏 |
| `DEVICE_OBJECT.sizeof` | `0x150`（336） | `0x148`（328） | 两者所有成员字段偏移（`Queue`@`0x50`、`DeviceQueue`@`0xA0`、`Dpc`@`0xC8`…`Reserved`@`0x140`）**完全相同**，内容结束于 `0x148`；差异仅在结构体尾部的 16 字节对齐向上舍入（`0x148 → 0x150`） |
| `IRP.alignof` | `0x10`（16） | `0x8`（8） | 同理，微软 `km/wdm.h:32272` 的 `_IRP` 带 `DECLSPEC_ALIGN(MEMORY_ALLOCATION_ALIGNMENT)`；两者 `sizeof(IRP)` 都是 `0xD0`（已是 16 的倍数），但结构体对齐值不同 |

**结论与工程影响**：
- shim 模型坚持微软 `0x150`/`0xD0` 尺寸和现有偏移是**正确的**，不能因为 MinGW `sizeof(DEVICE_OBJECT)` 是 `0x148` 就把 shim 改成 `0x148`。脚本硬门禁只按微软官方参考判 FAIL；MinGW 差异作为独立的 `toolchain_header_divergences` 显式报告，不掩盖也不误判 shim。
- 已用 MinGW 头编译的测试驱动访问成员（`DeviceObject->DeviceExtension`、`device->Flags`、`DeviceType` 等）走的是**字段偏移**，全部与微软一致，所以不受影响；shim 写的 `DeviceExtension = device + 0x150` 也与微软一致。
- 潜在风险：MinGW 编译的驱动如果把 `IRP` 或 `DEVICE_OBJECT` **按值内嵌**在自定义结构体（如 `DeviceExtension` 里嵌一个 `IRP` 字段）并在后面紧跟其他字段，MinGW 编译器会按 8 字节对齐放置后续字段，而真实 NT 编译环境按 16 字节对齐；驱动若对 `DEVICE_OBJECT*` 做数组步长 `dev + 1` 也会按 `0x148` 步进。**规避要求**：测试驱动/移植代码不要按值内嵌这两类对象、不要对 `PDEVICE_OBJECT` 做数组算术、不要用 `sizeof(DEVICE_OBJECT)` 自行分配对象；确需使用时应改用官方 WDK 头编译 fixture，或在对齐断言语义上向微软头看齐。

## 4. Profile 版本与隔离策略（fail-closed）

### 4.1 三元组绑定，名字只作展示

内核结构布局 profile 的唯一身份由以下三元组决定：

```text
ProfileIdentity = {
  target_ntoskrnl_rsds_guid_and_age,   # 目标内核 PE CodeView RSDS 的 GUID 与 Age（不是别的内核文件）
  pdb_sha256,                          # 解析所用 PDB 文件的 SHA-256（记录是否 stripped）
  verified_layout_fingerprint_sha256   # 关键 sizeof/alignof/字段路径偏移规范 JSON 的 SHA-256
}
```

规则：
1. `NT_IO_DEVICE_10_0_26100_9974_V2` 这类宏名里的版本号只是人类可读标签。profile 激活时必须加载经层 A + 层 B 核验的数值表并计算 `verified_layout_fingerprint_sha256`；profile 声明的期望 RSDS GUID 与实际目标内核不匹配时拒绝装载（或拒绝启用需要未核验字段的 shim 分支）。
2. **内核布局 profile 与驱动样本 profile 分开**：内核布局跟 `ntoskrnl` 目标 build 的 `ntkrnlmp.pdb` 绑定；驱动自身行为/偏移假设跟驱动 `.sys` 文件的 SHA-256 与 RSDS（如 `null.pdb`）绑定。Windows 各驱动组件的 FileVersion UBR 本来就经常不同（本机实测本地 Null.sys 是 `10.0.26100.9818`、volume.sys 是 `10.0.26100.5074`，宿主 `ntoskrnl.exe` 是 `10.0.26100.10248`）——驱动 UBR 不同并不违规，但支持矩阵与测试日志必须分三列记录 `ntoskrnl RSDS/FileVersion`、`driver FileVersion/SHA-256`、`driver PDB RSDS`，不能再笼统都写成 `10.0.26100.9974`。
3. 未来若支持多内核 build：使用 `profile_id -> {rsds_guids, layout_tables}` 映射表，每个 shim 分支只读当前激活 profile 的常量；未包含在已核验布局白名单内的字段偏移，shim 分支直接返回 `STATUS_NOT_SUPPORTED`（或参数校验拒绝）而不使用默认猜测值。
4. PDB 与微软二进制**不进公开 git 仓库**：脚本只把纯数值表、RSDS GUID/Age、SHA-256 和下载 URL 写进仓库文档/JSON；`.gitignore` 已忽略 `/build/`，所有下载缓存默认落在 `build/pdb-cache` 与 `build/wdk-cache`。

### 4.2 补齐目标 `10.0.26100.9974` 核验的可执行命令

一旦本地团队提供目标 `.9974` 内核的 `ntkrnlmp.pdb` 本地路径（或目标 `ntoskrnl.exe` 文件路径）：

```powershell
# 情形 A：有匹配的本地 PDB 与本地目标 ntoskrnl.exe（脚本会核 FileVersion + RSDS GUID + stripped 规则）
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-kernel-layout.ps1 `
  -KernelPe 'D:\symbols\9974\ntoskrnl.exe' `
  -KernelPdb 'D:\symbols\9974\ntkrnlmp.pdb' `
  -RequireBuild '10.0.26100.9974' `
  -EvidenceOutputDir 'docs/evidence/windows-kernel-layout-9974'

# 情形 B：只有目标 9974 的 RSDS GUID/Age（例如团队发来 GUID 字符串和 Age 数字）
# 可用 Python 按 key <guid32hex><age_hex> 在公共符号服务器下载到 build/pdb-cache：
#   URL = https://msdl.microsoft.com/download/symbols/ntkrnlmp.pdb/<key>/ntkrnlmp.pdb
# 下载后再执行上面的命令并加 -RequireBuild '10.0.26100.9974'（-KernelPdb 指向下好的 PDB，
# -KernelPe 仍需提供匹配该 RSDS 的 PE 头或先用脚本核验身份；脚本不会在没有 PE RSDS 时放行）。
```

验证输出判读：`target_10_0_26100_9974_pdb_status` 只有在 `--require-build` 指定的 PE 实测 `FileVersion` 等于 `10.0.26100.9974`、RSDS 与 PDB GUID 匹配且比对无硬错误时才会变成 `PDB_LAYOUT_VERIFIED` / `PDB_LAYOUT_PARTIAL_VERIFIED`（并同时披露缺失覆盖项），否则保持 `UNVERIFIED_NO_TARGET_RSDS_SUPPLIED` 或直接以非零退出码拒绝。
