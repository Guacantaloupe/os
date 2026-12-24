# 操作系统长期建设计划：从可启动原型到可日常使用、可验证兼容的系统

> 状态：已批准，作为项目的长期路线图与阶段门槛来源。G0 已开始实施；各阶段只有通过出口验收后才进入下一阶段。支持声明以 [support-matrix.md](support-matrix.md) 和 `config/support-matrix.json` 为准，当前状态快照见 [current-development-status.md](current-development-status.md)。

## 1. 目标与完成定义

目标不是继续堆功能，而是让系统形成完整、可安装、可恢复、可验证的产品闭环：自有内核与系统服务、自有的 Windows 类桌面和原生应用、双架构工作、真实硬件验证，以及按清单推进的 Linux/Windows 兼容。

最终完成条件：

- x86-64 与 AArch64 都能从安装介质安装、启动到桌面、重启后恢复数据、更新并可回滚。
- 桌面、文件、终端、任务管理、设置、通知、截图、锁屏、应用安装/更新/卸载构成完整用户流程，而不是分散的演示入口。
- 开发机上的 QEMU、真实硬件、应用兼容和驱动兼容分别有明确状态；任何“支持”都以对应支持矩阵条目和证据为准。
- Linux 应用、`.ko`、Windows `.exe`/DLL、`.sys` 的已支持清单、版本、架构和限制全部公开；不存在“任意二进制/任意驱动兼容”的暗示。
- 内核、服务、驱动和兼容层之间的权限边界在故障、恶意输入和升级后仍然成立。

**推进方式**：以下 G0–G6 是依赖门槛，不以日历日期代替验收；G0/G1 是当前主线，后续兼容和 GPU 扩展不得以牺牲桌面可用性为代价。

## 2. 当前基线

仓库已经具备能力 IPC 内核、SMP、内存/地址空间、IOMMU/DMA、FAT/ext4、lwIP、Wayland 合成器与桌面外壳、系统应用和隔离的 Linux/Windows 执行器，不是从零开始。当前主要缺口以仓库文档为准：

- 桌面功能很多，但集中在 `kernel/user/wayland_framebuffer_demo.c` 和 `kernel/user/wayland_welcome.c`，设置、文件管理器和系统应用仍大量共用同一个程序；AArch64 `-RequireInput` 当前通过两次，但 `-AppLaunchOnly` 仍在跨客户端剪贴板失败，AArch64 构建仍依赖未跟踪的本地 staging。
- 原生应用包 v1 的主机侧打包、签名、验证已存在，但在 OS 内的 `osapp` 安装、信任库、权限批准、运行时验证、更新和卸载尚未实现；当前 Settings 只有受限 sideload。
- Linux 兼容已有 ELF、部分系统调用、mlibc、Wayland 等记录，但还没有可复现的应用清单和统一的 glibc 用户态基线。
- Linux `.ko` 是 Ring 3 DBT 隔离执行，多模块组仍被禁用；Windows `.exe`/DLL 只有有限 PE/Win32/UCRT 桥接，Wine/Proton/DXVK 未集成；Windows `.sys` 只有指定隔离 runner 和少量驱动路径。
- 图形主要是 framebuffer 软件合成和受限 VirtIO-GPU；Intel/AMD/NVIDIA 仍以探测、固件预检和准备路径为主，不能算原生 GPU 支持。
- 测试以 PowerShell 脚本和串口 marker 为主，已有大量主机/QEMU 测试，但没有统一的 gate runner、机器可读支持矩阵和整体发布门槛。`current-development-status.md` 也存在新旧结论并存的问题，G0 必须消除。

现状依据见 [current-development-status.md](current-development-status.md)、[hardware-support-matrix.md](hardware-support-matrix.md)、[system-apps.md](system-apps.md)、[system-settings.md](system-settings.md)、[linux-ko-module-groups.md](linux-ko-module-groups.md)、[windows-driver-reimpl-integration.md](windows-driver-reimpl-integration.md) 和 [app-package-v1.md](app-package-v1.md)。

## 3. 关键决策与固定边界

