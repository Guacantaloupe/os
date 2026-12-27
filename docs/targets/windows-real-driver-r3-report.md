# Windows `.sys` 第三轮真实驱动检验报告（Null / volume 全生命周期 + `io_context` 泄漏修复 + 真实驱动缺口矩阵）

> 日期：2026-12-25
> 基线：`windows-integration-r2` @ `dca0ac017595fb10d0d42841b7c200cccfbdda27`（deepseek 已合并 `e0193cd6` 后的正式基线）
> 分支：`kimi/windows-real-driver-r3`（worktree `C:\Users\scree\Desktop\os-kimi-win-r3`，未 push）
> 环境边界：所有 OS 运行证据均来自本自研 OS 在 x86-64 QEMU 内启动、由 Ring 3 DBT runner 沙箱执行未修改的 Microsoft `.sys` 二进制。宿主机只做了只读 PE 头/导入表解析、`llvm-objdump` 静态反汇编和宿主编译器构建测试客户端/runner；**没有在 Windows 宿主机内核或 Windows VM 中执行任何 `.sys`，也没有用宿主解包/运行结果冒充 OS 证据**。`.sys` 在 DBT guest 中执行而非 OS Ring 0。

## 1. 结论摘要

1. **真实 Microsoft `Null.sys` 在 OS QEMU 内走通完整生命周期与 I/O/命名空间/负向 IOCTL**：新 runner（本分支源码打包）下，`DriverEntry` 成功、创建 1 台命名设备 `\Device\Null`、软件 endpoint 就绪；`OPEN` → `WRITE(8)` → `READ(8)`（真实返回 `STATUS_END_OF_FILE` `0xC0000011`、Information=0、缓冲区不变）→ `QUERY_INFORMATION`（class 5，`Information=24`）全部成功；未注册的 `IRP_MJ_DEVICE_CONTROL` 正确收到 `STATUS_INVALID_DEVICE_REQUEST`（`0xC0000010` = `3221225488`）且**会话继续可用**；`OPEN_NAMED` 混合大小写 `\dEvIcE\nUlL` 直接解析成功并完成 `WRITE`；`OPEN_NAMED \DosDevices\Null` 返回 `STATUS_OBJECT_NAME_NOT_FOUND`（`0xC0000034` = `3221225524`），证明**没有为未创建符号链接的真实驱动伪造链接**；持有会话 STOP → 会话清理 → `DriverUnload` → `exit status = 0` → `OP_START` 重启 → 重启后 `OPEN_NAMED` + `WRITE` 通过。
2. **真实 Microsoft `volume.sys` 在 OS QEMU 内走通完整 PnP 软件栈生命周期**：`DriverEntry` → `AddDevice` 挂接 synthetic PDO → 软件 `IRP_MN_START_DEVICE` FDO 启动 → endpoint active → 有序 STOP（PnP REMOVE + `DriverUnload`）→ `orderly stop completed` → `exit status = 0` → RESTART → 第二次 `DriverEntry`/`AddDevice`/`START_DEVICE` → RUNNING，客户端 `PASS`。
3. **真实驱动 OS 测试抓出并修复了一个真实状态机缺陷（非自研 fixture 缺陷）**：`driver_compat_windows_module_dispatch` 在回调为 NULL 或未经 DBT 验证时，先用 `validate_dispatch_request` 成功填充了 `module->io_context`（写入非零 `magic`），随后直接 `return -1` **未清零 `io_context`**。结果后续所有 IRP 派发和 `module_stop` 的前置检查（`module->io_context.magic` 必须为 0）全部失败，导致会话卡死、STOP 报 `orderly stop failed; aborting guest`、runner 以 `exit status = 40` 退出。修复前 OS 复现日志已归档（见第 4 节），修复后 Null.sys 全流程 OS QEMU 通过，并新增 host 回归测试。
4. **新增 fail-closed `KeBugCheckEx` 导入模型**，并明确其边界：`KeBugCheckEx` 是 NORETURN 内核崩溃入口，沙箱绝不“返回 guest 继续执行”；shim 返回 `-1` 使 DBT hostcall 失败并中止 guest。host 断言其不返回成功。加上该导出后 `WdBoot.sys` 导入审计变为 `1 imports; 1 registered; 0 unsupported`。
5. **用真实 `WdBoot.sys` 揭示了 DBT 加载器对“可执行段内嵌非代码数据”的真实边界**：`WdBoot.sys` 的 `DriverEntry` 只做 `DriverObject->DriverUnload = &stub; return 0;`（从不调用 `KeBugCheckEx`），但其 `INIT` 段 `VirtualSize = 0xf6`（`0x6000..0x60f6`）把导入表（RVA `0x60a0`）及 `"KeBugCheckEx"`/`"ntoskrnl.exe"` 字符串包含在段尾。当前 `driver_compat_windows_pe_prepare` 把整段 `virtual_size` 设为 `code_range.size`，DBT 两遍线性解码在 `guest_offset = 0x60a0` 处以 `DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION`（`fault=2`）拒绝整个 guest。OS 内表现为 `Native PE guest rejected`、`exit status = 7`，**DriverEntry 未执行**。本轮**没有**绕过或放松 DBT 验证边界，而是把 `wdboot` 做成明确的 **fail-closed 边界门禁**（断言拒绝、无 DriverEntry、无 panic、系统 M9/M10 正常），并提出 `.pdata` 函数区间精确裁剪的后续方案（需 DBT owner 协调）。
6. **485 个真实 AMD64 Native `.sys` 静态导入扫描**（可复现脚本 `scripts/audit-windows-real-driver-gaps.py`）：
   - 按官方审计 CLI 0 缺失导入计：原已有 `null.sys`（27）、`volume.sys`（7）、`storahci.sys`（24）、`stornvme.sys`（25）四个；加入 `KeBugCheckEx` 后 `WdBoot.sys`（1）和 `Dmpusbstor.sys`（14，含 4 个 storport 导入）也变为 0 缺失导入，`hwpolicy.sys` 本身为 0 导入。**但 0 缺失导入 ≠ OS 可运行**：本轮实际在 OS 跑通生命周期的仍只有 `null.sys` 与 `volume.sys`；`WdBoot.sys` 已在 OS 验证 fail-closed 拒绝边界（DriverEntry 未执行），`Dmpusbstor.sys` 与 `hwpolicy.sys` 本轮未在 OS 运行。
   - **92 个驱动导入 `IoCreateSymbolicLink`，但没有任何一个能在当前 profile 下仅靠 DriverEntry 路径走到符号链接创建**：0 缺失驱动没有一个导入 `IoCreateSymbolicLink`；真实 `IoCreateSymbolicLink` 导入驱动中导入缺口最小的是 `smclib.sys`（缺 5 个 ntoskrnl 符号），且静态反汇编证明它的 `DriverEntry` 直接返回 0，`IoCreateSymbolicLink` 只在其导出函数 `SmartcardCreateLink` 内对格式化字符串 `\DosDevices\SCReader%d` 做 0..9 重试，不在 DriverEntry 路径上。
