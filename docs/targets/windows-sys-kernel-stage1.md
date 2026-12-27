# Windows `.sys` 内核态 stage-1（Ring 0）实现与暂存

日期：2026-12-27。工作目录基线：`40146066`（工作树含其他成员未提交改动）。
本轮按 lead 的追加目标实现/暂存“在 OS 内核中加载并执行 `.sys`”的最小 stage-1；
不提交，不改写其他成员的工作。

## 1. 结论摘要

- 新增 x86-64 内核侧最小 `.sys` stage-1 路径：
  - `kernel/src/arch/x86_64/windows_sys_kernel_stage1.c`
  - `kernel/src/arch/x86_64/windows_sys_kernel_stage1.h`
  - 由 `kernel/src/main.c` 在 AP 启动前调用，仅在存在 Limine 模块
    `windows-sys:wdm-ioctl` 时运行。
- 该路径验证 PE32+ AMD64 Native 镜像、复制 section、应用 DIR64 relocation、
  将 `ntoskrnl.exe` 的 3 个导入解析到 Windows x64 ABI 内核 shim，调用
  `DriverEntry`，构造最小 `DRIVER_OBJECT`/`DEVICE_OBJECT`，执行
  `IRP_MJ_CREATE`/`IRP_MJ_DEVICE_CONTROL`/`IRP_MJ_CLOSE`，最后调用
  `DriverUnload` 并验证设备链清空。
- 本轮后续扩展了真实的 stock `Null.sys`（SHA-256
  `b757d1e19876aa235fe7fcbcb2676a0e5dbc35f434e61bda723e2c78ed8a4b91`）：
  解析其 27 个 ntoskrnl 导入、`SeExports` 数据符号和 load-config 安全
  cookie，提供最小安全描述符/SID/ACL 与 feature-usage shim，保存/恢复
  XMM（FXSAVE/FXRSTOR），并执行其 DriverEntry 与
  CREATE/WRITE/READ/QUERY_INFORMATION/CLOSE/DriverUnload 路径。该路径已
  通过 host 逻辑 harness；尚未在 QEMU 中启动。见第 10 节。
- 已暂存使用当前 `esp/` boot fixtures（当前 Win32 PE smoke 模块，无旧
  Win32 模块）的新内核/ESP：`build/windows-sys-null-kernel-stage1/kernel.elf`
  与 `build/windows-sys-null-stage1-esp/`。未启动 QEMU。
- 复用并行 Linux `.ko` 内核 stage-1 工作已经加入的共享
  `VMM_KERNEL_MODULE_BASE` / `vmm_map_kernel_module_range` /
  `vmm_protect_kernel_module_range` / `vmm_unmap_kernel_module_range`
  映射区，没有新增第二套内核可执行映射窗口。该共享代码属于并行工作，
  不是本任务新增的独立实现。
- 已通过：
  - fixture 构建（真实 PE32+ Native `.sys`，MinGW-w64 DDK 头 + LLD-COFF）；
  - Ring 3 host 回归（新增 WDM fixture 用例 + 既有 Windows driver host 套件）；
  - 内核 stage-1 **host 逻辑 harness**（用宿主机 `VirtualAlloc` 模拟共享映射区，
    运行同一份 loader 源码）；
  - 内核对象编译（使用 `build-x86_64.ps1` 的相同 clang kernel flags 编译
    loader、vmm、main）。
- 首次内核启动测试（由 lead 运行）在 protect 阶段失败：
  `windows-sys-kernel-stage1: FAIL code=-11`。根因是共享 VMM 的
  `kernel_module_leaf_locked` 在所有层级都拒绝 U/S=1，而 Limine 的
  `PT_TABLE_FLAGS = VALID | WRITE | USER` 会为**中间**页表项设置 U/S；
  叶子本身仍是 supervisor。当前工作树已包含该 walker 修复（并行 Linux
  stage-1 工作同步修正），本轮新增 protect 失败页诊断、重建了包含修复的
  完整 x86-64 内核并暂存新 ESP；**仍未启动 QEMU**，真实 Ring 0 PASS 证据
  待下一次启动确认。详见第 9 节。
- 不得把本结果表述为任意 `.sys`、WDM/KMDF 或“完美”驱动兼容。

## 2. 与既有架构文档的冲突（必须显式说明）