1. **内核只保留机制**：遵守 [design.md](design.md) 的能力模型；文件系统、网络、桌面、账户、更新、应用兼容和驱动兼容都放在用户态服务或 Ring 3 兼容执行器，不把策略下沉进内核。新 ABI 以现有 `kernel/include/abi/*.h` 的能力端点方式增加。
2. **原生应用路线**：v1 源码包和内存编译服务不作为普通用户安装路径。新增 v2 预编译 OS 原生包头和 v1 并存；v1 继续作为开发者格式，在编译器沙箱完善前只做开发/sideload 用途。v2 安装的目标是“签名的本机 ISA 原生 ELF + 资源 + 明确的 ABI/权限清单”。
3. **Linux 用户态路线**：OS 自身和桌面继续使用现有 mlibc/原生 ABI；Linux 应用使用固定的、以 glibc 为基础的用户态根文件系统，Linux UAPI 和用户态版本以现有 Ubuntu 6.8.0-31 配置为起点冻结。进程以能力受限的兼容主体运行，不获得任意根路径或设备访问。
4. **Windows 用户态路线**：通用 Windows 应用以 Wine 为主要用户态运行时，运行在上述 Linux 兼容环境上；自有 PE/Win32/UCRT 层继续支持小型命令行程序和系统集成，但不再独自追求重写整个 Windows 用户态。DXVK/Proton 必须等到原生 Vulkan/GPU 能力通过后另行加门。
5. **Windows `.sys` 与 Linux `.ko` 路线**：继续使用隔离的 Ring 3 DBT runner 和能力化设备/DMA/IRQ 边界，不把真实 `.ko`/`.sys` 装进特权内核。多模块组在共享 VM、资源所有权、事务回滚和撤销测试完成前保持禁用。
6. **启动、更新与数据**：安装后采用 ESP + A/B 系统槽 + 持久数据分区；系统槽只读，更新写非活动槽，签名校验后再切换；ESP 保留启动所需的最小内核/引导束和恢复镜像。启动成功由用户态健康检查确认，用户态失败可回滚，内核级失败通过启动菜单或恢复镜像恢复。
7. **账户与身份**：账户、密码、会话和权限是用户态 identity service 的职责；内核不引入 UID。每个用户有独立 home 和用户数据，管理操作、系统范围安装和更新需要管理员权限。密码使用内存困难 KDF（Argon2id），不保存明文。
8. **首批范围**：x86-64 UEFI 和 AArch64 UEFI/ACPI（沿用现有 FDT 路径）为第一目标；不在第一轮支持 Legacy BIOS、32 位 Linux/Windows 或 AArch64 Windows 用户态。Windows `.exe`/`.sys` 第一档为 AMD64；2026-12-24 登记的 SteamSetup 目标（[targets/steam-setup.md](targets/steam-setup.md)）要求 G5 增加独立的 32 位 Windows/WoW64 子门（i386 NSIS 安装器 + 32 位 Steam），该子门不在首批 64 位 gate 内；是否需要 32 位 Linux 支持由 Wine WoW64 实测决定。QEMU 通过和真实硬件通过分开记录。
9. **兼容域路线（2026-12-24）**：采用原生兼容层路线，不把真实 Linux/Windows 内核的 VM 兼容域作为后备。Linux 用户态由本机 Linux ABI + glibc 运行时承载；Windows 用户态由 Wine 运行其上，`.sys` 由隔离的 Ring 3 NT 运行时承载。兼容范围以支持矩阵为准，不承诺任意应用或驱动；G3 的 Wine 可行性检查是 G5 的前置门。如果未来重新考虑 VM 路线，必须作为计划变更重新评审。

## 4. 工程控制面、接口与证据

### 4.1 Gate 与证据

