# `_vsnwprintf`（`ntoskrnl.exe`）有界兼容切片设计 / 风险说明（待审批，未实现）

> 日期：2026-12-25
> 基线：`windows-integration-r2` @ `86522c2a76ea26104235c1bb79d06b9d1c107c0f`
> 作者：Kimi（Windows 兼容负责人）
> 状态：**仅设计文档，本提交不包含 `_vsnwprintf` 生产实现代码，也不声称其已可用。**
> 起因：deepseek `012` 要求“有界 `_vsnwprintf`（单独提交，按完整语义实现前先交设计）”，“先依据官方/Wine CRT 头或文档确认返回值和截断行为；不要凭印象实现”。

## 1. 目标函数、导入来源与现有模型边界

- 本切片目标是内核驱动导入的 **`ntoskrnl.exe!_vsnwprintf`**（4 参数），不是用户态 Wine/UCRT 实现，也不新增 Win32/NT 用户态 DLL 导出。
- WDK `10.0.26100.6584` 原型来源（本机缓存 `build/wdk-cache/wdk-10.0.26100.6584/`）：
  - `km/crt/stdio.h:502`、`km/crt/wchar.h:747`：
    `__DEFINE_CPP_OVERLOAD_STANDARD_NFUNC_0_2_ARGLIST_EX(int, __RETURN_POLICY_SAME, _CRT_STDIO_IMP, _snwprintf, _vsnwprintf, ..., _Pre_notnull_ _Post_maybez_ wchar_t, _Out_writes_(_Count) _Post_maybez_, wchar_t, _Dest, _In_ size_t, _Count, _In_z_ _Printf_format_string_ const wchar_t *, _Format)`
  - 宏展开（`km/crt/crtdefs.h:1842-1844` 非 C++ 分支）：
    `int __cdecl _vsnwprintf(_Out_writes_(_Count) _Post_maybez_ wchar_t *_Dst, _In_ size_t _Count, _In_z_ const wchar_t *_Format, va_list _Args);`
  - SAL 要点：目标缓冲区标注 `_Pre_notnull_` 且 `_Post_maybez_`（可能不以 NUL 结尾）；可写单位是 `_Count` 个宽字符；`_vsnwprintf` 原型上方**没有** `_IRQL_requires_max_` 标注。
- 内核导出确认：ReactOS `ntoskrnl/ntoskrnl.spec:1599` 有 `@ cdecl _vsnwprintf()`；Wine `dlls/ntdll/ntdll.spec:1635` 有 `@ cdecl _vsnwprintf(ptr long wstr ptr)`；Wine `dlls/ntdll/printf.c:69-76` 实现了 `_vsnwprintf`（`ntoskrnl` 与用户 `ntdll` 共享这份代码路径）。
- 当前 485 个 AMD64 Native `.sys` 静态导入扫描（`docs/evidence/windows-rtl-free-us-slice/driver-import-scan-after-usfree.json`，仅静态数据非运行证据）中 `_vsnwprintf` 缺失于 **172** 个驱动，排在缺失榜第 4 位（前 3 位 `IoWMIRegistrationControl`(250)、`ObReferenceObjectByHandle`(190)、`MmMapLockedPagesSpecifyCache`(183) 均为暂缓项）。
- 不修改 `MmGetSystemRoutineAddress` 现有白名单（仍只有 `RtlGetVersion`/`KeGetCurrentIrql`），不修改 `DbgPrintEx` 现有行为，不改动 context ABI（保持 `31U`）与 Wire RPC。

## 2. 已核实的返回值 / 截断 / NUL 契约证据（不凭印象）

### 2.1 非空 `buffer`、常规 `Count` 的核心契约：三类独立证据一致

1. **WDK 官方 `km/ntstrsafe.h` 调用方证据**（本仓库驱动也走 `ntstrsafe` 宏内联代码，因此强相关）：
   - `km/ntstrsafe.h:12410-12440`（`RtlStringVPrintfWorkerW`）：
     `cchMax = cchDest - 1; iRet = _vsnwprintf(pszDest, cchMax, pszFormat, argList);`
     随后判 `if ((iRet < 0) || (((size_t)iRet) > cchMax)) { ... *pszDest = L'\0'; status = STATUS_BUFFER_OVERFLOW; } else if (((size_t)iRet) == cchMax) { pszDest += cchMax; *pszDest = L'\0'; } else { cchNewDestLength = (size_t)iRet; }`。
   - `km/ntstrsafe.h:12909-12920`（`RtlWideCharArrayVPrintfWorker`）：`iRet = _vsnwprintf(pszDest, cchDest, pszFormat, argList); if ((iRet < 0) || (((size_t)iRet) > cchDest)) { ... status = STATUS_BUFFER_OVERFLOW; }`。
   - 推论：内核调用方把 **`iRet < 0`（典型 `-1`）视为截断/溢出**，把非负 `iRet` 视为**已写宽字符数（不含 NUL）**，且不能假定 `iRet == cchMax` 或截断时 CRT 自己写了 NUL（`ntstrsafe` 外层自己补 `*pszDest = L'\0'`）。