`docs/targets/kimi-windows-handoff.md` 明确记录本项目 `.sys` 的既定路线是
**Ring 3 DBT guest + driver_compat shim + manifest 能力**，而不是加载进 OS
Ring 0。仓库现有真实驱动材料（Null、volume、StorAHCI、StorNVMe）的验证都属于
该 Ring 3/DBT 路径。本轮新增的 kernel stage-1 是 lead 在
“kernel-mode driver compatibility is the remaining gap”的追加要求下做的
**opt-in 探索路径**：

- 它技术上不是被硬件/编译器阻断：内核已有页表、`pmm` 和可执行 supervisor
  页的映射能力，本任务新增的 loader 能复用该能力。
- 但它改变了安全边界：加载后的 `.sys` 在本机 Ring 0 以 CPL0 执行，**没有
  DBT/软件沙箱隔离**，具有完整内核权限。只能用于可信测试镜像，不能作为
  不受信任驱动的隔离运行方式。
- 如果项目最终仍坚持 “`.sys` 只在 Ring 3 DBT 中运行” 的架构，这个 stage-1
  不能替代现有 DBT 运行时；它应保持 opt-in 测试路径，或回退。若目标确实是
  内核内驱动加载，则本文件是最小起点，下一步必须是完整内核构建 + OS 内启动
  验证。

## 3. 实现内容

### 3.1 内核 loader

`kernel/src/arch/x86_64/windows_sys_kernel_stage1.c`：

1. `pe64_inspect_image` 校验 PE32+ AMD64 Native 子系统、可执行标志、入口；
   拒绝写+执行 section。
2. `pmm_alloc_frames` 分配连续物理帧，经共享
   `vmm_map_kernel_module_range(VMM_KERNEL_MODULE_BASE, ...)` 映射为
   supervisor-only、初始 RW/NX 页；清零并复制 headers/sections。
3. 用 `pe64_visit_relocations` 只接受 DIR64，按
   `image_base - preferred_base` 修正映射内指针。
4. 用 `pe64_visit_imports` 只接受 `ntoskrnl.exe` 别名和固定 3 个符号：
   - `IoCreateDevice`
   - `IoDeleteDevice`
   - `IofCompleteRequest`
   将 IAT 写成内核内 `ms_abi` shim 地址；其他模块/symbol/ordinal 拒绝。
5. 按 section 计算每页权限并调用
   `vmm_protect_kernel_module_range(..., writable, executable)`；
   W^X 冲突和非法入口拒绝。
6. 分配并清零 0x150 字节 `DRIVER_OBJECT`，用 `ms_abi` 调用 PE 入口
   (`DriverEntry`)；校验返回的 `DriverUnload`、
   `MajorFunction[CREATE/CLOSE/DEVICE_CONTROL]` 确实位于可执行 section，清除
   驱动创建设备的 `DO_DEVICE_INITIALIZING`。
7. 分配 guest-style 合成 IRP、IO_STACK_LOCATION、FILE_OBJECT 和 8 字节
   SystemBuffer：
   - `IRP_MJ_CREATE`；
   - 自定义 buffered `IOCTL`（`0x00222004`，8 字节输入 XOR 0x5A 后输出）；
   - 未知 IOCTL（`0x00222008`，期望
     `STATUS_INVALID_DEVICE_REQUEST/0xC0000010`、Information=0）；
   - `IRP_MJ_CLOSE`。
   `IofCompleteRequest` shim 只接受当前 dispatch 的 IRP，且拒绝
   `STATUS_PENDING`。
8. 调用 `DriverUnload`，要求设备表为空、`DRIVER_OBJECT.DeviceObject == 0`；
   最后 unmaps/free 物理帧和对象。

`windows_sys_kernel_stage1_boot_selftest()` 查找 tag
`windows-sys:wdm-ioctl`；不存在时静默返回，存在时执行上述流程并打印：

```text
windows-sys-kernel-stage1: PASS ring0 PE32+ DriverEntry/DRIVER_OBJECT/CREATE/DEVICE_CONTROL/CLOSE/DriverUnload
```

失败时打印 `windows-sys-kernel-stage1: FAIL code=<N>`。当前 hook 在
`smp_start_aps()` 之前运行，避免共享映射区在 AP 在线后缺少跨 CPU TLB
shootdown。

