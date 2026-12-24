# OS 当前开发成果

本报告依据当前工作区、已有测试记录和本次执行的主机测试整理。功能状态以实际验证范围为准。QEMU 历史通过记录仅覆盖对应镜像、配置和设备。

## 2026-12-24 更新

- Windows `.exe`/DLL 兼容层新增受限 UCRT 层：`ucrtbase.dll` 导出 42 个函数（覆盖工作单 P0a hello 导入面的全部 38 个函数，另加 `fflush`、`setvbuf`、`_initterm_e`、`_configthreadlocale`），另有 9 个只含转发导出的 `api-ms-win-crt-*` DLL（private/stdio/runtime/locale/heap/string/math/environment/time）。宿主脚本 `scripts/build-windows-ucrtbase-dlls.ps1` 和 `scripts/build-windows-ucrt-hello.ps1` 从 `tests/windows_ucrt_hello.c` 构建真实 UCRT CUI hello；内核引导模块白名单和 `windows_pe_ucrt_selftest` 支持按需加载 `windows:ucrt-hello`、8 个被导入的 API-set DLL、`ucrtbase.dll` 和 `kernel32.dll`（共 11 个模块）并启动真实 Win32 进程。x86-64 QEMU 启动输出 `Windows UCRT hello loaded 11 modules`、`hello from ucrt: argc=1 argv0=hello.exe` 与 `Windows UCRT hello process completed`；所有既有 Win32/PE/msvcrt 断言及 `M10 driver isolation active` 仍通过，且无 result mismatch 或 panic。连续通过（含 script-built 产物）的证据见 `build/win32-api-qemu/serial-win32-api.log`、`build/win32-api-qemu/run-win32-api-ucrt-script-build.log`、`build/win32-api-qemu/run-win32-api-ucrt-final.log`；构建日志见 `build/ucrtbase-build-round32.log` 和 `build/ucrtbase-hello-build-round32.log`。限制：ucrtbase 是单线程受限实现，不支持浮点 printf（占位输出）、宽 stdio 返回失败、宽 argv/环境为空，也没有完整 locale/timezone、SEH、线程、TLS 或动态 DLL；PE 装载器仍未处理 TLS 目录/回调或 LoadConfig/CFG（该 hello 未使用 TLS 回调）。测试对象是 MSYS2 clang64 构建的真实 UCRT hello，不是工作单原有的 MinGW GCC hello 二进制；`ucrtbase`/API-set 模块尚未接入默认完整构建镜像，需按测试镜像方式 staging（替换带哈希的模块后必须重新生成 Limine 配置）。
- Windows `.sys` 兼容层的 `volume.sys` 宿主 DBT 检查点扩展为完整的有界 PnP 生命周期：`DriverEntry`（ACTIVE）、回调捕获、`AddDevice`、software-only `IRP_MN_START_DEVICE`、software PnP `IRP_MN_REMOVE_DEVICE`（经 `IoForwardIrpSynchronously`）、`DriverUnload` 和最终 `destroy`。新断言检查 start/remove 成功状态、`pnp_started == 4`、`DriverUnload` 后 guest 到达 `STOPPED` 且无 fault，以及最终 destroy 成功；完整 Windows 驱动 host 套件（含 volume.sys 用例）通过。证据见 `build/windows-driver-compat-host-round31.log`。限制：QEMU 中由 driver manager 请求的有序 stop/remove/unload 仍未验证，volume.sys 的非 PnP I/O、MDL/direct、仅 UserBuffer 和异步 I/O 未支持；AArch64-host runner 未运行。
- Win32 用户态兼容层新增 `VirtualAlloc` 和 `VirtualFree`。内核新增 x86-64 Win32 系统调用 108/109；VirtualAlloc 仅接受一次性的 `MEM_RESERVE|MEM_COMMIT`，从 4 GiB 起的空闲用户虚拟区间按 64 KiB 粒度选择地址（非空提示地址不空闲时失败），每次最多 128 MiB，并使用与 VirtualProtect 相同的保护集合（含 `PAGE_EXECUTE_READWRITE` 的 Win32 W+X 例外）。内核使用零填充连续页和 owned 映射建立内存，kernel32 在每个进程内最多跟踪 128 个活动分配；VirtualFree 仅支持对完整分配执行 `MEM_RELEASE`（size 必须为 0），不支持单独保留/提交、decommit、部分释放、MEM_TOP_DOWN 或超过上限的分配。smoke 覆盖零填充、64 KiB 对齐、VirtualQuery/VirtualProtect 互操作、释放后提示地址复用、冲突提示、非法 allocation/protection/大小/释放类型、PAGE_NOACCESS 分配和释放以及未知基址释放失败；成功输出 `Win32 VirtualAlloc/VirtualFree API bridge PASS`，既有结果掩码与最终 35 字节 WriteFile 检查不变。连续两次 x86-64 QEMU 启动（重建隔离内核和新的 kernel32/smoke）中所有既有 Win32 PASS 行、新 PASS 行、Windows PE/msvcrt smoke 和 M10 均通过，无 result mismatch 或 panic。证据见 `build/win32-api-qemu/serial-win32-api.log`、`build/win32-api-qemu/run-win32-api.log` 和 `build/win32-api-qemu/run-win32-api-valloc-second.log`。该子集仍仅支持 x86-64 Win32 personality；完整保留/提交、decommit、部分释放和更大分配仍未实现。
- Win32 用户态兼容层新增 `VirtualProtect` 和 `VirtualQuery`；工作单 P0a 列出的 kernel32 扩展项（临界区、TLS、VirtualProtect/VirtualQuery、SetUnhandledExceptionFilter）现已全部有实现。内核新增 x86-64 Win32 系统调用 `SYS_WIN32_VIRTUAL_QUERY`（106）和 `SYS_WIN32_VIRTUAL_PROTECT`（107）：前者枚举当前线程用户页表中的区域并返回 48 字节 AMD64 `MEMORY_BASIC_INFORMATION`，后者将地址/长度按页取整后修改页表权限。VirtualProtect 支持 `PAGE_NOACCESS`、`PAGE_READONLY`、`PAGE_READWRITE`、`PAGE_EXECUTE_READ` 和 `PAGE_EXECUTE_READWRITE`；不支持仅执行、写时复制及 guard/cache 修饰，非法参数返回 `ERROR_INVALID_PARAMETER`，未映射范围返回 `ERROR_NOACCESS`。为兼容 Windows，VirtualProtect 允许创建可写可执行页，这是限定在 Win32 personality 的例外；普通 PE section 装载仍拒绝 W+X。VirtualQuery 的 `AllocationBase`/`AllocationProtect` 以当前页表区域近似，已提交区域统一报告 `MEM_PRIVATE`，空闲区域按页面映射间隙计算、不按 64 KiB 粒度对齐，并要求完整的 48 字节输出缓冲区。Win32 smoke 覆盖 RW 数据页、RX 代码页、空闲区域、READONLY/NOACCESS/RWX/RW 往返和旧保护值、非对齐地址/长度取整以及非法保护/指针/缓冲区长度，成功输出 `Win32 VirtualProtect/VirtualQuery API bridge PASS`；既有结果掩码与最终 35 字节 WriteFile 检查保持不变。连续两次 x86-64 QEMU 启动使用本轮重建的隔离内核和新的 kernel32/smoke：所有既有 Win32 PASS 行、新 PASS 行、Windows PE/msvcrt smoke 和 M10 均通过，无 result mismatch 或 panic。证据见 `build/win32-api-qemu/serial-win32-api.log`、`build/win32-api-qemu/run-win32-api.log` 和 `build/win32-api-qemu/run-win32-api-second.log`。新增系统调用仅在 x86-64 Win32 personality 实现，AArch64 未实现或未验证；该内存 API 子集仍不提供 VirtualAlloc/VirtualFree、MEM_IMAGE/MEM_MAPPED 分类或完整 Windows 内存语义。
- Win32 用户态兼容层新增 4 个 TLS API（`TlsAlloc`、`TlsFree`、`TlsGetValue`、`TlsSetValue`）以及 `SetUnhandledExceptionFilter`。TLS 在当前没有 Win32 线程创建能力的进程中实现为一个进程内 64 槽位表：分配返回最低空闲槽，初值为 NULL，Set/Get 只接受已分配槽位，非法或已释放槽位返回失败并设置 `ERROR_INVALID_PARAMETER`，槽位耗尽返回 `TLS_OUT_OF_INDEXES` 并设置 `ERROR_NO_MORE_ITEMS`，`TlsGetValue` 成功时按 Win32 语义清除 last error；`SetUnhandledExceptionFilter` 只保存并返回旧过滤器指针，不提供异常派发。全部为 guest `kernel32.dll` 用户态实现，不新增内核 syscall。Win32 smoke 覆盖两槽位分配/读写/清空/释放、非法和已释放槽位错误、全 64 槽位耗尽、`TlsGetValue` 成功清除 last error 以及异常过滤器存旧值恢复，成功输出 `Win32 TLS and exception-filter API bridge PASS`，并保持既有 `win32_smoke_result` 掩码与最终 35 字节 WriteFile 检查；完整 x86-64 QEMU 启动包含所有既有 Win32 PASS 行、新 PASS 行、Windows PE/msvcrt smoke 和 M10，无 mismatch 或 panic。证据见 `build/win32-api-qemu/serial-win32-api.log`、`build/win32-api-qemu/run-win32-api.log`。这是单线程进程级 TLS 和异常过滤器存储，不是按线程隔离的完整 TLS、SEH 或 CRT 兼容。
- Windows 类桌面新增保留系统快捷键 Meta+Up 和 Meta+Down：普通焦点窗口用 Meta+Up 最大化、用 Meta+Down 最小化；窗口已最大化时 Meta+Down 先还原。两个组合键不占用 18 个可配置快捷键槽位，也不改变 v3 持久化格式；用户已配置的同键绑定优先，且快捷键只作用于非全屏、非最小化的焦点窗口。按下后通过现有快捷键 claim 机制吞掉匹配的释放事件，避免客户端看到未配对按键。x86-64 QEMU `-FileManagerOnly -NativeWindowControlsTest` 增加了键盘步骤：Meta+Up 最大化、Meta+Down 还原、再次 Meta+Down 最小化、从 Dock 恢复，随后继续原生按钮最大化/还原、取消最小化、最小化和关闭；日志 `build/qemu-x86-wayland-file-manager-controls-20261224-083302-577.log` 包含 `Wayland window shortcut maximize/restore/minimize`、原生按钮标记和 `File Manager QEMU acceptance passed`。此前该测试的最小化超时在当前合成器版本未直接复现，但重复运行曾出现原生最大化还原或 Dock 恢复的合成点击超时；测试随后在每次精确标题栏/Dock 目标前调用 `Send-QmpPointerHome` 并修正第二次 Dock 恢复的标记计数，带这些修正的最近一次完整运行通过，剩余 QMP 相对指针输入时序稳定性仍需继续观察。宿主桌面快捷键测试通过；AArch64 桌面构建本轮因环境缺少 `build/libgcc-aarch64-root/.../libgcc.a` 未完成，AArch64 运行时未验证。该快捷键不是完整键盘窗口管理，Win+Up 的还原/最大化切换和 Win+Down 的“最大化先还原”语义仅覆盖当前焦点、非全屏窗口。
- Win32 用户态兼容层新增 8 个临界区 API：`InitializeCriticalSection`、`InitializeCriticalSectionAndSpinCount`、`InitializeCriticalSectionEx`、`SetCriticalSectionSpinCount`、`EnterCriticalSection`、`TryEnterCriticalSection`、`LeaveCriticalSection` 和 `DeleteCriticalSection`。实现使用 40 字节 x64 opaque 存储、原子 lock word、owner thread ID 和递归计数；spin count 只保存并可经 Set 返回，等待路径使用 `Sleep(0)`，不模拟 Windows 的 debug info 或 `LockSemaphore`。这些接口全部位于 guest `kernel32.dll`，不新增内核 syscall。smoke 覆盖初始化返回值、spin count 返回值、持锁期间的递归 `TryEnter`、完全释放后的重新获取以及 Delete/普通初始化路径，成功后输出 `Win32 critical-section API bridge PASS`；跨线程竞争因当前没有 Win32 线程创建 API 而未验证。完整 x86-64 QEMU 启动中出现全部既有 Win32 PASS 行、临界区/编码转换/原子字符串 PASS 行和 M10，无 result mismatch 或 panic。证据见 `build/win32-api-qemu/serial-win32-api.log`、`build/win32-api-qemu/run-win32-api.log`。这不是完整同步原语或线程兼容。
- Win32 用户态兼容层新增 `MultiByteToWideChar` 和 `WideCharToMultiByte`。支持 `CP_UTF8`（65001）和 `CP_ACP`（0）两个代码页；`CP_ACP` 在 MultiByteToWideChar 中仅接受 7-bit ASCII，在 WideCharToMultiByte 中非 ASCII 宽字符使用默认字符并设置 used-default 标志。实现支持 `-1` 终止长度、长度查询、缓冲区不足返回 `ERROR_INSUFFICIENT_BUFFER`、UTF-8 2/3/4 字节解码和 surrogate pair 编解码，以及 `MB_ERR_INVALID_CHARS`/`WC_ERR_INVALID_CHARS` 失败模式；不进行 best-fit、预组合/分解或其他代码页转换，非法 flags 返回 `ERROR_INVALID_FLAGS`。新 API 同样在 guest `kernel32.dll` 中实现，不新增内核 syscall。Win32 smoke 成功后额外打印 `Win32 UTF-8/ANSI conversion API bridge PASS`；完整 x86-64 QEMU 启动中出现全部既有 Win32 PASS 行、编码转换与原子/字符串 PASS 行以及 M10，无 result mismatch 或 panic。证据见 `build/win32-api-qemu/serial-win32-api.log`、`build/win32-api-qemu/run-win32-api.log`。这是受限的编码转换子集，不是完整代码页、CRT 或任意 `.exe` 兼容。
- Win32 用户态兼容层新增 25 个 kernel32 导出：32/64 位 `InterlockedIncrement/Decrement/Exchange/ExchangeAdd/CompareExchange`、`InterlockedExchangePointer`/`InterlockedCompareExchangePointer`、`lstrlenA/W`、`lstrcpyA/W`、`lstrcatA/W`、`lstrcmpA/W`、`lstrcmpiA/W`、`GetTickCount`、`AreFileApisANSI` 和 `IsDebuggerPresent`。原子操作使用 guest CPU 原子指令；字符串函数按 NUL 终止扫描，`lstrcmpiA/W` 仅折叠 ASCII A–Z。这些都是 kernel32.dll 的 guest 用户态实现，不新增内核 syscall。扩展后的 Win32 smoke 在不改变既有 `win32_smoke_result` 掩码 `0x7FFFFFF` 的前提下覆盖新 API（失败时强制清空结果位），成功时打印 `Win32 atomic and string API bridge PASS`。用新 `kernel32.dll` 与 `windows-pe-win32-smoke.exe` 替换既有完整 x86-64 QEMU 测试镜像后，所有既有 Win32 PASS 行、新 PASS 行和 M10 均出现，无 result mismatch 或 panic；该镜像同时存在既有的 `ahci-dma-test` 无硬件资源启动失败，与本改动无关。证据见 `build/win32-api-qemu/serial-win32-api.log`、`build/win32-api-qemu/run-win32-api.log`。这不是完整 CRT、通用代码页或任意 `.exe` 兼容。
- Windows `.sys` 兼容层新增 `volume.sys` 软件 PnP 检查点：本机 `volume.sys` 在宿主 DBT 测试完成 `DriverEntry`（ACTIVE）、捕获公共分派/`AddDevice`/`DriverUnload` 回调、执行 `AddDevice`，并通过软件 PnP `IRP_MN_START_DEVICE` 启动 FDO。`IoForwardIrpSynchronously` 已注册为该 profile 的 shim：对有界单 PDO 的 start/remove 请求复用现有同步完成模型，成功时返回 TRUE；其它 IRP/驱动路径返回 FALSE，不模拟通用转发。为支持无硬件 manifest 的 PnP，bus/PDO 的宿主侧 tagged heap 分配/释放改为 HALTED 状态允许的 quiescent 变体，上下文校验允许无 PCI/MMIO/DMA 能力的 synthetic bus PDO，且此时 PnP start 使用空资源列表。volume.sys 的 7 个导入现已全部注册（此前缺 `IoForwardIrpSynchronously`）。完整 host 套件（含 volume.sys 用例）通过；x86-64 与 AArch64-host runner 打包编译通过；x86-64 QEMU 中 driver-manager 接受 `manifest:driver:windows-volume`（id 65100），`user:volume` 输出 cookie setup=1、`DriverEntry completed; guest isolated`、`endpoint request service active`，系统达到 M9/M10。volume.sys 现在验证了加载、AddDevice、软件 PnP START，以及宿主 DBT 用例中的软件 PnP REMOVE 与 DriverUnload（见顶部条目）；其非 PnP 请求会转发到下层 PDO，当前 shim 不支持该通用下层路径，因此不能通过它完成设备 I/O；QEMU 中 manager 请求的 orderly stop/remove/unload、任意软件 PnP 驱动、StorAHCI/StorNVMe 的 QEMU 回归及 AArch64-host 运行未验证。证据见 `build/windows-driver-compat-host-round23.log`、`build/windows-driver-compat-host-round31.log`、`build/windows-volume-import-audit.txt`、`build/windows-volume-qemu/serial-volume.log`、`build/windows-volume-qemu/run-volume.log`。
- Windows `.sys` 兼容层新增 `IRP_MJ_QUERY_INFORMATION`。模块库的 IRP 准备/校验现在接受该 major：`control_code` 参数携带 `FileInformationClass`，输出长度写入 QueryFile 的 Length，SystemBuffer 指向输出缓冲区并接受完整的边界/重叠/读写权限检查。Runner endpoint 协议新增 `QUERY_INFORMATION = 7`，`data[1]` 为 class、`data[2]` 提供输出长度并携带一个 read/write MemoryObject；成功后按 Information 复制输出。宿主 `Null.sys` 测试对 class 5（FileStandardInformation）查询 24 字节，得到 dispatch/io 0/0、Information=24，并验证 AllocationSize=0、EndOfFile=0、NumberOfLinks=1、DeletePending=0、Directory=0；无效查询参数组合被拒绝。x86-64 QEMU 客户端在 WRITE/READ 后增加 QUERY_INFORMATION（同样得到 0/0、Information=24），随后执行 CLOSE，最终输出 PASS，系统达到 M9/M10。READ/WRITE 当前仍只支持 SystemBuffer、offset 0，QUERY_INFORMATION 使用受检 SystemBuffer 输出；MDL/direct、仅 UserBuffer、异步 I/O、通用名称空间和 AArch64-host 运行未验证；测试客户端仍未纳入默认启动/构建 profile。证据见 `build/windows-driver-compat-host-round22.log`、`build/windows-null-seexports-driverentry.log`、`build/windows-null-qemu/serial-null-io.log`。
- Windows `.sys` 兼容层完成 OS 级端到端设备 I/O 验证。`windows_driver_io.h` 协议新增 READ=5/WRITE=6；runner endpoint 接受带 OPEN token 的同步 READ/WRITE IPC，并用一个 read/write MemoryObject 作为 SystemBuffer。它校验 1 MiB 上限、方向长度、token 和缓冲区大小，WRITE 将输入复制到 guest，READ 在完成返回 Information 字节时复制回客户端，回复携带 dispatch/io NTSTATUS 与 Information。新增 Ring 3 客户端 `kernel/user/windows_driver_io_test.c` 和 manifest 配置 `config/driver-windows-null-io-test.json`（id 65002，endpoint_manifest 指向 Null runner 65001 的 slot 1，mem_broker 带 grant）；在 x86-64 QEMU 中它查询到 1 个设备（type 21），OPEN 的 dispatch/io 状态为 0/0，WRITE 为 0/0 且 Information=8，READ 的 dispatch/io 状态均为 `STATUS_END_OF_FILE`（`0xC0000011`）且 Information=0，CLOSE 为 0/0，输出 `windows driver endpoint IO test: PASS`，系统达到 M9/M10。客户端通过 SystemBuffer、offset 0 传递数据；MDL/direct、仅 UserBuffer、异步读取以及通用 Windows 名称空间/句柄枚举尚未实现，设备控制和卸载尚未验证。该测试客户端尚未纳入默认启动配置或构建 profile；本轮使用既有完整测试镜像、临时 staged runner 和客户端。AArch64-host 运行未完成。证据见 `build/windows-null-qemu/serial-null-io.log`、`build/windows-null-qemu/run-null-io.log`。
- Windows `.sys` 受限同步 IRP 服务新增 READ/WRITE 分发。READ 只接受输出缓冲区，WRITE 只接受输入缓冲区；非零长度必须与 guest `Irp->AssociatedIrp.SystemBuffer` 配对，缓冲区必须可读写且不与 IRP、栈、FILE_OBJECT、DEVICE_OBJECT 或 DRIVER_OBJECT 重叠；长度上限为 1 MiB，当前要求 Key/ByteOffset 为 0，完成返回的 Information 不得超过请求长度。未支持 MDL/direct、UserBuffer-only、异步完成或非 buffered IOCTL 语义。宿主 `windows_null_se_exports` 测试对真实 `Null.sys` 执行 CREATE→WRITE（8 字节 SystemBuffer）→READ（8 字节输出缓冲区）→CLOSE：WRITE 的 dispatch/IO 状态均为 0，Information=8；READ 的 dispatch/IO 状态均为 `STATUS_END_OF_FILE`（`0xC0000011`），Information=0；缺少缓冲区、错误方向长度和非零 control code 等无效 prepare 组合被拒绝。完整 host 套件通过。x86-64 与 AArch64-host runner 打包编译通过；包含 READ/WRITE 代码的 x86-64 runner 在 QEMU 中仍以 M9/M10、`DriverEntry completed` 和 `endpoint request service active` 通过启动验证，但该启动没有下发 READ/WRITE I/O。OS endpoint 的 READ/WRITE 随后已由 Ring 3 客户端验证（见上条）；AArch64-host runner 未运行。证据见 `build/windows-driver-compat-host-round19.log`、`build/windows-null-seexports-driverentry.log`、`build/windows-null-qemu/serial-null-rw.log`。
- Windows `.sys` 兼容层现在在 `DriverEntry` 成功返回后模拟 I/O manager 清除 `DRIVER_OBJECT` 设备链表上设备的 `DO_DEVICE_INITIALIZING`，仅适用于 `NT_IO_DEVICE_10_0_26100_9974_V2` profile。该 finalization 在写 flags 前校验完整设备链（类型/大小、驱动回指、循环、数量上限和读/写权限），校验失败会使 `DriverEntry` 失败；`AddDevice` 中新建的设备仍须驱动自行清除初始化标志。宿主 `windows_null_se_exports` 测试现在验证真实 `Null.sys` 的设备数量为 1 且初始化标志已清除，并拒绝非设备 profile、空 `DriverObject`、循环链表和错误回指；它还会通过受限同步 IRP 服务实际分发 CREATE 和 CLOSE，两者均以 NT_SUCCESS 完成。使用包含该改动的 x86-64 runner 重新打包并启动 QEMU 后，系统仍达到 M9/M10，`user:Null` 输出 `DriverEntry completed; guest isolated` 与 `endpoint request service active`。该轮尚未通过 OS runner endpoint 执行设备 I/O；随后宿主 READ/WRITE 与 OS endpoint 客户端 I/O 已分别验证（见上两条）；设备控制和卸载仍未验证；AArch64-host runner 仍未运行。证据见 `build/windows-driver-compat-host-round18.log`、`build/windows-null-qemu/serial-null-finalize.log`。
- Windows `.sys` 兼容层完成 x86-64 OS Ring 3 runner/QEMU 启动验证。把包含 v31 shims 和 `SeExports` 数据区的本机 `Null.sys` runner 加入既有完整测试 ESP/内核隔离启动配置后，driver-manager 接受 `manifest:driver:windows-null`（id 65001），系统达到 M9/M10，随后 `user:Null` 输出 cookie setup=1、`DriverEntry completed; guest isolated` 和 `endpoint request service active`。该启动配置移除了会与后续 manifest 冲突的内置 `ahci-dma-test`/`cherryusb-host` 驱动对，保留了 `uart-echo`；测试沿用既有完整测试镜像，本机全量源码构建因缺少 Mesa 所需 `libgcc_eh.a` 前置件未完成。宿主测试新增对 `Null.sys` 捕获的 `CREATE`、`CLOSE`、`READ`、`WRITE` 和 `DriverUnload` 回调的非空断言。该次 QEMU 启动本身没有下发设备 I/O；随后的宿主设备 finalization 与 CREATE/CLOSE 验证见上条。该轮也未运行 AArch64-host runner。证据见 `build/windows-null-qemu/serial-null.log`、`build/windows-null-qemu/run-null.log`。