2. **微软官方 Learn 文档正文**（`vsnprintf, _vsnprintf, _vsnprintf_l, _vsnwprintf, _vsnwprintf_l`，页面 `ms.date = 2023-06-27`，URL：`https://learn.microsoft.com/en-us/cpp/c-runtime-library/reference/vsnprintf-vsnprintf-vsnprintf-l-vsnwprintf-vsnwprintf-l`）：
   - 原文：`When you use _vsnprintf and _vsnwprintf, the buffer is null-terminated only if there's room at the end (that is, if the number of characters to write is less than count).`
   - 原文对比 C99 `vsnprintf` 与 legacy `_vsnprintf`：`if you run out of buffer, vsnprintf null-terminates the end of the buffer and returns the number of characters that would have been required, while _vsnprintf doesn't null-terminate the buffer and returns -1. Also, _vsnprintf() includes one more character in the output because it doesn't null-terminate the buffer.`
   - Behavior summary 表中明确：`buffer == NULL and count != 0` → 无效参数处理后续返回 `-1`（`errno = EINVAL`）；`format == NULL` → 不写数据、返回 `-1`（`errno = EINVAL`）；`buffer` 宽字符尺寸单位是 16-bit word。
3. **ReactOS legacy `_vsnwprintf` 实现**（`_vsnwprintf.c` 定义 `USE_COUNT 1`、`USE_VARARGS 1`、`_UNICODE` 后包含 `_sxprintf.c`，`IS_SECAPI` 为 0）：
   - `sdk/lib/crt/printf/_sxprintf.c:48-52,74-80,113-119`：`sizeOfBuffer = count`；`stream._cnt = (int)(sizeOfBuffer * sizeof(_TCHAR))`；`result = _tstreamout(&stream, format, argptr);`；非 secapi 分支 `if ((stream._cnt >= sizeof(_TCHAR)) && (stream._ptr)) *(_TCHAR*)stream._ptr = _T('\0'); return result;`。
   - `sdk/lib/crt/printf/streamout.c:236-245`（`_UNICODE` 经 `wstreamout.c` 包含）：写宽字符前检查 `if (stream->_cnt < sizeof(_TCHAR)) return 0;`，否则写 1 个 `_TCHAR` 并扣 `sizeof(_TCHAR)`；`_tstreamout` 各输出点在 `streamout_char` 返回 0 或 `streamout_string` 返回 `-1` 时**立即 `return -1`**（`streamout.c:271,355,377,408,662,679,686,704`），不再读取后续 Format 或参数。
   - 因此 ReactOS legacy 行为为：最多写入 **`count` 个宽字符**（不是 `count-1`）；写满 `count` 个宽字符即停止，**不写 NUL** 并**返回 `-1`**（已写入的 `count` 个宽字符保留在目标缓冲区）；只有格式化总宽字符数 `< count` 时才在 `buffer[result]` 写 `L'\0'` 并返回 `result`（不含 NUL）。
4. **Wine `ntdll` `_vsnwprintf` 实现**（`dlls/ntdll/printf.c:69-76` + `dlls/ntdll/printf.h:32-66,281-295`）：
   - `pf_output_w out = { str, len }; int r = pf_vsnprintf_w(&out, format, args); if (out.used < len) str[out.used] = 0; return r;`
   - `pf_output_wstr`：`if (out->buf && space < n) { ... out->used = out->len; return -1; }`（复制 `min(n, space)` 个字符后标记用满）；`pf_vsnprintf` 遇到子输出 `r < 0` 立即返回 `r`。
   - 与 ReactOS legacy 在非空 `str` 截断主路径完全一致：**写满 `count` 个宽字符（不保证 NUL）、返回 `-1`**；成功路径 `len < count` 时返回 `len` 并在 `str[len]` 补 `L'\0'`。

### 2.2 已证实的跨实现 / 文档内部不一致（不能靠猜统一）

以下边缘点官方表格、ReactOS、Wine 之间**存在真实分歧**，必须列出由 lead 拍板，不能 silently 选一个冒充唯一 NT 契约：

1. **MS Learn 页面正文与 Behavior summary 表格自相矛盾**：
   - 正文明确说 `_vsnprintf`/`_vsnwprintf` 截断时不补 NUL、多写一个字符、返回 `-1`；
   - 但 Behavior summary 表中却出现 `len > count` 行“写前 `count-1` 个字符 + NUL，返回本应写入的字符数”（这是 C99 `vsnprintf` 的行混入了共享表），以及 `count == 0` 行“返回 `-1` ERANGE”与紧邻的 `buffer == NULL and count == 0` 行“不写数据、返回本应写入的字符数”互相冲突。因此本设计以**正文 + WDK `ntstrsafe.h` 调用方判据 + ReactOS/Wine 代码**为核心依据，不采用该表格的混杂行。