### 3.2 共享内核映射区

本任务**没有**保留独立的 Windows `vmm_kernel_image_*` 实现。loader 调用的
`VMM_KERNEL_MODULE_BASE = 0xFFFFFFFFC0000000` 及 `vmm_*_kernel_module_range`
是并行 Linux `.ko` kernel stage-1 工作正在加入的共享 API
（`kernel/src/mm/vmm.h` / `kernel/src/arch/x86_64/vmm.c`）。本任务只在
`main.c` 增加了 Windows hook，并在 loader 中复用该映射区；没有修改该 API
的语义。

### 3.3 测试驱动 fixture

`tests/fixtures/windows_wdm_ioctl_driver.c`：

- 从 MinGW-w64 DDK 的 `ntddk.h`/`wdm.h` 编译，经 `lld-link` 链接为真实
  PE32+ AMD64 Native `.sys`；导入库为 toolchain 的 `libntoskrnl.a`。
- 仅 3 个 ntoskrnl 导入、1 个 DIR64 relocation、5 个 section
  (`.text/.rdata/.data/.pdata/.reloc`)。
- 使用 `#pragma GCC target("no-sse,no-sse2,no-mmx,no-avx")` 和
  `-fno-tree-vectorize`，确保内核回调中没有 XMM 指令（内核以
  `-mgeneral-regs-only` 构建且不保存 XMM 状态）。
- 创建 1 个未命名设备，安装 CREATE/CLOSE/DEVICE_CONTROL 和 DriverUnload；
  自定义 buffered IOCTL 在 SystemBuffer 上做 8 字节 XOR 0x5A。
- 明确标注为 OS-authored WDM 测试 fixture，不是 stock Windows 驱动。

构建命令：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-windows-wdm-ioctl-fixture.ps1
```

### 3.4 staging 脚本

`scripts/stage-windows-sys-kernel-stage1.ps1`：

- 生成并暂存 `build/windows-sys-kernel-stage1/windows-sys-wdm-ioctl.sys`
  （tag `windows-sys:wdm-ioctl`）；
- 生成 `limine-module.conf`、`staging.json`（含 SHA-256 与限制）；
- 可选 `-EspDirectory <esp>`：复制模块、插入 Limine config、重算 hash；
- **不启动 QEMU**。

## 4. 已执行的构建和测试

以下都在本机执行，原始日志在 `build/` 下：

| 命令 | 结果 | 证据 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-windows-wdm-ioctl-fixture.ps1` | PASS：真实 PE32+ Native fixture 构建，3/3 导入注册 | `build/windows-wdm-ioctl-fixture/build.log` |
| `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-wdm-ioctl-host.ps1` | PASS：PE 校验、导入解析、DriverEntry、CREATE/DEVICE_CONTROL/CLOSE、DriverUnload、PE32 机器拒绝 | `build/windows-wdm-ioctl-fixture/host-test.log` |
| `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-driver-compat-host.ps1` | PASS：既有 host 套件 + WDM fixture 用例 | `build/windows-driver-compat-host-round33.log` |
| `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-sys-kernel-stage1-host.ps1` | PASS：同一 loader 源码的 host 逻辑 harness（fixture + 真实 stock Null.sys）；loader/vmm/main 内核 flags 对象编译 | `build/windows-sys-kernel-stage1/host-test.log`、`host-test-null.log`、`kernel-object-build.log` |
| `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/stage-windows-sys-kernel-stage1.ps1` | PASS：暂存 boot module + metadata，无 QEMU | `build/windows-sys-kernel-stage1/staging.json` |
| `OS_LINUX_KO_KERNEL_STAGE1=1 scripts/build-x86_64-kernel-isolated.ps1 -OutputDirectory build/windows-sys-kernel-stage1-kernel-fixed` | PASS：含 VMM walker 修复的完整 x86-64 内核链接 | `build/windows-sys-kernel-stage1/kernel-build-fixed.log` |
| `OS_LINUX_KO_KERNEL_STAGE1=1 scripts/build-x86_64-kernel-isolated.ps1 -OutputDirectory build/windows-sys-null-kernel-stage1` | PASS：含真实 Null.sys stage-1 的完整 x86-64 内核链接 | `build/windows-sys-kernel-stage1/kernel-build-null.log` |

