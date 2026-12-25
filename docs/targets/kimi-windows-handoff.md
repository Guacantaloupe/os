# Kimi Windows 兼容工作交接

> 本文件是给外部 Windows 兼容负责人（Kimi）的任务交接说明。基线提交：
> `52e01438`，分支 `main`，仓库：
> <https://github.com/Guacantaloupe/os>。仓库当前包含其他成员的本地未提交
> 工作，Kimi 应在独立分支上工作，不要把本文件之外的本机改动当作基线。

## 1. 你的角色与目标

你是这个自研操作系统的 **Windows 兼容方向负责人**。你负责：

- Windows 用户态兼容：PE/PEB/TEB/Loader、32 位 WoW64、NT 原生接口、Win32/UCRT、
  注册表、COM/OLE、Shell、服务、进程/线程/同步、异常和 SEH 等；
- Windows 内核驱动兼容：`.sys`、WDM/KMDF、`ntoskrnl` shim、DriverEntry、
  DRIVER_OBJECT/DEVICE_OBJECT、IRP、PnP/Power、IRQL/DPC、DMA、对象/内存/
  注册表语义；
- Windows 兼容所需的逆向工程、行为审计、支持矩阵和验证测试。

主目标优先级：**先让原始 32 位 `SteamSetup.exe` 和 SteamSetup 所需的 Windows
用户态 API 能在 OS 内运行；同时推进真实 `.sys` 驱动的兼容性。** Linux、Wine
构建、Linux `.ko`、X11/Wayland、AArch64 和桌面壳层由其他成员负责；Windows
API 需求需要与这些成员通过交接/审查协调，但不要改 Linux/Wine 的共享实现来
“绕过” Windows 问题。

## 2. 当前事实与限制

- 这是一个自研 x86-64/AArch64 OS，不是 Windows，也不是 Linux。Windows 兼容
  必须由 OS 自身提供。
- **不得用 Windows VM、Linux VM、宿主机内核或宿主机解包结果冒充 OS 内运行
  证据。** 宿主编译器/工具链可以用于编译测试用 PE/`.sys`/驱动镜像；最终加载
  和执行证据必须来自 OS 运行时。
- 当前 Windows 用户态已有部分实现：
  - `kernel/user/windows_pe_win32_smoke.c`、`windows_pe_exe_smoke.c` 等 PE 与
    Win32 smoke；
  - `kernel/user/windows_ucrtbase.c`、`windows_apiset_stub.c`、
    `windows_msvcrt_heap.c` 等 UCRT/MSVCRT/API set 片段；
  - `kernel/user/win32*`、`driver_compat_windows_*` 等 Windows 兼容代码。
  - 完整 32 位 Windows/WoW64、Win32/UCRT/COM/Shell/服务语义尚未证明。
- 当前 Windows 驱动兼容已有大量代码：
  - `kernel/user/driver_compat_windows_pe.c`、`driver_compat_windows_module.c`、
    `driver_compat_windows_shims.c`、`driver_compat_windows_runner.c`；
  - `kernel/src/arch/x86_64/ntoskrnl_round1.c`；
  - `tests/windows_*`、`tests/fixtures/windows_wdm_ioctl_driver.c`；
  - `third_party/windows-driver-reimpl/`：clean-room 源码与移植材料
    （约 582 个 C 文件，含 409 个驱动源码和 172 个 Win32 组件源码）。
  - **注意：** `third_party/windows-driver-reimpl/src/ntoskrnl/ntoskrnl.c` 是模型
    和导出名称清单（约 2.5 万行、3,360 个导出名），不是可链接 NT 内核；
    `IoCreateDevice`、`IofCallDriver`、`KeInitializeEvent`、`MmMapIoSpace`、
    `PsCreateSystemThread` 等 WDM 入口并未完整实现；WDF 只有部分实现。
  - 现有驱动兼容测试不能证明任意真实 `.sys` 可运行，不能在报告中把
    “skeleton 能编译”写成“驱动兼容完成”。
- SteamSetup 的静态逆向已完成：
  - [steam-launch-analysis.md](steam-launch-analysis.md) 记录了原始 32 位
    NSIS-3 Unicode 安装器的 PE/NSIS 结构、首窗口调用链、`/S` 静默安装流程、
    `Steam.exe`/`SteamService.exe` 的 import 规模及 Windows API 需求。
  - SteamSetup 尚未在 OS 内运行；Wine console 阶段（W3）仍在本地推进，GUI
    路径（Wine Wayland/XWayland/font）也还没有验证。不要把这部分当作已完成。