## 2026-12-23 更新

- Windows `.sys` 兼容层新增 `SeExports` 数据导入并跑通真实 `Null.sys` 的 `DriverEntry`。装载器以带高位数据标记的 shim ID 指向固定 guest 数据槽（`0x180000000`），模块加载器扫描内核导入并安装 1 KiB 只读 host-backed `SE_EXPORTS`/SID 数据区；`IoCreateDevice` 现在校验并接受非空 `DeviceName`，但不注册全局 NT 名称空间；`ExFreePoolWithTag` 接受 tag=0 的未标记释放，非零 tag 仍须匹配。Windows driver shim ABI 30→31。本机 `Null.sys` 静态导入审计 27/27；新增宿主测试 `windows_null_se_exports` 加载真实 `Null.sys`、校验 IAT 数据槽和 SID 表、注入安全 cookie、执行 `DriverEntry`，断言 NTSTATUS=0 且模块进入 ACTIVE。证据见 `build/windows-null-import-audit-seexports.txt`、`build/windows-null-seexports-driverentry.log`、`build/windows-driver-compat-host-seexports.log`。这是宿主 DBT guest 的加载/入口执行证据；x86-64 与 AArch64-host 的 `Null.sys` Ring 3 runner 打包编译通过，但尚未经 OS runner/QEMU 执行，设备 IRP 读写、名称空间和符号链接仍未实现。
- Linux x86-64 ABI 增加 `getcpu`、`set_robust_list` 和 `get_robust_list`。`getcpu` 返回当前每 CPU 索引，NUMA node 当前固定为 0；`set_robust_list` 只接受 24 字节 `robust_list_head` 并保存每线程注册状态，`get_robust_list` 支持 pid=0 或当前线程 TID 并复制 head/length，其他 pid 返回 `ESRCH`；exec 时清除 robust-list 状态。线程退出时遍历 robust list 及 robust futex 唤醒仍未实现，跨线程查询也不支持。无 libc 的 Linux x86-64 smoke 新增契约并输出 `Linux x86-64 getcpu and robust-list compatibility: PASS`；完整配置 QEMU 启动到 M10，无失败或 panic，证据见 `build/linux-getcpu/qemu-full.log`。AArch64 对应的三个 Linux 系统调用尚未实现或验证。
- Win32 用户态时间兼容层增加 `QueryPerformanceFrequency`、`QueryPerformanceCounter`、`GetSystemTimeAsFileTime` 和 `GetSystemTimePreciseAsFileTime`。`GetSystemTimeAsFileTime` 通过新的 Win32 系统调用（编号 105）从内核实时时钟生成 1601 纪元、100ns 单位的 FILETIME；`QueryPerformanceCounter` 固定报告 1000 Hz 并复用单调毫秒 tick，因此单调但只有平台 10ms tick 刻度。`windows-pe-win32-smoke.exe` 结果掩码扩展到 `0x7FFFFFF`，新增检查 QPC 及 FILETIME 的单调递增、FILETIME 不低于 2020-01-01；标记为 `Win32 performance counter and FILETIME bridge PASS`。使用新内核、`kernel32.dll` 和新 smoke 的完整配置 x86-64 QEMU 启动到 M10，无 mismatch 或 panic，证据见 `build/win32-time/qemu-full.log`。这不是高分辨率计时器或完整 CRT/任意 `.exe` 兼容。
- Windows 类桌面新增 Windows/Meta 键单击启动器切换：按下到释放期间没有任何其他键输入时，释放会打开/关闭启动器；Meta+Space、Meta+E 等组合键的 Meta 释放不会误触。该行为属于保留系统快捷键，不加入可配置快捷键表，也不改变快捷键持久化格式。新增 x86-64 QEMU `-FileManagerOnly -WindowsKeyTest` 验收，覆盖 Win 单击打开、再次关闭以及 Meta+Space 后不误关，输出 `Windows key tap launcher QEMU acceptance passed`；日志见 `build/qemu-x86-wayland-file-manager-windows-key.log`。Meta+E 的 `-FileManagerShortcutTest` 回归也通过且未出现额外启动器标记，日志见 `build/qemu-x86-wayland-file-manager-windows-key-regress.log`。
- Windows 类桌面窗口支持双击标题栏最大化/还原：以 500 ms 时间窗和 4 像素按下位置匹配判定，普通与已最大化窗口均可切换。简单标题栏点击会吞掉对应 release，避免服务器绘制的标题栏下方客户端窗口夺取焦点。新增 x86-64 QEMU `-FileManagerOnly -TitlebarDoubleClickTest` 验收并输出 `Titlebar double-click QEMU acceptance passed`；日志见 `build/qemu-x86-wayland-file-manager-titlebar-dedicated.log`。既有 `-NativeWindowControlsTest` 回归的最大化/还原按钮步骤通过，随后最小化步骤在当时等待 `Wayland window decoration minimize` 超时；该按钮路径未被本功能修改。2026-12-24 在当前合成器版本复测中，该最小化按钮步骤以及新增的 Meta+Up/Down 步骤曾在完整运行中通过，原最小化超时未直接复现；重复运行随后在原生最大化还原/Dock 恢复点击步骤出现合成输入超时，测试已加入指针归零和恢复标记计数，原因未通过 bisect 确认。
- Windows `.sys` 兼容层补齐本机 `Null.sys` 的 11 个 `ntoskrnl.exe` 函数导入：`MmPageEntireDriver`、`RtlLengthSid`、`RtlCreateSecurityDescriptor`、`RtlSetOwner/Group/Dacl/SaclSecurityDescriptor`、`RtlCreateAcl`、`RtlAddAccessAllowedAce`、`RtlAddMandatoryAce` 和 `ObSetSecurityObjectByPointer`。新增受限 guest 内存的 SID/ACL/ACE/security descriptor 构造与校验；安全描述符 shim 不实施对象访问控制，`ObSetSecurityObjectByPointer` 是经校验的 no-op。Windows driver shim ABI 从 v29 升至 v30。宿主 `test-windows-driver-compat-host.ps1` 新增用例通过；以本机 `Null.sys` 计算，静态导入审计从 15/27 提升到 26/27，仍缺 `SeExports` 数据导入。真实 `Null.sys` 仍不能加载，本轮也没有 guest 回调或 QEMU 运行验收。证据见 `build/windows-driver-compat-host.log`、`build/windows-null-import-audit.txt`。
- Win32 用户态兼容层增加 CRT 启动相关接口：`GetStartupInfoA/W` 为 AMD64 `STARTUPINFOW/A` 结构填充 `cb`、显示/标准句柄标志和三个标准句柄；`GetEnvironmentStringsA` 从 kernel32 堆分配并转换双 NUL 环境块，`FreeEnvironmentStringsA` 释放该堆块。Win32 PE 启动 smoke 的结果位扩展到 `0xFFFFFF` 并通过，输出 `Win32 startup information and ANSI environment strings bridge PASS`；使用新内核、`kernel32.dll` 和 `windows-pe-win32-smoke.exe` 的完整配置 QEMU 启动无 mismatch 或 panic。证据见 `build/win32-startup/win32-crt-qemu-serial.log`。这仍是受限启动 API 切片，不是完整 CRT 或任意 `.exe` 兼容。
- Windows 类桌面新增 Meta+D Show Desktop：最小化当前工作区中尚未最小化的窗口并记录此前焦点；再次按下恢复这些窗口，未由 Show Desktop 最小化的窗口不会被恢复。快捷键表增加第 18 个可配置槽位（`DESKTOP_SHORTCUT_SHOW_DESKTOP`），Settings 显示 `SHOW DESKTOP`，快捷键持久化格式升级到 v3（双槽 `.shortcuts-v3a/v3b`）。宿主测试通过；x86-64 QEMU 组合 `-FileManagerOnly -FileManagerShortcutTest -ShowDesktopTest` 先以 Meta+E 启动 File Manager，再以 Meta+D 最小化/恢复 2 个窗口并恢复 File Manager 焦点；独立 `-ShowDesktopTest` 验收也通过；`-ShortcutEditorTest`、`-ShortcutEditorResumeTest` 在 v3 格式下通过。日志见 `build/qemu-x86-wayland-file-manager-shortcuts.log`、`build/qemu-x86-wayland-file-manager-showdesktop.log`、`build/qemu-x86-wayland-file-manager-editor3.log`、`build/qemu-x86-wayland-file-manager-editor3-resume.log`。
- Windows 类桌面新增 Meta+E 打开 File Manager：快捷键表增加第 17 个可配置槽位（`DESKTOP_SHORTCUT_FILE_MANAGER`），Settings 显示 `FILE MANAGER`，当时快捷键持久化格式升级为 v2（现为 v3）。宿主快捷键测试通过；x86-64 QEMU `-FileManagerOnly -FileManagerShortcutTest` 注入 Meta+E 后 File Manager 获得焦点并完成文件操作，日志见 `build/qemu-x86-wayland-file-manager-shortcut.log`。快捷键编辑器与重启恢复也在同一数据盘上通过（`-ShortcutEditorTest`、`-ShortcutEditorResumeTest`）；测试中的 Settings 选择已从依赖目录顺序改为按名称搜索，日志见 `build/qemu-x86-wayland-file-manager-editor2.log`、`build/qemu-x86-wayland-file-manager-editor2-resume.log`。
- 桌面构建链在本机恢复（共享 mlibc、libffi、Wayland 静态库、framebuffer/compositor/welcome/input method 均可重新构建）。修复 `xdg_toplevel_icon` smoke 在 Dock 存在固定应用时的取样错误：改用 `dock_item_collect` 获取实际 Dock 槽位，并对齐 `render_dock` 的标准/紧凑图标中心几何。x86-64 QEMU 上 `-WaylandOnly` 与持久 `-DesktopSession` 启动均通过；日志同时确认 Win32 五个 smoke、Linux `prctl`、整体 Linux syscall 与 `execve` 标记通过。证据见 `build/qemu-x86-wayland-only-rebuilt3.log`、`build/qemu-x86-desktop-session-rebuilt.log`。共享 mlibc 的完整构建步骤目前依赖本地 UAPI/编译器包装器等环境准备，尚未固化为仓库脚本。
- Win32 用户态文件兼容层增加 `CreateDirectoryA/W` 和 `RemoveDirectoryA/W`，内核新增对应 Win32 目录系统调用；启动期测试进程的 `/ext` 读/写范围已显式授予，PE Win32 smoke 验证 ANSI/UTF-16 目录创建、目录属性、删除和删除后属性失败，同时保留 `/ext` 之外写入被拒绝的检查。结果位扩展到 `0xFFFFF` 后通过，标记为 `Win32 CreateDirectoryA/W/RemoveDirectoryA/W bridge PASS`；证据见 `build/win32-ansi/win32-dir-qemu-serial.log`。
- Linux ABI 增加 `prctl(2)` 的受限实现：`PR_SET_NAME`/`PR_GET_NAME`、`PR_SET_DUMPABLE`/`PR_GET_DUMPABLE`、`PR_SET_NO_NEW_PRIVS`/`PR_GET_NO_NEW_PRIVS` 和 `PR_GET_SECCOMP`。线程名和 prctl 状态保存在每线程字段，`PR_SET_NAME` 不改变内核内部角色名；未支持的 prctl 选项返回 `EINVAL`。x86-64 无 libc 原始 syscall smoke 通过并输出 `Linux x86-64 prctl compatibility: PASS`，整体 Linux syscall smoke 通过；AArch64 的 `syscall.c`、`sched.c` 编译通过、运行时验收仍待完成。证据见 `build/win32-ansi/linux-prctl-qemu-serial.log`。
- Win32 用户态兼容层进一步提供 `GetEnvironmentVariableA/W`，并在 Win32 进程参数环境块中设置最小兼容变量 `PATH=/ext`、`TEMP=/ext`、`TMP=/ext`、`USERPROFILE=/ext`。启动期 PE Win32 自检已覆盖 `TEMP` 的 ANSI/UTF-16 查询，结果低位扩展到 `0x3FFFF` 后通过；环境值使用当前 OS 文件系统命名空间，不是 Windows 盘符模型。证据见 `build/win32-ansi/win32-ansi-qemu-serial.log`。
- Win32 用户态兼容层增加 ANSI 命令行接口和路径封装：`GetCommandLineA`、`GetFileAttributesA`、`CreateFileA`、`DeleteFileA`、`MoveFileA`。转换仅支持 ASCII，非 ASCII 输入以 `ERROR_NO_UNICODE_TRANSLATION` 拒绝；底层复用现有 UTF-16 Win32 系统调用。启动期 PE Win32 自检已覆盖 ANSI 文件属性、文件打开和命令行访问，`windows-pe-win32-smoke.exe` 的结果位扩展到 `0xFFFF` 后通过；证据见 `build/win32-ansi/win32-ansi-qemu-serial.log`。这不是通用 ANSI CRT 或任意 `.exe` 兼容。
- 左右分屏的 configure 携带共同版本。合成器在首个提交后最多等待 100 ms，以便两个窗口同帧显示；超时恢复呈现，锁屏立即显示。宿主测试和 x86-64 QEMU 拖动、替换、键盘调整及取消测试通过，AArch64 桌面编译通过。通用多窗口事务仍待实现。

