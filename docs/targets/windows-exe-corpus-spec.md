# `.exe` 方向 Windows 应用兼容测试语料与行为规格（供 Wine + WoW64 路线）

> 路线边界（交接 7.1）：`.exe` 走 **Wine + WoW64**，由 Wine 提供 Win32/NT 用户态 API；本语料只是**测试应用程序**，不包含任何 Win32/NT shim、不实现 PE32 加载器，也不要求 OS 原生 kernel32。
> **当前状态**：已在宿主机交叉编译并完成静态 PE/导入校验与两遍确定性哈希验证；**未在 OS 内运行，未在宿主机 Windows 执行**，不能写成 Wine 或 Windows API 已通过。

## 1. 目录与文件

- 机器可读规格单一数据源：`tests/win32_compat_corpus/spec.json`（覆盖目标范围、前置原语、输出协议、各套件 DLL/必需导入符号、严格断言说明与参数化模式）。
- 测试源码与资源：`tests/win32_compat_corpus/`（`common.h`、`freestanding_mem.c`、8 个功能 `.c` 文件、`corpus_dialog.rc`）。
- 交叉编译 + 纯 Python 静态校验脚本：`scripts/build-windows-exe-corpus.py`；PowerShell 封装 `scripts/test-windows-exe-corpus-static.ps1`。
- 本轮静态验证证据（文本 JSON/Markdown）：`docs/evidence/windows-exe-corpus-round2/`。

## 2. 构建与静态验证命令

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-exe-corpus-static.ps1 `
  -OutputDirectory 'build/windows-exe-corpus' `
  -ExportDir 'docs/evidence/windows-exe-corpus-round2'