未执行：

- `scripts/build-x86_64.ps1` 的全量内核/用户态构建（使用了既有
  `build/x86_64` 库的隔离内核构建）；
- 任何 QEMU/OS 启动和 Ring 0 运行时断言（本轮明确 without QEMU）。

因此，当前最强证据是“含修复的完整内核链接 + 内核对象编译 + 同一 loader
逻辑的宿主执行”，**仍不是 Ring 0 成功执行证据**。生产可用的结论必须等
下一次 QEMU/OS 启动测试。

## 5. 支持/不支持边界

### 已支持（仅 stage-1 测试目标）

- PE32+、AMD64、Native subsystem、可执行 `.sys` 镜像（含 DIR64 relocation）。
- 合成 fixture 的 3 个 ntoskrnl 导入；以及 pinned stock `Null.sys` 的 27 个
  导入（含 `SeExports` 数据符号、security descriptor/ACL/SID 与 feature
  shim）。
- 最小 `DRIVER_OBJECT`、单一非 PnP 设备；命名 device 仅做结构校验、
  不注册全局 NT 命名空间。
- 合成 fixture 的 CREATE/DEVICE_CONTROL/CLOSE；stock `Null.sys` 的
  CREATE/WRITE/READ/QUERY_INFORMATION/CLOSE；DriverUnload。
- load-config security cookie 种子；driver 执行期间用 FXSAVE/FXRSTOR
  保存/恢复 XMM。
- stage-1 自身的 supervisor 映射 W^X 与基本对象/回调指针校验。
- Host 逻辑 harness 已验证 loader 的控制流（fixture 与真实 stock Null.sys）；
  **不代表 OS 运行时**。

### 不支持/未验证

- Ring 0 运行时：`Null.sys` 尚未在 QEMU/OS 中启动验证（新内核/ESP 已暂存）；
  仅有 host 逻辑 harness 证据。
- 真实 stock `.sys`：仅 pinned `Null.sys` 在 host 逻辑 harness 中通过；
  其他 stock 驱动（volume、StorAHCI、StorNVMe、WDF 等）未在 kernel
  stage-1 中支持或验证。
- PE32 (i386) `.sys`：共享 PE inspector 只接受 AMD64；无 32 位内核模式路径。
- 命名设备/符号链接/全局 NT 命名空间；device name 只校验、不注册。
- AddDevice、PnP、Power、资源列表、设备栈、IRP queue、异步/pending、
  cancellation、MDL/direct、UserBuffer-only I/O。
- 除 fixture/Null 使用清单外的 ntoskrnl/HAL/WDF 导入、导出表、跨模块
  符号解析、签名/完整性验证；load-config 仅处理 security cookie。
- Windows GS 基址/CurrentThread/IRQL/DPC/线程/定时器、异常/SEH、WDF/KMDF、
  DMA/IOMMU/MMIO/中断。
- 多 CPU TLB shootdown、模块地址复用、并发加载/卸载；当前仅在 AP 上线前、
  复用单槽共享映射区运行一次。
- 一般 XMM/AVX 驱动：仅在 stage-1 调用边界用 FXSAVE/FXRSTOR 保存/恢复
  XMM，未实现 XSAVE/AVX、线程级 FPU 状态管理或内核 FPU 上下文切换。
- 任意 `.sys` 兼容、KMDF/WDF、即插即用/电源/存储/网络/文件系统等驱动类别。

## 6. 关键限制与风险

1. **安全边界改变**：Ring 0 native 执行不是沙箱。loader 若被用于不可信镜像，
   相当于允许镜像取得完整内核权限。现有 Ring 3 DBT 的 manifest/能力隔离
   在此路径不适用。
2. **内核 ABI 不完整**：`DRIVER_OBJECT`/`DEVICE_OBJECT` 只按目标 x64 布局
   构造必要字段；没有 Windows 对象管理器、引用计数、IRP 管理、线程/IRQL、
   GS 基址、异常分发。真实驱动很可能在这些地方首先失败。
3. **编译器/浮点状态**：内核 `-mgeneral-regs-only`；fixture 特意 disable SSE。
   对真实 stock Null.sys 的 SSE 使用，当前只在 stage-1 调用边界用
   FXSAVE/FXRSTOR 保存/恢复 XMM；没有 XSAVE/AVX 或跨线程 FPU 上下文管理。