## 2026-12-22 更新

- Linux ELF 链接器可为多个模块分配共同的 DBT 地址空间，解析跨模块函数和数据引用，合并 hostcall 并分配独立的 per-CPU 槽。双模块宿主测试覆盖指针、写保护、损坏跳板和对齐检查。生产组运行器仍禁用，资源归属、共享堆和卸载流程尚未完成。固定版 `e1000.ko` 的 QEMU 初始化、DHCP 和卸载回归通过。
- 原生文件管理器支持跨卷剪切粘贴。移动前后校验文件内容和对象身份，保留普通权限位，支持发布前取消。x86-64 QEMU 已验证 `/ext` 与 `/data` 往返、目标冲突、源变化和 GUI 操作。特殊权限位、所有权与时间戳仍有限制。
- 原生 Settings 支持文本与 BMP 默认处理程序的双槽持久化和重启恢复。文件管理器可通过只读能力启动独立文本与图片查看器。x86-64 QEMU 已验证多页 BMP 显示、缩放平移、文本打开、焦点恢复及默认设置重启；AArch64 内核和桌面构建通过。
- 修复数据处理程序能力转交时过早撤销 GRANT 的问题，并让输入法跨焦点变化保留抓取对象。x86-64 QEMU 的 Compose、UTF-8 提交及弹窗关闭回归通过。
- Linux shim registry ABI 76 增加可验证的 PCI D0 无操作路径。宿主测试覆盖设备身份、能力链、D0 和不支持的电源转换。固定版 e1000 的 QEMU 初始化、DHCP 和卸载回归通过。