2. **`buffer == NULL` 与 `count == 0`（计长查询）**：
   - ReactOS apitest `modules/rostests/apitests/crt/_vsnwprintf.c` 对不同来源期望不同：NTDLL（Vista+）下 `(NULL, INT_MAX, ...)` 期望 `-1`，但 `(NULL, 0, ...)` 却期望返回 `20`（`L"%s it really work?"` 格式长度），且 NTDLL/CRTDLL 下断言 `errno == 0`。
   - Wine `ntdll` 源码上，`out.buf == NULL` 时 `pf_output_wstr` 的 `if (out->buf && space < n)` 不触发 overflow，`out.used` 一直累加，因此 `(NULL, 0, ...)` 返回 `20`、`(NULL, INT_MAX, ...)` 也返回 `20`（Wine 未特判 `len` 上限）。
   - ReactOS legacy `_sxprintf.c` 对 `_base == NULL` 在 `streamout_char`/`streamout_astring` 也走“只计数不写内存”分支（`_cnt` 为 0 时也计总长）。但 `_base != NULL` 且 `count == 0` 时 `_cnt == 0`，非空格式第一个字符即写失败返回 `-1`（若格式串是空串 `L""` 则直接返回 `0`）。
   - 本 OS 内核模型中**不存在驱动可观察的 CRT `errno` 变量**（内核 `ntoskrnl` 也不维护 ReactOS user-CRT 的 `errno`），不伪造 `errno` 写入。
3. **未知格式符的容错**：ReactOS `streamout.c:636` `default: format--; continue;` 会把无法识别的字符部分回退再当普通字符继续走；MSVC 安全参数校验对未知 specifier 通常走 invalid parameter 路径。本切片绝不能把未知格式“当普通字符输出了并返回成功”。
4. **字符串 `%s` 参数越界扫描长度**：Wine `pf_output_wstr` 先 `wcslen` 全量求长再截断复制（若目标已写满但字符串参数后面接不可读页，`wcslen` 会读到不可读页崩溃）；ReactOS 逐字符读并写满即停（不会多扫）。从最小 guest 读取安全边界出发，本设计推荐流式逐字符消费并在截断/上限处立即停止。

### 2.3 宽字符 `wprintf` 家族的 `%s` / `%S` / `%ls` 窄宽约定（已查证，勿与 `DbgPrintEx` 混淆）

- 微软 Learn `format-specification-syntax-printf-and-wprintf-functions`（`Type Character` 表）与 ReactOS `streamout.c:485-489`（`FLAG_WIDECHAR`）确认：
  - 在 **`_vsnwprintf`（宽字符输出函数）** 中：
    - `%s` = **宽字符 UTF-16 串**（`wchar_t*` / `const uint16_t*`）；
    - `%S`（大写）= **窄字节串**（`char*`）；
    - `%ls` = **宽字符 UTF-16 串**（`l` 长度前缀）。
  - 对比本仓库 `DbgPrintEx` shim（`shims.c:4030` 起）是窄字符调试输出，`%s` 按窄字节处理且仅允许窄 ASCII 打印字符——**`_vsnwprintf` 不能照抄 `DbgPrintEx` 的 `%s` 语义**。
  - `c` 在宽输出函数中代表宽字符（`Type Character` 表 `c` 行），`C` 在宽输出函数中代表窄字符（本最小集不支持 `%C`）。
  - Windows x64 是 **LLP64**：`long` 是 **32 位**！所以 `%ld`/`%lu`/`%lx` 读取参数槽后仍须**截取低 32 位**，只有 `ll` / `I64`（以及 `%p`）读取完整 64 位槽值；`int`/`unsigned int`/`long`/`unsigned long` 的 varargs 参数在 x64 每个 8 字节槽传递，高位 32 位由调用方约定不保证有意义，读取时**必须掩码低 32 位**，不能直接用整个 64 位槽（否则负数 `%d` 或高位垃圾会输出错值）。ReactOS `va_arg_f`（`streamout.c:57-65`）也印证默认取 `int`/`unsigned int`，仅 `FLAG_INT64` 取 `__int64`。

### 2.4 Guest `va_list` ABI 模型（关键差异点）

- Windows x64 MSVC/Clang ABI 下 `va_list` 是 `char *`（指向 varargs 当前 8 字节槽的指针）。
- `_vsnwprintf(String, Count, Format, argList)` 调用 shim 时：
  - `RCX` = `String`（guest `uint16_t *`）；
  - `RDX` = `Count`（guest `size_t`，u64）；
  - `R8` = `Format`（guest `const uint16_t *`）；
  - **`R9` = `argList` 指针值本身**（即调用方 `va_start` 后指向第 1 个可变参数的 guest 地址）。
- 读取第 `k` 个可变参数（`k` 从 0 开始）：
  1. `argList != 0` 且 `argList <= UINT64_MAX - (k+1)*8`（地址回绕预检）；
  2. `range_accessible(guest, argList + k*8, 8, MEMORY_READ)` 为真且 `copy_from` 读满 8 字节成功；
  3. 累加已消费参数槽数 `arg_slots_used++`，若超过 `MAX_ARG_SLOTS`（建议 `16`）立即失败返回 `-1`。
- **严禁**使用 `DbgPrintEx` 里的 `windows_argument(guest, 3 + args_used, ...)` 去读 shim 自己的 guest 调用栈：那只适用于直接 `...` 的 `DbgPrintEx`，对第 4 参数是 `va_list` 指针的 `_vsnwprintf` 会读错位置（驱动里典型写法是包装函数 `MyLogW(fmt, ...) { va_start(ap, fmt); _vsnwprintf(buf, cch, fmt, ap); va_end(ap); }`，`ap` 指向 `MyLogW` 栈帧的 home/overflow 区，不在 `_vsnwprintf` 调用帧第 4 槽之后）。

## 3. 建议目标契约（提案 A —— 请 deepseek 审批或逐行修改）