4. **单 CPU/映射区**：共享 `VMM_KERNEL_MODULE_BASE` 是单槽 stage-1 映射区，
   无通用 TLB shootdown/模块回收；当前在 AP 启动前运行。
5. **证据强度**：host harness 已用真实 stock Null.sys 证明 loader/shims 的
   数据流/控制流，但不能证明 CPL0 执行、页权限、FXSAVE 时序、崩溃恢复或
   栈/ABI 在 OS 内成立；这些仍需 QEMU 启动证据。
6. **项目路线冲突**：与 `kimi-windows-handoff.md` 的 Ring 3 DBT 记录冲突，
   需要架构决策与文档统一。

## 7. 下一步（按顺序）

1. 完整构建并链接含 stage-1 的 x86-64 内核；用
   `scripts/stage-windows-sys-kernel-stage1.ps1 -EspDirectory <esp>` 把
   `windows-sys-wdm-ioctl.sys` 作为 Limine 模块放入测试 ESP，启动 QEMU
   （单 CPU 优先），确认：
   - `windows-sys-kernel-stage1: PASS ring0 PE32+ ...` 出现；
   - 无 guest fault/panic；
   - 与既有 M9/M10 测试标记共存。
2. 若 Ring 0 目标被项目否决，则保留现有 Ring 3 DBT 路径，把本 stage-1
   明确标为实验/不可默认启用，并修订架构文档。
3. 通过 boot test 后再逐个增加：命名设备、更多 IRP major/minor、错误路径、
   load-config cookie、更多导入（仅按 profile reviewed 添加）、GS/IRQL/线程
   安全、XMM 状态保存。
4. 继续用真实 stock `.sys` 分层验收（Null、volume、StorAHCI、StorNVMe、WDF
   样本），每层保留 OS 内原始日志与范围声明。

## 8. 文件与 SHA-256

核心文件（本轮新增/修改；`vmm.c`/`vmm.h` 含并行 Linux stage-1 改动，本任务
仅复用其映射 API）：

| 文件 | SHA-256 |
|---|---|
| `kernel/src/arch/x86_64/windows_sys_kernel_stage1.c` | `7a93a4c1a87bf6aa65b36fda36a07015e48c4a230fa89068fabc6ede9ebb0746` |
| `kernel/src/arch/x86_64/windows_sys_kernel_stage1.h` | `6710c996666fa80461ad91fefd40f434f6468677b633072f3e6cf3e4e4847bb1` |
| `kernel/src/main.c` | `89fd78e65bd69a62a536b522af1c4c4d04d1a7bf34d2e870787442894d68529a` |
| `kernel/src/arch/x86_64/vmm.c`（共享，含 walker 修复） | `d09ebf20fe3693f44e9d34e5ac492eaa4dd55702ef76dd4ac822edbc65e306e5` |
| `kernel/src/mm/vmm.h`（共享） | `57c39da0767d5f909f2e7ba0641c41446ba3cab11b4af27cd586266b95870fc9` |
| `tests/fixtures/windows_wdm_ioctl_driver.c` | `c8f81da6524864f199975c9c8f768a9da149bca9c95f831d1b9795ebeaccb5bf` |
| `tests/windows_sys_kernel_stage1_host_test.c` | `a6fbaeaad5cb1eaf9cdc410bbec4d56a761d9a5be6306f1ac868d37b9677777e` |
| `scripts/test-windows-sys-kernel-stage1-host.ps1` | `941414c919f495df3848a743deaa7ce8328361f7669943c28cd5d6caa9cfef1a` |
| `scripts/stage-windows-sys-kernel-stage1.ps1` | `0ca3e84afe5f64fc7cb3c56cb3a7734775f4603669fc623b1d6cba4411da20c6` |

产物与暂存：