- Storport SList 增加重复入队、循环、截断和结果缓冲区别名检查，Windows 驱动宿主套件通过。固定版 StorAHCI 在 QEMU 通过读写和回读，日志见 `build/storahci-isolated-qemu/20261222-131634-762/serial.log`。
- 原生桌面支持拖动左右分屏的共享边界，提供水平缩放光标并限制两侧窗口尺寸。Alt+F8 支持方向键调整和 Escape 取消。x86-64 QEMU 已验证双向拖动、替换窗口继承位置、键盘调整与取消；AArch64 桌面组件编译通过。触控路径和原子多窗口显示仍需验证。
- KDE Plasma、KWin、Qt 的项目集成脚本、补丁和 ECM 文件已从工作树移除。旧的 `build` 目录中仍有历史构建产物。
- 原生 Wayland 桌面在移除这些集成后，已分别通过 x86-64 和 AArch64 编译，窗口布局宿主测试通过。专用历史构建目录尚未清理。
- 自有窗口菜单增加左右分屏窗口选择器。x86-64 QEMU 已验证鼠标选择、键盘选择和取消，两个窗口的提交仍各自独立。
- 修复输入法焦点切换期间的键盘抓取释放流程。x86-64 QEMU 的 Compose、UTF-8 提交和弹窗关闭回归通过。
- AArch64 桌面组件重新编译通过。Linux 驱动兼容层的主机测试通过，任意 `.ko` 和 `.sys` 的运行兼容仍未完成。
- 修复 Linux 锁记录释放后的回收，避免顺序访问大量不同锁时耗尽记录表。主机测试覆盖表满、嵌套读锁及 IRQ 状态恢复。真实 `e1000.ko` 的 QEMU 初始化、DHCP 和卸载回归通过，日志见 `build/e1000-qemu-lock-reuse-final-20261222/os-qemu/serial.log`。