下列表格中 **R（推荐）** 为提案 A 默认值；对存在来源分歧的项同时给出备选说明，lead 回复确认哪一行选哪个即可，获批后再单独提交生产实现。

### 3.1 常量上限（硬资源边界）

| 常量 | 建议值 | 含义 |
| --- | --- | --- |
| `MAX_CCH` | `1024` | `Count` 的最大允许宽字符数（同时是宿主临时缓冲容量，1024 个 u16 = 2 KiB） |
| `MAX_FMT_UNITS` | `1024` | 从 `Format` 消费的 UTF-16 code unit 总数上限（含 NUL 之前字符；超限未终止即失败） |
| `MAX_STR_UNITS` | `256` | 单个 `%s`/`%S`/`%ls` 参数允许扫描的最大源字符数（无 NUL 或越界即失败） |
| `MAX_ARG_SLOTS` | `16` | 最多消费的 varargs 参数槽数（`%%` 不消费槽；不支持 `*` 故宽度/精度不额外消费槽） |
| `MAX_FIELD_WIDTH` | `64` | 固定十进制字段宽度上限（`-`/`0` 标志可用；`*` 不支持） |

### 3.2 返回值、NUL 与 `String` 写入时机（采用“宿主缓冲暂存 + 一次性提交”）

| 场景 | 提案 A（R）行为 | 返回值（`int` / `RAX`） | 备选 / 说明 |
| --- | --- | --- | --- |
| 完整格式化长度 `L < Count`（且 `Count <= MAX_CCH`） | 写 `String[0..L-1]` 为输出，写 `String[L] = L'\0'`，一次提交 `L+1` 个 u16 | `L`（`>= 0`） | 与 ReactOS/Wine/MS 正文一致；返回 `int` 故 `RAX` 为 32 位符号扩展 |
| 完整格式化长度 `L >= Count`（`1 <= Count <= MAX_CCH`） | 写 `String[0..Count-1]` 为前 `Count` 个输出 u16，**不写 NUL**，一次提交恰好 `Count` 个 u16 | **`-1`**（`RAX = 0xFFFFFFFFFFFFFFFF`） | 与 ReactOS legacy、Wine ntdll、MS 正文一致；**区别于** C99 `vsnprintf` 返回所需长度 |
| `String` 目标写权限 | 只对**本次实际提交的字节区间**（`commit_units * 2` 字节，且 `commit_units <= Count`）做 `range_accessible(WRITE)` 检查 | 不可写则 `-1` 且不改 `String` | **不要求 `Count*2` 整个区间可写**（调用方 `Count` 常大于结果串长） |
| 格式/参数/源串/目标内存错误、未支持格式、`Count` 超限 | **不写入 `String` 的任何字节**（临时缓冲尚未提交） | `-1` | 与 ReactOS/Wine 流式“已写前缀保留”不同，属安全模型取舍，请 lead 明确确认接受原子不脏写 |
| 截断后的读取短路 | 一旦累计输出宽字符数达到 `min(Count, MAX_CCH)` 且 `Count <= MAX_CCH`（即第 `Count+1` 个非 NUL 宽字符即将产生，确认发生截断时）立即停止读 `Format` 与后续参数；也可直接停止于写满 `Count` 个字符时 | `-1` | 推荐：**写满 `Count` 个宽字符即停**（此时已满足“写满 Count 且未遇 NUL 前完成”即无法保证 `L < Count`，直接判截断返回 `-1` 最省 guest 读；`Count` 边界测试已覆盖） |

> 关于“写满 `Count` 即停”的边界精确说明：当输出计数达到 `Count` 时立即判定截断返回 `-1`（哪怕后面紧跟的恰好是格式串末尾 NUL，返回也是 `-1`、不写 NUL，而输出正好写满 `Count` 个字符）。这与 ReactOS/Wine 完全一致（两者在写第 `Count+1` 个字符失败时返回 `-1`，结果同样是 `-1` 且前 `Count` 字符内容相同），同时避免为了“看看后面是不是刚好结束”而多扫格式串/参数。实现逻辑因此极为简单：临时缓冲写满 `Count` 个字符即触发截断路径 → 提交这 `Count` 个 u16 → 返回 `-1`。

### 3.3 边缘参数与错误行为（请 lead 逐项拍板）