```

构建产物位置（gitignored，不进 git）：`build/windows-exe-corpus/pass1/<name>.exe`（`pass2/` 为第二次独立编译副本，仅用于哈希一致性核对）。将产物交给本地团队时，按 `build-manifest.json` 中的 `sha256` 核对即可。

### 交叉编译与链接技术细节（可复现要点）

- 工具链：LLVM clang 23.1.6（`--target=i686-w64-windows-gnu` 和 `x86_64-w64-windows-gnu`），MinGW-w64 用户态头文件（`C:\mingw64\x86_64-w64-mingw32\include`），GNU binutils `dlltool` 2.44 + `windres`，LLVM `llvm-dlltool`、`lld-link`。
- 无 CRT：每个程序入口为 `corpus_entry`，链接 `-entry:corpus_entry -nodefaultlib -timestamp:0`。`freestanding_mem.c` 提供 `memcpy`/`memmove`/`memset` 三个内存原语满足编译器生成的库调用；构建器断言 `freestanding_mem.o` 无任何未定义符号。
- 32 位导入库的正确生成方式（实测坑，供团队以后编 i386 测试 PE 复用）：
  - 从 `.o` 的 `U __imp_...` 未定义符号自动提取 `Func@N` 写入 `.def`（参数栈字节数 `N` 直接来自编译器符号，不靠手数），用 GNU `dlltool -m i386 -f "--32" -k` 生成导入库：链接器得到 `__imp__Func@N` 符号，而 PE `.idata` 中的导入名字是**干净的 `Func`**。
  - `x86` `lld-link` 必须加 `-safeseh:no`（GNU 汇编桩未声明 SafeSEH 表；普通 Wine 运行不需要 SafeSEH）。
  - 64 位用 `llvm-dlltool -m i386:x86-64` 配纯函数名 `.def`。
  - 非 fixed 变体显式加 `-dynamicbase`（lld-link 对 i386 默认 `/fixed`）。
- **纯 Python PE 静态验证器直接解析 `.idata` 原始字节**核对导入字符串（不是只看 `llvm-readobj` 显示格式），保证：
  - 所有导入名字匹配 `^[A-Za-z][A-Za-z0-9_]*$`（无 `@N` 后缀、无前导 `_`、无意外 ordinal 导入）——否则到 Wine 按名字解析 `KERNEL32` 导出时会失败；
  - 导入 DLL 集合与 `spec.json` 完全相等，必需导入符号全部存在；
  - 每个 `.sys`/`.exe` 测试程序没有任何 `MSVCRT`/`UCRT` 隐式依赖。

## 3. 产物清单、期望标记与 SHA-256（19 个 PE）

注意：每个二进制打印的套件名是它源码里的 `suite_name`，**不一定等于二进制文件名**（例如 `win32_console_file_fixed32.exe` 打印的是 `CORPUS SUITE PASS win32_console_file`）。下表给出了唯一正确对应关系，验收脚本请按“期望行字符串”匹配：

| 二进制名（`build/windows-exe-corpus/pass1/` 下） | 期望完整 PASS 行（精确整行） | SHA-256 |
|---|---|---|
| `win32_console_file_x86.exe` | `CORPUS SUITE PASS win32_console_file` | `e91c1215c1ef70ba76ca08b1ca487fdeb17d9e51f7cb45cad9237754d3e82d1e` |
| `win32_console_file_x64.exe` | `CORPUS SUITE PASS win32_console_file` | `a092f1ba05ead399b4d4e2390b594a282a576affe59c7f006cfbe269aaafceb3` |
| `win32_console_file_fixed32.exe` | `CORPUS SUITE PASS win32_console_file` | `9afbc8647912593ef605a4212ea3f3c79dec1666a65bab622ce5f051554c7fea` |
| `win32_sync_thread_tls_x86.exe` | `CORPUS SUITE PASS win32_sync_thread_tls` | `0b8f3e427ffe19126a245825d40294906a9a0271ef85432cef43fd3c0fb8155d` |
| `win32_sync_thread_tls_x64.exe` | `CORPUS SUITE PASS win32_sync_thread_tls` | `5f925bcc2d80931e44ae6631e144f0e26f8475a1ed19d5cbcb415fdbdf046d6d` |
| `win32_registry_x86.exe` | `CORPUS SUITE PASS win32_registry` | `b9eae7b4a07bb9d9f55d2ea486bc083c4e36361dab8b783aa7590baf0bcdf082` |
| `win32_registry_x64.exe` | `CORPUS SUITE PASS win32_registry` | `32d0dcc6503d5854fca5441d583d94858ee9fcad7cdeb62838019c241c031371` |
| `win32_com_ole_x86.exe` | `CORPUS SUITE PASS win32_com_ole` | `5edba8fb8c00b2b7caad990322774973536ad79b463c1edcbff4e7449edf7480` |
| `win32_com_ole_x64.exe` | `CORPUS SUITE PASS win32_com_ole` | `e98c8c6cb2f33699ca5ba4a8beb9745f2d92667cbfc197f13624361401948858` |
| `win32_shell_x86.exe` | `CORPUS SUITE PASS win32_shell` | `1cf78856f143332cf002d369b76f25bd76174b66fb55fd2a7e3cac9c324f4c53` |
| `win32_shell_x64.exe` | `CORPUS SUITE PASS win32_shell` | `42e2c159770a46b06afb7770c400b5c4bf1ec7be1f5775d1ab3b21e537ee84ff` |
| `win32_gui_dialog_x86.exe` | `CORPUS SUITE PASS win32_gui_dialog` | `9c346b6a283cb12fb7c02dfc046f8c99284bfd5bc53bc7f2d0c4fe2540073b92` |
| `win32_gui_dialog_x64.exe` | `CORPUS SUITE PASS win32_gui_dialog` | `91e8a6c4ef72f008106b25e242c961d134bb59aca02a197f255863901f499515` |
| `win32_gui_dialog_gui_x86.exe` | `CORPUS SUITE PASS win32_gui_dialog` | `01dc4b2c1d992b79dc85e1fa5b2d368ded750f0f08e1114c4f6b9730122579bd` |
| `win32_gui_dialog_gui_x64.exe` | `CORPUS SUITE PASS win32_gui_dialog` | `660d8270d5ee2451566ac25da790fcc55ab4e199092fe1537d480a7eddac43aa` |
| `win32_installer_primitives_x86.exe` | `CORPUS SUITE PASS win32_installer_primitives` | `49e54ca1a682fa02577da0f59360760a95149bad14791a2f07699124f79391bc` |
| `win32_installer_primitives_x64.exe` | `CORPUS SUITE PASS win32_installer_primitives` | `23a845a87fba57f25ba6aa39edf1c21b744284fd95b801ebe056d59ac80b3d53` |
| `win32_service_scm_x86.exe` | `CORPUS SUITE PASS win32_service_scm` | `613e9eee52e7c8d0406bbdf59af496e47745cbd0a3fde32959097014d0bea0ba` |
| `win32_service_scm_x64.exe` | `CORPUS SUITE PASS win32_service_scm` | `c89cbfc566be435158066fdc5c387da6b6a51b68f89ef01df0cc76b01d428361` |

验收规则：
- **每个进程退出码必须为 `0`**，且 stdout（由 runner 重定向到串口或串口可见日志）出现对应的期望 `CORPUS SUITE PASS ...` 行。
- 所有 `CORPUS PASS <tag>` 子项行也会打印；任一失败子项会打印 `CORPUS FAIL <tag>` 且进程 `ExitProcess(1)`。
- **失败/拒绝模式**：`CORPUS FAIL `、`CORPUS SUITE FAIL `、非零退出码、单个测试超过 60 秒未完成、Windows/Wine 崩溃弹窗标题（`Wine` 崩溃对话框或致命错误框）。
- `_x86` 结尾二进制必须走 Wine 的 32 位 WoW64 路径（i386 PE32）；`_x64` 结尾走 64 位 Wine PE32+。`win32_console_file_fixed32.exe` 是 i386 PE32、`ImageBase=0x400000`、`IMAGE_FILE_RELOCS_STRIPPED` 置位、重定位目录 RVA/Size 为 `0/0`、`DYNAMIC_BASE` 关闭——与 SteamSetup 的固定基址无重定位属性一致，专门检验 Wine/WoW64 loader 在固定 `0x400000` 装载原文件镜像的能力。

## 4. 各套件严格断言摘要与边界

完整逐条英文/结构化说明见 `tests/win32_compat_corpus/spec.json` 各套件的 `strict_summary`。中文要点：

1. **控制台 / 文件 / 内存 / 编码（`win32_console_file`）**：`GetVersion` major 在 `{5,6,10}`（不强绑具体小版本，因为 manifest 会影响版本返回）；进程堆零初始化分配释放；`VirtualAlloc/VirtualQuery/VirtualFree` 分配粒度对齐与释放后 `MEM_FREE`；UTF-8 中文与 `0xFF` 非法序列拒绝（错误时 `GetLastError` 数值只作诊断，不硬卡）；`%TEMP%` 文件完整读写 32 字节/查找/flush/close/delete 与删除后打开报 `ERROR_FILE_NOT_FOUND(2)`；临时目录创建、目录属性位、删除及删除后 `INVALID_FILE_ATTRIBUTES`（LastError 允许 `2` 或 `3`）。
2. **同步 / 线程 / TLS（`win32_sync_thread_tls`）**：按 PID 唯一命名互斥体的第二次打开返回 `ERROR_ALREADY_EXISTS(183)`；手动重置事件保持信号 vs 自动重置事件消费语义（未置信号 0 超时返回 `WAIT_TIMEOUT`）；`CreateThread` 子线程内修改 TLS 不影响主线程 TLS（验证真实每线程隔离，而非进程全局表）、线程退出码 `42`；临界区同线程递归 `TryEnter`；QPC 频率非零且单调不减。所有等待都有毫秒超时（最长 10 秒），不会无限挂死。
3. **注册表与 WOW64 视图（`win32_registry`）**：在 `HKCU\Software\OSWinCorpusTest<pid>` 写读 `REG_DWORD` 与 `REG_SZ`（含类型、字节数和字符串精确比对）、越界枚举 `ERROR_NO_MORE_ITEMS(259)`、缺失值 `ERROR_FILE_NOT_FOUND(2)`、关句柄与删除键清理均返回 `ERROR_SUCCESS(0)`。以 `KEY_QUERY_VALUE|KEY_WOW64_32KEY`（不要求管理员权限）读 `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion` 的 `CurrentVersion` 字符串。32 位进程默认视图与 `KEY_WOW64_64KEY` 高级差异不在本套件首测硬卡，后续可扩展切片。
4. **COM / OLE（`win32_com_ole`）**：`OleInitialize(NULL)` 接受 `S_OK` 或 `S_FALSE`（按 MSDN 配对一次 `OleUninitialize`）；`CoCreateInstance` 激活内置进程内 COM 类 `CLSID_ShellLink`（不依赖外部 COM 服务器注册新组件）；`IShellLinkW` vtable `SetPath` 返回 `S_OK`、`GetPath(SLGP_RAWPATH)` 非空、`QueryInterface(IID_IShellLinkW)` 成功、两次 `Release`（不强卡具体引用计数字面值）；`CoTaskMemAlloc/Free` 往返。
5. **Shell（`win32_shell`）**：`SHGetSpecialFolderLocation(CSIDL_PROGRAM_FILES)` + `SHGetPathFromIDListW` 路径非空并用 `CoTaskMemFree` 释放 PIDL；真实存在文件的 `SHGetFileInfoW(SHGFI_DISPLAYNAME)` 成功；不存在路径的 `SHGFI_ATTRIBUTES` 返回 `FALSE`；对不存在 `.exe` 调 `ShellExecuteW` 返回 `<= 32` 的错误值（不会启动任何子进程）。
6. **GUI / 对话框 / 消息（`win32_gui_dialog`）**：
   - 默认模式（无参数）**不需要人工点击**：`DialogBoxParamW` 加载资源 `101`（`#32770` 标准对话框），在 `WM_INITDIALOG` 内校验 `lParam=0x1234`、控件 `1001` 存在、初始文本精确为 `OS_WIN_CORPUS_DIALOG_BODY`，再通过 `SetDlgItemTextW` 改为 `OS_WIN_CORPUS_DIALOG_UPDATED` 并读回确认，最后 `EndDialog(hDlg, 0x77)`，外层断言 `DialogBoxParamW` 返回 `0x77`——直接验证对话框资源装载、模板控件创建、对话框过程参数传递和 `EndDialog` 返回值链路，而不是只检查“有一个窗口”。
   - 自定义 `WNDCLASS`/`CreateWindowExW`/`GetWindowTextW`/`SetWindowTextW` 标题精确读回、`SendMessageW(WM_USER+1)` 同步返回自定义 `0xCAFE`、先 `PostMessageW` 再 `GetMessageW`（消息已入队，非阻塞）确认消息队列、`DestroyWindow` 后 `IsWindow==0` 与 `UnregisterClassW`。
   - **可视化验收模式（`-HoldWindow`）**：命令行带 `-HoldWindow` 时，窗口显示标题 `OS Corpus Renamed`，`WM_PAINT` 中通过 `BeginPaint`/`DrawTextW`/`EndPaint` 绘制 `OS_WIN_CORPUS_CUSTOM_CLIENT`，调用 `ShowWindow(SW_SHOWNA)`/`UpdateWindow` 并保持约 3 秒后正常关闭。本地团队在窗口保持期间抓 QMP 截图（建议循环抓 3–5 张避免错过 3 秒窗口期），判定标准：标题栏为 `OS Corpus Renamed` **且**客户区可见 `OS_WIN_CORPUS_CUSTOM_CLIENT` 文本，**不是空外框，也不是 NSIS Error / Wine 崩溃弹窗**。3 秒只是短时窗口，若 OS 下帧率低导致截图错过，可在复测时把保持秒数作为测试参数调大（当前代码常量 3000 ms）。
   - 子系统为 `windows (GUI)` 的两个变体（`_gui_x86`、`_gui_x64`）在运行时依赖 runner 用管道重定向其标准输出句柄（`CreateProcessW` 重定向后 GUI 进程同样能从 `GetStdHandle(STD_OUTPUT_HANDLE)` 拿到 stdout）。若直接裸启 GUI 进程没有 stdout，仍可用退出码 + 截图方式验收。