- 新增 `config/validation-gates.json` 和 `scripts/verify-gates.ps1`。每个 gate 条目包含 `id/phase/architectures/runs/steps/requiredMarkers/evidence`；`steps` 直接调用现有构建/测试脚本，不复制测试逻辑。桌面及关键 gate 默认连续两次运行，任何一步失败即 gate 失败。
- Runner 在 `build/validation/<gate>/<timestamp>/` 保存完整日志，并生成 `summary.json` 和 `summary.md`。进入 `docs/evidence/<gate>/` 的摘要记录提交号、构建 ID、架构、命令、结果和日志位置；不把大体积日志提交进库。
- 每个 gate 在本路线图中有明确入口/出口条件；现有 `test-*.ps1`、`run-*.ps1` 继续是测试事实来源。

### 4.2 支持矩阵

- 新增 `config/support-matrix.json`、`config/support-matrix.schema.json`、`scripts/check-support-matrix.py`，并由脚本生成可读的 `docs/support-matrix.md`。条目字段至少包括 `kind`（feature/app/driver/hardware/compat）、`id`、`name`、`version`、`architecture`、`hardware`、`status`、`testCommands`、`evidence`、`limitations`、`doc`。
- 状态只能使用“已实现/已编译/主机测试/QEMU 验证/真实硬件验证/已发布”等有限层级。`QEMU 验证`必须有架构和命令；`真实硬件验证`必须有型号、固件版本和实机记录；缺失这些字段时校验失败。
- 应用、驱动和硬件在矩阵中是逐项条目，不再用 API 导出数量、探测成功、截图或单个 hello 程序代替支持声明。

### 4.3 版本与原生应用契约

- 产品版本、构建 ID、内核 IPC ABI、原生应用 ABI、Linux 运行时版本和更新通道统一写入 `config/os-version.json`，构建时生成系统只读的 `os-release` 信息；Settings 的系统信息页读取该服务，而不是写死。
- v2 包 manifest 至少包含：格式版本、app ID、语义版本、发布者、目标 ISA、`nativeAbiVersion`、文件清单与 SHA-256、声明的能力、文件类型/动作声明、最低 OS/运行时版本、安装范围（用户/系统）。签名使用现有 Ed25519 格式并覆盖规范化 manifest 与负载哈希；OS 内置只读信任根，支持信任库更新、撤销和设备迁移策略。
- 用户安装流程：`os-package` 服务验签、校验 ABI/依赖/范围 → 写入暂存区并 fsync → 原子发布 → App Manager 注册 → 用户确认能力。更新要求同一 app ID、同一发布者和更高版本；保留上一已签名版本以支持失败回滚；新增权限必须重新批准；卸载默认保留用户数据，明确选择才清除。
- 应用默认以用户范围安装，系统范围安装需要管理员授权；G1 在单主用户配置上先实现用户范围安装，G2 扩展到多用户和管理员审批。文件类型声明进入统一的 handler registry，用户默认处理程序按用户保存；打开文件时向处理程序传递仅覆盖该文件的读取能力，而不是根路径。

### 4.4 其他公开接口与数据流

- 账户：新增 identity service 端点，负责认证、创建/修改用户、会话和管理员授权；路径为 `/data/users/<uid>/home` 等。应用文件访问经文件服务/handler registry 转成能力，不靠路径字符串授权。
- 系统服务：G2 增加签名/固定版本的服务 manifest（id、可执行文件、参数、能力、依赖、重启/健康策略、日志）。系统服务管理器负责启动顺序、崩溃隔离、重启和状态查询；App Manager 和驱动管理器仍分别负责应用和驱动。
- 更新：`os-update` 服务检查并写入非活动槽，验证签名和哈希，设置下一次启动槽；启动后由健康检查提交或回滚。G2 至少支持用户态启动失败后的自动回退，内核级失败由启动菜单/恢复镜像处理。
- Linux 运行时：固定根文件系统位于 `/system/linux/<baseline>`，只读；用户可写层和运行目录位于用户数据区；`/proc`、`/sys`、`/dev`、`/run`、`/tmp` 由 OS 服务按能力视图提供，不直接暴露内核对象。
- 兼容驱动：继续使用 `config/driver-*.json`、`config/linux-*-profile*.json` 等精确版本 profile；每个支持条目绑定模块/驱动 SHA、内核或 Windows 版本、设备 ID、已实现请求和未实现行为。