## 总览

OS 已具备可启动的双架构内核、用户态服务、基础图形桌面和部分真实驱动的兼容验证。当前仍是开发系统。完整桌面体验、广泛硬件支持和任意 `.ko`/`.sys` 兼容尚未完成。当前优先完善 OS 自有桌面。

## 内核与平台

| 模块 | 已有成果 | 边界 |
| --- | --- | --- |
| x86-64 / AArch64 | 内核可构建，已有 QEMU 启动记录，包含页表、内存管理、调度、用户态和系统调用 | 实机覆盖及长期稳定性仍需验证 |
| SMP | 四核迁移和固定工作线程测试已有记录，AArch64 另有八核启动测试 | 测试通过范围有限，需持续压力和回归验证 |
| 中断与平台 | x86 APIC、部分 ACPI/ACPICA、TSC/RTC，AArch64 GIC、架构计时器及设备树 | x2APIC、多 I/O APIC、完整电源管理和热插拔覆盖不足 |
| 隔离与资源 | 能力控制、内存对象、设备/MMIO/DMA 权限和撤销机制已有实现，部分路径有负向测试 | 各硬件拓扑、设备异常和恶意驱动的完整安全验证仍需推进 |
| 随机数 | 已有硬件种子检测、混合和 DRBG 路径及失败处理测试 | 启动输入和硬件熵质量依赖平台信任边界 |