- 当前本地有并发工作，尤其修改了：`kernel/src/syscall/syscall.c`、
  `kernel/src/storage/vfs.c`、`kernel/src/storage/fatfs_vfs.c`、Wine/W3
  构建与运行时脚本、compositor/桌面文件。Kimi 的改动应尽量放在 Windows
  相关的新文件/测试/文档中；确需公共钩子时，先给出最小接口方案和影响范围。

## 2.1 DBT 架构（重要）

本仓库的 Linux/Windows **内核驱动**兼容路线是 **DBT（Dynamic Binary
Translation）隔离执行**，不是把 `.ko`/`.sys` 直接链接进原生内核，也不是运行
Linux/Windows 内核虚拟机：

- `.ko` / `.sys` 作为外部驱动二进制进入 per-driver 的 DBT guest；
- 指令和内存访问通过 DBT/软件沙箱翻译和隔离；驱动调用的内核 API 由
  `driver_compat_*` 的 shim 实现；
- MMIO、IRQ、DMA、内存等由 driver manager/manifest 和受控设备能力提供；
- Windows `.sys` 已有一些真实驱动的 DBT guest 验证（例如 `Null.sys`、
  `volume.sys` 的 AArch64-host 启动/endpoint I/O/停止重启；以及 x86 下的
  Storport/StorNVMe 工作），但这不代表任意 `.sys` 或完整 WDF/KMDF 兼容；
- Linux `.ko` 使用单模块 DBT guest；模块组因为每个成员有独立 guest 地址
  空间、跨模块指针/共享堆问题尚未解决，目前禁用；当前验证包含合成 ABI
  fixture，不等同于真实 `.ko` 的完整兼容；
- 现有 `ntoskrnl.c` 是模型/导出清单，`kernel/user/driver_compat_windows_*` 是
  实际驱动兼容运行时的一部分；两者不能混为一谈。

所以 Kimi 应在 **DBT 驱动 guest + 内核 API shim** 这个既有架构中补 Windows
内核结构、API、IRP/WDM/KMDF、对象/内存/电源语义和测试；不要提出新建
Windows/Linux 内核或改用 VM 的方案（那与本项目约束不符）。Windows 用户态
仍走 Wine + Win32/UCRT 兼容；DBT 驱动架构不等同于 Windows 用户态兼容。

## 3. 第一轮要做什么

按以下顺序交付，先理解再动手：

1. **审计与支持矩阵**
   - 逐项判定 Windows 用户态和 `.sys` 兼容代码中：真实实现、部分实现、
     stub/占位、仅模型/源码素材、未实现。
   - 建立最小但真实的 `.sys` 支持矩阵：PE 解析、加载、导入解析、
     DriverEntry、设备创建、IRP major/minor、IOCTL、PnP/Power、卸载、
     注册表/DMA/IRP 完成、错误路径。
   - 建立 32 位 Windows 用户态支持矩阵：PE32 加载、PEB/TEB、NT syscall、
     Win32/UCRT、注册表、COM/Shell、消息/窗口/对话框、服务、同步。
   - 明确哪些来自公开文档/头文件，哪些必须逆向真实驱动/闭源组件。

2. **真实兼容缺口与逆向清单**
   - 列出为运行一个真实的最小 WDM `.sys` 和 32 位 SteamSetup 首窗口仍需的
     Windows 内核/用户态结构、函数语义、IRP/消息行为、注册表和 shell 行为。
   - 优先使用公开 Windows DDK/Wine 头文件、官方文档和仓库已有 clean-room
     材料；对闭源 `.sys`/Steam 二进制只把逆向结果作为行为依据，不复制专有
     源码，不伪造 OS 运行证据。

3. **选一个垂直切片并实现**
   - 建议二选一：
     - **用户态优先**：完成 32 位 SteamSetup 首窗口所需的缺失 Win32/UCRT/
       registry/Shell/COM 或 WoW64 用户态 ABI 的一组 API，并给出 Windows 侧
       测试；
     - **驱动优先**：用一个真实的最小 PE32+ WDM `.sys` 驱动，走通 PE 加载、
       `DriverEntry`、`IoCreateDevice`、`IRP_MJ_CREATE`/`IRP_MJ_DEVICE_CONTROL`
       与卸载，给出 OS 内运行证据；如果依赖用户态 DBT guest，必须明确说明
       它是不是 OS 内核内执行。
   - 先在一个分支或补丁中实现，保持改动可合并；不要改动无关的 Linux/
     Wine/桌面路径。

## 4. 约束与验证

