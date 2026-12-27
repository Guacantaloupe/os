# Windows 兼容负责人第一轮报告：审计、支持矩阵、缺口与最小 WDM 生命周期切片

> 报告日期：2026-12-25。工作分支：`kimi/windows-compat-r1`。基线提交：
> `c2b87e3f015eff44227e0dbf5f4d9f09e823fe3b`（即交接文档标注基线 `52e01438` 之后仅多出
> “Add Kimi Windows compatibility handoff brief” 一个提交）。
> 独立 worktree：`C:\Users\scree\Desktop\os-kimi-win`（主工作区 `C:\Users\scree\Desktop\os` 的他人未提交改动未做任何修改）。

## 1. 结论摘要

### 1.1 已完成

- **完成用户态与 `.sys` 双层代码审计**：逐项区分“真实实现（在 OS 内执行）”“部分实现（有界子集/单模型语义）”“stub/占位”“仅模型或源码素材”“未实现”，并单独标出**主工作区未提交的在途改动**，不把在途代码当作基线能力。
- **核实 `ntoskrnl` 剩余实现**（交接文档重点提示）：
  - `third_party/windows-driver-reimpl/src/ntoskrnl/ntoskrnl.c` 共 27,117 行，`NK_EXPORT_COUNT_EXPECTED` 为 **3,360**，本质是 `Nk...` 私有模型 + 导出名字分类清单，**不是可链接 NT 内核**，未定义 `IoCreateDevice` 等 WDM 入口。
  - 链接进 x86-64 内核的 `kernel/src/arch/x86_64/ntoskrnl_round1.c`（仅 53 行）把模型依赖的 `IoCreateDevice` 绑到固定返回 `STATUS_NOT_SUPPORTED` 的 fail-closed 桩，把 `IofCompleteRequest` 绑到 `ud2`；`ntoskrnl_round1_selftest()` 正常启动不调用。
  - `.sys` 运行时真正使用的是 `kernel/user/driver_compat_windows_shims.c` 里的**有界 shim 表**，全部导出表合计 **98 个不重复名字**（含 `SeExports` 数据符号和 18 个 StorPort 导出），其中主力 `NT_IO_DEVICE_10_0_26100_9974_V2` 表为 **80 项**。
- **选定并实现了一个与在途工作不重叠的最小垂直切片**（驱动优先）：真实 PE32+、Native 子系统的最小 WDM `.sys` 完整非 PnP 生命周期闭环：
  `DriverEntry` → `IoCreateDevice`（**命名设备 + 非零 DeviceExtension**）→ `IRP_MJ_CREATE` / `IRP_MJ_DEVICE_CONTROL`（正/负路径）→ 客户端**保持会话不关闭** → manager 请求有序 `STOP`（自动回收会话，触发 guest 内 `CLEANUP` → `CLOSE`）→ `DriverUnload`（硬校验计数并调用 `IoDeleteDevice`）→ runner `exit status = 0` → `START` 重启 → 再次 `DriverEntry` → 重启后新会话 `OPEN/IOCTL/CLOSE` 成功。
- **取得 OS 内运行证据**：用本分支干净 HEAD 新编隔离 x86-64 内核 + 新编 DBT runner + MinGW-w64 DDK 头文件编译的 `.sys`，在 QEMU（`q35`、TCG、4 vCPU、1 GiB）中启动本 OS 执行，串口门禁 `bad=False missing=0 orderErr=`，输出 `Windows WDM lifecycle QEMU PASS`，退出码 0。完整证据归档于 `docs/evidence/windows-wdm-lifecycle-round1/`。
- **修了两处本分支可直接归属的小问题**（均在干净文件 `driver_compat_windows_runner.c`）：
  1. 有序停止路径增加明确的 `DriverUnload starting` / `DriverUnload completed` 串口标记（在 `module_destroy` 清零 module 结构前保存 `had_unload_callback`）。
  2. runner 的 endpoint `DEVICE_CONTROL` 入口原先写 `(control_code & 3U) != 0U`，把 CTL_CODE 的访问位 bits 0..1 当成传输方式位；改为 `(control_code & (3U << 14U)) != 0U`（只放行 `METHOD_BUFFERED` 的 method 位）。

### 1.2 未完成

- **32 位 Windows 用户态/WoW64 原生路径未实现**：PE 加载器硬编码 `0x8664` + `PE32+`（`0x20B`），只接受 `DIR64` 重定位，根进程拒绝 `IMAGE_SUBSYSTEM_NATIVE` 之外还需 GUI/CUI。SteamSetup（i386 PE32，无重定位、固定 `0x400000`）在原生 loader 下无法装载。
- **原生 Win32 DLL 层离 SteamSetup 首窗口差距很大**：没有 Win32 注册表 API、没有 `ole32`/`shell32`/`user32`/`gdi32`/`comctl32`/`comdlg32` 原生 DLL、无 Win32 窗口/消息/对话框管理、无 `CreateMutexW`/`WaitForSingleObject`/`GetVersion`、`LoadLibraryW` 不能从磁盘动态加载新 DLL、无 SEH 分发。
- **UCRT 仅覆盖测试镜像内的有界子集**：`ucrtbase.dll` 与 12 个 API set forwarder 只在专用测试镜像 staging，不是默认全量镜像的一部分，且无宽 argv/env 初始化、无 SEH（`__C_specific_handler` 固定返回 `ExceptionContinueSearch`）。
- **驱动模型不能泛化**：命名设备只在 guest 内部维护，**不进全局 NT 命名空间**；无符号链接、无通用下层设备栈、IRP 只准同步完成、`STATUS_PENDING` 拒绝、无 WDM 通用 DMA/中断服务、无驱动侧注册表 API、KMDF（WDF）未接入 runner。任意真实 `.sys` 兼容远远谈不上“完成”，更谈不上“完美兼容”。

### 1.3 最大风险

1. **把 Ring 3 DBT 沙箱原型误读为完整 NT I/O 管理器**：`.sys` guest 代码是在本 OS 的 **Ring 3 runner 用户进程内由 DBT 解释器执行**（不是 OS Ring 0 内核态执行，也不是宿主机 Windows 内核执行）。这一模型刻意串行化 guest 回调，无法直接承载多线程、异步取消、`STATUS_PENDING`、真实中断/多核并发语义的驱动。
2. **并发本地改动冲突风险**：主工作区 `kernel/src/syscall/syscall.c`、`kernel/src/main.c`、`kernel/src/arch/x86_64/x86_compat*`、`kernel/user/driver_compat_windows_shims.c`、`scripts/test-windows-driver-compat-host.ps1` 等均有未提交改动，且存在未跟踪的 `windows_wdm_ioctl_*` 在途切片（与本切片只差卸载/命名设备部分）和未跟踪的 `x86_wow64_compat_*`（**Linux** WoW64 自测，非 Windows NT WoW64）。集成前必须先由所有者提交这些在途改动。
3. **IOCTL method mask 修复只完成了一半**：他人未提交改动修了 `driver_compat_windows_shims.c` 的 `WINDOWS_IOCTL_METHOD_MASK`（`0x03U` → `0x03U << 14U`），但基线代码里 **shims.c 宏与 runner.c 入口掩码是两处独立错误**。本分支在不改他人脏文件的前提下只改了 runner.c；合并时必须两边都保留，否则 `METHOD_BUFFERED` + `FILE_READ_ACCESS`/`FILE_WRITE_ACCESS` 的 IOCTL 仍会在其中一层被误拒。
4. **构建/镜像产物卫生**：工作区 `build/` 和 `esp/` 中的 `kernel32.dll`（实测 38 或 57 个导出）、`ucrtbase.dll`（85 个导出）是旧轮次快照，晚于它们的源码已有约 141 个 Win32 API / 185 个 UCRT 函数导出。以二进制产物判断支持面会严重低估；以文档或导出名判断又会高估语义。本报告同时标注“源码/脚本声明”和“二进制实测”。

## 2. 审计口径、证据等级与目标版本

### 2.1 分类定义

| 标签 | 含义 |
|---|---|
| 真实实现 | 在本 OS 运行时有完整受限功能逻辑，非空壳/非固定返回值，并有对应代码与测试路径 |
| 部分实现 | 只覆盖明确子集、单一执行上下文、特定结构布局或特定 NT build profile |
| stub/占位 | 固定返回成功/失败/`ExceptionContinueSearch`、只保存指针、no-op 或仅检查名字存在 |
| 仅模型/源码素材 | clean-room C 代码、COFF 编译检查或导出清单存在，未接入可装载该二进制的运行时 |
| 未实现 | 无对应模块、导出或内核路径 |

### 2.2 证据等级（严格区分）

- **E-OS（本轮新 OS 内证据）**：本轮在本机用 QEMU 启动本 OS 内核，guest 代码在 OS Ring 3 runner 内执行产生。只有第 4 节的 WDM 生命周期切片属于此类。
- **E-HOST（本轮宿主模型证据）**：`tests/windows_wdm_lifecycle_host_test.c` 在宿主进程里链接 OS 的 DBT 解释器/shim 跑同一个 `.sys`。只作预检，**绝不冒充 OS 证据**，输出字符串显式包含 `HOST MODEL` 与 `not OS runtime evidence`。
- **E-HIST（仓库已有/工作区现存历史日志）**：用于描述 Null.sys、volume.sys、Win32/UCRT 冒烟的既有状态，本轮**未重新运行**它们的完整验收。
- **E-DOC（仅文档记录）**：文档记载但当前工作区找不到对应日志文件的记录（例如 `build/qemu-x86-windows-storahci.log` 当前不在工作区）。

### 2.3 目标版本

- **内核驱动目标**：Windows 10/11 x64，PE32+（`Magic=0x20B`），`IMAGE_SUBSYSTEM_NATIVE`（`1`），WDM 模型绑定 `NT_IO_DEVICE_10_0_26100_9974_V2`（目标 NT build `10.0.26100.9974`）。`DRIVER_OBJECT` 与 `DEVICE_OBJECT` 尺寸 `0x150`（`driver_compat_windows_shims.c:149-150`）声明按 9974 PDB profile 绑定；`IRP` 尺寸 `0xD0`、`IO_STACK_LOCATION` 尺寸 `0x48`（`:152`、`:163`）来自本地 WDM 头文件，其中 `0x48` **尚未通过目标 PDB 核验**。KMDF 不作为本阶段目标。
- **用户态目标（战略优先级）**：32 位 i386 Windows 程序（PE32，`Machine=0x14C`），优先 SteamSetup/Steam 所需子集。SteamSetup 精确样本哈希（本轮已在本机 `C:\Users\scree\Downloads\SteamSetup.exe` 核对 `sha256sum` 一致，**未解包、未执行、未交给宿主安装器**）：
  `7d3654531c32d941b8cae81c4137fc542172bfa9635f169cb392f245a0a12bcb`。

## 3. 当前 Windows 支持矩阵

### 3.1 代码资产审计总览（`.sys` 方向）