7. **安装器通用原语（`win32_installer_primitives`）**：命令行 `/S`、`/D=` 解析辅助函数；IN 文件 `WritePrivateProfileStringW`/`GetPrivateProfileStringW` 读写（`'C:\Test\Steam'` 长度 13 精确往返、默认值 `'DEFAULT_OK'` 长度 10）；`CopyFileW`（`bFailIfExists=TRUE` 重名返回 `ERROR_FILE_EXISTS(80)` 或 `ERROR_ALREADY_EXISTS(183)`）、`MoveFileExW` 覆盖移动、`SetFileAttributesW` 只读设置/观察/恢复、`ExpandEnvironmentStringsW`、SteamSetup 直接 import 的旧式 `GetDiskFreeSpaceW` 计数一致性。退出前清理临时文件。
   - 参数诊断标记：`print_u32` 输出格式是 `<label>=<十进制数>\n`，即 `installer.diag.live_cmdline_has_slash_s=0` 或 `=1`。本地团队可以额外做两组参数测试：默认无参数运行期望诊断行 `installer.diag.live_cmdline_has_slash_s=0`；命令行带 `/S` 运行期望 `=1`（两种情况下套件本身都应当 `SUITE PASS` 且退出码 `0`，因为测试内只硬性断言字面量解析器）。