## 5. 分阶段门槛

### G0 — 工程控制面与可复现基线

- 创建 roadmap、证据政策、支持矩阵及校验器、gate runner；为 core 和双架构桌面建立首批 gate，复用现有脚本。
- 把 AArch64 桌面所需的 libgcc/UAPI、mlibc、libffi、Wayland（以及实际使用的 Mesa）做成带版本和哈希的 bootstrap 脚本/清单，消除对未跟踪本地 staging 的必需依赖。
- 用当前源码重新跑 x86-64 与 AArch64 基线，AArch64 记录已验证的 `-RequireInput` 和待修的 `-AppLaunchOnly`；消除当前文档中互相矛盾的结论。
- 产出桌面模块边界清单（protocol core、window registry、shell、input、renderer、system apps），不在本阶段大改代码。
- 出口：支持矩阵校验通过；core/桌面 gate 可重复执行并产生摘要；AArch64 构建可从干净检出加脚本复现；每个已知失败都有状态和后续 gate，而不是被隐藏。

### G1 — 桌面可用（当前最高优先级）

- 桌面外壳：Start menu 的固定/最近应用、搜索、任务栏/Dock 状态、窗口 configure/ack/commit 与多窗口行为、键鼠/触控可靠性、已知输入超时回归；只以真实服务驱动快捷设置和状态区。
- 原生应用：Terminal 增加真实 PTY、进程执行和 shell；Task Manager 增加可见窗口之外的进程/CPU/内存查看和停止；File Manager 增加属性对话框、冲突处理和完整文件关联入口；补齐 Image Viewer/Text Viewer 的基础实用流程。
- 应用平台：实现 v2 包、SDK/API 版本化、签名信任库、安装/更新/卸载、权限批准、handler registry 和用户数据隔离；v1 保持开发者路径，不在 G1 依赖 OS 内编译器。
- 持久化与双架构：`/data` 在 QEMU 上跨重启保存文件、设置、应用和用户数据；用户卸载/安装不能静默落到易失 `/ext`。修复 AArch64 `-AppLaunchOnly` 跨客户端剪贴板，并让两个架构的桌面 gate 连续通过。
- 设置：每个可操作页面必须连接真实服务并有自动化验收；尚不存在的控制明确显示“未实现”，不能用可点击占位页伪装。
- 维护性：新应用/新功能不得继续加入共享超大文件作为独立功能；至少把一条应用流程抽成独立应用或明确模块，并记录边界。
- 出口：双架构当前源码连续两次通过桌面完整 gate；可从 Start menu/Dock 启动已安装应用、编辑文件并保存、在 Terminal 执行命令、查看并结束进程、修改并持久化设置、锁屏/解锁、打开已注册文件类型、安装/更新/卸载签名应用；无已知高危输入或会话缺陷。

### G2 — 可安装、可更新、可恢复、多用户

- 实现安装介质和磁盘布局（ESP + A/B 系统槽 + journaled 数据分区）；系统槽只读，更新写非活动槽，校验签名/哈希后切换；ESP 保留恢复镜像和最小引导束。保留 QEMU/开发用 ESP 启动模式，但正式安装走 A/B。
- 实现 `os-update` 服务、启动健康检查、自动/菜单回滚、恢复环境和用户确认；更新覆盖内核、系统服务、原生应用运行环境和兼容运行时，并支持签名撤销。
- identity service、多用户、管理员角色、用户 home、登录/登出/锁屏、密码修改；把现有 `/data/home` 迁移到主用户 home。
- 系统服务管理器、服务 manifest、启动/停止/重启/健康状态和崩溃日志；记录持久日志并提供有界本地崩溃信息，避免保存秘密。
- 数据与电源故障：文件的 journaled 写、设置双槽、安装事务、更新截面都经受强杀/断电测试；实现 fsck/恢复策略和用户数据备份/恢复的最小闭环。
- Settings 增加账户、更新、恢复、服务状态和存储管理页面。
- 出口：从安装介质安装、重启、更新到新系统并回滚；启动失败能回到上一槽/恢复镜像；多用户登录和文件隔离有效；在安装/更新/写设置过程中断电不破坏已提交数据；QEMU 和至少一台可用的真实 x86-64 安装流程通过。