| 文件 / 资产 | 判定 | 审计依据与边界 |
|---|---|---|
| `kernel/user/driver_compat_windows_pe.c`（1,065 行） | 部分实现 | 真 AMD64 Native PE32+ 解析、节映射（区分 R/W/X 权限，拒绝 W+X 或受限映射）、`DIR64` 重定位、名字/ordinal 导入交给 profile resolver 写 IAT、`DRIVER_OBJECT`/`DRIVER_EXTENSION` 构造（28 个 MajorFunction 槽位、boot 入口 thunk 调用 DLL entry 式 DriverEntry）、LoadConfig `SecurityCookie`（偏移 `0x58`）播种。**不含 `.sys` TLS 目录/TLS 回调处理**，不建全局 NT 对象目录。 |
| `driver_compat_windows_module.c`（2,222 行） | 部分实现 | 串行单 guest 状态机：`LOADED`→`ENTRY_RUNNING`→`ACTIVE`→（请求/PnP/Storport/DPC 子状态）→`UNLOAD_RUNNING`→`STOPPED`；严格拒绝重入、并发 dispatch、IRQL/spinlock 未归零的 stop；`module_stop` 无 `DriverUnload` 时直接转 `STOPPED`，否则重启 Windows ABI 调用 `DriverUnload`；`destroy` 检查 MMIO 映射清空与 PnP detach 状态。 |
| `driver_compat_windows_shims.c`（8,930 行） | 部分实现 / 部分 stub | 注册了 98 个不重复名字（`nt_io_device` 表 80 项 + StorPort 18 项 + 基础表重叠项）。详见 3.2 各函数语义。含大量对 guest 内存范围、类型/尺寸魔数、IRQL、链表的强校验（质量好），但模型只服务单 vCPU 串行上下文。 |
| `driver_compat_windows_runner.c`（本分支修改前 6,977 行） | 部分实现 | 每驱动独立 Ring 3 ELF 进程；DBT 解释器默认执行（`--native-dbt` 才选 x86 原生翻译后端）；加载 guest、调用 `DriverEntry`、捕获回调、投递 bounded endpoint RPC（OPEN/CLOSE/DEVICE_CONTROL/READ/WRITE/QUERY_INFORMATION）、支持 manager 控制消息触发有序停止（关会话 → CLEANUP/CLOSE → 受限 PnP REMOVE → `DriverUnload` → MMIO/DPC/堆清理 → `exit(0)`）。 |
| `kernel/src/arch/x86_64/ntoskrnl_round1.c` + `ntoskrnl.c` 模型 | 仅模型/源码素材 + fail-closed 桩 | 模型含 `Nk...` 内部自测与 3,360 项导出名字表；`ntoskrnl_round1.c` 明确把 `IoCreateDevice` 返回 `0xC00000BB`、把 `IofCompleteRequest` 设为 `ud2`。不构成驱动运行能力。 |
| `third_party/windows-driver-reimpl/src/wdf01000/wdf01000.c`（359 行） | 仅模型/源码素材（部分 KMDF 模型） | 文件末尾自述“The object model, the power state machine and the WDFLDR binding are GAPs”。runner 的导入 profile 没有 `WdfDriverCreate`/`WdfLdr` 绑定，packager 也不编译链接它（`package-windows-driver-compat.py:410-416` 只编 runner/pe/shims/module 等源文件）。**KMDF 二进制驱动目前无法经此路径加载**。 |
| `third_party/windows-driver-reimpl/` 的 582 个 C 文件（409 驱动源码 + `ntoskrnl.c` + 172 个 Win32 源码，分布在 168 个 Win32 组件目录） | 仅模型/源码素材（一处例外见下） | `scripts/build-windows-driver-reimpl.ps1` 用 MinGW 把它们编成 COFF `.o` 做语法/类型检查。**例外**：`src/win32/msvcrt/msvcrt.c` 被 `scripts/build-windows-msvcrt-dll.ps1` 真正编译链接进 guest `msvcrt.dll`（配 `windows_msvcrt_heap.c` 堆桥接与 45 项 `config/windows/msvcrt.def` 导出）。其余 Win32 目录（含 `user32`、`ntdll`、`ole32`、`shell32`、`advapi32` 等）**未**进入原生 PE 运行时。 |
| 主工作区未提交在途 WDM IOCTL 文件 | 未提交在途，**不计入基线** | `tests/fixtures/windows_wdm_ioctl_driver.c`、`kernel/user/windows_wdm_ioctl_test.c`、`tests/windows_wdm_ioctl_host_test.c`、`scripts/build-windows-wdm-ioctl-fixture.ps1`、`scripts/test-windows-wdm-ioctl-{host,qemu}.ps1`、`config/driver-windows-wdm-ioctl-test.json`，及对 `shims.c`（修 `WINDOWS_IOCTL_METHOD_MASK`）和 `test-windows-driver-compat-host.ps1` 的修改。主工作区有一次 `build/windows-wdm-ioctl-qemu/20261225-050402-978/`，但目录里无 `serial.log`，**未见 OS 内运行证据**（本报告不评判其结果，只记录观测到的事实）。 |

### 3.2 最小真实 `.sys` 支持矩阵