| 输入情况 | 提案 A（R） | 依据 / 备选 |
| --- | --- | --- |
| `Count == 0`（无论 `String` 是否为 NULL） | 不写任何 guest 内存，返回 **`-1`**（shim handler 正常返回 `0`，设 `*return_value = (uint64_t)(int64_t)-1`） | 避开 ReactOS/Wine/MS 表格在 `NULL+0` 计长上的分歧；**备选 B1**：`Format` 为非 NULL 可读空串 `L""` 时返回 `0` 否则 `-1`；**备选 B2**：支持 `String==NULL && Count==0` 计长模式（不推荐本轮做，会要求继续消费参数和格式串） |
| “负长度” `Count`：ABI 为 `size_t`（u64），负数传入即位模式 `(size_t)-1 = 0xFFFFFFFFFFFFFFFF` 等高位巨值 | 统一处理：`Count == 0` 或 `Count > MAX_CCH`（含所有负 `int` 强转 `size_t` 的巨值）→ 不写 `String`，返回 `-1` | **备选 B3**：区分 `Count` 是否 `> INT64_MAX`（负值位模式）与 `> MAX_CCH`，前者返回 `-1`，后者钳制写宽度到 `MAX_CCH` 返回 `-1`（会在 `Count` 很大时写 `MAX_CCH` 个字符）。推荐提案 A 全拒以杜绝大宽度写入 |
| `String == NULL`（且 `Count` 未落入上一行拒绝规则，即 `1 <= Count <= MAX_CCH`） | 返回 `-1`，不写任何内存 | 与 WDK `_Pre_notnull_` 和 MS Learn `buffer==NULL and count!=0 → -1` 一致 |
| `Format == NULL` 或格式串在 `MAX_FMT_UNITS` 内不可读/无 NUL | 返回 `-1`，`String` 不变 | 与 MS Learn `format == NULL → -1` 一致；格式串按 u16 **逐单元边解析边读**（每次先查 `range_accessible(2, READ)`），不预读整个 1024 单元区间 |
| `argList == NULL` 或某参数槽不可读 / 地址回绕 / 消费槽数 `> 16` | 返回 `-1`，`String` 不变（仅在实际消费到该参数时检查） | 注意：格式串为纯字面量（无转换符）时即使 `argList == NULL` 也**可正常成功**（CRT 不消费参数就不碰 `va_list`） |
| 字符串参数指针 `NULL`（`%s`/`%ls`）或源串不可读或 `MAX_STR_UNITS` 内无 NUL | 返回 `-1`，`String` 不变 | MS Learn 对 `%s` 编码/字符串错误返回 `-1`；注意 ReactOS `streamout.c:533-538` 对 NULL 字符串参数会替换为 `_nullstring`（`"(null)"` 文本）而非失败——本切片建议 fail-closed `-1` 而非打印 `"(null)"`，若 lead 希望对齐 ReactOS `(null)` 行为可单独指定 |
| 未知/未支持转换符（如 `%f %e %g %n %Z %wZ %C` 及未列入下表的其它字母）、孤立 `%` 结尾、`%l` 结尾、`%` 后格式未闭合、`*` 宽度或精度、`.` 精度、`+`/` `/`#` 标志、`h`/`I32`/`z` 前缀 | 一律返回 `-1`，`String` 不变 | 绝不把未支持格式当字面量伪造输出成功；不实现 `%n`（安全约束） |
| `errno` | **不写任何 guest `errno` 内存**（shim 不查找也不伪造 CRT TLS 状态） | 内核 `ntoskrnl` 契约不依赖 `errno`；ReactOS apitest 对 NTDLL 亦断言 `errno` 不变 |
| IRQL | 不额外限制（由 `windows_driver_context_valid` 保证 context IRQL 字段合法） | WDK `_vsnwprintf` 原型无 `_IRQL_requires_max_` 标注，纯栈上内存格式化不分配池 |

### 3.4 最小支持格式集合（明确白名单，其余一律 `-1`）

1. **普通输出**：`%%`（输出 `'%'`，不消费参数槽）；其它非 `%` 的 UTF-16 code unit 原样写入临时缓冲（按 `u16` 值原样保留，包括非 ASCII BMP；代理项 code unit 不做组合转换，与定宽 `wchar_t` 流模型一致）。
2. **标志与宽度**：可选 `-`（左对齐）、可选 `0`（零填充，仅用于整数且非 `-` 时），以及可选十进制固定宽度 `width`（`0 <= width <= 64`；前导 `0` 与宽度数字的解析规则同 C printf：先消费标志 `'0'`，后续连续数字解析为 width，width 数字解析过程中一旦超过 `64` 立即失败返回 `-1`，不做无界整数累加）。不支持 `+`、空格、`#`、`*`、`.`。
3. **整数转换与长度修饰符**（`conv` ∈ `d`, `i`, `u`, `x`, `X`，可选 `o` 本切片不支持以保持最小）：
   - 无修饰 / 单 `l`（`%ld` 等）：取参数槽**低 32 位**；`d/i` 解释为 `(int32_t)`，`u/x/X` 解释为 `(uint32_t)`（LLP64 下 `long` 同为 32 位）。
   - `ll` 或 `I64`（`%lld`/`%llu`/`%llx`/`%llX`/`%I64d`/`%I64u`/`%I64x`/`%I64X`）：取参数槽完整 64 位（`d`/`i` 解释为 `(int64_t)`，注意 `-INT64_MIN` 须用无符号运算避免 C UB）。
   - 十进制/十六进制格式不使用 locale 分组，无前缀（不支持 `#`）。