7. **StorAHCI / StorNVMe 本轮未做新 OS 运行声明，并说明具体阻塞原因**：宿主机 `C:\Windows\System32\drivers` 中二者已随 Windows Update 变为 **`10.0.26100.10248`**（哈希与 `.9974` 钉死值不同），精确 `.9974` 二进制（`storahci.sys` `E7D3E113...`、`stornvme.sys` `0c93c92a...`）本机已不存在；其 QEMU 脚本有 `.9974` 版本/哈希门禁（`run-windows-stornvme-qemu.ps1` 实测拒绝 `.10248`，exit 1）；专用 Storport 测试内核需 `-StorAhciQemuTest` 重编 3 个内核文件并链接 `build/x86_64/lwext4.a`，而该静态库当前是 W3 团队 00:56 重建的 **WIP 版本**，按团队要求避免把 WIP `lwext4.a` 链入测试内核，故未混用。静态与代码审计确认 `.10248` `stornvme.sys` 的 `FeatureSupport` 仍为 `0xC003B1B8`（`orl $0xc003b1b8` 位于 RVA `0x12d9c`），`storport` 仍只允许 `0x0003FFFF`，若加载仍会 fail-closed 拒绝注册。

## 2. 改动清单（全部位于本分支，未碰 `syscall.c`/`main.c`/Wine/W3/lwext4）

### 2.1 生产代码（3 个文件 + 1 个头文件注释）

- `kernel/user/driver_compat_windows_module.c`（真实缺陷修复）
  - `driver_compat_windows_module_dispatch` 的拒绝分支（`!dispatch_entry || dispatch_entry > UINT32_MAX || !is_verified_entry(...) || request_valid != 0`）在 `return -1` 前执行 `module->io_context = (driver_compat_windows_io_context_t){0};`。与文件内 `restart` 失败分支及 AddDevice/StartDevice/RemoveDevice 既有清理惯例完全一致。
- `kernel/user/driver_compat_windows_shims.c`
  - `driver_compat_windows_shim_resolve_named_device`：在保留原有 `\DosDevices\...` 符号链接查找和错误码不变的前提下，支持直接按 `\Device\...` 设备对象名（大小写折叠）查找当前 `driver_object` 名下的已登记设备（`namespace_devices` 表项必须 `active` 且 `d->driver_object == driver_object`），再通过 `driver_compat_windows_shim_device_info` 校验其仍在当前设备链上并映射到真实 `device_index`。未知设备/链接返回 `0xC0000034`，非法名称（如末尾反斜杠）返回 `0xC0000033`。context 结构布局未变，context ABI version 维持 `27U`；`OPEN_NAMED = 8` 线协议格式未变。
  - 新增 `shim_ke_bug_check_ex`：`*return_value = 0; return -1;`（fail-closed hostcall 失败），加入 `nt_io_device_exports`（82→83 项，保持 `{"Name", sizeof("Name") - 1U,` 起始行格式供审计脚本正则解析）。
- `kernel/user/driver_compat_windows_shims.h`：新增 `DRIVER_COMPAT_WINDOWS_SHIM_KE_BUG_CHECK_EX = 0x57494E64U`（接在 `0x57494E63U` 之后，不改动已有 ID 数值）。
- `kernel/include/abi/windows_driver_io.h`：仅更新 `OS_WINDOWS_DRIVER_IO_OPEN_NAMED` 注释，说明支持 `\DosDevices\...` 链接和 `\Device\...` 直接设备名（枚举数值与请求/回复格式不变）。