| 能力 | 当前判定 | 当前真实语义与限制 | 本轮新增 OS 证据 |
|---|---|---|---|
| PE 解析 / 文件格式门禁 | 部分实现 | AMD64、`PE32+`、Native 子系统、可执行文件标志、入口非 0；`IMAGE_FILE_DLL` **不是**必需条件（`driver-binary-sandbox` 文档已修正）；拒绝 i386/PE32。 | 是（`.sys` 通过 loader/packager/DBT 三重检查并在 OS 内加载；host test 另验 PE32 机器码被 `pe64_inspect_image` 拒绝） |
| 映像映射 / 重定位 / W^X | 部分实现 | 按节映射 R/W/X 权限；只支持 `IMAGE_REL_BASED_DIR64`（类型 10），`pe64_visit_relocations` 遇到其他类型失败关闭；页对齐与 RVA 越界严格校验。 | 是（基址 `0x140000000` + `/dynamicbase` 的 `.sys` 在 guest 内运行） |
| 导入解析 / IAT | 部分实现 | 只解析 profile 白名单内符号（`nt_io_device` 80 项，全部表去重 98 名）；支持 `SeExports` 合成数据导入；不在表内的导入在 DriverEntry 前拒绝。**profile 名字可解析 ≠ 函数语义完整**。`scripts/audit-windows-driver-imports.py` 仅做静态名字比对。 | 是（3 个导入 `IoCreateDevice`/`IoDeleteDevice`/`IofCompleteRequest` 全部注册并实际调用） |
| `.sys` TLS / LoadConfig / CFG | 部分实现 | 支持 LoadConfig `SecurityCookie` 读取和播种（runner 日志 `windows driver cookie setup result = 0`）；**无 `.sys` TLS 目录/TLS 回调处理**，无 CFG/LoadConfig 完整语义。 | Cookie=0（无 cookie 字段）路径通过 |
| `DriverEntry` | 部分实现 | 在 Ring 3 DBT guest 中以 Windows x64 ABI 调用 `(DriverObject, RegistryPath)`；`RegistryPath` 为合成服务路径数据；返回非 `NT_SUCCESS` 则模块失败；通过后清除已链接设备 `DO_DEVICE_INITIALIZING`。 | 是（首次与重启后共两次 `DriverEntry completed; guest isolated`） |
| `DRIVER_OBJECT` / `DEVICE_OBJECT` 布局 | 部分实现 | `DRIVER_OBJECT`/`DEVICE_OBJECT` 均为 `0x150`，`DRIVER_OBJECT` 偏移布局有 `_Static_assert`（`driver_compat_windows_pe.c:42-52`）；`DriverExtension.AddDevice` 捕获；`IoGetCurrentIrpStackLocation` 由 DDK 头内联读 `CurrentStackLocation`。 | 是（回调读取 stack 参数与 DeviceExtension 全部正确） |
| 设备创建 `IoCreateDevice` | 部分实现 | 真 guest 堆分配 `0x150 + DeviceExtensionSize`、写 Type/Size/DriverObject/NextDevice/Flags（`DO_DEVICE_INITIALIZING`/`DO_EXCLUSIVE`）/Characteristics/Flags/DeviceExtension/StackSize=1，并挂到 `DriverObject->DeviceObject` 链头；`Extension` 指向尾部扩展。**设备名只校验 `UNICODE_STRING` 合法性，不注册任何全局 NT 命名空间**（shim 注释 `driver_compat_windows_shims.c:2758`）；`Exclusive` 只映射 flag；无 `IoCreateDeviceSecure`、无 `IoCreateSymbolicLink`（未在 98 个注册名中）。 | 是（`\Device\KimiWdmLife` + 24 字节 DeviceExtension + `DO_BUFFERED_IO`） |
| 设备删除 `IoDeleteDevice` | 部分实现 | 校验 Type/Size/DriverObject 归属、tagged 分配所有权、禁止删除 PDO/attach FDO；从驱动设备链摘除并释放 guest tagged 内存。失败时 `shim` 返回 `-1` 触发 hostcall 失败（不是 Windows `VOID` 静默语义）。 | 是（`DriverUnload` 调用后 host model test 验证 `DriverObject->DeviceObject == 0`，QEMU 内无 fault 完成 stop） |
| IRP major / minor 分发 | 部分实现 | 非 PnP 分发支持 `CREATE(0)`、`CLOSE(2)`、`READ(3)`、`WRITE(4)`、`QUERY_INFORMATION(5)`、`DEVICE_CONTROL(14)`、`CLEANUP(18)`。`MajorFunction` 未填的槽位在 `module_dispatch` 直接拒绝（本 host test 用 `WRITE` 验证）。PnP 仅 `IRP_MN_START_DEVICE`/`IRP_MN_REMOVE_DEVICE` 受限单栈模型，Power 有单独受限入口。无通用 `minor` 传递/设备栈顶指针推进语义。 | 是（CREATE/CLEANUP/CLOSE/DEVICE_CONTROL 四种 major 在 OS guest 内实际进入回调） |
| IOCTL | 部分实现（本轮未改 shims 层缺陷） | 设计上只允许 `METHOD_BUFFERED`，缓冲上限 1 MiB，`SystemBuffer` 由 runner 从 MemoryObject 拷入/按 `Information` 拷出（`Information <= output_bytes` 强校验）。**基线两处 method mask 错误**：`shims.c:196` `WINDOWS_IOCTL_METHOD_MASK` 为 `0x03U`（他人未提交改动已修此宏），`runner.c:5856` 原为 `(control_code & 3U)`（本分支已修为 `3U<<14U`）。两处合并前，访问位非 0 的 buffered IOCTL 仍会误败。METHOD_IN_DIRECT/OUT_DIRECT/NEITHER 不支持。 | 是（`FILE_ANY_ACCESS` + `METHOD_BUFFERED`：ECHO 16 字节 XOR + 尾字节不动断言、INFO 0 入 32 出、8 字节短输出 `STATUS_BUFFER_TOO_SMALL(0xC0000023)`、未知码 `STATUS_INVALID_DEVICE_REQUEST(0xC0000010)` 全通过）。**访问位非 0 的 code 本轮刻意未测**（避免依赖在途 `shims.c` 修改） |
| IRP 完成 / `IofCompleteRequest` | 部分实现 | **只允许同步完成**：每个请求必须恰好一次 `IofCompleteRequest` 且 IRP 地址等于当前活动 IRP；`STATUS_PENDING` 明确拒绝（`shims.c:2961-2966`）；`PriorityBoost` 忽略；无 APC/IOCP/取消例程/完成例程。`IoAllocateIrp` 只放行 `StackCount==2 && ChargeQuota==0` 的特定形态（`:2349-2351`）。 | 是（每次 CREATE/CLEANUP/CLOSE/IOCTL 都走一次且仅一次完成；重复/遗漏完成会失败） |
| PnP / Power | 部分实现 | 仅在 `AddDevice` 存在时构造单个 guest 合成 PDO（软件清单无硬件或单授权 BAR）、`IoAttachDeviceToDeviceStack`/`IoDetachDevice`、单层 `IoCallDriver`/`IofCallDriver` 转发到合成总线，`IoForwardIrpSynchronously` 仅限同一 start/remove；Power 有 `PoCallDriver`/`PoStartNextPowerIrp` 局部模型。非 PnP 驱动本切片不挂 PDO（也验证了 `module_dispatch` 不要求 `pnp_started` 当 `add_device==0`）。 | 本轮测的是非 PnP 路径（无 PnP 声明）；volume.sys 的受限 PnP/停止重启仅作 E-HIST 引用 |
| 卸载 / 停止 / 重启 | 部分实现（本切片核心补强点） | manager 控制通道发送 kernel 来源的 `OS_DRIVER_CONTROL_ORDERLY_STOP`（带私有 endpoint flag 和 `sender_group_id` 防伪造）→ 关闭私有服务端点、拒绝排队调用 → `runner_close_sessions_for_stop` 对所有活动会话依次跑 `CLEANUP`→`CLOSE` 并释放 `FILE_OBJECT` → 受限 PnP remove → `DriverUnload` → DPC/MMIO 清理 → `module_destroy` → `runner_exit(0)`。manager 等旧线程组 quiesce 后 `START` 重开同一稳定 endpoint。 | **是**：客户端持有会话不 CLOSE；STOP 后自动 CLEANUP=1/CLOSE=1；guest `DriverUnload` 在计数不符时主动写空地址 fail-stop，只有计数全对才删设备并成功返回；日志见 `DriverUnload completed`、`runner exit status = 0`、重启后再次 `DriverEntry` 及 `restart IOCTL PASS` |
| 池 / 内存管理 | 部分实现 | 5 个池导出（`ExAllocatePool2`、`ExAllocatePoolWithTag`、`ExAllocatePool`、`ExFreePoolWithTag`、`ExFreePool`）映射到约 2 MiB 的受限 guest 堆（带 tag 与分配表跟踪，最多 128 项等模型边界）；非真实分页池/非分页池/会话池、无 lookaside list。 | 设备对象分配/释放走了池路径（3 导入 fixture 未直接 import 池 API） |
| MMIO / DMA | 部分实现 / WDM DMA 未实现 | `MmMapIoSpace`/`MmUnmapIoSpace` 仅映射 manifest 授权的单个 PCI BAR 子区间；无硬件授权时 MMIO/DMA/IRQ 全部不可用。**通用 WDM DMA**（`HalGetAdapter`、`IoGetDmaAdapter`、`IoAllocateAdapterChannel`、`MmAllocateCommonBuffer` 等）均未注册。StorPort 另有单请求 SG 列表、common buffer 与 IOVA/IOMMU 映射子集（仅 Storport profile）。 | 未测硬件 MMIO/DMA（本切片为纯软件驱动） |
| IRQL / 自旋锁 | 部分实现 | 9 个 Ke 自旋锁/IRQL 导出注册；guest 内维护 `current_irql` 和锁深度栈，串行单执行流模拟 DISPATCH_LEVEL 提升/恢复；dispatch/complete 后 `runner_guest_irql_quiescent()` 强制检查归零。**无真实并发抢锁、无多 vCPU 同时执行 guest**。 | 本 fixture 未用自旋锁（未 import），回调结束时 IRQL=0 检查通过 |
| DPC / Timer | 部分实现 / Timer 未注册 | `KeInitializeDpc`/`KeInsertQueueDpc`/`KeRemoveQueueDpc` 注册并测过 host 测试（重排、重复抑制、callback 期间再入队延迟到当前调用结束）；DPC 在 runner 静止边界串行执行。`KeInitializeTimer`/`KeSetTimer`/`KeSetTimerEx` **不在注册表内**。 | 未在本 fixture 测 DPC（`runner_orderly_stop` 的 `runner_dpc_drain()` 空队列通过） |
| Event / Mutex / 同步等待 | 部分实现 | `KeInitializeEvent`/`KeSetEvent`/`KeClearEvent`/`KeWaitForSingleObject`/`KeInitializeMutex`/`KeReleaseMutex` 注册。`KeWaitForSingleObject` 限制 `IRQL<=1`、`Executive`、`KernelMode`、`Alertable=FALSE`，且**不支持真实竞争线程等待队列**（`:5720-5722` 注释明示）；条件不满足或需真正阻塞时失败关闭。 | 未在本 fixture 测 Event/Mutex（注释明确限制） |
| Remove Lock / 引用计数 | 部分实现 | 5 个 RemoveLock 导出注册（有 host 测试）；`ObfDereferenceObject` 有界模型。 | 未在本 fixture 测 |
| 驱动注册表语义 | **基本未实现** | `ZwOpenKey`/`ZwCreateKey`/`ZwQueryValueKey`/`ZwSetValueKey`/`RtlQueryRegistryValues`/`IoOpenDriverRegistryKey` 均未注册；仅 StorPort 的 `StorPortRegistryRead` 等有受限局部模型。`RegistryPath` 只是传给 DriverEntry 的字符串数据，不能用它做注册表查询。 | 无（明确未实现） |
| 对象命名空间 / 系统线程 / 安全 ACL | 部分实现 / 多为未实现 | 无 `PsCreateSystemThread`、无 `ObReferenceObjectByName`/`ObOpenObjectByName`、无 `IoRegisterDeviceInterface`。14 个 `Rtl*SecurityDescriptor`/`Rtl*Acl`/`ObSetSecurityObjectByPointer`/`SeExports` 做 guest 内 SID/ACL/SD 结构校验与合成只读数据（`shims.c` 注释明确“do not enforce object access control”）。 | 无 |
| KMDF / WDF | **未接入运行时** | `Wdf01000`/`WdfLdr` 不在 runner shim 表与链接源中；`wdf01000.c` 只是局部对象/电源/队列模型素材。 | 无 |

### 3.3 其他真实 `.sys` 样本现状（非本轮重跑，按证据等级标注）

- **`Null.sys`（本地 Windows 样本）**：27 个导入全部注册（含 `SeExports` 合成数据）。文档与工作区现存日志 `build/windows-null-qemu/serial-null-io.log`（2026-12-24 02:09）包含 `[user:win-null-io] windows driver endpoint IO test: PASS`（E-HIST）。本轮 QEMU 中该基础 ESP 自带的 Null runner 也同时启动并输出 `DriverEntry completed` 和 `endpoint request service active`（E-OS，但本轮门禁不对 Null 的读写断言）。其 DeviceControl 与卸载在 Null 历史测试里未覆盖。
- **`volume.sys`（本地 Windows 样本）**：7 个导入注册，host 测试跑通 AddDevice、软件 PnP START、REMOVE、DriverUnload；`build/windows-volume-multicycle/serial-volume-multicycle-pass1.log` 现存，含多轮 `orderly stop completed` 与 `[user:windows-driver-stop-test] windows driver stop test: PASS`（E-HIST）。其非 PnP 分发仍因转发到未建模下层 PDO 而不支持。
- **`StorAHCI`（Windows `10.0.26100.9974` 样本）**：文档内部有新旧结论层叠——`docs/windows-driver-reimpl-integration.md:409-470` 的旧段落记录 WRITE 后读回全零，而同文件 `:630-648` 的较新段落记录 READ(16)、WRITE(16) 和 readback 在 TCG/WHPX 四 CPU 下通过，且 `docs/windows-compatibility-stack.md:1200-1210` 也记录读写回读通过。当前工作区**未找到**文档引用的 `build/qemu-x86-windows-storahci.log` 文件，因此按 **E-DOC** 处理，本轮未重跑，不作为本轮已验证结论。
- **`StorNVMe`**：文档（`docs/windows-driver-reimpl-integration.md:58-92`）明确记录初始化在性能选项查询后失败（要求 perf flags 低 4 位，runner 返回 0），未注册块端点、未完成块 I/O；即使有 Identify Controller/Namespace 的 DMA 动作，也不能写成 NVMe 驱动可用。
- **其他审计样本**：`virtualstoragevss.sys` 曾有 71 个导入仅 15 个注册（56 缺失，含 `WMILIB.SYS!WmiSystemControl`、PnP/power、事件、MDL、work item、资源 API；之后是否变动文档标注“未重新审计”）；`wmiacpi.sys` 样本版本 `10.0.26100.1150` 与 profile 钉死的 `9974` 不匹配，且有 13 个未解析导入，当前策略为 DriverEntry 前拒绝（版本对齐原则是正确的）。

### 3.4 Windows 用户态支持矩阵（重点 32 位 / SteamSetup）

