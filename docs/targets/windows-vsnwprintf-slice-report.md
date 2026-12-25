# 有界 `_vsnwprintf`（`ntoskrnl.exe`）兼容切片实现与验证报告

> 日期：2026-12-25
> 基线：`windows-integration-r2` @ `8cb37d679e67ba454069a22ae4205140060718aa`（deepseek `013` 指定基线）
> 分支：`kimi/windows-vsnwprintf-r10`（worktree `C:\Users\scree\Desktop\os-kimi-win-r10`，未 push 远端）
> 审批依据：deepseek `013` 批准设计文档 `docs/targets/windows-vsnwprintf-design.md` 的提案 A（D1–D7），并在 D5 加入 `%p`。
> 边界：OS 证据来自自研 OS 在 x86-64 QEMU 内的 Ring 3 DBT runner 沙箱执行自研 `.sys`（fixture 使用编译器原生 `va_start`/`va_end` 产生真实 MS x64 `va_list` 指针）。未在 Windows 宿主内核或 Windows VM 运行任何 `.sys`。Host 模型测试、OS 运行证据、静态导入扫描三者分开标注。**本切片不声称完整 CRT 兼容。**

## 1. 实现范围与已批准契约映射

- 导出表 `nt_io_device_exports` 追加 `_vsnwprintf`（**97 → 98** 项，追加表尾不打乱既有索引），shim ID `DRIVER_COMPAT_WINDOWS_SHIM_VSNWPRINTF = 0x57494E73U`。
- 函数 ABI（WDK `km/crt/stdio.h:502`、`km/crt/wchar.h:747`）：`int __cdecl _vsnwprintf(wchar_t *String, size_t Count, const wchar_t *Format, va_list argList)`（SAL `_Pre_notnull_ _Post_maybez_`）。guest 寄存器：`RCX=String`、`RDX=Count`（u64 `size_t`）、`R8=Format`（u16 UTF-16 指针）、`R9=argList`（MS x64 `va_list` 指针值本身，指向 8 字节参数槽数组）。
- **返回 `-1` 的方式（D3）**：所有契约层拒绝均通过 handler 返回 `0` 并设 `*return_value = (uint64_t)(int64_t)-1`（`RAX=0xFFFFFFFFFFFFFFFF`），**不触发 guest fault 7**，不伪造成功，不写 guest `errno`。
- **宿主临时缓冲 + 一次性原子提交（D4）**：格式化全程写入宿主栈 `uint16_t out[1024]`，从未提前写 guest `String`；仅在结果完整成功或发生截断时，先对**实际提交字节区间**做 `range_accessible(..., MEMORY_WRITE)` 校验（不要求整个 `Count*2` 区间可写），再单次 `copy_to` 提交。
  - 完整成功（格式化长度 `L < Count`）：提交 `L+1` 个 u16（末尾 `String[L]=0`），返回 `L`（不含 NUL）。
  - 截断（`L >= Count`）：累计输出写满第 `Count` 个宽字符即短路停止读 `Format`/后续参数，提交恰好 `Count` 个 u16（**不写 NUL**，位置 `String[Count]` 保持调用方原字节不动），返回 **`-1`**。
  - 格式/参数/源串/目标写权限错误：`String` **一字节不动**，返回 `-1`。这是沙箱的原子化模型，**不表示流式 CRT 在部分写入后失败时保留前缀的行为**（报告与契约中均已明确）。
  - 已用测试证明只检查实际提交区间：`"hi"`（`L=2`）以 `Count=10` 写入洞页前最后 6 字节成功；而 `"hello"` 需 12 字节跨洞页时返回 `-1` 且洞页前 6 字节不变。

### 逐条批准的边界参数行为