| 产物 | SHA-256 |
|---|---|
| `build/windows-wdm-ioctl-fixture/wdm_ioctl.sys` | `aaf18f000f8412be7fffa33a284aca751b6b52eb8a213ba800eba1c842c6853b` |
| `build/windows-sys-kernel-stage1/windows-sys-wdm-ioctl.sys` | `aaf18f000f8412be7fffa33a284aca751b6b52eb8a213ba800eba1c842c6853b` |
| `build/windows-sys-kernel-stage1/windows_sys_kernel_stage1.o` | `73233500c352f91d8f9bf16853a7148a4316b44f843b48023e9f9239681795ba` |
| `build/windows-sys-kernel-stage1/vmm.o` | `c69ed561f79d0fe781883b92bb155c1d53855ed50aacf1188e83e9026b286a4e` |
| `build/windows-sys-kernel-stage1/main.o` | `62bfae4d427f2d2bf597ac2d5ae6ab62ad7d9d447a23d5454b0eec8f2b6657d9` |
| `build/windows-sys-kernel-stage1/staging.json` | `d96e14b48e760fc464c8667b840675ba8382434d8e12b7444437810df25a7fea` |
| `build/windows-sys-kernel-stage1-kernel-fixed/kernel.elf`（含修复） | `17e0c09127d712304b5f56535e5217cd0b85400e6479f52ebdfff8924bc699f0` |
| `build/windows-sys-kernel-stage1-esp-fixed/kernel.elf` | `17e0c09127d712304b5f56535e5217cd0b85400e6479f52ebdfff8924bc699f0` |
| `build/windows-sys-kernel-stage1-esp-fixed/windows-sys-wdm-ioctl.sys` | `aaf18f000f8412be7fffa33a284aca751b6b52eb8a213ba800eba1c842c6853b` |
| `build/windows-sys-kernel-stage1-esp-fixed/limine.conf` | `a3e0d889b2b3fe22ba2420da70c7649a2a715919d543efa377e6ef1daa4e6b02` |
| `build/windows-sys-null-kernel-stage1/kernel.elf`（真实 Null.sys 支持） | `6f4163ca02f3d1657cf76c2d8446610ac3b87d7e4c00669d2557951934d3ee61` |
| `build/windows-sys-null-stage1-esp/kernel.elf` | `6f4163ca02f3d1657cf76c2d8446610ac3b87d7e4c00669d2557951934d3ee61` |
| `build/windows-sys-null-stage1-esp/windows-sys-null.sys` | `b757d1e19876aa235fe7fcbcb2676a0e5dbc35f434e61bda723e2c78ed8a4b91` |
| `build/windows-sys-null-stage1-esp/limine.conf` | `86f4c5174f704f18e753b96af13e59dc465fa803ae656ab8fbe51caae3670686` |
| `build/windows-sys-null-stage1-esp.staging.json` | `72200dfa8c33d415b219d82b6cb7e610367290bb2119cec9e1bf92da5105a4b6` |

注：对象和 staging JSON 的 hash 随重新构建可能变化；以对应日志/文件为准。

## 9. 首次内核启动测试、protect 失败诊断与重新暂存

### 9.1 首次启动结果

lead 的 Windows-only 启动（Linux module tag disabled）在
`build/qemu-x86-windows-sys-stage1-whpx.log` 第 185 行记录：

```text
windows-sys-kernel-stage1: FAIL code=-11
```

此前已执行到 `vmm_map_kernel_module_range` 成功、进入逐页 protect，随后
`vmm_protect_kernel_module_range` 返回 -1；失败发生在 `DriverEntry` 之前。
同一构建的 combined 启动中 Linux 模块也加载失败并保留页，随后 Windows
在 map 阶段以 `-8` 失败（共享 arena 的页仍被占用），与本次诊断一致。

### 9.2 根因：Limine 中间页表项的 U/S 位

检查 Limine x86-64 实现和失败内核的反汇编：

- Limine 的 `PT_TABLE_FLAGS = VALID | WRITE | USER`；`get_next_level()` 为
  **所有中间页表项**设置 U/S=1，即使下级叶子的映射是 supervisor-only。
- x86-64 的用户访问要求**每一级** U/S 均为 1；因此中间表项 U/S=1 + 叶子
  U/S=0 仍是 supervisor-only 映射，这是合法的。
- 旧 `kernel_module_leaf_locked` 在 39/30/21 位移层都执行
  `if (entry & ENTRY_USER) return -1`，于是任何位于 Limine 创建的
  PML4/PDPT 之下的 kernel stage-1 映射都会在 protect 的第一页失败。