| 能力项 | 当前判定（原生 OS 层） | 审计依据与具体缺口 | 与 SteamSetup 首窗口的关系 |
|---|---|---|---|
| PE32 / i386 映像加载 | **未实现** | `kernel/src/arch/x86_64/pe_format.c:6,8` 写死 `0x8664` 与 `0x020B`；`pe64_visit_relocations`（`:638`）只接受重定位类型 10（`DIR64`）；`pe.c:415-416` 根进程要求 GUI/CUI 子系统。PE32 无加载器。 | **硬阻塞**：SteamSetup 是 `0x14C` i386、无重定位表，必须固定在 `0x400000` |
| `.sys` 走普通 PE 进程加载 | 拒绝（设计如此） | `driver-binary-sandbox` 路线将 Native 子系统 `.sys` 与 GUI/CUI 应用隔离，`.sys` 只能走独立 Ring 3 runner。 | 正确隔离，无问题 |
| 64 位 PE32+ Loader / 模块映射 | 部分实现 | `pe.c` 支持 AMD64 GUI/CUI 根映像、命名+ordinal 导入解析、API-set/转发解析辅助、ASLR/基址重定位、W^X 节权限、模块回收；boot 期自测标记 `Windows PE32+ DLL/named+ordinal-imports/IAT/ASLR/W^X/reclaim PASS`（`main.c:981`）。模块数上限 64（`win64_process.h:7`）。 | 仅对 64 位有效，不能直接跑 32 位 PE 或 32 位插件 |
| 动态 `LoadLibrary` / `GetProcAddress` | 部分实现（**LoadLibrary 非真动态加载**） | `windows_pe_dll_smoke.c:553` 的 `LoadLibraryW` 只是 `GetModuleHandleW` 查已映射模块再 `win32_module_reference_adjust(entry, 1)` 调引用计数，**不从 VFS 读取/映射新 DLL，也不调用新模块 DllMain**；`LoadLibraryExW` 未导出。`FreeLibrary` 只减引用计数。`GetProcAddress`（`:816`）按名/ordinal 解析并处理 forwarder 递归深度。 | **硬阻塞**：NSIS 要 `LoadLibraryExW` 从 `$PLUGINSDIR` 加载 `System.dll`、`nsDialogs.dll` |
| PEB / TEB / 进程参数 / Loader 链表 | 部分实现（仅 x86-64） | `sched.c:1315` `thread_create_windows_x64_user` 建 1 页参数 + PEB + TEB；`win64_process.h` 固定 TEB 前缀 `0x70` 字节（`Self`@0x30、`PEB`@0x60、`LastError`@0x68、`TLS` 指针等）、PEB 前缀 `0x38`（`ImageBase`@0x10、`Ldr`@0x18、`ProcessParameters`@0x20、`ProcessHeap`@0x30）、`RTL_USER_PROCESS_PARAMETERS` `0x88`；`win64_map_loader_data` 建三条 LDR `LIST_ENTRY` 链（`InLoadOrder`@0x10 等偏移断言在 `win64_process.h:140-145`）。限制：TEB `ExceptionList=UINT64_MAX`；命令行 buffer 只有映像路径本身（`sched.c:1385` 起），未拼完整 argv；环境块固定 `PATH=/ext TEMP=/ext TMP=/ext USERPROFILE=/ext`，非盘符路径。 | 32 位需要独立的 PEB32/TEB32（`WOW64` TEB 双视图）与 32 位 LDR 项布局，当前为零 |
| WoW64（32 位 Windows 代码执行） | **基线未实现** | 基线没有 Windows `THREAD_SYSCALL_WINDOWS_X86` personality 或 32 位 NT syscall 层。`syscall.c:15785` 的 WoW64 GS base 处理属于 **Linux/Wine 新 WoW64** personality。工作区未跟踪的 `x86_wow64_compat_payload.S` / `x86_wow64_compat_selftest.c` 也是 `linux-wow64-compat` + `linux_signal_x86_64.h`（Linux 信号 ucontext）且**未提交**。 | **硬阻塞**；但 Wine 新 WoW64 路线只需要内核执行 i386 代码 + Wine 自带 64 位 Unix DLL 提供 Win32，**不要求 OS 原生实现全套 Win32**（见第 4 节路线选择） |
| NT 原生接口（`ntdll` / `Nt*` / `Zw*`） | **未实现（原生用户态）** | 无运行时 `ntdll.dll`；`kernel/user` 只有 `kernel32`/`ucrtbase`/`msvcrt` 片段。Win32 程序通过内核自定义 syscall（`SYS_WIN32_*` 42–60、103–117）和少量 native syscall（如 CPU_INFO）服务，不走 NT `Nt*` syscall 号/`int 0x2e`/`syscall` ntdll 存根约定。 | 原生路径硬阻塞；Wine 路径由 Wine 自带 `ntdll.dll` 把 NT syscall 转成 OS Linux ABI |
| kernel32 原生导出与文件/路径/编码 | 部分实现（x64） | 源码 `windows_pe_dll_smoke.c` 有 **143 个 `__declspec(dllexport)` 函数**（含 2 个 smoke 测试导出；文档口径为 kernel32 141 个 API）。覆盖文件 open/read/write/close/属性/时间/查找/目录/移动/磁盘空间/路径、环境变量（大小写不敏感）、启动信息、`GetProcAddress`/`LoadLibrary`/`FreeLibrary`、QPC（固定 1000 Hz，10 ms tick 粒度）、FileTime 转换（固定 UTC）、`MultiByteToWideChar`/`WideCharToMultiByte`（仅 `CP_UTF8` 和 7-bit ASCII `CP_ACP`，非 ASCII ANSI 返回 `ERROR_NO_UNICODE_TRANSLATION`）、基础原子操作。`CreateFileA` 在源码里有定义（`windows_ucrtbase.c` extern 引用它），但属于 A 系列 ASCII 路径层。**注意**：当前磁盘上的 `esp/kernel32.dll`（38 导出）和 `build/x86_64/user/kernel32.dll`（57 导出）均落后于源码。 | SteamSetup stub 单独要 66 个 KERNEL32 导入，其中 `GetVersion`、`CreateMutexW`、`WaitForSingleObject`、`CreateThread`、`CreateProcessW`、`SetEnvironmentVariableW`、`GetWindowsDirectoryW`、`GetSystemDirectoryW`、`GetShortPathNameW`、`SearchPathW`、`GetPrivateProfileStringW`、`WritePrivateProfileStringW`、`LoadLibraryExW`、文件映射等大量符号缺失或语义不足；路径模型是 `/ext` 不是 `C:\...` |
| Win32 同步 / 进程线程 / TLS | 部分实现（极窄） | 临界区 8 函数用 guest atomics + 递归计数，竞争时 `Sleep(0)` 且无多线程测试；`TlsAlloc/Free/GetValue/SetValue`（`TlsGetValue` 在 `:2422`）使用**进程全局 64 槽数组 `win32_tls_values`**（注释与文档均明确非每线程隔离）；`GetCurrentThreadId`/`GetCurrentProcessId` 走 syscall。**无 `CreateThread`、`CreateMutexW`、`CreateEventW`、`WaitForSingleObject`、`WaitForMultipleObjects`**（grep 均无导出）。 | SteamSetup `.onInit` 明确要 `System::Call kernel32::CreateMutexW("SteamSingleInstance")`；`CreateThread` 和 `WaitForSingleObject` 都在 66 个直接导入内 |
| 虚拟内存 API | 部分实现（x64） | `VirtualAlloc`/`VirtualFree`/`VirtualProtect`/`VirtualQuery` 有 syscall 支持（106–109）。限制：`VirtualAlloc` 只支持 `MEM_RESERVE|MEM_COMMIT` 合并申请（上限 128 MiB、128 槽跟踪、从 4 GiB 向上找 64 KiB 对齐），`VirtualFree` 只支持整体 `MEM_RELEASE`（不支持 decommit/reserve-only 分离）。 | 32 位 `VirtualAlloc` 地址范围（`<4GB`）与分配粒度/保留语义未实现 |
| MSVCRT（`msvcrt.dll`） | 部分实现（真实构建并接入 x64 PE 路径） | 编译 reimpl `msvcrt.c` + OS `windows_msvcrt_heap.c`，45 个 `msvcrt.def` 导出（malloc/free/qsort/bsearch/字符串/mem*/ctype/strtol 等；磁盘上 `build/windows-dll/msvcrt.dll` 实测 45 导出，与 def 一致）。有 boot 自测 `Windows PE -> msvcrt -> kernel32 malloc/free/string ABI PASS`（`main.c:1352`）。`signal` 类不在其中；堆句柄是 kernel32 进程局部模型。 | SteamSetup 主 stub 不 import CRT，首窗口插件（System、nsDialogs）直接 import 也不含 MSVCRT；`StdUtils.dll`（仅收尾/杀进程路径）要 24 个 MSVCRT 符号，非首窗口门槛 |
| UCRT / API set | 部分实现（专用测试镜像） | `windows_ucrtbase.c` 用 `UCRT_API` 导出 185 个函数（源码 `grep -c UCRT_API` 为 186 含宏定义行；构建脚本 `build-windows-ucrtbase-dlls.ps1` 校验 185 项导出及 12 个 `api-ms-win-crt-*` forwarder DLL）。`windows_apiset_stub.c` 仅返回 0 的链接占位对象，API set DLL 只靠 `.def` forwarder（`$export = ucrtbase.dll.$export`）跳转。已在 OS 内跑过 clang64 hello（非 MinGW GCC 原始 hello）验证 stdio/宽格式化/字符串/qsort/文件流/errno/TLS 回调等（E-DOC 引用 `docs/windows-compatibility-stack.md`）。限制：单线程全局 `errno`、`strtok`/`gmtime` 静态缓冲、UTC/C locale、`___lc_codepage_func`/`___mb_cur_max_func` 固定返回常量、宽流输出非 ASCII 变 `?`、宽输入 `>0x7F` 报 EILSEQ、`%a/%A`/`%Lf` 占位、`swprintf`/`_snwprintf` 截断语义与 MSVC 有偏差（文档自述）、`fpos_t` 限 32 位 long、无 `scanf` 家族、无宽 argv/env（`_configure_wide_argv`/`_initialize_wide_environment` 为 no-op，`windows_ucrtbase.c:366,376`）、`signal` 只存指针不投递（`:790`）。**默认全量构建不 staging 这组 DLL**。 | SteamSetup 不依赖 UCRT；首窗口门槛不在 UCRT，强行补 UCRT 不会推进 SteamSetup |
| 注册表（Win32/NT） | **未实现（用户态）** | 原生 kernel32/ucrtbase 中无 `RegOpenKeyExW`/`RegCreateKeyExW`/`RegQueryValueExW`/`RegSetValueExW`/`RegEnumValueW`/`RegCloseKey`；无注册表 hive/键值内核子系统。 | **硬阻塞**：stub import `ADVAPI32` 13 个含大量 `Reg*`；`.onInit` 读 `HKLM\SOFTWARE\Valve\Steam\NSIS Path`/`InstallPath`，安装阶段写 HKLM/HKCU（还有 WOW64 32 位注册表重定向视图问题） |
| COM / OLE（`ole32`/`combase`） | **未实现（原生用户态）** | 无 `ole32.dll` 构建目标，`OleInitialize`/`OleUninitialize`/`CoInitializeEx`/`CoUninitialize`/`CoCreateInstance`/`CoTaskMemFree` 均不存在于原生 DLL。reimpl 树有 `ole32`/`combase`/`oleaut32` 源码目录但未集成。 | **硬阻塞**：入口点预 UI 阶段在 `DialogBoxParamW` 之前就调用 `OleInitialize`（即使 `/S` 也调用，`steam-launch-analysis.md:86-87,112`），并 import `CoCreateInstance`/`CoTaskMemFree` |
| Shell（`SHELL32`） | **未实现（原生用户态）** | 无 `shell32.dll` 原生构建，`SHGetFileInfoW`、`SHGetSpecialFolderLocation`、`SHGetPathFromIDListW`、`SHBrowseForFolderW`、`ShellExecuteW`、`SHFileOperationW` 均无。 | **硬阻塞**：`SHGetFileInfoW` 在入口预 UI 阶段就调用；`$PROGRAMFILES` 推导与桌面/开始菜单快捷方式（`/S`）都需要 Shell |
| 窗口 / 消息 / 对话框（`USER32`） | **未实现（原生 Win32）** | OS 有自己的 compositor + Wayland/原生窗口协议，不是 Win32 窗口站、消息队列或窗口过程模型。原生 PE 层没有 `USER32.dll`，无 `DialogBoxParamW`、`CreateDialogParamW`、`CreateWindowExW`、`GetMessageW`/`PeekMessageW`/`DispatchMessageW`、`DefWindowProcW`、`SendMessageW`、`ShowWindow`、`RegisterClassW`、菜单/剪贴板/定时器等。 | **硬阻塞**：stub import 65 个 USER32 函数；首窗口核心是外层资源 105 `#32770` 对话框 + `DialogBoxParamW` + nsDialogs 子对话框（资源 1、控件 1044、`WM_NOTIFY_CUSTOM_READY`）+ 消息泵 |
| GDI32 / COMCTL32 / COMDLG32 | **未实现（原生）** | 无 `GDI32.dll`（`SelectObject`、`CreateFontIndirectW` 等 8 个导入全无）；无原生 `COMCTL32.dll`（ordinal 17 `InitCommonControls`、`ImageList_*` 全无）；无原生 `COMDLG32.dll`（`nsDialogs.dll` 加载时必须解析 `GetOpenFileNameW`/`GetSaveFileNameW`/`CommDlgExtendedError` 3 个 comdlg32 导入，见 `steam-launch-analysis.md:46`）。 | **硬阻塞**：插件是“加载时解析全部导入”，不是“用到才解析”，所以即使首屏不弹文件对话框，comdlg32 这 3 个导入也必须能绑定 |
| 服务 / 令牌 / 安全（SCM/ADVAPI） | **未实现（Windows 语义）** | 无 `OpenSCManagerW`/`CreateServiceW`/`StartServiceW`/`OpenProcessToken`/`LookupPrivilegeValueW`/`AdjustTokenPrivileges`/`SetFileSecurityW`。OS 的 `driver-control-service` 与 `manager.c` 是 OS 自有 capability + endpoint IPC 管理协议（manifest 权限模型），不是 Windows SCM/RPC/令牌模型。 | 首窗口 `.onInit` 与 ADVAPI 导入解析需要；`/S` 安装还会拉起 32 位 `SteamService.exe /Install`（258 导入） |
| 异常与 SEH | stub/占位（Win32 层） | `SetUnhandledExceptionFilter`（`windows_pe_dll_smoke.c:2441`）只保存并返回旧指针；`ucrtbase` 的 `__C_specific_handler`（`windows_ucrtbase.c:3730`）固定返回 `ExceptionContinueSearch`（代码注释：“no SEH dispatch is implemented”）。无 `.pdata`/`RUNTIME_FUNCTION` unwind、无 VEH/SEH 帧分派、无 Windows 异常码到信号/异常端口的投递。 | **硬阻塞（运行时迟早触发）**：编译器生成的 `/EHsc` 或 SEH `__try/__except`、CRT 异常栈展开以及 Wine/NT 异常机制都依赖它 |
| Wine 路线状态（与 Windows 负责人职责的边界） | 其他成员负责 / 在途未验证 | 文档确认 Wine/Proton 源码未完整 vendored 集成，Wine console W3 仍在推进，GUI（X11/XWayland/Wayland 显示、字体）未验证；`w3-wine-console.md` 与 `docs/targets/wine-preloader-layout.md`（后者为未提交在途文档）属于 Linux ABI/WoW64 方向。`steam-launch-analysis.md` 推荐用 **Wine 新 WoW64** 提供 Win32/USER32/OLE/Shell/NSIS 支持，而不是在原生 kernel32 里重造一套部分 Wine。本报告认同这一判断。 | 32 位首窗口现实路线是 Wine WoW64，Windows 负责人负责 Windows API 语义需求对接与 Windows 侧验收 |