### 2.2 新增测试与脚本

- `kernel/user/windows_real_null_client.c`：真实 Null.sys 数据面客户端（16 位显式 `u16` 字符串，不用裸机 4 字节 `wchar_t` 的 `L""`）。
- `kernel/user/windows_real_driver_control_test.c`：通过 `#ifndef TEST_DRIVER_ID` 参数化的 STOP→RESTART→RUNNING 控制客户端。
- `config/driver-windows-real-null-client.json`：客户端 id `65061`，`endpoint_manifest` 指向 `65060` slot 1。
- `scripts/test-windows-real-drivers-qemu.ps1`：`-Mode All/null/volume/wdboot`。
  - `null`、`volume`：正向生命周期 OS QEMU 门禁；复制基础 ESP 时剔除旧预编译 Null runner 与旧 Null I/O 客户端模块引用，避免同服务名旧二进制混淆，使用当前 checkout 重新打包的 runner。
  - `wdboot`：PE/DBT 拒绝边界门禁（断言 `Native PE guest rejected`、`exit status = 7`、无 `DriverEntry completed`、无 `KERNEL PANIC`/`guest fault`，系统 `M9-OK`/`M10` 正常）。
- `scripts/audit-windows-real-driver-gaps.py`：复用仓库 `audit-windows-driver-imports.py` 的 PE 导入解析与 profile 导出表解析，静态统计目录下 AMD64 Native `.sys` 的缺失导入、最小缺口驱动与高频缺失符号，输出 JSON（明确标注“仅静态导入覆盖，非 OS 运行证据”）。
- `tests/windows_wdm_namespace_host_test.c` 扩展（host 模型，非 OS 运行证据）：
  - `OPEN_NAMED` 直接 `\Device\` 解析（混合大小写命中 index 1、未知设备 `0xC0000034`、末尾反斜杠 `0xC0000033`、错误 `driver_object` 作用域拒绝）；
  - `KeBugCheckEx` hostcall 返回非零（fail-closed）；
  - `module_dispatch` 在 NULL 回调与未验证回调两种拒绝路径后，`module.io_context.magic == 0`、`module` 仍为 `ACTIVE`、`operation_context` 为空，随后 CLOSE 派发和 `module_stop` 正常完成（若无 `module.c` 修复，此测试会因 `magic != 0` 失败）。

## 3. 支持矩阵（严格区分“真实 Microsoft 驱动 OS 验证”与“自研 fixture 验证”）

### 3.1 真实 Microsoft 系统驱动

目标 shim profile 名称保持 `nt_io_device_10_0_26100_9974`（ABI profile ID）；被测真实驱动文件版本按实际磁盘文件列出，**profile 名称不等于每个 `.sys` 文件版本号都是 `.9974`**。本轮 OS 证据统一使用稳定预编译 `-KernelImage`（SHA-256 `ec639a29be0a431e7f5d828c3740d8202aa90eff1670789cc6075f1c278b1688`）。

| 真实驱动 | 文件版本 / SHA-256（前缀） | 导入覆盖 | OS 内已验证（本分支源码新 runner） | OS 内未验证 / 仍为模型边界 |
| --- | --- | --- | --- | --- |
| `null.sys` | `10.0.26100.9818` / `b757d1e1…d91` | 27/27 | DriverEntry、`\Device\Null` 命名设备（index 0）、初始化标志清除、CREATE/WRITE(8, Info=8)/READ(EOF `0xC0000011`, Info=0)/QUERY_INFORMATION(5, Info=24)/CLOSE、未注册 IOCTL（空 MajorFunction[14]）返回 `0xC0000010` 且会话存活、直接 `OPEN_NAMED \Device\Null` 正路径与 `\DosDevices\Null` `0xC0000034` 负路径、持有会话 STOP 清理、`DriverUnload`、exit 0、RESTART 与重启后 `OPEN_NAMED` I/O | 无硬件/块 I/O（本为 NULL 设备）；无全局 NT Ob 命名空间（沙箱表内解析）；guest 内 `MajorFunction[14]` 字段内存值本身仍为 0 而非 `IopInvalidDeviceRequest` 代码指针（默认错误由 runner 合成回复）；非缓冲/异步 IOCTL 不支持 |
| `volume.sys` | `10.0.26100.5074` / `42e63746…06f` | 7/7 | DriverEntry、AddDevice 挂接 synthetic PDO、软件 PnP `IRP_MN_START_DEVICE` FDO（`IoForwardIrpSynchronously` 模型）、endpoint active、STOP→PnP REMOVE+`DriverUnload`→`orderly stop completed`→exit 0→RESTART 第二次完整启动 | 非 PnP I/O **不支持**：`shim_io_call_driver`/`IofCallDriver` 仅模型化单一 PDO 的 START/REMOVE 转发，其它 IRP 直接 `-1` hostcall 失败；真实磁盘卷枚举、mountmgr/volmgr 交互、真实块读写、IRQ/DMA 未实现 |
| `WdBoot.sys` | `4.18.25080.5 (aec027e9…)` / `fae9e12e…3c50` | 1/1（新增 `KeBugCheckEx` 后） | **仅验证了 fail-closed PE/DBT 拒绝边界**：manifest 接受、runner 拒绝 guest（`Native PE guest rejected`）、`exit status = 7`、DriverEntry 未运行、系统 M9/M10 正常无 panic | DriverEntry/Unload **未执行**；被 `INIT` 段内嵌导入表（RVA `0x60a0`）与线性全 `virtual_size` 解码冲突阻塞（见第 5 节） |
| `storahci.sys` | 当前磁盘 `10.0.26100.10248` / `888bb409…6e1`（历史 `.9974` 验证版哈希为 `E7D3E113…6A8D`） | 24/24 静态注册 | 本轮未做新 OS 运行（`.9974` 原镜像缺失；历史 `.9974` 在隔离 QEMU 中有 DriverEntry/HwFindAdapter/HwInitialize/READ CAPACITY/READ(16)/ext2 LBA2 证据，引用自 `run-windows-storahci-qemu.ps1` 与既往记录，不当作本轮新跑结果） | Storport 模型外：异步/多队列并发、真实 MSI-X 中断路由以外的通用中断、通用 DMA/IOMMU 重映射、非 PnP/通用下层 IRP 转发；当前驱动需 `-StorAhciQemuTest` 内核块设备钩子与干净 `lwext4.a` |
| `stornvme.sys` | 当前磁盘 `10.0.26100.10248` / `18d7cfe6…200`（历史 `.9974` 为 `0c93c92a…b3d`） | 25/25 静态注册 | 本轮未做新 OS 运行；静态确认 `.10248` `DriverEntry` 仍 OR `FeatureSupport=0xC003B1B8`、结构大小 `0xd0`，当前 `storport_features_valid` 仅接受 `0x0003FFFF`（普通构建）会 fail-closed 拒绝（reason 3） | MFND 能力请求、bit 31 SRB/device-relations/rescan 分支、bit 30 NVMe 适配器/扩展命令清理路径全部未建模；不得以放宽掩码方式放行（保持 fail-closed） |
| `smclib.sys` | `10.0.26100.3323` / `b09c01f8…b0dd` | 18 导入缺 5 ntoskrnl | 未运行（仅静态反汇编与导入分析） | `DriverEntry` 虽简单，但导入表缺 `IoAllocateErrorLogEntry`、`IoStartPacket`、`IoWriteErrorLogEntry`、`__C_specific_handler`、`_vsnwprintf`；`SmartcardCreateLink` 在导出函数中而非 DriverEntry |

### 3.2 Storport shim 模型 vs 占位（逐函数核对 `storport_exports`）

- **受限模型实现**（依赖 manifest PCI/MMIO/DMA 能力或 guest context）：`StorPortInitialize`（受特性掩码 `0x0003FFFF`、`SrbTypeFlags`、回调地址等校验）、`StorPortGetBusData`、`StorPortGetDeviceBase`/`StorPortFreeDeviceBase`、`StorPortStallExecution`、`StorPortGetScatterGatherList`、`StorPortGetUncachedExtension`、`StorPortGetPhysicalAddress`、`StorPortAllocateRegistryBuffer`/`FreeRegistryBuffer`/`RegistryRead`、`StorPortExtendedFunction`、`StorPortNotification`、`StorPortPause`/`StorPortResume`。
- **仅返回形状的占位/空操作（`shim_storport_unsupported`：返回 `0U`）**：`StorPortDeviceBusy`、`StorPortSetDeviceQueueDepth`。源码注释已明确“Only profile entries with an explicitly reviewed no-op/failure-shaped result use this fallback. It is not a general Storport implementation.” 报告与矩阵不得把这两个算成真实功能。
- **系统时间**：`StorPortQuerySystemTime` 复用 `shim_query_system_time`。

### 3.3 自研 fixture 驱动（不属于真实第三方/微软驱动证据）

| Fixture | 用途与 OS 状态 | 不得外推的结论 |
| --- | --- | --- |
| Round 1 `wdm_ioctl` 等 | 最小 WDM DriverEntry/CreateDevice/IOCTL/Unload 垂直切片 | 不证明任意商业驱动可运行 |
| `windows_ioctl_access_*` 测试驱动 | IOCTL Method/Access 组合正/负回归（含基线缺陷复现探针） | 不证明非缓冲 DMA I/O 可用 |
| `windows_wdm_lifecycle` fixture | 生命周期/会话清理/重启 host 与 OS 测试 | 同上 |
| `wdm_ns.sys` / `wdm_ns_leak.sys` | 符号链接创建/删除/冲突/容量/泄漏 exit 43 正负切片（本轮在最终代码树上重跑 `-Mode All`，正路径与泄漏负路径均 PASS，`exit=0`） | 自研驱动主动按我们 API 契约清理链接，不代表商业驱动都会成对调用 DeleteSymbolicLink |

### 3.4 485 个真实 `.sys` 的静态导入缺口定量数据

复现命令（只读解析 PE 导入表，不在宿主执行任何驱动）：
```powershell
python scripts/audit-windows-real-driver-gaps.py --output build/real-driver-import-scan.json
```
归档结果：`docs/evidence/windows-real-driver-r3/real-driver-import-scan.json`（扫描 `485` 个文件，`KeBugCheckEx` 已在本分支 profile 内）。

Top 缺失 `ntoskrnl.exe` 符号（按缺失该符号的驱动数量排序）：

| 符号 | 驱动数 | 符号 | 驱动数 |
| --- | ---: | --- | ---: |
| `ZwClose` | 312 | `MmMapLockedPagesSpecifyCache` | 183 |
| `MmGetSystemRoutineAddress` | 301 | `DbgPrintEx` | 180 |
| `IoWMIRegistrationControl` | 250 | `_vsnwprintf` | 172 |
| `EtwRegister` | 243 | `EtwSetInformation` | 166 |
| `ZwQueryValueKey` | 238 | `IoAllocateWorkItem` | 164 |
| `EtwUnregister` | 231 | `IoFreeWorkItem` | 162 |
| `ZwOpenKey` | 226 | `KeEnterCriticalRegion` / `KeLeaveCriticalRegion` | 157 / 157 |
| `EtwWriteTransfer` | 218 | `IoFreeMdl` / `IoAllocateMdl` | 152 / 148 |
| `RtlFreeUnicodeString` | 200 | `ObfReferenceObject` | 143 |
| `__C_specific_handler` | 193 | `IoBuildDeviceIoControlRequest` / `ZwSetValueKey` | 140 / 140 |
| `ObReferenceObjectByHandle` | 190 | `KeDelayExecutionThread` | 138 |

按族归类后最突出的真实阻塞是：
1. **内核注册表与句柄族**：`ZwOpenKey`(226) + `ZwQueryValueKey`(238) + `ZwClose`(312) + `ZwSetValueKey`(140) + `ZwCreateKey`(122)。许多 WDM `DriverEntry` 会直接读 `RegistryPath`（`Parameters` 键）下的值（如功能开关、设备参数），失败后直接 `return STATUS_...` 退出，导致后续设备创建根本不会发生。
2. **ETW/遥测初始化族**：`EtwRegister`(243)、`EtwUnregister`(231)、`EtwWriteTransfer`(218)、`EtwSetInformation`(166)。大量微软驱动在 DriverEntry 前段调 ETW `TraceLogging` 注册，失败虽不总是致命，但会阻塞导入解析。
3. **字符串/CRT 辅助与异常表导入**：`RtlFreeUnicodeString`(200)、`__C_specific_handler`(193)、`_vsnwprintf`(172)——`__C_specific_handler` 只在异常展开时调用，但缺它连 PE 导入解析都过不去。

## 4. 真实 OS 证据与 SHA-256

### 4.1 修复前真实缺陷 OS 复现（`module.c` 修复前同分支运行）

- 运行目录：`build/windows-real-drivers-qemu/20261225-064758-668/null`
- 归档：`docs/evidence/windows-real-driver-r3/module-dispatch-leak-repro/serial.log`，SHA-256 `19d9fff206e7a3d2f2cfb93ab74d883bf17dac3bb1e7e814342598f4ea6e1b9f`
- 关键串口顺序：
  ```text
  [user:win-real-null] windows real Null test: WRITE/READ/QUERY_INFORMATION PASS
  [user:win-real-null] windows real Null IOCTL unregistered major status = 3221225488
  [user:win-real-null] windows real Null client: FAIL
  [user:win-real-null] windows real Null client stage = 12
  ...
  [user:Null] windows-driver-compat: orderly stop failed; aborting guest
  [user:Null] windows driver runner exit status = 40
  ```
  说明：stage 11（IOCTL 负向返回 `0xC0000010`）已通过，失败发生在 stage 12（同一 token 紧接着 `WRITE` 失败），随后 STOP 也因 `io_context.magic` 非零无法 orderly stop。这正是第 2.1 节修复的根因证据。

### 4.2 修复后最终代码树上的 OS QEMU 结果

所有运行均显式使用稳定内核：
`-KernelImage C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf`
（SHA-256 `ec639a29be0a431e7f5d828c3740d8202aa90eff1670789cc6075f1c278b1688`），`-BaseEsp` 为 `build/windows-null-qemu/esp-null`，`-Firmware` 为 `build/win32-ansi/ovmf.fd`。

构建并复现命令（在 worktree 根目录执行）：
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-real-drivers-qemu.ps1 -Mode All `
  -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
  -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
  -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' `
  -WaitSeconds 150
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-wdm-namespace-qemu.ps1 -Mode All `
  -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
  -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
  -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' `
  -WaitSeconds 150