4. **`%p`**（**可选纳入**，外观已由源码查证）：ReactOS `streamout.c:592-598` 对 `%p` 设置 `precision = 2 * sizeof(void*)`（x64 为 16 位数字精度零填充）、`FLAG_INTPTR` 并落入大写 `digits_u` 十六进制分支（无 `#` 时**无 `0x` 前缀**）；Wine `printf.h:454-465` 同样 `Format='X'`、`PadZero=TRUE`、`Precision = 2*sizeof(void*)`（**16 位大写十六进制、无 `0x`**）。故裸 `%p` 外观为 **16 个大写十六进制字符（补零、无 `0x`）**，如 `0000000000001234`。若纳入最小集，仅允许裸 `%p`（不允许 `%lp`/`%llp`），读完整 64 位参数槽。
5. **字符**：裸 `%c`（无长度修饰）：取参数槽低 16 位作为 `u16` 宽字符输出（MS `wprintf` 的 `%c` 为宽字符）；不支持 `%C`。
6. **字符串**：
   - `%s` 与 `%ls`：参数槽为 guest `const uint16_t *`（宽字符串），逐 u16 读取（每次先查 `2` 字节可读再 `copy_from`）到 `L'\0'` 或 `MAX_STR_UNITS` 上限，原样复制 u16。
   - `%S`：参数槽为 guest `const char *`（窄字节串），逐字节读取到 `'\0'` 或 `MAX_STR_UNITS` 上限；每个非零字节 `b` 零扩展为 `u16`（`0x00XX`）。**明确限制：零扩展是无 locale/代码页模型的近似**——对 ASCII（`< 0x80`）精确；对 `>= 0x80` 的字节不做系统 ANSI 代码页/多字节转换（真实 MSVCRT 在 `wprintf` `%S` 走当前 locale `mbtowc`，内核 ntoskrnl CRT 行为亦未在本轮实测——列为已知模型边界与未验证项，请 lead 确认是否接受零扩展，或最小集先只支持 `%s`/`%ls` 宽串而不支持 `%S`）。**推荐提案 A 最小集先只含 `%s`/`%ls`（宽串）**，`%S` 作为可选扩展等代码页语义确认后再加，这样连 `mbtowc`/代码页近似都不引入！（Host/OS 负测试“不可读参数”可用宽串 `%s` 指针不可读来覆盖。）

> **最终推荐最小格式白名单（提案 A）**收敛为：
> `%%`、`%c`、`%s`、`%ls`、`%d`、`%i`、`%u`、`%x`、`%X`（整数带可选无/`l`/`ll`/`I64` 修饰），可选标志仅 `-`、`0` 与 `width <= 64`，不支持精度与 `*`。
> 该集合已覆盖驱动最常见的状态码/整数/计数/版本/名字拼接场景，并避免浮点、locale 代码页、`%n`、`%Z` 结构体和 `va_list` 变宽参数的歧义。
> 可选附加项（外观与代码页已说明，lead 可直接勾选是否并入首批）：
> - `%p`：外观已核实为 16 位大写零填充十六进制、无 `0x`（实现简单，建议一并纳入）；
> - `%S`：窄串，若纳入仅建议按“ASCII 原样、>=0x80 零扩展”近似并显式标注非完整 codepage（或暂不加）。

## 4. 安全与原子性设计细节

- **整数溢出防护**：所有 guest 地址相加前检查 `base <= UINT64_MAX - delta`；`commit_bytes` 因 `Count <= MAX_CCH`（1024）最大为 `2048` 字节，`commit_units` 最大 `1024`，不会溢出 `uint32_t`/`uint64_t`。
- **目标写权限按实际提交量检查**：一次性提交前调用 `range_accessible(guest, String, commit_units * 2, MEMORY_WRITE)`（同时要求 `String != 0`），再调用一次 `driver_compat_x64_guest_copy_to` 写入；写入失败则 shim handler 返回 `-1` 走 hostcall 拒绝（此时属于模型内部不可恢复的 `copy_to` 异常，正常已做预检不会走到）。
- **正常返回 `-1` 不是 guest fault（极重要）**：`_vsnwprintf` 返回 `-1` 是合法的 C 返回值，因此参数/格式/截断类拒绝**必须由 shim handler 返回 `0` 并设 `*return_value = (uint64_t)(int64_t)-1`**（或在 `int` 语义下确认 shim dispatch 对 `RAX` 的写回宽度：`invoke_shim` 把 `uint64_t return_value` 写回 `RAX`，guest `call _vsnwprintf` 后按 `int` 读 `EAX`，故 `RAX = 0xFFFFFFFFFFFFFFFF` 与 `RAX = 0x00000000FFFFFFFF` 在 `EAX` 都是 `-1`；统一写 `0xFFFFFFFFFFFFFFFF` 最干净）。**不能**像 VOID `RtlInitAnsiString` 那样对普通 `-1` 契约返回 handler `-1` 去触发 `HOSTCALL_REJECTED` guest fault。
- **宿主栈占用**：`uint16_t tmp[MAX_CCH]`（2 KiB）+ 少量局部变量，远小于现有 shim 栈帧使用习惯；不调用宿主 libc `vswprintf`/`vsnprintf`（宿主 wchar_t/locale/va_list 与 guest 均不同，绝不能用宿主机 CRT 代算）。格式化循环、整数除 10/16 转字符串、宽度填充全部用本 shim 内的纯 C 整数代码（可参考 `dbg_format_unsigned` 的整数转换方式，但输出到 `u16` 缓冲）。

## 5. 获批实现后的测试与证据计划（本轮仅设计，未执行以下测试）

### 5.1 Host 模型测试（`tests/windows_vsnwprintf_host_test.c`，非 OS 证据）

使用 guest 内显式构造的 **x64 varargs 槽数组**（`uint64_t slots[]` 放在 guest 可读写内存，`argList = slots_guest_addr`），每个槽 8 字节：