## 4. 真实缺口与逆向 / 行为确认清单

### 4.1 最小 WDM `.sys` 走向“可运行一组受限真实驱动”还缺什么

| 缺口 | 公开资料可确定的部分（WDK 头 / MSDN / DDK 文档） | 需要 PDB / 二进制行为逆向或观测的部分 |
|---|---|---|
| NT 对象与 IRP 精确布局 | `DRIVER_OBJECT`、`DEVICE_OBJECT`、`IRP`、`IO_STACK_LOCATION` 字段定义、成员类型、`CTL_CODE` 宏位域（DeviceType 31..16、Function 13..2、Method 15..14、RequiredAccess 1..0）完全公开。本机 MinGW DDK `C:\mingw64\x86_64-w64-mingw32\include\ddk\wdm.h` 已用于 fixture 编译。 | **按具体 build（如 10.0.26100.9974）核验布局偏移**：`IO_STACK_LOCATION` 大小 `0x48` 未与目标 PDB 对过；`IRP` 尾部 union（`Tail.Overlay.*`）与 `AssociatedIrp` 不同 I/O 方法下的有效字段组合需对目标 PDB/头文件版本核对。优先用公开 PDB/DIA 或 dumpbin 类工具读符号，不需要猜。 |
| 设备命名空间与符号链接 | MSDN 明确定义 `IoCreateDevice`/`IoCreateSymbolicLink`/`IoDeleteSymbolicLink`、`\Device\...`、`\DosDevices\...`（全局/局部 `??` 映射）和 `DO_DEVICE_INITIALIZING` 清除时机、`FILE_DEVICE_SECURE_OPEN` 行为。 | 非公开内部 `OBP` 对象目录项/命名锁定/设备对象 `Type` 对象头不在本 OS 模型中；若实现 guest 内全局命名空间，需要定义本 OS capability 模型下哪些名字/盘符可见、如何避免跨驱动冲突（这是本 OS 接口设计，不只是逆向）。**严禁**直接暴露宿主或全内核物理内存。 |
| IRP 完成、取消与异步 | `IofCompleteRequest` 完成例程逆序调用、`IoStatus.Information` 各 IRP 类型规则、`STATUS_PENDING` + `IoMarkIrpPending` 配对、取消自旋锁（`CancelSpinLock`）与 `IRP` cancel 位、DPC 回调 IRQL 规则都在 WDK 文档公开。 | 现有 runner 所有缓冲/IRP 都在 `runner_dispatch` 返回后立刻释放，要支持异步完成必须改 runner 生命周期（持有 IRP/SystemBuffer/MemoryObject lease、追踪 pending 计数、超时/取消、退出前排空或 fail-stop）。这是内核态宿主架构改造，必须先在沙箱模型里写状态机规格和 host 负向测试，再动 runner 共享文件。 |
| PnP / Power 栈行为 | `IRP_MN_*` 子码、PnP 状态机（枚举、START、STOP、REMOVE、SURPRISE_REMOVAL）、IRP 栈位置 `IoSkipCurrentIrpStackLocation`/`IoCopyCurrentIrpStackLocationToNext`、`IoCallDriver`/`PoCallDriver`/`PoStartNextPowerIrp` 顺序（仓库已从 `wmiacpi.sys` 1150 反汇编确认过 `PoStartNextPowerIrp`→`PoCallDriver` 顺序和栈位置推进）。 | 真实总线驱动（ACPI/PCI/USB 栈）多设备枚举、资源重平衡、`BusRelations` 变化通知、多 PDO/FDO 栈深 >2 时的 `StackSize` 处理；`wmiacpi.sys` 1150 与 profile `9974` 版本不一致问题需要先确定按哪个 NT build 钉 profile，不能混用 PDB。 |
| DMA / 中断 | WDK 公开 `DEVICE_DESCRIPTION`、`IoGetDmaAdapter`、`DMA_OPERATIONS`、`MapTransfer`/`AllocateCommonBuffer`/`GetScatterGatherList`、DIRQL 与 ISR/DPC 同步契约。本 OS 已有 IOMMU/DMA lease 原语（`docs/driver-binary-sandbox.md` 描述）。 | 各真实设备驱动对 scatter/gather 元素数、边界双缓冲（double-buffering）、缓存一致性 `FlushAdapterBuffers` 的时序假设需用具体样本逆向/追踪确认；QEMU 虚拟硬件与真硬件差异不可忽略。 |
| 注册表 / 驱动参数 | WDK 公开 `ZwOpenKey`/`ZwQueryValueKey`（`KEY_VALUE_PARTIAL_INFORMATION` 变长布局）、`RtlQueryRegistryValues` 的 `RTL_QUERY_REGISTRY_TABLE` 结构、`RegistryPath` 键名规则。 | 具体真实驱动在 DriverEntry 里读取哪些值、对值缺失/类型错误的容错分支、Service 键与硬件键路径（32 位 WOW64 视图在驱动层对应 64/32 位标志），需对目标 `.sys` 做 import 调用点静态审计与动态 trace。 |
| KMDF / WDF | `wdf.h` 公开 WDF 类型与 DDI 函数名，KMDF 库版本绑定机制（`WdfDriverCreate` 与 `WdfLdr` 动态绑定、客户端 WDF 版本协商）。 | `wdf.h` 本身不在当前 MinGW 头集合里（`wdf01000.c:354` 注释已指出），KMDF 运行时是闭源框架 DLL（`Wdf01000.sys` + `WdfLdr.sys`），其内部对象句柄编码、方法表布局、版本绑定握手和内存回收依赖闭源二进制行为逆向，工作量和风险都远高于非 PnP WDM，建议放到通用 IRP/异步/命名空间完成之后。 |

### 4.2 32 位 SteamSetup 首窗口仍缺的语义与逆向清单

已知静态分析（`docs/targets/steam-launch-analysis.md`，公开 NSIS 3.01 源码交叉核对）已经给出硬事实，本报告不重复解包专有载荷：

- **首窗口导入规模**：stub 自身 **166** 个导入；首窗口路径共 **3 个模块（stub + `System.dll` + `nsDialogs.dll`）、239 个导入绑定 / 192 个不重复 `DLL!符号`、8 个直接依赖 DLL**（7 个 stub DLL + `comdlg32`）。加上 `nsProcess` 和 `nsExec` 到 307 绑定，`StdUtils` 到 399 绑定/267 distinct（后两者**不属于首窗口门槛**）。
- **入口到窗口顺序**：`SetErrorMode`/`GetVersion`/可选 `SetDefaultDllDirectories` → `InitCommonControls`（COMCTL32 ordinal 17）→ `OleInitialize` → `SHGetFileInfoW` → 命令行/临时目录校验与 NSIS 头解析（solid LZMA）→ `DialogBoxParamW`（资源 105，`#32770` 331×222，控件 1044 为占位矩形）→ `.onInit`（`InitPluginsDir` 解压插件与 BMP、加载 `System.dll`、`CreateMutexW("SteamSingleInstance")`、读 `HKLM\SOFTWARE\Valve\Steam\...` 或 `$PROGRAMFILES\Steam`）→ 页 0 前函数 `nsDialogs::Create 1044`（`GetDlgItem`/`GetWindowRect`/`MapWindowPoints`/`CreateDialogParamW`/`SetWindowPos`/`CreateWindowExW`/`LoadImageW`/`SendMessageW(STM_SETIMAGE)`/`CreateFontIndirectW`）→ `nsDialogs::Show`（`WM_NOTIFY_CUSTOM_READY`）→ `ShowWindow` → `GetMessageW`/`IsDialogMessageW` 循环。

仍需补齐或行为确认的项目：