参考 [SMP 验证](aarch64-smp-validation.md)、[随机数](randomness.md)、[硬件矩阵](hardware-support-matrix.md)。

## 图形与桌面

| 模块 | 已有成果 | 边界 |
| --- | --- | --- |
| 显示 | 固件 framebuffer 软件合成；VirtIO-GPU 2D 有指定 QEMU 路径验证 | GPU 3D、通用显示模式设置和多显示器尚未完成 |
| Wayland | 有自研合成器、窗口与输入协议、共享内存及受限 DMA-BUF v4 导入；4K 快照已有双架构 QEMU 通过记录 | DMA-BUF 限于线性单平面 32 位格式，4K 缓冲不代表 4K 输出已验证 |
| 窗口管理 | 移动、缩放、关闭、最小化、最大化、工作区、切换和部分平铺已有代码 | 交互和新修改的完整回归仍待验收 |
| 桌面外壳 | 壁纸、程序坞、应用菜单、任务分组和通知横幅已有实现或实验路径 | 已有鼠标窗口控件和 File Manager 的 QMP 回归通过记录；原生按钮点击仍有偶发合成输入超时，更广 GUI 交互仍需验收 |

鼠标已有 PS/2 位移修复和主机测试。较早的 QEMU 测试记录显示点击、窗口映射及光标局部刷新通过。最新合成器版本已编译；2026-12-24 的当前合成器有 QMP 指针的原生窗口控制和 File Manager 操作回归通过记录，但原生按钮点击仍有偶发合成输入超时；实机鼠标仍需验证。参考 [图形](graphics.md)、[窗口管理设计](window-manager-compositor-design.md)。