8. **服务 / SCM（`win32_service_scm`）**：只用最小 `SC_MANAGER_CONNECT` 权限（不要求管理员）连接 SCM；查询绝对不存在的虚构服务名返回 `NULL` 且 `GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST(1060)`；`EnumServicesStatusW` 传 0 大小空缓冲返回 `FALSE` 与 `ERROR_MORE_DATA(234)`（同时打印 `service.diag.enum_services_zero_buffer_bytes_needed=<N>` 诊断）；最后 `CloseServiceHandle`。**测试从不创建、修改或启动任何真实服务**，无副作用。前置条件：Wine 前缀的 `services.exe`/SCM 服务后端已启动；若 `OpenSCManagerW` 失败会打印诊断行 `service.diag.open_scmanager_lasterror=<code>`，便于团队区分是 `services.exe` 未运行还是 SCM 行为问题。

## 5. 与 W3/WoW64 本地团队的协作与错误归因

- **先跑前置检查，再跑语料**：建议在 OS 内的测试引导脚本里先单独检查 Linux 层前置原语（wineserver socket 连接、`SCM_RIGHTS` fd 传递、`sendmsg`、Wine 所需的 `mmap`/tmpfs、`dosdevices/c:`/`z:` 的 symlink/readlink 支持等）。当前团队正在修 `symlink/symlinkat/readlink` 与 `dosdevices/c:`、`z:`——在这些前置项通过前，语料运行失败属于**启动/环境前置失败**。
- **推荐失败归因分类（写进本地 Wine 测试报告）**：
  - `PREREQ_LINUX_FAIL`：进程未能进入 Wine 或被 Linux 系统调用阻塞（如 `symlinkat`/`readlink` 不支持、`SCM_RIGHTS` 失败、socket errno 错误、tmpfs `mmap` 失败）——属于本地 G3/W3 阻塞，不算 Windows API 缺陷；
  - `WINE_MODULE_IMPORT_FAIL`：进程启动即报 PE import 无法解析（例如缺 `USER32.dll` 某导出或 `ADVAPI32.dll` 导出）——属于 Wine 模块 staging/导出覆盖问题；可用静态 PE 导入表直接比对 Wine 模块导出表提前定位；
  - `CORPUS_FAIL_API_BEHAVIOR`：进程已运行到入口并打印 `CORPUS FAIL <tag>` 或返回非零退出码——这才是具体 Win32 API/语义行为差异，此时附带对应的 `CORPUS FAIL` tag 和诊断数值行（`label=value`）反馈给 Wine 团队；
  - `VISUAL_CONTENT_FAIL`：`-HoldWindow` 串口断言全过但 QMP 截图不满足标题/客户区文本标准——属于 Wine 显示驱动/窗口绘制/字体呈现路径问题，要区分开“Win32 消息逻辑已过”和“显示后端未渲染”。
- **与 SteamSetup 验收的衔接**：本语料全部通过后，只说明这些通用 Win32/COM/Shell/注册表/服务原语在 OS 内的 Wine 路径上通过，**仍不等于 SteamSetup 首窗口已通过**。SteamSetup 仍必须按交接要求用原哈希 `7D365453...A0A12BCB`、无参数启动、核对 Welcome 页真实文本/控件内容截图（不能拿空框或错误弹窗顶替）；`/S` 静默安装与首窗口分开验收。当前 W3 console 尚未 PASS，SteamSetup 未在 OS 内运行。