1. **i386 执行与 Wine 新 WoW64 内核原语（公开 Linux/Wine 接口为主，无需逆向 Steam）**
   - 内核必须能在 Ring 3 执行 i386 用户态指令（32 位代码段/LDT、`CS`/`SS` 切换、32 位页表映射于低 4 GiB，特别是无重定位映像固定 `0x400000`）、处理 32 位栈和返回地址截断、提供正确的 `GS`/`FS` 基址读写以访问 32 位 TEB。
   - Wine 新 WoW64 的 64 位 Unix 侧模块需要 `GS_BASE` 指向 64 位 TEB、同时维护 32 位 TEB（`TEB32`），并在进入 32 位代码/回到 64 位代码时正确切换段选择子与信号返回上下文（`ucontext`/`sigcontext` 32 位 vs 64 位布局、`ptrace`/异常信号投递、线程局部存储 `arch_prctl`/`set_thread_area`/`modify_ldt` 行为）。这部分依赖 Linux/WoW64 负责人正在做的 `x86_ldt.c`/`syscall.c`（主工作区未提交），Windows 负责人**不应**绕过或重写这套 Linux 层，而应提出 Wine 所需的 NT/PE 加载测试清单。
2. **NSIS 专有壳层与插件 ABI 行为（基于公开 NSIS 源码核对，辅以闭源样本行为观测）**
   - NSIS 3.0 对应的具体版本（样本 manifest 标 `Nullsoft.NSIS.exehead` v3.0，`FileVersion 2.10.91.91` 是 Steam 版本）与公开 v3.01 源码的差异：`LZMA:23` solid 解压读取块边界、`$PLUGINSDIR` 生成规则和清理时机、`dlg_offset`（语言/RTL 模板偏移）选择逻辑。公开 NSIS exehead `Main.c`/`Ui.c` 是第一参考，闭源 exehead 行为只需确认版本差异点。
   - `WM_NOTIFY_CUSTOM_READY` 的具体消息数值、外层 `#32770` 窗口过程对该自定义消息的处理（采纳子窗口、调整尺寸/焦点、`ShowWindow(SW_SHOWDEFAULT)` 时机）以及 `nsDialogs` 如何通过窗口属性（`SetPropW`/`GetPropW`/`RemovePropW`）保存回调上下文：可从公开 `Contrib/nsDialogs/nsDialogs.c` 源码核对，再用反汇编确认目标 DLL 的编译版本差异。
   - `System.dll` 的 `System::Call` 插件调用约定（NSIS plugin stack 结构 `plugin_t`、参数压栈字符串宽度、`system` 调用回调返回 `nsis::...`）是公开 NSIS 插件 ABI，但 `SteamSingleInstance` 名称检查失败分支会执行 `FindWindowExW`/`SetForegroundWindow`（标题 `Steam Setup`、类名 `#32770`），如果兼容层错误地让互斥“已存在”，首窗口会被误判为已有实例而直接退出——验收测试必须确认 `ERROR_ALREADY_EXISTS` 语义准确且初始状态为首次创建。
3. **Win32/NT/COM/Shell 行为（公开 MSDN/Wine 源码可实现，Wine 已具备大部分成熟实现）**
   - 注册表 WOW64 视图：`HKLM\SOFTWARE\Valve\Steam` 由 32 位进程访问走 `KEY_WOW64_32KEY` 重定向（`WOW6432Node`），首窗口读不到路径时回退 `$PROGRAMFILES\Steam`；`$PROGRAMFILES` 对 32 位进程应解析为 `Program Files (x86)`（Wine 的 `GetSystemInfo`/环境变量/`SHGetSpecialFolderPath` 联动），这是纯公开行为。
   - `OleInitialize` 单线程公寓初始化、`CoTaskMemFree` 分配器一致性、`SHGetFileInfoW` 图标/文件属性返回缓冲结构对齐、comctl32 v6 manifest 激活上下文（SxS manifest 中 `Microsoft.Windows.Common-Controls` 版本绑定）——Wine 的实现通常已覆盖，关键是 OS 能否让 Wine 进程/wineserver/显示后端跑起来，而不是在 OS 内核重写这些 API。
   - 消息语义边界：验收必须确认看到的窗口**不是** NSIS Error MessageBox，也不是空的外层 `#32770` 框（`steam-launch-analysis.md:104` 明确警告），必须含 Welcome 页定制内容（英文 `Welcome to Steam Setup` 与正文 `LSTR_42` 对应的文本/位图控件存在且可见）。
4. **必须明确排除在首窗口里程碑之外的逆向工作**：`Steam.exe`（325 导入/14 DLL，含 Winsock、CRYPT32、bcrypt、PSAPI、OLEAUT32）、`SteamService.exe`（258 导入，含服务/安全/网络）、网络自更新、UAC 宿主弹窗（Wine 本就不模拟真实 Windows UAC 桌面切换提示）。把首窗口证据外推为“Steam 可运行”属于错误声明。

## 5. 下一步优先级与第一切片选择说明

### 5.1 候选垂直切片（3–5 个，按建议优先级排序）

1. **P0（主目标路线，跨团队协调）：打通 Wine 新 WoW64 的最小 32 位 Windows console 执行链**
   - 内容：由 Linux/WoW64 负责人收尾其已在进行的 i386 段/兼容模式执行、LDT/TLS、信号/异常上下文、wineserver Unix socket 与动态 glibc 前提（不改 Windows 负责人名下的 PE/驱动代码）；Windows 负责人提供/审核一个自写 32 位 i386 PE GUI/控制台导入测试（固定 `0x400000`、无重定位表以复现 SteamSetup 映射约束）在 OS 内由 Wine WoW64 加载执行。
   - 验收：OS 内日志出现真实 32 位进程入口与 Win32 `GetCommandLineW`/`WriteFile` 执行结果，不是宿主运行结果，也不是用 64 位 hello 代替。
2. **P0（SteamSetup 首窗口 Wine 依赖切片）：验证/补齐首窗口 Wine 模块与临时目录/插件加载链**
   - 内容：在 Wine 路径能跑 32 位 exe 后，针对首窗口 192 个 distinct 导入做 Wine 模块缺口核对（优先 `advapi32` 读注册表重定向视图、`ole32` `OleInitialize`、`shell32` `SHGetFileInfoW`/`SHGetSpecialFolderLocation`、`comctl32` ordinal 17、`comdlg32` 3 个绑定、32 位插件 `LoadLibraryExW` + `CreateMutexW`/`WaitForSingleObject`、NSIS `System`/`nsDialogs` 插件加载）。大部分 Wine 自带实现已存在，重点是**在 OS 内实际链接、装载并让 wineserver 响应**，而非重写 Wine 源码。
   - 验收：自写的 32 位 Win32 测试 exe 完成注册表读、OLE 初始化、Shell 文件信息查询、创建命名 mutex（含 `ERROR_ALREADY_EXISTS` 语义）、`CreateDialogParamW` 创建嵌套子对话框并跑消息泵；全部在 OS 内运行。通过后再用原哈希 SteamSetup 无参启动，以截图 + 控件文本断言 Welcome 页内容。
3. **P1（驱动层本轮已交付切片）：最小 WDM `.sys` 非 PnP 生命周期闭环**
   - 内容：真实 PE32+ Native `.sys` 的 `DriverEntry`/`IoCreateDevice`（命名 + DeviceExtension）/IOCTL 正负路径/持有会话的有序停止（自动 CLEANUP/CLOSE）/`DriverUnload`/`IoDeleteDevice`/重启后再服务。
   - 验收：本轮已在 OS QEMU 内通过（详见第 6、7 节）。
4. **P2（驱动层后续合并切片，建议紧接本切片）：统一 IOCTL CTL_CODE 掩码并做访问位非零回归**
   - 内容：将他人未提交的 `shims.c` `WINDOWS_IOCTL_METHOD_MASK = (0x03U << 14U)` 修复与本分支已修的 `runner.c` method 位检查合并，增加 `CTL_CODE(FILE_DEVICE_UNKNOWN, fn, METHOD_BUFFERED, FILE_READ_ACCESS)` 和 `FILE_READ_ACCESS|FILE_WRITE_ACCESS` 在 OS 内的正路径 IOCTL 测试，以及非 `METHOD_BUFFERED`（`METHOD_IN_DIRECT`/`OUT_DIRECT`/`NEITHER`）在 runner 入口返回 `STATUS_INVALID_PARAMETER` 且不派发 guest 的负向测试。
   - 前置条件：等 `shims.c` 在途修改的所有者先提交，避免并行改同一宏冲突。
5. **P2（驱动进阶或原生 x64 PE 改进二选一）**
   - 驱动方向：`IoCreateSymbolicLink` + 受限 `\DosDevices`/`GLOBAL??` 会话局部名称映射（需先写 capability/沙箱接口规格），或受限异步 IRP（仅含 IRP 所有权转移、pending 跟踪与超时 fail-stop 的最小模型）。
   - 原生 x64 PE 方向：实现真正从 VFS 读盘并映射新 DLL 的 `LoadLibraryExW`（含 DllMain 调用、TLS 回调、重定位、导入解析）与 `IRP` 无关的 `CreateEventW`/`CreateMutexW`/`WaitForSingleObject`。明确：这对 64 位原生 PE 有价值，但**不是** SteamSetup 32 位首窗口的捷径。

### 5.2 本轮为什么先选切片 3（驱动优先），而不是直接做 32 位 SteamSetup 首窗口用户态切片

- 交接文档允许二选一；SteamSetup 首窗口的真实瓶颈不在“少几个 Win32 函数实现”，而是 **32 位执行/WoW64 地基、Wine wineserver 与显示栈仍在其他成员的在途工作中**（未提交的 `x86_ldt.c`、`x86_wow64_compat_*`、`syscall.c` 大改）。在他人未完成的地基上直接写“首窗口 API”，既无法独立在 OS 内跑通原 exe，又极容易与 `syscall.c`、`x86_compat*` 的未提交改动冲突，或沦为宿主机上的单元测试而拿不到 OS 内证据。
- 驱动侧已有成熟的 Ring 3 DBT runner、packager 和 base ESP，可以在**完全不改内核 `main.c`/`syscall.c`、不碰在途 `shims.c`** 的情况下补一个明确、可合并、有严格 OS 内因果证据的生命周期切片。
- 与主工作区已有的在途 `windows_wdm_ioctl_*` 相比，本切片增加了在途测试未覆盖的三件事：①命名设备与非零 DeviceExtension（且校验 `DO_BUFFERED_IO` 和设备链）；②持有未关闭会话时由 manager 触发停止，自动走 CLEANUP→CLOSE，并由 guest `DriverUnload` 在 guest 内存里**硬校验计数**后执行 `IoDeleteDevice`（计数错则 guest fault、测试必败，杜绝“runner 日志说成功但 guest 没执行”的假阳性）；③停止后 runner 退出码为 0、重启后旧会话失效与新会话 IOCTL 恢复。

## 6. 本次代码/补丁与验证

### 6.1 文件清单与改动隔离