## 系统应用

| 状态 | 项目 |
| --- | --- |
| 部分实现 | 文件管理器、系统设置、桌面与窗口管理、程序坞、任务管理器、终端、通知中心、截图、ZIP 列表、时钟、壁纸、会话锁屏 |
| 仍缺主要功能 | 文件关联、通用终端 PTY 和 shell、设置中多数硬件控制、完整任务资源监控、持久通知和截图管理、账户登录与密码恢复 |
| 尚未实现或未集成 | 录音机、摄像机、图片查看器、VLC 播放器 |

系统设置有 47 类入口，其中许多仅显示状态或待实现。文件管理器可在主目录创建、重命名、复制、移动和操作回收站。会话锁屏可在挂载 `/data` 时保存密码校验值。详见 [系统程序清单](system-apps.md)、[文件管理器](native-file-manager.md)、[设置目录](system-settings.md) 和 [会话锁屏](session-lock.md)。

## 驱动与硬件

| 模块 | 已有成果 | 边界 |
| --- | --- | --- |
| 存储 | FAT、ext4 适配及部分 RAM/QEMU 存储读写路径，AHCI、NVMe 有受限实现；双架构 QEMU 已验证锁屏校验值读回 | 物理磁盘和广泛控制器支持仍需验证 |
| 网络 | lwIP、套接字和指定网卡路径；固定版本 Linux `e1000.ko` 在 QEMU 完成初始化、DHCP、卸载 | `e1000e` 的静态审查不等于网卡已正常运行，其他网卡需分别验证 |
| 图形硬件 | Intel、AMD、NVIDIA 有探测、固件检查或受限 DMA 准备工作 | 原生厂商 GPU 初始化、渲染和硬件加速尚未完成 |
| 输入、音频、USB | PS/2 输入、有限 VirtIO 音频与 USB 协议代码已有实现 | USB 3/4、Type-C/PD、通用无线、蓝牙、物理音频和外设覆盖不足 |
| IOMMU | VT-d、AMD-Vi、SMMUv3 有不同程度的受限路径 | 不能据此认定任意设备、拓扑及 DMA 都可安全使用 |