- 失败内核的 `kernel_module_leaf_locked` 指令为
  `andl $0x85, %eax`（present|user|large 必须恰为 present），会拒绝
  Limine 的中间表项；当前修复后内核为 `andl $0x81, %eax`
  （present|large，仅叶子检查 U/S）。

修复位于共享 VMM：`kernel_module_leaf_locked` 只在**最终叶子**上拒绝
`ENTRY_USER`，中间层只检查 present/large。该修复与并行 Linux `.ko`
kernel stage-1 工作是同一处修改；Windows loader 通过同一 arena 自动受益。
本轮还在 Windows loader 的 protect 失败路径增加了定向诊断：

```text
windows-sys-kernel-stage1: protect rejected page=%lu virt=%lx writable=%d executable=%d
```

（仅失败时输出，不改变成功路径。）

### 9.3 重新构建与暂存（未启动 QEMU）

- 使用当前源码和共享 walker 修复重建完整 x86-64 内核：
  `build/windows-sys-kernel-stage1-kernel-fixed/kernel.elf`
  （SHA-256
  `17e0c09127d712304b5f56535e5217cd0b85400e6479f52ebdfff8924bc699f0`）。
- 以其替换测试 ESP 的 `kernel.elf`，复制 Windows WDM module，保留
  `disabled-linux-ko:stage1`（Linux 模块 tag 禁用）与
  `windows-sys:wdm-ioctl`，重算 Limine hash：
  - ESP：`build/windows-sys-kernel-stage1-esp-fixed/`
  - `limine.conf` SHA-256：
    `a3e0d889b2b3fe22ba2420da70c7649a2a715919d543efa377e6ef1daa4e6b02`
  - Windows module SHA-256：
    `aaf18f000f8412be7fffa33a284aca751b6b52eb8a213ba800eba1c842c6853b`
  - `make-limine-config.js` 验证 37 个 boot path。
- 新 ESP 元数据：`build/windows-sys-kernel-stage1-esp-fixed.staging.json`。
- 未启动 QEMU。下一次启动期望看到：
  `windows-sys-kernel-stage1: PASS ring0 PE32+ DriverEntry/DRIVER_OBJECT/CREATE/DEVICE_CONTROL/CLOSE/DriverUnload`。
  若仍失败，新的 protect 行会指出页号和权限，结合 VMM 诊断可继续缩小范围。

另：当前源码的完整启动在后续 Win32 `GetStdHandle`/`WriteFile` smoke
（`main.c` 约 1960 行）有独立 panic，与本 stage-1 无关；本切片的 Windows
marker 在其之前执行，未在本轮修改该无关路径。

### 9.4 相关但未改动的潜在假设

`vmm_kernel_virt_to_phys`（x86 版本）同样在中间层拒绝 `ENTRY_USER`，而
Limine 的中间表项可能带 U/S。该函数目前没有 x86 调用者，本轮未修改；若
后续内核代码用它在 Limine 映射的 kernel 地址上取物理地址，需要按相同
原则修正。

## 10. 真实 stock Null.sys 的内核 stage-1（host 逻辑验证；未启动 QEMU）

### 10.1 支持范围

目标为 host 上的 pinned stock 驱动
`C:\Windows\System32\drivers\Null.sys`（SHA-256
`b757d1e19876aa235fe7fcbcb2676a0e5dbc35f434e61bda723e2c78ed8a4b91`），
不是合成 fixture。为此阶段加入：

- 27 个 ntoskrnl 导入解析：IoCreateDevice/IoDeleteDevice/IofCompleteRequest、
  MmPageEntireDriver、RtlInitUnicodeString、RtlCreate/Set*SecurityDescriptor、
  RtlLengthSid、RtlCreateAcl/RtlAddAccessAllowedAce/RtlAddMandatoryAce、
  ObSetSecurityObjectByPointer、ExAllocatePool2/ExFreePoolWithTag、Null.sys 的
  feature-config/usage 函数，以及数据导入 `SeExports`。
- 合成 kernel `SeExports` 数据槽：offset 0 是指针变量，+0x80 是表，
  +0x300 起为 8 个 SID 对象；覆盖 Null.sys 使用的
  0xC0/0x108/0x110/0x158/0x1E0/0x208/0x258 字段。