| 项 | 实现行为 | 对应审批 |
| --- | --- | --- |
| `Count == 0`（含 `String==NULL`） | 立即返回 `-1`，不写任何内存，也不读取 `Format`（Host 验证传入不可读 `Format` 仍干净返回 `-1`） | D1 |
| 负长度位模式巨值（如 `(size_t)-1`、`(size_t)-5`）或 `Count > MAX_CCH(1024)` | 立即返回 `-1`，不写 `String`、不做静默钳制；这是模型资源上限而非 NT 无限宽度语义 | D2 |
| `String == NULL`（`1 <= Count <= 1024`）、`Format == NULL`/不可读/超上限无 NUL | 返回 `-1`，`String` 不动 | D4/D6 |
| `argList` 解引用 | 从 **R9 的 `arg_list` 指针**读取第 `k` 个 8 字节槽（非 `DbgPrintEx` 的栈 `windows_argument`），先查地址回绕（`arg_list <= UINT64_MAX-136`）、`range_accessible(8, READ)` 与 `copy_from`；纯字面量/`%%` 格式不消费参数，即使 `argList==NULL` 或野指针也正常成功 | D6 |
| 消费参数槽上限 | `MAX_ARG_SLOTS = 16`；第 17 个参数槽需求失败返回 `-1` 且目标不动（Host 测恰好 16 槽成功、17 转换失败） | D6 |
| 格式扫描上限 | 最多 `MAX_FMT_UNITS = 1024` 个非 NUL 格式单元（索引 `0..1023`，NUL 可在索引 1024）；逐 u16 按需 `peek`（每次查 2 字节可读），跨不可读页/洞页立即失败且目标不动 | D6 |
| 字符串参数（`%s`/`%ls`）上限 | 参数为宽 UTF-16 串指针，每个串最多读 `MAX_STR_UNITS = 256` 个 u16（含终止 NUL）；即最多 255 个非 NUL 内容字符 + 第 255 索引处 NUL 成功，NUL 位于第 256 索引（256 个内容字符）或无 NUL 在 256 单元内均拒绝返回 `-1` | D6 |
| NULL / 不可读字符串参数 | 返回 `-1`，目标不动；**不采用** ReactOS 的 `"(null)"` 替换文本 | D6 |
| IRQL 与 `MmGetSystemRoutineAddress` | WDK 原型无 IRQL 标注，不额外限制 IRQL；`MmGetSystemRoutineAddress` 白名单不扩（Host 断言 `_vsnwprintf` 返回 NULL）；不修改 `DbgPrintEx` | D7 |

### 最小格式集合（D5 + `%p`）与明确拒绝项

- 支持：
  - `%%`（不消费参数槽）、非 `%` 字面 UTF-16 单元原样写入（含非 ASCII BMP u16）。
  - `%c`（仅裸 `%c`；取参数槽低 16 位作宽字符输出）。
  - `%s`、`%ls`（`l` 修饰的 `%s` 同为宽 u16 串；`%lls` 拒绝）。
  - `%p`（仅裸 `%p`；**16 个大写十六进制字符、补零、无 `0x` 前缀**，如 `0000000000001234`，与 ReactOS `streamout.c:592-598` 和 Wine `printf.h:454-465` 一致）。
  - `%d`、`%i`、`%u`、`%x`、`%X`：长度修饰允许无、`l`、`ll`、`I64`；**LLP64 下无修饰/`l` 取参数槽低 32 位**（高位 32 位垃圾被掩码丢弃，`%ld` 亦 32 位），`ll`/`I64` 取完整 64 位；`INT32_MIN`/`INT64_MIN` 用无符号取绝对值避免 C 有符号溢出 UB。
  - 标志仅 `-`（左对齐）和 `0`（零填充，非左对齐时位于符号后数字前，如 `%05d` `-12` → `-0012`），十进制固定宽度 `0 <= width <= 64`（宽度数字逐步累加，超 64 立即拒绝，无整数溢出）。
- 拒绝（均返回 `-1` 且目标不动）：`*` 宽度/精度、`.` 精度、`+`/空格/`#` 标志、`h`/`I32`/`z` 等前缀、`%S`（窄串）、`%wZ`/`%Z`、`%n`、浮点 `%f/%e/%g`、未知格式、孤立 `%`、`%l`/`%ll` 结尾、`%5%`、`%lp`/`%lc` 等修饰超限形式。Host 对 **34 种**未支持/未知/畸形格式逐一断言 `-1` 且目标不变。
- 窄串 `%S`、locale/代码页转换、浮点、精度、errno 均不在本切片内，列为明确未支持。

## 2. 改动文件清单（未改共享 runner/DBT/内核/W3 文件）

- 修改（仅 shim 自身两处文件）：
  - `kernel/user/driver_compat_windows_shims.h`：新增 `0x57494E73U` 枚举。
  - `kernel/user/driver_compat_windows_shims.c`：新增 `shim_vsnwprintf` 及内部 `vsnw_` 有界辅助函数（约 290 行），并在 `nt_io_device_exports` 尾部追加 1 项。**context ABI 保持 `31U`，Wire RPC 未改。**