分支 `kimi/windows-compat-r1`，基线 `c2b87e3f`。具体提交哈希以 `git rev-parse kimi/windows-compat-r1` 为准（最终回复中同步给出）。

| 文件 | 性质 | 说明 |
|---|---|---|
| `kernel/user/driver_compat_windows_runner.c` | 修改（基线干净文件，仅 +7/-1 行小改，6,977→6,983 行） | `runner_orderly_stop` 增加 `had_unload_callback` 及 `DriverUnload starting`/`DriverUnload completed` 日志；`runner_handle_device_control` 的 method 掩码由 `3U` 改为 `(3U << 14U)` |
| `tests/fixtures/windows_wdm_lifecycle_driver.c` | 新增（196 行） | WDM 测试 fixture：仅 3 个 `ntoskrnl.exe` 导入（`IoCreateDevice`、`IoDeleteDevice`、`IofCompleteRequest`），无 memset/memcpy 导入，静态 `UNICODE_STRING` 命名设备，24 字节 DeviceExtension，CREATE/CLEANUP/CLOSE/DEVICE_CONTROL/Unload |
| `kernel/user/windows_wdm_lifecycle_client.c` | 新增 | Ring 3 数据面客户端（manifest 清单授权 endpoint + Memory Broker）：测试 IOCTL 正/负路径，保持会话不关闭，STOP 后确认旧 token 失效，重启后新 OPEN/ECHO/CLOSE |
| `kernel/user/windows_wdm_lifecycle_control_test.c` | 新增 | Ring 3 控制面客户端：借已有的 `user:windows-driver-stop-test` 启动标签获得 handle 0 驱动控制端点（**无需改 `main.c`**），执行枚举→STOP→重试 START→确认 RUNNING |
| `config/driver-windows-wdm-lifecycle-client.json` | 新增 | 数据面客户端 manifest 配置：id `65031`（目标驱动 id `65030` 避开 Null 65001/65002 与在途 65020；名称 `win-wdm-life`，4 页 Memory Broker） |
| `tests/windows_wdm_lifecycle_host_test.c` | 新增 | Host 模型预检（非 OS 证据）：PE32/Native 检查、3 导入解析、设备/扩展/标志位检查、ECHO/INFO/短缓冲/未知码/METHOD_NEITHER 拒绝/缺失 WRITE 回调拒绝、CLEANUP→CLOSE、stop 后 `DeviceObject` 链头为 0 |
| `scripts/build-windows-wdm-lifecycle-fixture.ps1` | 新增 | MinGW-w64 GCC 15.1.0 + DDK `ntddk.h` + LLVM `lld-link` 编译 `.sys`；校验 PE32+/Native/3 导入与静态 import audit，记录编译器/链接器版本和 SHA-256 |
| `scripts/test-windows-wdm-lifecycle-host.ps1` | 新增 | 独立 host 预检入口（不改动在途的 `test-windows-driver-compat-host.ps1`） |
| `scripts/test-windows-wdm-lifecycle-qemu.ps1` | 新增 | 独立端到端 OS QEMU 门禁脚本（不改共享 `validation-gates.json`） |
| `docs/evidence/windows-wdm-lifecycle-round1/` | 新增目录 | 本轮通过运行的完整 `serial.log`、`qemu-gate-summary.log`、`build-evidence.txt`、`fixture-build.log`、`host-model.log` |
| `docs/targets/kimi-windows-round1-report.md` | 新增 | 本报告 |

未触碰的内核/共享文件：`kernel/src/main.c`、`kernel/src/syscall/syscall.c`、`kernel/src/storage/vfs.c`、`kernel/user/driver_compat_windows_shims.c`、`scripts/test-windows-driver-compat-host.ps1`、`config/validation-gates.json`、Linux/Wine/桌面路径。主工作区文件 0 修改。

### 6.2 构建与测试命令

宿主机依赖路径（本机实测存在）：

- LLVM：`C:\Program Files\LLVM\bin`（clang 23.1.6、`ld.lld.exe`、`lld-link.exe`）
- QEMU：`C:\Program Files\qemu\qemu-system-x86_64.exe`（脚本默认用此路径，`-accel tcg`）
- MinGW-w64：`C:\mingw64\bin\x86_64-w64-mingw32-gcc.exe`（15.1.0）、`C:\mingw64\bin\gcc.exe`
- DDK 头文件与导入库（MinGW-w64 自带）：`C:\mingw64\x86_64-w64-mingw32\include\ddk`、`C:\mingw64\x86_64-w64-mingw32\lib\libntoskrnl.a`
- OVMF 固件：本机可用 `C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd`（3,653,632 字节，本次实测可引导；标准 `C:\Program Files\qemu\share\edk2-x86_64-code.fd` 也可由 `-Firmware` 指定）
- 基础 ESP 与内核预编译库：基础 ESP 提供驱动控制服务 `driver-control-service.elf`、Limine/根模块等；隔离内核脚本只需要预编译的 `build/x86_64` 7 个库文件（`.a` 和 `ntoskrnl-round1-native.o`），**内核本身会从当前分支源码全部重编**。

在独立 worktree 中执行（若工作目录就是主 checkout 且已有 `build/` 产物，可省略 `-BaseEsp`、`-Firmware`、`-LibraryDirectory` 参数）：

```powershell
# 1. 单独运行 Host 模型预检（明确非 OS 证据）
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-wdm-lifecycle-host.ps1

# 2. 完整 OS 内 QEMU 验收（包含 host 预检、干净 HEAD 隔离内核编译、DBT runner 打包、
#    .sys 编译与静态 import 审计、两个客户端 ELF/manifest 编译、私有 ESP Limine 哈希重算、QEMU 串口门禁）
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-wdm-lifecycle-qemu.ps1 `
  -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
  -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
  -LibraryDirectory 'C:\Users\scree\Desktop\os\build\x86_64' `
  -WaitSeconds 360
```

成功判据（脚本自动检查，缺一不可）：

- 退出码 `0`，末尾输出 `Windows WDM lifecycle QEMU PASS`。
- 所有 required markers 齐全，`$bad` 为 `False`（无 `KERNEL PANIC`、无 `windows driver guest fault`、无非零 `windows driver runner exit status`、无客户端/控制端 `FAIL`、无 `orderly stop failed`）。
- `$orderErr` 为空，严格因果顺序链为：
  `session left open` → `driver-manager: orderly stop requested for KimiWdmLife (id 65030)` → `windows-driver-compat: manager requested orderly stop` → `DriverUnload starting` → `DriverUnload completed` → `orderly stop completed` → `driver-manager: started manifest 65030 (KimiWdmLife)` → `restart IOCTL PASS` → 客户端 `PASS`。

### 6.3 工具链、产物哈希与 PE 信息

来源：`docs/evidence/windows-wdm-lifecycle-round1/build-evidence.txt` 与 `fixture-build.log`。

- `.sys` 编译命令要点：
  - `x86_64-w64-mingw32-gcc.exe -c -O2 -std=gnu11 -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-stack-protector -mno-stack-arg-probe -D_AMD64_ -DWIN64 -D_WIN32_WINNT=0x0A00 -IC:\mingw64\x86_64-w64-mingw32\include\ddk`
  - `lld-link.exe /nologo /entry:DriverEntry /subsystem:native /nodefaultlib /machine:x64 /base:0x140000000 /dynamicbase /timestamp:0 /lldmingw <obj> libntoskrnl.a`
  - 用 `/lldmingw` + LLD 的原因是生成严格的 `Size=0x28` 导入描述符表（GNU ld 会把整个 `.idata` 大小写成目录 Size，被严格 PE loader 拒绝——此经验来自在途脚本注释，本切片实测同样适用）。
- PE 头与导入审计实测：
  - `Magic 020b (PE32+)`，`Subsystem 00000001 (NT native)`，`SizeOfImage` 符合 DBT 限制。
  - 导入表只有 `IoCreateDevice`（hint `0x1d4`）、`IoDeleteDevice`（`0x1e9`）、`IofCompleteRequest`（`0x2aa`）。
  - `audit-windows-driver-imports.py`：`wdm_lifecycle.sys: 3 imports; 3 registered; 0 unsupported (nt_io_device_10_0_26100_9974)`。
- 产物 SHA-256（`kernel.elf` 与 runner 均来自 `20261225-052057-893` 这次干净通过运行）：
  - `wdm_lifecycle.sys`（fixture 本体，两次独立编译哈希一致）：`3b516be5becc5f3f8f78593db567fb73b0c670dd243464c5962f0279df9b6284`
  - 私有 ESP `kernel.elf`（本分支源码新编隔离内核）：`ec639a29be0a431e7f5d828c3740d8202aa90eff1670789cc6075f1c278b1688`
  - `wdm-lifecycle-runner.elf`（含本分支 runner.c 改动的 DBT runner）：`df7cfe154fa932ed5fb22b447a54ba417615e515b669f723ebf8a16933702421`
  - `wdm-lifecycle.manifest`：`02244e43a9f723aafa353c56c69029c12da38ff0e5332cb691c15fd56a5eaf18`
  - `windows-wdm-lifecycle-client.elf`：`a20e43ffbd08f06afb70b9289b4769e07ab5c2c0d8295643abc7d099a9c12bff`
  - `windows-wdm-lifecycle-client.manifest`：`6e7c193d923c7bd94b558b8d6ce8c0c17dfb7873601ebc21f72fc8cdde9e2161`
  - `windows-wdm-lifecycle-control.elf`：`eef04c9b802368e445a62ec8ec92e495ab530924c632e5fa163d313ac0c3c5b4`
  - 基础 ESP 的 `driver-control-service.elf`：`5ab06fa4842701b718bb9660feede454a1bc40b5f12d893d36df34addbf2279d`
  - 归档 `docs/evidence/windows-wdm-lifecycle-round1/serial.log` 的 SHA-256：`ced2e73e490fcbfe4c36eb319b5662ecea863299686b16c1846c3bd12f338964`

### 6.4 OS 内运行日志证据（E-OS）

完整原文见 `docs/evidence/windows-wdm-lifecycle-round1/serial.log` 与 `qemu-gate-summary.log`。QEMU 参数为：

```text
-machine q35 -m 1024 -smp 4 -accel tcg
-drive if=pflash,format=raw,readonly=on,file=<ovmf.fd>
-drive format=raw,file=fat:rw:<run>/esp
-serial file:<run>/serial.log -serial null -display none -no-reboot -no-shutdown
```

私有 ESP 的 `limine.conf` 重新生成了全部 42 个启动路径的 BLAKE2b-512 哈希（`hashed and verified 42 Limine boot paths`）。关键串口摘录（前缀 `[user:KimiWdmLife]` 是该 DBT runner 进程的内核打印标签，`[user:win-wdm-life]` 是清单启动的数据面客户端，`[user:windows-driver-stop-test]` 是控制面客户端）：