### G3 — Linux 用户态 Tier 1

- 冻结单一 Linux 6.8 UAPI 兼容、以 glibc 为基础的用户态基线；提供动态加载器、共享库、基础命令行工具和 XDG 目录视图。补齐进程创建/等待、线程、信号、futex/robust-list、mmap、epoll/eventfd/timerfd、Unix socket/socket、TLS、时间/权限和文件语义等缺口。
- 桌面集成：Wayland 客户端、XWayland、D-Bus 会话总线、XDG portals、MIME/文件选择器和剪贴板；Linux 进程的能力由 OS 授予，不能在用户态自行提权或直接控制设备。
- 建立应用兼容分级：L1 为固定命令行集合（候选 bash、coreutils、grep/sed/awk、git），L2 为至少一个经过选择的 Wayland/X11 GUI 应用；L3（浏览器、办公、大型工具链）只在 L1/L2 和 syscall 覆盖达标后另设清单。
- 每个 Linux 应用在支持矩阵中有版本、依赖运行时、启动参数、桌面集成能力和已知限制；自动测试覆盖安装、启动、文件读写、退出和重复运行。
- 音频用户态（PipeWire/ALSA 兼容层）在 G4 的原生音频设备路径可用后接入并列项验证，不能以软件测试音代替应用音频。
- Wine 可行性检查（G5 前置）：在固定的 Linux 运行时上构建并打包一个 pin 住的 Wine，先运行未修改的最小 Win32 控制台程序，再运行最小 Win32 GUI 程序；验证进程/线程、信号、mmap、glibc 动态加载、`wineserver`/Unix socket、文件与注册表、Wayland/XWayland、字体和干净退出。同时评估 32 位 Windows/WoW64 所需的宿主接口（包括是否需要 32 位 Linux 支持），产出明确的补丁/工作量记录。若失败，G5 不启动；不得以未声明的替代或兼容 VM 绕过。
- 出口：L1 清单全部两次通过；至少一个 L2 GUI 应用在 Wayland 和 XWayland 路径上完成真实窗口/文件交互；Linux 应用不能越过其能力边界；提供固定的 Linux 运行时版本和升级/回滚路径；Wine 可行性检查有明确通过/失败记录。

### G4 — 真实硬件基线与 Linux `.ko`

- 冻结参考硬件：至少一台 x86-64 UEFI 机器和一台 AArch64 UEFI/ACPI 板（若实际硬件未提供，本 gate 的实机部分保持未通过，不能以 QEMU 补位）。记录型号、固件、CPU、内存、存储、网络和输入设备。
- 把原生驱动基线放到实机：AHCI/NVMe、e1000/e1000e 或指定网卡、PS/2/USB HID、framebuffer/VirtIO 显示、HDA/VirtIO 音频、ACPI 重启/关机；每种能力有对应硬件矩阵条目和故障/隔离测试。
- 完成 `.ko` 多模块组的共享 VM、逐成员资源所有权、事务加载/初始化、逆序卸载、回调和 IRQ 隔离，再按 [linux-ko-module-groups.md](linux-ko-module-groups.md) 的顺序重新启用组加载；先覆盖 e1000、NVMe/AHCI、HDA 等精确 profile，再扩展类别。
- `.ko` 继续是可选能力：核心设备优先由原生驱动提供；不把驱动兼容运行器作为启动依赖。
- 出口：两张参考机从已安装磁盘启动、完成基本文件/网络/输入/音频/电源流程；指定 `.ko` 清单在 QEMU 和对应实机上完成初始化、I/O、停止/卸载和异常恢复；所有失败和未支持请求可观测且不导致宿主内核崩溃。

### G5 — Windows 用户态与 `.sys` 扩展