- 正路径：
  1. 纯字面量 + `%%`（`argList = 0` 也成功，证明不消费参数不碰 `va_list`）；
  2. `%d %i %u %x %X` 含负数 `(-1, INT32_MIN, INT32_MAX)`、高位带垃圾的槽（如槽 `0xDEADBEEF0000002AU` 对 `%d` 应输出 `42` 而非把高位算入）验证低 32 位掩码；
  3. `%lld %I64d %I64x` 64 位参数（`0x1122334455667788`、`-1`、`INT64_MIN`）验证 64 位未截断；
  4. `%ld` 验证 LLP64 32 位 `long`；
  5. `%c %s %ls` 混合中文/非 ASCII BMP u16 字面与宽串参数（在 C 源里用显式 `uint16_t` 数组，不依赖 host `L""` 宽度）；
  6. 字段宽度 `-`、`0`、`width`（含 width=0、width=64）与边界 `Count = L+1`（NUL 在 `buf[L]`）/`Count = L`（满 `L` 个字符、无 NUL、返回 `-1`）/`Count = L+10`。
- 截断与 `Count` 边界：
  - 截断发生在字面量中间、`%s` 参数中间、`%0Nd` 填充中间；截断返回 `-1` 且目标 `buf[0..Count-1]` 恰为前 `Count` 个 u16、`buf[Count]` 保持调用前哨兵不变（验证未多写 NUL/未越界写）；
  - `Count == 0`：目标缓冲 16 字节（含前哨）全不变，按批准契约断言返回值；
  - `Count = (size_t)-1`、`(size_t)-100`（负长度位模式）与 `Count = MAX_CCH + 1`：按批准表断言返回 `-1` 且目标不变（或 B3 选项断言钳制长度）；
  - 消费参数槽数恰好 `16` 成功、第 `17` 个转换需要第 `17` 个槽时返回 `-1`。
- 负路径（全部验证目标 `String` 缓冲区逐字节未变）：
  - `String == NULL`（`Count != 0`）、`Format == NULL`；
  - 不可读 `Format`（完全不可读地址、以及格式串中途跨只读/不可读洞页且前面无 NUL）；
  - `argList == NULL` 但格式串有 `%d`（拒绝 `-1`），`argList` 指向不可读页或槽跨不可读页；
  - `%s` 字符串参数指针为 `NULL`、指向不可读地址、或在 `MAX_STR_UNITS` 内无 NUL；
  - 未知格式 `%q`、`%f`、`%n`、`%Z`、`%S`（若未纳入）、`%*`、`%.*s`、`%p`（若未纳入）、孤立 `%`、`%l` 结尾；
  - 部分目标页不可写但短结果落在可写前缀内 → **成功**；结果需要写入不可写尾部 → 返回 `-1` 且目标可写前缀也不脏写（原子提交验证）。

### 5.2 OS QEMU 证据（自研 fixture `.sys` + Ring 3 IOCTL 客户端）

- 自研非微软 `.sys` 通过 `llvm-dlltool` 生成本地导入库导入 `_vsnwprintf`（以及 `IoCreateDevice`/`IoDeleteDevice`/`IofCompleteRequest` 等，fixture 带 `g_anchor_ptr` 绝对重定位确保 `.reloc` 存在，编译 `-mno-sse -mno-sse2`）。fixture 内提供变参包装函数（使用 guest 编译器原生 `__builtin_va_start` 生成真实 MSVC x64 `va_list`）调用 `_vsnwprintf`——**直接验证真实 guest `va_list` 指针 ABI**，而不是只测合成槽数组。
- 正路径：
  - `DriverEntry` 执行真实变参调用自检（整数、64 位 `ll`/`I64`、宽串、截断返回 `-1` 且 `Count` 位置后哨兵不变、`Count==0`、未知格式返回 `-1`）；
  - IOCTL 回调中调用 `_vsnwprintf` 生成宽字符串，写入 METHOD_BUFFERED 系统缓冲回传 Ring 3 客户端，客户端逐 u16 核对内容与长度；
  - 走完整 STOP → `DriverUnload` → `orderly stop completed` → `exit status = 0` → 重启 `started manifest` → 重启后 IOCTL 再 PASS → 系统 `M9-OK`/`M10`。
- OS 负输入证据方式说明（与 VOID 函数不同）：
  - 因为 `_vsnwprintf` 对错误输入按契约**返回 `-1`（正常 `RAX` 返回）而不是触发异常**，OS 测试由 fixture 对多组负输入（不可读 `Format`、不可读 `argList` 槽、不可读 `%s` 宽串参数、未知 `%q`/`%f`、负长度位模式 `Count`、`Count==0`）逐一调用并把“返回值 + 目标缓冲是否未被改脏”编码进 IOCTL 输出，由 Ring 3 客户端独立断言全部符合预期后才打印 PASS。这比故意让驱动崩溃更能证明“负输入返回 `-1` 且无副作用”的 CRT 契约在 OS 内真实成立。
  - 若 lead 另要求“hostcall 拒绝 → `guest fault = 7`”的 OS 故障门禁（例如测试 `String` 指针在提交时预检后仍不可写之类的模型内部错误，或可选把“不可读参数”设为 hostcall 拒绝策略——但那会改变 `_vsnwprintf` 的 C 契约，不推荐），可在获批时指定。