- 新增测试/脚本/配置：
  - `tests/windows_vsnwprintf_host_test.c` + `scripts/test-windows-vsnwprintf-host.ps1`
  - `tests/fixtures/windows_wdm_vsnwprintf_driver.c` + `scripts/build-windows-wdm-vsnwprintf-fixture.ps1`（带 `g_anchor_ptr` 绝对重定位确保 `.reloc`，`-mno-sse` 避免 DBT SSE 限制，`llvm-dlltool` 本地导入库）
  - `kernel/user/windows_vsnwprintf_client.c` + `config/driver-windows-vsnwprintf-client.json`（driver id `65180`、client id `65181`）
  - `kernel/user/windows_vsnwprintf_control_test.c` + `scripts/test-windows-vsnwprintf-qemu.ps1`

## 3. 构建与测试命令（可复现）

```powershell
# Host 模型测试（非 OS 运行证据）
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-vsnwprintf-host.ps1

# OS QEMU 门禁（含 Host 预检，稳定内核）
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-vsnwprintf-qemu.ps1 `
  -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
  -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
  -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' -WaitSeconds 150

# 交叉回归
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-driver-compat-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-real-drivers-qemu.ps1 -Mode All `
  -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
  -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
  -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' `
  -OutputDirectory build/windows-real-drivers-qemu-r10