- G3 的 Wine 可行性检查通过后，在 G3 的 Linux 运行时上 pin 一个 Wine 版本并作为系统组件打包；每个应用使用独立的 per-user prefix，运行在能力受限的兼容主体中，文件通过 portal/handler 访问。Wayland/XWayland、剪贴板、字体和基础窗口集成纳入 gate。
- 自有 PE/Win32/UCRT 层继续服务小型命令行程序和系统集成；不将其扩张为通用 Windows 用户态重写。通用 Windows 应用以 Wine 为准，并把实际 Wine pin、运行时和设置写入支持矩阵。
- 建立未修改 Windows 应用测试集：至少包含命令行与 GUI 两类；记录精确版本、哈希、启动参数、前缀和失败原因。Wine 应用不因“能够安装”而进入支持清单，必须完成实际工作流和干净退出。
- 扩展 Windows `.sys` 隔离 runner 的 NT/WDM/WDF 对象、IRP、MDL/直接缓冲、异步 I/O、取消、PnP 和卸载路径；以现有 Null/Volume/StorAHCI 路径为回归基线，按驱动版本、设备 ID、功能和限制建立 profile 与负向测试。
- 第一档 Windows 支持限定 AMD64；AArch64 Windows 用户态/驱动兼容另立项目，不在 G5 承诺。
- 32 位 Windows/WoW64 子门（SteamSetup 目标）：SteamSetup.exe 是 i386 NSIS-3 Unicode GUI 安装器，内嵌 32 位 Steam.exe/SteamService.exe。在 G3/G5 的 Wine 上先通过未修改的最小 32 位 Win32 控制台和 GUI 程序，再运行指定哈希的 SteamSetup 安装、校验文件/注册表/卸载器，最后单独评估 Steam.exe 启动。该子门是 G5 内的独立目标，不在首轮 AMD64 64 位 gate 中，也不改变第一档支持声明；通过前不得声明 Steam 可安装或通用 32 位 Windows 支持。详细分析见 [targets/steam-setup.md](targets/steam-setup.md)。
- DXVK/Proton 不在 G5 宣称；只有在 G6 的原生 Vulkan/GPU 通过后才建立 Windows 游戏兼容门槛。
- 出口：一批未修改 Windows 应用完成真实工作流；选定 `.sys` 驱动在隔离 runner 中通过启动、I/O、停止/卸载和错误路径；任何支持声明都来自支持矩阵并排除未测试请求。SteamSetup 目标按独立 32 位/WoW64 子门验收，不在 AMD64 初始出口内。

### G6 — GPU、硬件扩展与生产发布

- 原生 GPU 依次建立 KMS/模式设置、显存与 GPU MMU、显示输出、2D 合成、OpenGL/Vulkan 用户态和 Mesa 集成；Intel、AMD、NVIDIA 各自作为独立硬件事项立项和验收，不允许用探测/固件读取代替驱动支持。DXVK/Proton 只在原生 Vulkan 和对应 GPU 硬件通过后加入。
- 扩展硬件：xHCI/USB、USB HID/存储、有线与无线网络、音频混音/路由、电池/电源管理/休眠唤醒、热插拔、多显示器和缩放；每项分别记录实机型号、固件和功能清单。
- 生产安全：能力/端点审计、服务隔离和资源上限、DMA/IOMMU 和撤销负向测试、解析器 fuzzing（PE/ELF/应用包/文件系统/网络/驱动映像）、故障注入、长时间运行、SMP 与双架构压力；建立 UEFI Secure Boot/签名内核与引导、更新密钥轮换/撤销、可选的 TPM 和磁盘加密设计。
- 发布工程：可复现构建、SBOM/许可证清单、签名交付物、版本和 ABI 兼容策略、更新通道、回滚和恢复演练、发布说明与已知问题。补齐中文界面/区域格式、输入法、辅助功能和高对比等产品化项。
- 出口：指定硬件矩阵全部有“真实硬件验证/已发布”记录；高风险未解决项为零；更新/回滚/恢复在断电和故障测试中通过；发布构建可复现并可审计。

## 6. 横切保障