```text
driver-manager: accepted boot manifest manifest:driver:windows-wdm-life (id 65030)
driver-manager: accepted boot manifest manifest:driver:windows-wdm-life-client (id 65031)
driver-stop-test: launched with driver-control endpoint handle 0
M9-OK
M10 driver isolation active
[user:win-wdm-life] windows WDM lifecycle client: starting
[user:KimiWdmLife] windows driver cookie setup result = 0
[user:KimiWdmLife] windows-driver-compat: DriverEntry completed; guest isolated
[user:KimiWdmLife] windows-driver-compat: endpoint request service active
[user:win-wdm-life] windows WDM lifecycle client: OPEN 1 PASS
[user:win-wdm-life] windows WDM lifecycle client: ECHO IOCTL PASS
[user:win-wdm-life] windows WDM lifecycle client extension bytes = 24
[user:win-wdm-life] windows WDM lifecycle client: short IOCTL rejection PASS
[user:win-wdm-life] windows WDM lifecycle client: unknown IOCTL rejection PASS
[user:win-wdm-life] windows WDM lifecycle client: IOCTL PASS
[user:win-wdm-life] windows WDM lifecycle client: session left open
driver-manager: orderly stop requested for KimiWdmLife (id 65030)
[user:KimiWdmLife] windows-driver-compat: manager requested orderly stop
[user:windows-driver-stop-test] windows WDM lifecycle control test: STOP accepted
[user:KimiWdmLife] windows-driver-compat: DriverUnload starting
[user:win-wdm-life] windows WDM lifecycle client: old session invalidated
[user:KimiWdmLife] windows-driver-compat: DriverUnload completed
[user:KimiWdmLife] windows-driver-compat: orderly stop completed
[user:KimiWdmLife] windows driver runner exit status = 0
driver-manager: started manifest 65030 (KimiWdmLife)
[user:windows-driver-stop-test] windows WDM lifecycle control test: RESTART accepted
[user:windows-driver-stop-test] windows WDM lifecycle control test restart flags = 3
[user:KimiWdmLife] windows driver cookie setup result = 0
[user:KimiWdmLife] windows-driver-compat: DriverEntry completed; guest isolated
[user:KimiWdmLife] windows-driver-compat: endpoint request service active
[user:win-wdm-life] windows WDM lifecycle client: restart IOCTL PASS
[user:win-wdm-life] windows WDM lifecycle client: PASS
[user:windows-driver-stop-test] windows WDM lifecycle control test: PASS
```

**这条证据链具体证明了什么：**

1. `.sys` 不是宿主编译后由宿主加载执行，而是作为 `driver-module:...` 只读模块送进本 OS 的驱动管理器，由本 OS 的 Ring 3 DBT runner 加载并在 QEMU 客户机里执行其 x86-64 指令。
2. `DriverUnload` 的 guest 函数体内包含对 DeviceExtension 中 `CreateCount == 1`、`CleanupCount == 1`、`CloseCount == 1`、链表头及 `NextDevice` 的检查；任一不满足即向地址 0 写入触发 guest 内存 fault（此前一次调试运行里，因为客户端 bug 未建立预期会话，它确实触发了 `DriverUnload starting` 后 `windows driver runner exit status = 41`，证明这条 fail-stop 分支不是摆设）。本次 `DriverUnload completed` + `runner exit status = 0` 证明 OS 内 guest 实际收到了自动 CLEANUP 与 CLOSE，并完成了 `IoDeleteDevice`。
3. 重启后客户端先确认旧会话 token 失效（`old session invalidated`），再在新 runner 上完成新的 `OPEN`、16 字节 XOR IOCTL 数据比对和显式 `CLOSE`（`restart IOCTL PASS`），排除了“只打印重启日志但新实例不能服务 I/O”的情况。

日志中另有一条 `USER FAULT general protection error=0: terminating group 7 after driver-portio-deny-selftest (id 7) rip=400006`：这是本 OS 内核启动时**故意执行越权端口 IO 以验证驱动端口访问隔离的负向自测**（名称即 `driver-portio-deny-selftest`），与本驱动 fixture 无关，也不是沙箱 guest fault。

## 7. 未验证内容与不能声称兼容的范围

- **不能声称“完美兼容”或“通用 `.sys` 兼容”**。本切片只证明了一个 **OS 自研、仅 3 个 WDM 导入的非 PnP PE32+ 测试驱动**在上述受限同步模型内完成了非 PnP 生命周期闭环。它不是微软原版 WDK 示例驱动，也没有测试真实第三方厂商 `.sys`。
- **执行位置限制**：guest `.sys` 在 OS **Ring 3** runner 进程中由 DBT 解释器执行（本切片未开 `--native-dbt`，也未用宿主 Windows 内核），**不是 OS Ring 0 内核内执行**，不具备 NT 内核 Ring 0 线性地址直访能力。需要直接内核态内存操作/未公开内核结构指针操作的驱动不在当前模型内。
- **IOCTL 访问位未测**：`FILE_READ_ACCESS`/`FILE_WRITE_ACCESS`（CTL_CODE bits 0..1 非零）的 `METHOD_BUFFERED` IOCTL 本轮**未在 OS 内验证**；基线 `shims.c` 的 `WINDOWS_IOCTL_METHOD_MASK` 宏缺陷在他人未提交改动里修复，本分支为了不碰该脏文件未包含该宏修改。合并两层修复前不能声称带读/写访问位的 buffered IOCTL 已通。`METHOD_IN_DIRECT`/`METHOD_OUT_DIRECT`/`METHOD_NEITHER` 的 IOCTL 也未支持。
- **未验证的驱动能力**：PnP `AddDevice`/`START_DEVICE`/`REMOVE_DEVICE` 与 Power IRP（本轮纯非 PnP）、DPC 实际投递（仅 runner 排空检查）、Event/Mutex 等待、IRQL/spinlock 竞争、MMIO/PIO/硬件中断、通用 WDM DMA、注册表读写、`PsCreateSystemThread`、WMI、异步 `STATUS_PENDING`/取消/IOCP/APC、多设备命名空间与 `\\.\` 打开、KMDF 驱动、32 位 `.sys` 驱动。Windows 自带 `StorAHCI`、`StorNVMe` 等本轮**没有重跑**（历史结论按 3.3 的证据等级引用）。
- **未验证用户态 Windows 兼容**：本轮没有运行原生 x64 PE Win32/UCRT 冒烟的新 QEMU 验收（相关结论来自代码审计与 E-HIST/E-DOC）；**SteamSetup 完全没有在 OS 内运行**，没有 32 位 WoW64 Windows 执行证据，没有 Welcome 窗口/截图，没有 NSIS 插件解压加载证据，没有 `/S` 或 `Steam.exe`/`SteamService.exe` 执行证据。本机 `Downloads\SteamSetup.exe` 仅做了 SHA-256 比对确认样本身份。
- **基础 ESP 组合方式限制**：本轮 QEMU 复用了工作区已有的 `build/windows-null-qemu/esp-null` 中的非内核启动组件（`root.elf`、`driver-control-service.elf`、compositor 等，它们来自本地 12 月 22–24 日构建），并替换了新编译的内核。Limine 哈希全部重算并核对通过，但不是“从空目录全量 bootstrap 整个桌面 OS”的验证；完整全量构建在本机历史上曾因 Mesa 前置依赖问题未完成（文档自述）。
- **已知测试时序假设**：控制面客户端在发现驱动 RUNNING 后做 `yield_pause(20000)` 再请求 STOP，并配合串口因果顺序链检查保证 STOP 发生在客户端打印 `session left open` 之后；本轮在 TCG 下通过，但未在 WHPX 或极高 CPU 争抢下做压力时序矩阵测试。

## 8. 需要本地 OS 团队提供的接口、文件或测试协助

1. **在途 WDM IOCTL 改动的提交与归属确认（最高优先的合并协调）**
   - 请 `driver_compat_windows_shims.c` 修改者和 `windows_wdm_ioctl_*` 未跟踪文件的作者告知计划并先提交（或给出分支/commit）。
   - 合并最小方案：本分支不改 `shims.c`，他们的 `WINDOWS_IOCTL_METHOD_MASK` 宏修复与本分支的 `runner.c` method 掩码修复是互补关系；合并后只需在 P2 切片（5.1 节第 4 项）补 `FILE_READ_ACCESS`/`FILE_WRITE_ACCESS` 正路径与三种非 buffered method 的 OS 内负路径测试。runner.c 新增的 `DriverUnload` 日志与其他驱动停止测试兼容（仅多两行日志，现有测试按 `Contains` 匹配标记）。
2. **Wine WoW64 / G3 内核接口对接单（对应 P0 切片 1）**
   - 请 Linux/WoW64/W3 负责人提供：当前可复现的 i386/新 WoW64 与 `wineserver` 构建/运行脚本入口、依赖的 `syscall.c`/`x86_ldt.c`/`x86_compat.c` 最小接口清单（`modify_ldt`/`arch_prctl`/`GS_BASE`/信号 `ucontext` 布局/Unix socket/`execve` 加载器行为）及在途分支/commit。
   - Windows 负责人承诺不直接改这些在途共享内核文件来“绕过” Linux 层；若 Wine 需要 Windows 侧协助定义验收 binary 或审查 NT/PE 边界语义，请指定一个统一的接口 issue/文档位置，并提供一个已能在 OS 内运行 Wine 代码的最小 boot ESP/kernel 组合。
3. **目标 PDB/符号布局来源（`.sys` 模型精度核验）**
   - 请提供仓库生成 `0x150` `DEVICE_OBJECT` PDB profile 所用的工具脚本路径和 `10.0.26100.9974` 符号来源（本机仓库脚本目录中未找到独立 `*pdb*` 脚本，可能在外部或内嵌于文档工具），以便核验 `IO_STACK_LOCATION` `0x48` 大小、`IRP` union 偏移与 `DRIVER_OBJECT` 其余字段；并明确未来 profile 版本策略（固定 9974，还是支持多版本 profile 表）。
4. **可复用的干净基础 boot ESP / 构建依赖说明**
   - 请提供不依赖外部 `C:\Users\scree\Downloads` 或特定机器上遗留 `build/windows-null-qemu/esp-null` 的标准测试基础镜像构建入口（或指明仓库中哪个脚本可从干净 checkout 构建带 `user:driver-control` 的最小 x86-64 UEFI ESP），以及缺失 Mesa 依赖时跳过桌面 compositor、仅启动驱动管理器和测试客户端的最小 boot 配置开关（当前 `main.c` 对 `user:driver-control` 的启动嵌在 Wayland/桌面 provisioning 分支内，若要裁掉 Wayland 模块需先确认这条依赖关系）。
5. **SteamSetup OS 内验收基础设施（用于后续 P0 里程碑，现在不需要先做）**
   - 请确认当 Wine 32 位路径就绪后，团队对原始只读输入文件（SHA-256 `7d3654...`）放入 OS 测试盘的标准只读挂载方式，以及 `scripts/qemu-qmp-screenshot.ps1` + 串口/窗口查询的联合验收环境（含可显示的 `MS Shell Dlg` 等字体和 XWayland/Wine Wayland 后端）。在 `steam-launch-analysis.md` 指定的“原哈希、无参数、可见 Welcome 文本内容”验收门槛之外，不用空窗口或错误弹窗顶替。