- 目标版本请明确写出来；建议：
  - Windows 内核驱动：Windows 10/11 x64 PE32+、WDM；KMDF 可先作为后续阶段；
  - Windows 用户态：32 位 i386 程序兼容，优先 SteamSetup/Steam 所需子集。
- 如果要运行 QEMU/OS 验证，使用仓库现有构建和 QEMU 脚本；不要创建替代的
  Windows/Linux VM 环境作为兼容证据。
- 宿主编译器可以生成 `.sys`/PE 测试镜像，但必须记录编译器、头文件来源、
  产物 SHA-256 和 OS 内执行日志。
- 所有结论需带文件路径、命令、日志/标记和未验证项。输出请用中文 Markdown。
- 如果你无法访问仓库或无法运行 OS 测试，请输出：
  1. 基于本说明和仓库代码的缺口分析；
  2. 可直接应用的补丁/代码片段；
  3. 详细验证命令和预期标记；
  并明确标记“未在 OS 中验证”，不要声称已验证。

## 5. 关键阅读材料

- [windows-compatibility-stack.md](../windows-compatibility-stack.md) — 现有
  Windows 兼容路线、未实现依赖和限制。
- [windows-driver-reimpl-integration.md](../windows-driver-reimpl-integration.md) —
  Windows 驱动重实现素材、`ntoskrnl` 模型和集成边界。
- [windows-storport-featuresupport-audit.md](../windows-storport-featuresupport-audit.md) —
  Storport 能力审计。
- [steam-launch-analysis.md](steam-launch-analysis.md) — SteamSetup 静态逆向
  与首窗口/静默安装 Windows API 需求。
- [w3-wine-console.md](w3-wine-console.md)、[w3-wine-server-socket.md](w3-wine-server-socket.md) —
  W3 正在解决的 Linux/Wine 侧阻塞（不是 Windows 内核语义本身）。
- `docs/driver-binary-sandbox.md`、`docs/driver-manifests.md` — 驱动运行时
  隔离和设备能力模型。

## 6. 交付格式

请返回一份便于审查的中文 Markdown 报告，包含：

1. 结论摘要（已完成、未完成、最大风险）；
2. 当前 Windows 支持矩阵；
3. 下一步优先级（建议 3–5 个垂直切片，选出第一个并说明理由）；
4. 本次代码/补丁（文件清单、分支/提交、构建与测试命令）；
5. 未验证内容和不能声称兼容的范围；
6. 需要本地 OS 团队提供的接口、文件或测试协助。

## 7. 第二轮任务：Windows `.sys` + `.exe` 兼容

### 7.1 目标与边界

项目追求的是**可验证的最大兼容覆盖**，不是口头宣称“完美”。任意未修改的
Windows 应用/驱动要完全兼容，最终仍需覆盖 Windows 内核和大量用户态行为；
本项目的路线已经确定：

- `.sys`：在 Ring 3 DBT guest + Windows 内核 API shim + driver manager
  受控设备能力中执行；**不是**加载进 OS Ring 0，也**不是** Windows 内核或
  Windows VM。
- `.exe`：走 **Wine + WoW64**，由 Wine 提供 Windows 用户态 API，自研 OS
  负责 i386/Compat32 执行、Linux ABI、VFS、显示和 GUI 语义。不要另建第二套
  原生 Win32/NT 用户态实现，除非项目明确另行立项。

Kimi 主要负责 `.sys`/Windows 内核态 DBT 兼容、Windows 行为审计和 Windows
兼容测试；`.exe`/Wine 的运行时主线由本地 W3/WoW64/GUI 团队负责，双方通过
行为规格、测试和报告协作。

### 7.2 立即任务（按顺序）

1. **保留并交回 Round 1，并修正 IOCTL 掩码**
   - 保留 `kimi/windows-compat-r1` 的 `e13bc3c2` 作为历史，不要 rebase 或
     改写历史；本地会在独立 integration 工作树中处理后续修正。
   - **2026-12-25 重要更正（Kimi 主动发现）**：Windows 官方 `CTL_CODE` 公式为
     `(DeviceType << 16) | (Access << 14) | (Function << 2) | Method`。
     `Method` 在 bits 0..1，`Access` 在 bits 14..15。因此基线
     `WINDOWS_IOCTL_METHOD_MASK 0x03U` 和
     `(control_code & 3U)` 本来就是正确的方法位检查；把掩码改成
     `(0x03U << 14U)` / `(3U << 14U)` 检查的是访问位，是错误改动。
   - 合并前必须在修正提交中恢复：
     - `driver_compat_windows_shims.c` 的
       `WINDOWS_IOCTL_METHOD_MASK = 0x03U`；
     - `driver_compat_windows_runner.c` 的 `(control_code & 3U)`；
     - 检查 `prepare_dispatch_irp` 等所有等价位置。
   - `e13bc3c2` 中的错误掩码改动静默保留在历史里，不进入修正后的运行基线；
     因该错误写成“已修复”的 Round 1 报告由 Round 2 勘误说明。
   - 修正提交由 Kimi 在 `kimi/windows-ioctl-access-regression` 或后续分支完成
     并验证后，本地再更新 integration 分支。`windows-integration-r1` 的
     `58c76e5d` 不是可用基线。