### 5.3 交叉回归与导入扫描（与运行证据分开）

- Host 全量 `scripts/test-windows-driver-compat-host.ps1`（确认现有 DBT/shim 测试不回归）。
- 真实 Microsoft `Null.sys` 与 `volume.sys` OS QEMU 生命周期回归（使用稳定 `-KernelImage`）。
- 静态导入扫描 `audit-windows-real-driver-gaps.py`：更新 `driver-import-scan-after-vsnwprintf.json`（或实际提交轮次命名），单独标注“仅静态导入覆盖、非运行证据”，统计 `_vsnwprintf`（原 172）移出缺失榜后是否带来 `ntoskrnl_only_zero_missing_drivers` 名单变化，且不声称任何新增驱动已在 OS 内跑通。

## 6. 已知风险与明确未验证项

1. **未在真实 Windows / PDB 上做二进制级动态实测**：受硬约束（不使用 Windows VM / 宿主机内核代跑）限制，本文契约来自 WDK 头/`ntstrsafe.h` 内联调用方、MS Learn 官方文档正文、ReactOS 源码与 Wine 源码交叉验证；`10.0.26100.9974` 目标 PDB 继续保持 `UNVERIFIED`。`ntoskrnl` 实际二进制内部是否在某些边缘（如 `count==0`）与 ReactOS legacy 源码完全相同，属于**未验证项**，故采用提案 A 明确保守边界而不声称完美 CRT 兼容。
2. **窄转宽代码页**：提案 A 最小集不含 `%S`，避免 `mbtowc`/locale 近似；若 lead 要求加入 `%S` 并选零扩展，则非 ASCII（`>=0x80`）转换明确标注为非完整 ANSI codepage 语义。
3. **截断时已写内容**：ReactOS/Wine 流式保留已写前缀，提案 A 在格式/参数错误时保留原目标不变（原子不脏写），截断时提交前 `Count` 个宽字符且不加 NUL。两者截断时的 `String[0..Count-1]` 内容一致、返回值一致；仅“非截断类错误（如第 3 个参数不可读）时已写的前 2 段是否留在 `String`”不同——提案 A 不留半成品更安全，需 lead 明确确认。
4. **不实现项**：浮点、`%n`、`%Z`/`%wZ`（`ANSI_STRING`/`UNICODE_STRING` 结构体指针，驱动虽常用但涉及结构体校验与额外模型，可后续独立切片评估）、locale/多字节精确转换、`errno` 设置、用户态 MSVCRT/UCRT `_vsnwprintf`（`.exe` 路线继续走 Wine+WoW64，不在本内核 shim 职责内重复实现）。

## 7. 证据来源与可复核哈希

本机 WDK 头文件（`C:\Users\scree\Desktop\os-kimi-win-r2\build\wdk-cache\wdk-10.0.26100.6584\`）：
- `km/wdm.h`、`km/crt/stdio.h`、`km/crt/wchar.h`、`km/crt/crtdefs.h`、`km/ntstrsafe.h`（行号见上文）。

上游源码固定 commit（通过 GitHub commits API 查询该文件最近提交 commit）与下载快照 SHA-256：
- ReactOS `sdk/lib/crt/printf/_sxprintf.c`（commit `b707be90a193b12e84c219d121662adc21b15827`，文件 SHA-256 `8180107c206373a444b9fd5aa9ce3495958793550c3c5a94e3602fa09d741264`）
- ReactOS `sdk/lib/crt/printf/_vsnwprintf.c`（SHA-256 `5281f3f71ddd6acdd5ef2ed33cd0bc9718684cf7df159ca8c424d0e5c84a6b36`）
- ReactOS `modules/rostests/apitests/crt/_vsnwprintf.c`（SHA-256 `5e957407b2daf42bdc3394ac2a6d08bedf5774ef1c6a251a65e1d03c23414822`）
- ReactOS `sdk/lib/crt/printf/streamout.c`（SHA-256 `a0e3fa34eefbed825b38e10edd8dc5d2b92a33bb839211742781fb7af5b52463`）
- Wine `dlls/ntdll/printf.c`（commit `607a38246b2690014fb5cf36bca8818119742e54`，文件 SHA-256 `1ca816eaa8e449331a48c0bfdc0828be8cf42387049fa30c78bff1f3b6cbc6d7`）
- Wine `dlls/ntdll/printf.h`（文件 SHA-256 `10c9de458ecf490e923efe777fca26e676a7c70cb43f465ea0a598e695be87e6`）
- 官方文档 HTML 快照（抓取日期 2026-12-25，页面 `ms.date=2023-06-27`）：`https://learn.microsoft.com/en-us/cpp/c-runtime-library/reference/vsnprintf-vsnprintf-vsnprintf-l-vsnwprintf-vsnwprintf-l`（SHA-256 `966dde875fabb60dda36e6e5d447406ee90c1a34c751bd896d23f501f265e744`）
- 官方格式说明文档：`https://learn.microsoft.com/en-us/cpp/c-runtime-library/format-specification-syntax-printf-and-wprintf-functions`

另附关键行原文摘录于 `docs/evidence/windows-vsnwprintf-design/upstream-excerpts.txt`，便于不联网复核。