## 兼容层

| 模块 | 已有成果 | 边界 |
| --- | --- | --- |
| Linux 用户态 | ELF、部分系统调用、mlibc、线程、文件系统、网络和 Wayland 已有运行记录 | Linux ABI/POSIX 仍不完整 |
| Linux `.ko` | Ring 3 隔离、DBT、ELF 装载和 ABI 检查已有实现；指定 `e1000.ko` 有 QEMU 网络验证 | 多模块组目前禁用，任意 `.ko` 和通用硬件适配未完成 |
| Windows `.sys` | PE 装载、部分内核/Storport 兼容与隔离路径；指定 StorAHCI 在 QEMU 完成 READ/WRITE 和读回；本机 Null.sys 在宿主 DBT 测试完成加载和 DriverEntry（ACTIVE），宿主清除其设备初始化标志，完成 CREATE/CLOSE、受限同步 WRITE/READ 以及 QUERY_INFORMATION（class 5 返回 24 字节 FileStandardInformation），并在 x86-64 QEMU 中由 Ring 3 客户端经 runner endpoint 完成 OPEN/WRITE/READ/QUERY_INFORMATION/CLOSE；本机 volume.sys 在宿主完成 DriverEntry、AddDevice、软件 PnP START、软件 PnP REMOVE 和 DriverUnload，并在 x86-64 QEMU 中达到 DriverEntry completed/endpoint active | Null.sys 已通过 OS endpoint 验证 SystemBuffer READ/WRITE（offset 0）和 QUERY_INFORMATION；volume.sys 的软件 PnP remove/DriverUnload 已在宿主 DBT 验证，但 QEMU 中 driver manager 请求的有序停止/卸载尚未验证，其非 PnP I/O 未支持；MDL/direct、仅 UserBuffer、异步 I/O、通用设备控制与卸载未验证，AArch64-host runner 未运行；StorNVMe 仍有未建模功能，任意 `.sys` 兼容未完成 |
| Windows `.exe`/DLL | 有限 AMD64 PE/Win32 装载与部分 API 桥接；kernel32 新增原子/字符串/编码转换/临界区/TLS/虚拟内存等 44 个用户态导出并通过 QEMU Win32 smoke；受限 ucrtbase 与 API-set 转发 DLL 已运行真实 UCRT CUI hello | Wine、Proton、DXVK 等完整栈未集成，完整 CRT/线程/SEH 与通用应用兼容未完成 |

参考 [驱动隔离](driver-binary-sandbox.md)、[Linux 模块组](linux-ko-module-groups.md)、[Windows 驱动边界](windows-driver-reimpl-integration.md)、[应用兼容栈](windows-compatibility-stack.md)。

## 本次核查与证据

- 文件管理器已支持按卷保存原路径、恢复时禁止覆盖以及递归永久删除。x86-64 QEMU 已验证文件和非空目录的移动、恢复与删除。
- Linux 文件打开和 `fcntl` 支持普通文件及目录的 `O_NONBLOCK` 状态，重复描述符共享该状态。x86-64 与 AArch64 已运行对应的 Linux 测试。
- x86-64 压力启动曾出现 TLB 确认超时。已为未确认的核心增加有界 NMI 重发，并保护本地 APIC 命令写入；超时仍会停止内核以保护页表安全。长期压力验证仍需继续。

- x86-64 QEMU 通过锁屏设置、错误密码拒绝、限速、解锁、重启恢复和文件管理器操作。记录见 `build/qemu-x86-wayland-file-manager-lock-credential-access.log`。
- AArch64 四核 QEMU 通过 NVMe 挂载、锁屏恢复和非授权凭据访问拒绝。记录见 `build/qemu-aarch64-wayland-lock-credential-access.log`。

- 当前分支为 `main`，HEAD 为 `f967b0cb`。先前指定的 `9bac3e4b` 是其祖先，其后有 50 个提交。
- 本次主机测试通过 `test-ps2-mouse-host.ps1`、`test-linux-record-locks-host.ps1` 和 Python 测试集的 24 个测试。
- 已有 x86-64 内核和最新 Wayland 合成器编译成功记录，分别见 `build/input-ui-v9-kernel.log` 和 `build/input-ui-v10-x86.log`。
- 历史驱动运行证据见 `build/e1000-qemu-final-compat-20261221/os-qemu/serial.log` 和 `build/storahci-isolated-qemu/20261222-001550-501/serial.log`。后者另有 Linux 自测失败，StorAHCI 读写验证通过。
- 旧版鼠标交互记录见 `build/input-ui-v6-pointer-final.log`。较新的 v7 设置窗口测试未完成注入验收。最新 v10 尚未重新运行 QEMU 交互测试。
- 工作区有 39 个已修改的跟踪文件和多项未跟踪文件，包含启动镜像与实验代码。此次核查保留现有修改，未提交或推送。

## 建议开发顺序

1. 使用当前构建重新验证鼠标移动、点击、拖动、窗口缩放和关闭，修复影响实际操作的问题。
2. 完善 OS 自有桌面，优先实现可靠的窗口管理、程序坞、应用启动和文件管理。
3. 补齐系统设置、通知、登录锁屏、终端和持久存储的端到端流程。
4. 按具体驱动和硬件逐项验证 `.ko`、`.sys` 与原生 GPU，保留隔离失败时的拒绝机制。
5. 持续进行双架构、多核和长时间回归测试，建立可重复的通过记录。