```

1. **真实 Null.sys 正向**（最终合并运行 `build/windows-real-drivers-qemu/20261225-065230-558/null`）：
   - 判定行：`Windows real Null.sys lifecycle+namespace+IOCTL QEMU PASS`（`bad=False missing=0 orderErr=`）
   - 归档 `null/serial.log` SHA-256：`28e9fda030955a7608eb5eccdb0b535224dbce6a101c1166e41c0f80d4f7afad`
   - 关键串口：
     - `windows real Null device count = 1`
     - `windows real Null test: WRITE/READ/QUERY_INFORMATION PASS`
     - `windows real Null IOCTL unregistered major status = 3221225488` → `unregistered IOCTL and session survival PASS`
     - `windows real Null test: OPEN_NAMED direct \Device\Null PASS`
     - `windows real Null no symlink OPEN_NAMED status = 3221225524` → `no fabricated DosDevices symlink PASS`
     - `session left open` → `DriverUnload starting` → `old session invalidated` → `DriverUnload completed` → `orderly stop completed` → `windows driver runner exit status = 0` → `driver-manager: started manifest 65060 (Null)` → `post-restart OPEN_NAMED PASS` → 客户端 `PASS` 与控制端 `PASS`。
2. **真实 volume.sys 正向**（同一运行目录 `.../volume`）：
   - 判定行：`Windows real volume.sys lifecycle QEMU PASS`
   - 归档 `volume/serial.log` SHA-256：`bf18553c6d02fbb8cf96394e69731a6882fa8a2498ffa6f28277ca262afcce46`
   - 关键串口顺序：`driver-manager: accepted boot manifest manifest:driver:windows-real-volume (id 65070)` → `DriverEntry completed` → `endpoint request service active` → `orderly stop requested for volume (id 65070)` → `DriverUnload starting` → `DriverUnload completed` → `orderly stop completed` → `exit status = 0` → `started manifest 65070 (volume)` → 第二次 `DriverEntry completed` / `endpoint request service active` → `windows real driver control test: PASS`。
3. **真实 WdBoot.sys PE 边界门禁**（`build/windows-real-drivers-qemu/20261225-065641-323/wdboot`，脚本 `-Mode wdboot`）：
   - 判定行：`Windows WdBoot.sys PE fail-closed boundary QEMU PASS (DriverEntry NOT executed)`（`exit=0`）
   - 归档 `wdboot-boundary/serial.log` SHA-256：`eaac8567d0079059736654d98bf90f2b005bf420a97021670f44061da1d06bdd`
   - 串口只有 1 次 `Native PE guest rejected` 和 `windows driver runner exit status = 7`，无 `DriverEntry completed`。
4. **符号链接/命名空间回归（最终代码树）**：`test-windows-wdm-namespace-qemu.ps1 -Mode All` 输出 `Windows WDM namespace QEMU positive PASS` 与 `Windows WDM namespace leak negative QEMU PASS`（`exit=0`），归档 `namespace-qemu-regression.log`。

### 4.3 Host 模型与静态审计证据（明确标注非 OS 运行证据）

- `scripts/test-windows-wdm-namespace-host.ps1`：`exit=0`，9 项 `PASS HOST MODEL`（归档 `host-namespace-model.log`）。
- 全量 `scripts/test-windows-driver-compat-host.ps1`：`exit=0`（归档 `full-windows-host-suite.log`，包含 Null.sys SeExports/I/O、Null.sys 安全 shim、volume.sys 生命周期、Storport pipeline/DPC/pause/resume 等全部既有测试，无回归）。
- 导入审计（`import-audits.log`）：`null.sys` 27/27、`volume.sys` 7/7、`storahci.sys` 24/24、`stornvme.sys` 25/25、`WdBoot.sys` 1/1、`Dmpusbstor.sys`（10 ntoskrnl + 4 storport）及 `smclib.sys` 差异均在日志中。

## 5. 根因逆向细节

### 5.1 Null.sys 的 `IRP_MJ_DEVICE_CONTROL` 为什么是 NULL

静态反汇编 `null.sys`（ImageBase `0x140000000`）：
- `0x140009725`–`0x140009766` 向 `DriverObject` 写入：
  - `+0x68`（`DriverUnload`）= `0x1400011a0`
  - `+0x70`（major 0 CREATE）、`+0x80`（major 2 CLOSE）、`+0x88`（major 3 READ）、`+0x90`（major 4 WRITE）、`+0x98`（major 5 QUERY_INFORMATION）均指向同一共享处理桩 `0x140001030`
  - `MajorFunction[14]`（偏移 `0x70 + 14*8 = 0xE0`）**未被写入，保持 0**。
- 在真实 Windows 中，I/O 管理器在调用 `DriverEntry` 前把所有 `MajorFunction` 槽位预填为 `IopInvalidDeviceRequest`，所以 Null.sys 只需覆盖它实现的少数 IRP。我们的 guest `DRIVER_OBJECT` 是零初始化的，NULL 槽位由 `module_dispatch` 拒绝并由 `runner_handle_device_control`/`runner_dispatch` 合成为 `STATUS_INVALID_DEVICE_REQUEST`（`0xC0000010`）返回客户端且不杀 runner——行为结果正确，本轮顺带修复了这条拒绝路径上的 `io_context` 脏状态泄漏。

### 5.2 WdBoot.sys 为何在 PE/DBT 准备阶段被拒

详见归档 `wdboot-pe-analysis.txt`（含节表、入口反汇编、host 探针插桩定位与方案）。核心事实：
- `INIT` VA `0x6000` `VirtualSize=0xf6`；导入目录 RVA `0x60a0`（size `0x28`）及导入名字符串 `0x60d8..0x60f5` 都在 `[0x6000, 0x60f6)` 内。
- DriverEntry 实际代码到 `0x609c`（`retq`）结束，`0x609d..0x609f` 为 `int3`。
- DBT `driver_compat_x64_init_mapped_internal` 对每个 code_range 线性解码并要求 `op.next_offset <= end`，在 `guest_offset=0x60a0` 解码非代码数据失败（`fault=2`）。
- **安全含义**：不能为了放行 WdBoot 把 `0x60a0+` 的数据字节标为合法跳转边界；正确做法是把可执行 code_ranges 收窄为真实函数区间（结合 `.pdata` `RUNTIME_FUNCTION` 的 `BeginAddress`/`EndAddress`、入口函数以及经解码器验证的叶函数/thunk），让导入表/跳转表/数据岛不在 verified instruction boundary 集合内。

### 5.3 为什么真实驱动的符号链接路径本轮仍是“未证明”

对 92 个导入 `IoCreateSymbolicLink` 的 `.sys` 全部做了 IAT 交叉引用与静态字符串扫描：
- 最小导入缺口 `smclib.sys`（`SHA-256 b09c01f8…b0dd`，version `10.0.26100.3323`）：
  - `DriverEntry`（RVA `0xc010`）只初始化 `/GS` cookie 后调用 `0xa008`（`xor eax,eax; ret`），**不创建设备也不创建链接**。
  - `IoCreateSymbolicLink` 调用点 RVA `0xa0b6`（IAT `0x9078`）在导出函数 `SmartcardCreateLink`（ordinal 3，RVA `0xa020`）内：格式化 `\DosDevices\SCReader%d`（计数从 0 开始），失败后递增重试最多 10 次，目标名由参数传入。它服务的是智能卡读卡器客户端驱动的 AddDevice/初始化流程，当前 runner 不支持调用任意导出函数，也不模拟智能卡栈。
- 在 `DriverEntry` 附近（入口 RVA 距离 < 1.5 KB）就创建 `\DosDevices\...` 链接的真实驱动（如 `partmgr.sys` 的 `\DosDevices\PartmgrControl`）都还有 67–130 个缺失 ntoskrnl 符号及 `hal.dll`/`wmilib.sys`/`storvsp.sys` 外部模块依赖。因此本轮**明确不声称任何未修改的真实第三方/系统驱动通过 `IoCreateSymbolicLink` 创建了符号链接**；本轮在符号链接 shim 上给出的真实驱动证据是“真实 `IoCreateDevice` 命名捕获 + 直接设备名解析 + 无链接时不伪造链接”。

## 6. 下一最小 shim 切片建议（回应 deepseek 安排第 2 条）

基于第 3.4 节的实测驱动频次，建议下一切片选 **有界只读内核注册表读取（`ZwOpenKey`/`ZwQueryValueKey`/`ZwClose`）+ 少量导入解锁项**，优先于异步 IRP 或 KMDF：
- 理由：直接命中 `ZwClose`(312)/`ZwQueryValueKey`(238)/`ZwOpenKey`(226) 三个 Top-10 阻塞；大量 WDM `DriverEntry` 第一件事就是打开 `RegistryPath` 查询 `REG_DWORD`/`REG_SZ` 参数。模型可在 runner 沙箱内提供确定性的、per-driver 只读键值表（来自 manifest 配置或内置最小表），不伪造全局 NT 配置管理器（CM）。
- 公开头文件已核实的精确 ABI 常量（版本来源已写入行号，未依赖 `9974` PDB 做布局猜测）：
  - `KEY_VALUE_PARTIAL_INFORMATION`（官方 WDK `10.0.26100.6584` `km/wdm.h:8638-8643`）：`TitleIndex` `+0x00`（ULONG）、`Type` `+0x04`（ULONG）、`DataLength` `+0x08`（ULONG）、`Data` `+0x0C`（UCHAR[]），固定头长 **12 字节**。`KEY_VALUE_INFORMATION_CLASS` 中 `KeyValuePartialInformation = 2`（`wdm.h:8663-8667`）。
  - `KEY_READ = 0x00020019`（`READ_CONTROL=0x20000` `wdm.h:6230` + `KEY_QUERY_VALUE=0x1`/`KEY_ENUMERATE_SUB_KEYS=0x8`/`KEY_NOTIFY=0x10`，`~SYNCHRONIZE`，`wdm.h:8395-8410`）。
  - `OBJ_CASE_INSENSITIVE = 0x40`（SDK `10.0.26100.0` `shared/ntdef.h:1840`）。
  - `REG_SZ = 1`、`REG_DWORD = 4`、`REG_QWORD = 11`（`um/winnt.h:24998/25002/25010`）；`REG_OPTION_NON_VOLATILE = 0`（`winnt.h:24895`）。
  - NTSTATUS（SDK `10.0.26100.0` `shared/ntstatus.h`）：`STATUS_SUCCESS=0`（:175）、`STATUS_INVALID_HANDLE=0xC0000008`（:2139）、`STATUS_INVALID_PARAMETER=0xC000000D`（:2184）、`STATUS_OBJECT_NAME_NOT_FOUND=0xC0000034`（:2559）、`STATUS_OBJECT_NAME_INVALID=0xC0000033`（:2550）、`STATUS_OBJECT_PATH_SYNTAX_BAD=0xC000003B`（:2624）、`STATUS_BUFFER_TOO_SMALL=0xC0000023`（:2401，当 ResultLength 能写出但小于所需 `12+DataLength`）、`STATUS_BUFFER_OVERFLOW=0x80000005`（:1501，按 `ZwQueryValueKey` 惯例当 ResultLength 已写部分头信息但装不下完整值——具体写回策略需在切片设计时固定并测正负例）、`STATUS_INSUFFICIENT_RESOURCES=0xC000009A`（:3502，句柄表满）。
- 最小方案与共享影响（先报方案再动共享结构）：
  - 只改 `driver_compat_windows_shims.c/.h`（新增 `ZwOpenKey`/`ZwQueryValueKey`/`ZwClose` shim、context 尾部固定 `key_handles` 数组，context ABI version `27→28`，不碰 1..8 RPC 编号）和 `driver_compat_windows_module.c`（`module_clear_driver_context` 清理键句柄表）。
  - `ZwOpenKey` 参数结构 `OBJECT_ATTRIBUTES`（`Length=0x30` x64）只接受调用者已验证 guest 缓冲区、`OBJ_CASE_INSENSITIVE` 可选；`RootDirectory` 非 0 仅允许先前返回的键句柄（首切片可先只允许 0/纯路径并明确返回不支持相对打开）；键句柄使用小的非指针整数值（如 `(index + 1) * 4`），`ZwOpenKey`/`ZwQueryValueKey`/`ZwClose` 从不把句柄值当 guest 指针解引用，只在本模块 context 的 `key_handles` 表内按值查找，查不到一律返回 `STATUS_INVALID_HANDLE`。
  - `ZwClose` **只接受本沙箱分配的键句柄**；其它句柄返回 `STATUS_INVALID_HANDLE`（首切片不声称实现事件/文件/设备句柄的通用 `ObClose`），防止误关驱动其它句柄。
  - 不修改 `syscall.c`、`main.c`、内核对象子系统或 Wine/lwext4。所有表项只存在于 runner 沙箱 context。
- 配套“低成本导入解锁”建议（可与注册表切片分开提交）：
  - `__C_specific_handler`：注册进导出表，handler 返回 `-1`（沙箱不支持 SEH 展开，真触发异常时 fail-closed 而非静默返回），可消除 193 个驱动的 PE 导入阻塞（需同步评估 `__C_specific_handler` 在 profile 校验/DBT hostcall 映射中的行为）。
  - `RtlInitAnsiString`/`RtlFreeUnicodeString`/`RtlEqualUnicodeString`/`RtlCompareUnicodeString`：边界明确的 guest 字符串操作（`ExAllocatePool` 分配的字符串释放须走 guest heap tagged free 配对检查）。
- 关于 PE 代码区间裁剪（解锁 `WdBoot.sys` 一类导入数据嵌入代码段的驱动）：建议另立与 DBT owner 协调的切片，基于 `.pdata` `RUNTIME_FUNCTION` 区间生成 `code_ranges` 并保持数据岛非 verified boundary；不放进注册表切片里混入大改。

## 7. 明确未验证 / 需要本地团队协助的事项

1. `10.0.26100.9974` 的 `ntkrnlmp.pdb` 与 RSDS 仍无来源，继续保持 `UNVERIFIED`。本轮所有 x64 内核结构偏移沿用已验证 profile 前缀与公开 WDK `10.0.26100.6584` 头文件；新增 `KEY_VALUE_PARTIAL_INFORMATION` 仅依据公开 WDK 头。
2. StorAHCI/StorNVMe 若要恢复 OS QEMU 验收，需要本地团队提供其一：
   - 钉死版本的 `.9974` `storahci.sys`（`E7D3E113…6A8D`）/ `stornvme.sys`（`0C93C92A…b3d`）与配套 `storport.sys`（`e2b75b03…`），**以及** 一个未混入 W3 WIP `lwext4.a` 的 `-StorAhciQemuTest` 预编译 `kernel.elf`（或确认当前稳定内核含对应测试钩子）；
   - 或明确指定允许测试 `.10248` 版本对并批准对应的模型范围说明。
   - 另外 `scripts/test-windows-storahci-isolated-qemu.ps1` 在 Windows PowerShell 5.1 下因 `1U`/`7U` 字面量直接 ParserError（本机无 `pwsh`），建议本地脚本维护者补 PS 5.1 兼容（本轮未改动他人脚本）。
3. 真实驱动符号链接（`IoCreateSymbolicLink`）OS 路径仍只验证了自研 fixture；如需在未修改微软二进制上覆盖，需先完成 PE 代码区间函数级裁剪（解锁入口即建链接的低缺口驱动）或一个高缺口驱动的较大 shim 批次——本轮不做超出证据的宣称。
4. `.exe` 语料仍只保留静态验证；W3/Wine console PASS、32 位 WoW64 基线未就绪。不另写 Win32/NT 用户态或 PE32 loader。
5. 本轮 QEMU 均在 Windows 宿主上与本地团队并行任务共存时以 `tcg` 运行，使用独立 worktree、独立 ESP 副本与唯一 driver id（`65060/65061/65070/65080`），未改主工作区在途文件，未 push 远端。