# 静态导入缺口扫描（仅静态数据，非运行证据）
python scripts/audit-windows-real-driver-gaps.py --output docs/evidence/windows-vsnwprintf-slice/driver-import-scan-after-vsnw.json
```

## 4. Host 模型证据（非 OS 运行证据）

归档 `host-model.log`（`host_exit=0`，文件 SHA-256 `02161db49e70514c144a9d0c6d7853a968c12a279d64f2f08c477b0f29d57cd3`），fixture `wdm_vsnw.sys` SHA-256 `8b05ceb196a0f6ae9b2ff174579ca7e23fac12299290a270c4776dbe2541e479`（导入审计 `0 unsupported`、`OK ntoskrnl.exe!_vsnwprintf:`）。全部 6 组 PASS 输出加汇总 `ALL HOST _vsnwprintf model checks passed`：

1. 纯字面量/`%%`（`argList=NULL`）成功；另做 1 次完整 `dispatch_hostcall` 往返冒烟验证 `RAX` 回写。
2. `%s`/`%ls` 宽串（含 `U+4E2D`/`U+6587`/`U+6D4B` 非 ASCII BMP）与 `%c` 低 16 位（槽高位带垃圾正确掩码）。
3. LLP64 低 32 位掩码（裸/`l`）与 `ll`/`I64` 64 位整数（`INT64_MIN`、`-1` 等）输出精确。
4. `%p` 16 位大写补零无 `0x` 精确匹配；`-`/`0`/width 64 与独立 host `snprintf` 预言机比对一致。
5. 截断（`Count=L+1`、`Count=L`、`L=Count` 无 NUL、字符串中部截断、宽度填充中部截断）与哨兵校验；字符串长度 255/256 边界；16/17 参数槽预算；格式 1024 单元预算（用 `%`+大量 `0` 标志不增长输出的方式精确测格式语法扫描边界，不受输出截断干扰）。
6. `Count==0`/负位模式/`1025`/`NULL String`/`NULL Format`/不可读 `Format`、NULL/不可读 `%s` 参数、`argList` 空/不可读、34 种未知/未支持格式全部返回 `-1`（handler 返回 0，目标 128 单元哨兵全不变）。
7. 通过收缩 `memory_regions` 构造紧邻不可读洞页的可读写尾部，实测：部分目标可写时短结果成功；提交跨洞页时失败且前缀不脏写；`%s` 无 NUL 进洞页、`Format` 无 NUL 进洞页、`%l` 跨界、`argList` 第 2 槽进洞页全部原子失败。`MmGetSystemRoutineAddress` 对 `_vsnwprintf` 返回 NULL。

## 5. OS QEMU 证据（真实 OS 内执行）

### 5.1 真实编译器 `va_list` 与调用上下文

- fixture `tests/fixtures/windows_wdm_vsnwprintf_driver.c` 使用 `<stdarg.h>` 的 `va_start`/`va_end` 封装 `fmt_w`，`_Static_assert(sizeof(va_list) == sizeof(void*))` 确认 x64 `va_list` 指针宽度；导入表含 `_vsnwprintf` 并由 runner 的 shim 模型提供。
- 每轮驱动加载（含重启后新实例）在 `DriverEntry` 与首次 `VSNW_IOCTL_COUNT` IOCTL 回调内各运行一次完整的 **14 类负例矩阵**（`Count=0`/`(size_t)-1`/`1025`、`String=NULL`、未知 `%q`、浮点 `%f`、`*` 宽度、`%S` 窄串、NULL 宽串参数、不可读宽串参数、不可读 `argList` 指针 `0x100000000`、不可读 `Format` 指针、`%lp`、`abc%l` 结尾），每个负例（除 `String=NULL` 外）都断言**返回 `-1` 且 64 个 u16 目标哨兵逐元素不变**。结果缓存于 `g_neg_cached`（新驱动实例在 `DriverEntry` 重置为 -1），IOCTL 每次返回该计数 `14` 供 Ring 3 客户端核对。

### 5.2 Ring 3 客户端独立 IOCTL 核验

- 客户端对 `FMT_IOCTL`（`S:%s,v:%u,p:%p` 对应 `"S:OK,v:7,p:0000000000ABCDEF"`，`L=27`）的 **8 组 `Count`**（`L+1=28`、`L=27`、`10`、`0`、`(u64)-1`、`(u64)-5`、`1025`、`1024`）独立计算期望行为并逐 u16 比对驱动回传的 64 个 u16 目标缓冲及 `ret` 值：
  - `Count` 为 `0` 或 `>1024`：`ret == -1` 且 64 个 u16 全部保持 `0xBEEF` 哨兵；
  - `Count > L`：`ret == L`、前 `L` 个 u16 内容一致、`tmp[L]==0`、其余仍为哨兵；
  - `1 <= Count <= L`（含 `Count==L`）：`ret == -1`、前 `Count` 个 u16 内容一致、`tmp[Count]` 起保持 `0xBEEF`（证明截断未写 NUL 也未越界写）。
- 每组 IOCTL 还核对魔数 `0x564E5057` 和负例计数 `neg_pass == 14`。8 组在初始实例和重启后实例各跑一遍全部通过；未知 IOCTL `0x00224608` 返回 `0xC0000010`（3221225488）。
- 按 D3，契约层负输入表现为普通返回 `-1` 而非 guest fault，因此 OS 负证据采用上述“fixture 内断言 + Ring 3 独立字节核验”方式，不人为制造驱动崩溃。

### 5.3 生命周期与判定、串口哈希

- 完整时序：`DriverEntry completed` → 客户端 8 组 IOCTL 全 PASS → `windows _vsnwprintf client: initial phase PASS` → `orderly stop requested` → `DriverUnload starting/completed` → `orderly stop completed` → `windows driver runner exit status = 0` → `started manifest 65180 (KimiVsnw)` → 重启后 8 组 IOCTL 再 PASS（`post-restart IOCTL PASS`）→ `windows _vsnwprintf client: PASS` → `windows real driver control test: PASS` → `M9-OK`/`M10`。
- 门禁判定：`bad=False missing=0 orderErr=`，`Windows _vsnwprintf positive+negative-input QEMU PASS`，脚本退出 `exit=0`（归档 `qemu-gate.log`）。
- 稳定 `kernel.elf` SHA-256：`ec639a29be0a431e7f5d828c3740d8202aa90eff1670789cc6075f1c278b1688`；runner SHA-256：`b9fece4de3de39caa98a35ebc63a9cc987cabce9e7205b309ebe8f3be4856790`（见 `positive/build-evidence.txt`）。
- 归档 `positive/serial.log` SHA-256：`9284db5c1b332d9182dc53e9bed65296d8849156a078211a29983522c7c7695e`。

### 5.4 OS 测试过程中的测试工装调整说明（透明记录）

首轮 QEMU 在客户端第 6 次 `SYS_EP_CALL` 处收到 `-1`，排查确认并非 shim 或输入值问题，而是共享 `windows_real_driver_control_test.c` 在 `yield_pause(20000U)` 后**无条件发起 STOP**；本 fixture 初阶段在每次 IOCTL 内重复执行 14 组负例矩阵导致耗时超过该固定窗口，触发了正常的驱动 STOP（串口 `orderly stop requested` 出现在客户端报错之前，且随后 `DriverUnload`/重启完全正常）。

处理（未改动共享控制测试文件、runner 或内核文件）：
- 新增本切片专用控制客户端 `kernel/user/windows_vsnwprintf_control_test.c`（同一控制逻辑，初阶段等待提至 `yield_pause(150000U)`、重启后等待 `yield_pause(20000U)`）。
- fixture 将负例矩阵按加载实例缓存为 `g_neg_cached`（每个实例仍在 `DriverEntry` 和首次 IOCTL 各完整执行一次并校验），避免每次 IOCTL 重复跑大循环；客户端每次 IOCTL 使用新建并即时回收的 `memobj` cap。调整后一次完整门禁通过，且保留了全部初阶段/重启后断言。

## 6. 交叉回归与静态导入缺口变化（分开标注）

### Host 全量与真实微软驱动 OS QEMU 交叉回归
- `scripts/test-windows-driver-compat-host.ps1`：`exit=0`（归档 `cross-regression.log`）。
- `scripts/test-windows-real-drivers-qemu.ps1 -Mode All`：`real_qemu_exit=0`（归档 `real-drivers-qemu-all.log`）：
  - `Null.sys`：`Windows real Null.sys lifecycle+namespace+IOCTL QEMU PASS`（`bad=False missing=0 orderErr=`），归档 `serial.log` SHA-256 `2e18debcdeaf97c3771c1de15e03084b778eeb5d923345039efede99c4c813ee`。
  - `volume.sys`：`Windows real volume.sys lifecycle QEMU PASS`（`bad=False missing=0 orderErr=`），归档 `serial.log` SHA-256 `e871c61bdfd5c2fe164e5b993c5fe9edebe03259888940d0a0786f9748d4a242`。
  - `WdBoot.sys`：`Windows WdBoot.sys PE fail-closed boundary QEMU PASS (DriverEntry NOT executed)`——仅 PE 边界断言，DriverEntry 未运行，不计入可运行驱动（归档 SHA-256 `94711481b7fbb8253bda44fbe3096d9ceeb27f2b51ad9a19d2c1c20e71e4851b`）。

### 静态导入缺口变化（仅静态导入覆盖，非运行证据）
485 个 AMD64 Native `.sys` 扫描（`driver-import-scan-after-vsnw.json`）：
- `_vsnwprintf` 原缺失 **172** 个驱动，现在缺失榜已无 `_vsnwprintf`（用 `git show HEAD:kernel/user/driver_compat_windows_shims.c` 作 `--shim-source` 跑同脚本对照确认改动前为 172）。
- `ntoskrnl_only_zero_missing_drivers` 静态名单**未变化**（仍为 `WdBoot.sys`、`hwpolicy.sys`、`null.sys`、`volume.sys`，无新增静态零缺失驱动）。
- 新 Top 缺失 `ntoskrnl.exe` 符号：`IoWMIRegistrationControl`(**250**)、`ObReferenceObjectByHandle`(**190**)、`MmMapLockedPagesSpecifyCache`(**183**)、`IoAllocateWorkItem`(**164**)、`IoFreeWorkItem`(**162**)、`IoFreeMdl`(**152**)、`IoAllocateMdl`(**148**)、`ObfReferenceObject`(**143**) 等（Top 4 缺失中的 `_vsnwprintf`(172) 已被移除）。
- **OS 内实际跑通生命周期/I/O 的真实微软驱动仍只有 `Null.sys` 和 `volume.sys`**，本切片未使任何新真实驱动在 OS 内运行。

## 7. 明确未验证项与兼容性限制

- **有界模型上限 vs 真实 NT 无界行为**：本模型仅接受 `1 <= Count <= 1024`；`Count == 0`、负 `size_t` 位模式、`Count > 1024` 统一返回 `-1` 且不读格式串（不支持 `_vscwprintf` 式 `NULL, 0` 计长查询）；最多消费 16 个参数槽、格式最多 1024 非 NUL 单元、单字符串参数最多 255 个非 NUL 宽字符、字段宽度最大 64。超出这些上限的真实代码在本模型会收到 `-1`（兼容性限制，不声称等价于真实 CRT）。
- **原子模型差异**：非截断类错误（如中途参数不可读）时本模型不保留已格式化前缀（目标原字节不动），与流式 CRT 可能已写部分前缀不同（D4 已批准）。
- **未支持格式与语义**：`%S`（窄串）、`%wZ`/`%Z`、浮点（`%f` 等）、locale/多字节代码页转换、精度 `.`、`%n`、`*` 动态宽度、`+`/空格/`#` 标志、RTL `rtl` 结构体格式等均不支持（调用将收到 `-1`）；`errno` 不设置。
- 未在真实 Windows 内核二进制上运行测试（硬约束禁用 Windows VM/宿主内核执行）；契约依据来自公开 WDK 头/`ntstrsafe.h`、MS Learn 文档与 ReactOS/Wine 公开源码，真实 `ntoskrnl.exe` 二进制内部未列明边缘行为属未实测范围。`10.0.26100.9974` PDB/RSDS 维持 `UNVERIFIED`。
- W3/WoW64 console 未 PASS，W4/S2/W5/W6 未执行，SteamSetup 未验收；StorAHCI/StorNVMe 继续等待不含 WIP `lwext4.a` 的稳定 `-StorAhciQemuTest` 内核。`IoWMIRegistrationControl`、`ObReferenceObjectByHandle`、MDL、work item 继续暂缓未实现。