- 安全边界从 G0 开始，而不是等到最后：每个新服务、包、文件系统或兼容运行器都必须说明能力请求、失败模式、撤销路径和负向测试。兼容层始终在 Ring 3，核心设备优先使用原生驱动。
- 测试分类固定为主机测试、QEMU（x86-64/AArch64）、真实硬件、负向/安全测试和长时间压力测试；关键 gate 连续两次通过，硬件 gate 记录确切机器和固件。现有脚本和串口 marker 继续作为输入，不因 gate 包装而改变测试含义。
- 可维护性：禁止把新的系统应用继续塞进 Wayland compositor/共享系统应用的巨型文件；按 [window-manager-compositor-design.md](window-manager-compositor-design.md) 的边界逐步抽取模块，新应用作为独立项目进入 `applications/`。每个抽取步骤先跑同一 gate，确认行为不回归。
- 版本与兼容：内核 IPC ABI、原生应用 ABI、应用包格式、Linux 运行时、兼容驱动 profile 都版本化；删除/变更接口要有 deprecation 和回归矩阵。
- 文档：`current-development-status.md` 只保留当前快照和证据链接，定期归档历史；`support-matrix.json` 是支持声明的事实来源，文档不能出现与它冲突的“已验证”结论。

## 7. 风险与处理

- **桌面巨型文件难以维护**：先建边界清单和 gate，再按应用/模块逐步抽取，不做一次性重写；新功能不得继续扩大单体。
- **兼容性范围失控**：应用和驱动都按清单/版本/硬件逐项纳入；Linux 使用固定用户态基线，Windows 使用固定 Wine/pin，驱动按 profile；未测试即拒绝或标未支持。Wine 可行性不成立时，G5 保持未启动，只保留受限 PE/Win32/UCRT 子集；不用兼容 VM 隐瞒这一缺口。
- **32 位 Windows/Steam 目标**：SteamSetup 是 32 位 i386 NSIS GUI 安装器，当前原生 64 位 PE/Win32 层无法执行。必须先通过 G3/G5 的 Wine/WoW64 子门；不得用宿主解包后的文件复制冒充安装，也不使用 VM 后备。
- **GPU 难度高**：软件合成、VirtIO 和现有 framebuffer 保持可用；厂商 GPU 分任务推进，禁止以探测代替支持，也不让 GPU 阻塞桌面和系统基础 gate。
- **`.ko`/`.sys` 隔离漏洞**：继续禁用到共享 VM、资源所有权、事务回滚和撤销测试齐全；所有设备/DMA/IRQ 通过能力 broker。
- **启动/更新导致不可启动**：A/B、签名、健康检查、恢复镜像和启动菜单回退同时设计；先实现并测试回滚，再开放正式更新。
- **真实硬件不足**：参考机在 G0/G4 前选定并记录；没有实机时明确 gate 未通过，QEMU 结果继续可用但不算硬件支持。
- **时间和范围**：不承诺日历交付，只用 gate 推进；若某阶段验收不通过，不开启下一阶段的“支持”声明。

## 8. 批准后的首批实施顺序

1. 新增 `docs/roadmap.md`、证据政策、`config/validation-gates.json`、`scripts/verify-gates.ps1`、支持矩阵 schema/校验器；把当前桌面、兼容、驱动和硬件的支持声明迁入矩阵并消除文档矛盾。
2. 加入 AArch64 桌面工具链 bootstrap/版本清单，冻结当前可复现构建；用 gate runner 重跑 x86-64/AArch64 基线并提交摘要。
3. 修复 AArch64 `-AppLaunchOnly` 的跨客户端剪贴板失败，完成桌面双架构连续两次通过。
4. 进入 G1：先做 v2 应用包/安装服务/权限和 handler registry，再按垂直切片完成 Terminal、Task Manager、File Manager 属性和 Start menu/输入可靠性；每一切片都增加 gate 和证据。
5. G1 通过前，不作新的 Linux/Windows 兼容功能扩张和 GPU 支持声明；只保留阻塞修复与回归维护。G1 通过后再按 G2→G6 推进。