- 读取 load-config 目录、把随机的 48-bit security cookie 写入镜像
  `__security_cookie`（RNG 为内核 DRBG，host harness 用确定性 mock）；
  否则 Null.sys 的入口 wrapper 会走 `int 0x29` 失败路径。
- 最小 security descriptor/SID/ACL 构造 shim（只做结构验证与写入，
  不做访问控制/真实对象安全状态）；ExAllocatePool2 的分配按 tag 追踪，
  ExFreePoolWithTag 只接受已追踪块（tag 0 也接受，匹配 Null.sys 调用）。
- 驱动执行边界保存/恢复 XMM（FXSAVE/FXRSTOR）。Null.sys 是 stock MSVC
  驱动，入口路径使用 SSE/XMM；kernel 本身以 `-mgeneral-regs-only` 构建，
  因此不能用“fixture 被强制整数化”的旧假设。
- DriverEntry 后执行 CREATE、WRITE、READ、QUERY_INFORMATION(class 5,
  FileStandardInformation) 与 CLOSE；验证 WRITE Information=8、READ
  Status=STATUS_END_OF_FILE、QUERY Information=0x18 及
  FileStandardInformation 字段。最后执行 DriverUnload，要求设备链和
  pool 分配均清空。

Host 逻辑 harness：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-sys-kernel-stage1-host.ps1
```

已通过（**host 进程，不是 Ring 0 证据**）：

- `build/windows-sys-kernel-stage1/host-test.log`
- `build/windows-sys-kernel-stage1/host-test-null.log`：
  `driver image = C:\Windows\System32\drivers\Null.sys`、`load result = 0`、
  `PASS windows-sys-kernel-stage1 host logic harness`。
- loader/vmm/main 的内核 flags 对象编译：`kernel-object-build.log`。

### 10.2 新鲜 kernel/ESP 暂存（未启动 QEMU）

- 内核：`build/windows-sys-null-kernel-stage1/kernel.elf`
  （SHA-256
  `6f4163ca02f3d1657cf76c2d8446610ac3b87d7e4c00669d2557951934d3ee61`），
  构建日志 `build/windows-sys-kernel-stage1/kernel-build-null.log`。
- ESP：`build/windows-sys-null-stage1-esp/`：
  - `kernel.elf` 同上 SHA；
  - `windows-sys-null.sys`（tag `windows-sys:null`）SHA-256
    `b757d1e19876aa235fe7fcbcb2676a0e5dbc35f434e61bda723e2c78ed8a4b91`；
  - `limine.conf` SHA-256
    `86f4c5174f704f18e753b96af13e59dc465fa803ae656ab8fbe51caae3670686`；
  - 36 个 boot path，`make-limine-config.js` 校验通过。
  - 从当前 `esp/` 复制 boot fixtures；`windows-pe-*`、kernel32/msvcrt 的
    SHA-256 已与当前 `esp/` 比对一致；未包含旧
    `windows-sys-wdm-ioctl.sys`、`linux_ko_kernel_probe.ko`，无
    `disabled-linux-ko` 或 `windows-sys:wdm-ioctl` 模块 tag。
- staging metadata：`build/windows-sys-null-stage1-esp.staging.json`。
- 期望的下一次启动 marker：
  `windows-sys-kernel-stage1: PASS ring0 stock Null.sys DriverEntry/DRIVER_OBJECT/CREATE/WRITE/READ/QUERY_INFORMATION/CLOSE/DriverUnload`。
- **未启动 QEMU**；真实 Ring 0 `Null.sys` PASS 证据待下一次启动。

### 10.3 本切片明确限制

- 仅 pinned Null.sys；不是任意 stock `.sys`、volume、Storport、WDF/KMDF。
- security descriptor/ACL/SID shim 只为 Null.sys 的 DriverEntry 构造路径；
  不实施对象访问控制、真实 COM/对象安全状态或全局 NT 命名空间。
- `IoCreateDevice` 接受并校验 device name，但不注册
  `\Device\Null` 或符号链接；依赖按名查找的驱动不兼容。
- 无 PnP/Power/AddDevice、IRP queue/异步/cancellation、MDL/direct、
  thread/IRQL/GS、异常/SEH、DMA/IRQ、XSAVE/AVX、多 CPU TLB shootdown。
- host harness 的通过是 loader/shims 逻辑证据，不是 Ring 0 运行时证据。