2. **IOCTL 访问位/方法位回归**
   - 在修正掩码后，加入 `FILE_READ_ACCESS`/`FILE_WRITE_ACCESS` 非零的
     buffered IOCTL 正向和负向测试；同时保留三种非 `METHOD_BUFFERED` 未支持
     的负向断言。
   - host 模型至少覆盖 4 method × 4 access 组合；OS QEMU 必须证明：
     - `METHOD_BUFFERED` 且访问位非零的 IOCTL 能进入 guest 回调；
     - `METHOD_IN_DIRECT`/`OUT_DIRECT`/`NEITHER`（尤其 Access=0）在进入 guest
       前被拒绝，且 guest 回调计数不变。

3. **Windows 结构/PDB 核验**
   - 用公开 WDK 头文件/Pdb 或可信工具核对 Windows 10.0.26100.9974 的
     `IO_STACK_LOCATION`（0x48）和 IRP union/tail 精确偏移，以及
     `DRIVER_OBJECT`/`DEVICE_OBJECT` 目标布局。
   - 把版本/profile 策略写入文档；不要用未核验结构推断真实驱动行为。

4. **继续 `.sys` shim 垂直切片**
   - 可按以下顺序逐个交付，每个切片都要有真实 OS QEMU marker、host 回归、
     支持矩阵和负向边界：
     - 命名设备/符号链接、`IoCreateDevice`/`IoDeleteDevice`、设备命名空间；
     - 注册表 API（`ZwOpenKey`/`ZwQueryValueKey` 等）；
     - 线程/定时器/DPC/APC 基础、IRQL/spinlock 规则；
     - 异步 IRP/取消、`IofCompleteRequest` 的 pending 路径；
     - PnP/Power 设备栈、DMA/IOMMU/MMIO 的受控映射；
     - WDF/KMDF 的最小必要子集（先做真实 WDF 驱动验证）。
   - 真实驱动测试应分层记录：Null/volume 生命周期、StorAHCI、StorNVMe、
     WDF 样本等。只有完整 OS 内证据和范围说明才能写入支持矩阵。
   - 单模块 `.ko` 不是你的范围；模块组禁用状态保持不变。

5. **`.exe` 方向（与本地 Wine 团队协作）**
   - **不要**重写一套 Win32/NT 用户态或 PE32 原生加载器；当前 `.exe`
     路线是 Wine + WoW64。
   - 提供 Windows `.exe` 兼容测试语料和行为规格（32/64 位控制台、GUI、
     安装器、注册表/服务、Shell/COM），供本地 Wine/WoW64 团队驱动缺口。
   - 在本地 W3 console 和 32 位 WoW64 基线就绪后，参与原始 32 位
     `SteamSetup.exe`（SHA-256 `7D365453...A0A12BCB`）的验收：
     - 原始 PE32、固定 ImageBase `0x400000`、无重定位；
     - 首窗口与 `/S` 静默安装分开记录；
     - 需要真实窗口内容/控件文本/截图，不接受空外层框或错误弹窗。
   - 32 位 Wine/i386/LDT/WoW64 需要本地团队提供可运行基线和测试 ESP；
     Kimi 不要直接修改这些未提交的在途文件，先给出测试计划/补丁建议。

6. **支持矩阵与“完美”的判定**
   - 每轮必须更新：已支持驱动/API、已测真实驱动、未验证项、已知差异。
   - “完美兼容”只能由覆盖矩阵和可复现测试逼近；禁止把单个测试驱动、
     仿真 shim 或 host 模型测试写成对任意 `.sys`/`.exe` 的支持结论。

### 7.3 本地团队将提供

- 合并后的 main 提交（包含 Kimi Round 1 和 ioctl mask 修复）
- 当前内核/QEMU 构建命令、基础 ESP 入口和 W3/WoW64 状态
- 如需目标 PDB 布局工具或数据来源，会单独提供；Kimi 可先给出验证方法
- Wine/WoW64 基线就绪后通知 Kimi 进行 32 位 SteamSetup 测试
