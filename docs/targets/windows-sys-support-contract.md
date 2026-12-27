# Windows `.sys` 支持契约与可行性评估

日期：2026-12-27。范围：本仓库的 Windows 内核驱动兼容（`.sys`）。
本文区分 **既有的 Ring 3 DBT 运行时** 与 **本轮新增的 Ring 0 内核 stage-1**，
两者不能混写为同一种支持等级。

## 1. 两条执行路径

### 1.1 既有路径：per-driver Ring 3 DBT guest（仓库既定架构）

- 每个驱动由一个 Ring 3 runner 进程承载；`.sys` 作为 PE 数据镜像加载到该进程
  私有的 DBT guest 地址空间，由解释器/可选 x64 native 翻译执行。
- guest 没有内核页表权限；只能通过预先解析的允许列表导入，调用 runner 内
  可信的 `driver_compat_windows_shims` 宿主调用；再由 runner 用 OS
  manifest 授予的有限能力（MemoryObject、endpoint、PCI/MMIO、IRQ、DMA、
  block authority 等）访问系统。
- 现有 `driver_compat_windows_{pe,module,shims,runner}.c` 即此路径。
- 隔离边界是“runner 进程 + DBT guest + manifest 能力”，不是 Ring 0。
- 这条路径的导入允许列表按 profile 固定：当前主要 profile 为
  `NT_IO_DEVICE_10_0_26100_9974_V2`，另有 `minimal_rtl`、`nt_pool`、
  `nt_base` 和 `storport.sys` provider。未登记的导入在加载前拒绝。

### 1.2 本轮新增：x86-64 内核 stage-1（实验，无沙箱）

- `kernel/src/arch/x86_64/windows_sys_kernel_stage1.c` 在内核中解析 PE32+
  Native 镜像，映射到 supervisor-only 可执行页，解析固定 ntoskrnl 导入，
  直接以 CPL0 调用 `DriverEntry`/IRP 回调/`DriverUnload`。
- 它复用并行 Linux `.ko` stage-1 工作的共享映射区
  `VMM_KERNEL_MODULE_BASE` 与 `vmm_*_kernel_module_range`。
- 支持的导入只有 `IoCreateDevice`、`IoDeleteDevice`、`IofCompleteRequest`；
  仅 unnamed device、单设备、同步 CREATE/DEVICE_CONTROL/CLOSE 和 unload。
- 只验证了 OS-authored fixture 的 host 逻辑；**没有 QEMU/OS 内运行证据**。
- 安全边界显著不同：加载后的 native 代码拥有完整内核权限，不提供 Ring 3
  DBT 的隔离。因此它不能用于不受信任驱动。

> 架构冲突：`docs/targets/kimi-windows-handoff.md` 记录 `.sys` 应保持在
> Ring 3 DBT；本轮 Ring 0 路径是 lead 追加目标下的 opt-in 探索。是否把它
> 纳入产品架构需要明确决策，不能默默替换既有 DBT 路线。

## 2. 现有真实驱动的支持状态（按证据等级）

以下来自仓库既有文档/测试材料；本轮没有重新启动这些 QEMU 用例。

| 驱动（pin 10.0.26100.9974 x64） | 静态导入 | 已记录执行范围 | 不支持/未验证 |
|---|---|---|---|
| `Null.sys` | 27/27 在 NT IO profile 注册（含 `SeExports` 数据槽） | Ring 3 host DBT：DriverEntry、设备 finalization、CREATE/CLOSE、WRITE/READ、QUERY_INFORMATION(class 5)、DriverUnload；仓库文档另记录 x86-64/AArch64 QEMU endpoint I/O | 通用 device control/卸载（部分）、MDL/direct、UserBuffer-only、异步、全局 NT 命名空间 |
| `volume.sys` | 7/7（含受限 `IoForwardIrpSynchronously`） | Ring 3 host DBT：DriverEntry、AddDevice、软件 PnP START/REMOVE、DriverUnload；仓库文档另记录 x86-64 QEMU 有序 stop/restart | 非 PnP 下层 PDO I/O、真实 bus、非空资源、其他软件 PnP 驱动 |
| `storahci.sys` | 导入名静态可解析，但这不是运行时证明 | 窄 Storport 路径：HwFindAdapter/HwInitialize/HwBuildIo/HwStartIo；QEMU AHCI 上 READ(16)、WRITE(16) 与回读的仓库记录 | 通用 Storport 队列、并发/共享 IRQ、通用 SCSI、其他控制器 |
| `stornvme.sys` | 25 个导入解析 | QEMU 发现/DPC/MSI/DMA Identify 的仓库记录 | 性能选项协商未完成，block endpoint 未注册，读写未验证 |

其他：WMIACPI 1150 等版本不匹配样本、WDF/KMDF、NDIS、文件系统过滤、通用
PnP/电源、IRP/MDL/direct、异步/取消、存储/网络/音频等类别均不能声称支持。
静态“导入注册”只证明名称存在，不证明 ABI 布局、语义或设备安全。

## 3. PE 支持契约

- 支持 `IMAGE_FILE_MACHINE_AMD64` 的 PE32+、Native subsystem、可执行镜像。
  不要求 PE `IMAGE_FILE_DLL` 标志；要求有效入口。
- **PE32 (i386) 不支持**：`pe64_inspect_image` 只接受 AMD64；本仓库没有
  32 位内核模式加载/执行路径，也没有 i386 `.sys` 的内核 DBT。WDM fixture
  host 用例包含“把 machine 改为 i386 必须被拒绝”的断言。
- section 按 RVA 复制，只应用 DIR64 relocation；不支持 arbitrary relocation
  类型/增量链接未验证。
- 导入只能来自 profile 允许的模块/符号；ordinal import 在该 profile 被拒绝
  （除 `SeExports` 特殊数据导入路径）。没有通用导出表解析/跨模块符号
  resolution/依赖驱动加载。
- 安全 cookie：Ring 3 runner 会处理带 load-config cookie 的镜像；Ring 0
  stage-1 现在也读取 load-config 并写入随机 48-bit security cookie（真实
  Null.sys 必需），但仍未实现签名/完整性验证和完整 load-config/CFG 语义。

## 4. 设备/IRP 支持契约（Ring 3 现有）

- 同步、单栈、单请求模型；每个 dispatch 要求恰好一次
  `IofCompleteRequest`，拒绝 `STATUS_PENDING`。
- 支持 CREATE/CLEANUP/CLOSE、buffered DEVICE_CONTROL、SystemBuffer offset 0
  的 READ/WRITE、QUERY_INFORMATION(class 5 等经验证类)。
- `SystemBuffer` 必须在 guest 可读写范围内，并与 IRP/stack/FILE/DEVICE/
  DRIVER_OBJECT 不重叠；上限 1 MiB。非 buffered IOCTL、MDL/direct、
  UserBuffer-only、异步、general lower-driver forwarding 被拒绝。
- 软件 PnP：合成单个 PDO、AddDevice、空资源 START_DEVICE/REMOVE_DEVICE；
  非空资源只覆盖 manifest 授权的 PCI BAR 子片；没有通用 bus/设备栈。
- 设备名会被校验但不会注册到全局 NT 命名空间/符号链接；依赖按名查找的
  驱动不兼容。
- DriverUnload 仅在模块 quiescent 且资源/设备链满足条件时调用；模块销毁
  要求 MMIO 映射表清空，未清理的 MMIO 由 runner/supervisor 清理。

## 5. 当前支持/不支持类别总结

**可声明为已支持（但严格按上述 profile/驱动/路径限定）**

- 指定 10.0.26100.9974 x64 profile 下，上述 Null/volume 的有限路径；StorAHCI
  的窄 Storport I/O 路径；StorNVMe 的发现/DPC/MSI 子集（不包含 block I/O）。
- 合成 WDM fixture 的 Ring 3 host 路径（PE 校验/映射/3 个导入/DriverEntry/
  CREATE/DEVICE_CONTROL/CLOSE/DriverUnload）。
- 合成 WDM fixture 的 Ring 0 stage-1 **host 逻辑 harness**（明确不是 OS
  内核运行证据）。
- pinned stock Null.sys 的 Ring 0 stage-1 **host 逻辑 harness**：27 个导入、
  SeExports、security cookie、security descriptor/ACL/SID、CREATE/WRITE/
  READ/QUERY_INFORMATION/CLOSE、DriverUnload；明确只是 host 逻辑证据。

**不能声明支持**

- 任意 `.sys`、任意 WDM/KMDF、除 pinned Null.sys 之外的真实 stock 驱动
  内核 stage-1；pinned Null.sys 也尚无 Ring 0 运行时证据。
- PE32/i386 内核驱动、通用命名空间、通用 PnP/电源、IRP 队列/异步/取消、
  MDL/direct、通用 DMA/IRQ、WDF/KMDF、NDIS、文件系统过滤、网络/存储类
  驱动、KMDF 样本。
- AArch64 上的 Ring 0 Windows 驱动执行（本轮未实现；AArch64 只有 Ring 3
  runner 的部分启动证据）。

## 6. “完美 `.sys` 兼容”可行性

结论：**当前不是可行的一次交付，也没有证据支持此宣称。**

- 一个“任意 stock `.sys` 无修改运行”的目标需要：完整 NT 对象管理器、
  设备/驱动对象生命周期、I/O manager/IRP 队列与 cancellation、PnP/电源、
  线程/IRQL/DPC/APC、执行体内存/池/映射、注册表、安全描述符、文件系统/
  存储/网络/音频等设备栈，以及 WDF/KMDF 运行时和大量导出语义。这些不是
  少量 shim 能补齐的。
- 现有 Ring 3 DBT 方案能以能力隔离覆盖“选定驱动 + 选定路径”，每支持一个
  真实驱动都要按导入/profile/运行路径做审计和测试；它不等价于通用 NT
  内核。
- 本轮 Ring 0 stage-1 证明了“可以在内核页表中加载/执行一个受控 PE 测试
  驱动”的最小技术路径，但没有解决上述 ABI/语义/并发/安全边界问题。
- 合理的下一步是继续按可验证垂直切片推进（先 boot test 当前 stage-1，再
  按真实驱动需求增加 API），而不是宣称完美兼容或重写第二套 Windows。

## 7. 测试命令与证据位置

主机侧（本轮已跑）：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-windows-wdm-ioctl-fixture.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-wdm-ioctl-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-driver-compat-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-sys-kernel-stage1-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/stage-windows-sys-kernel-stage1.ps1
```

证据：

- `build/windows-wdm-ioctl-fixture/build.log`
- `build/windows-wdm-ioctl-fixture/host-test.log`
- `build/windows-driver-compat-host-round33.log`
- `build/windows-sys-kernel-stage1/host-test.log`
- `build/windows-sys-kernel-stage1/kernel-object-build.log`
- `build/windows-sys-kernel-stage1/staging.json`

QEMU/Ring 3 既有脚本（本轮未重跑）：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-storahci-isolated-qemu.ps1 -DriverPath <pinned-image>
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-aarch64-windows-null-qemu.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-aarch64-windows-volume-qemu.ps1
```

本轮新增的 WDM IOCTL QEMU 脚本 `scripts/test-windows-wdm-ioctl-qemu.ps1`
尚未完成端到端验证（第一次 staging 在复制 ESP 时因磁盘空间失败，未启动
QEMU）；不能作为已验证证据。

**真实 stock Null.sys 的 Ring 0 证据尚不存在**：lead 已报告合成 fixture
stage-1 的 Ring 0 clean boot，但 pinned Null.sys 的新 ESP
（`build/windows-sys-null-stage1-esp/`）尚未启动。启动后需要检查
`windows-sys-kernel-stage1: PASS ring0 stock Null.sys ...`；在此之前，
不能把 host 逻辑 harness 当作“内核态 Null.sys 已运行”的证据。

## 8. 剩余工作

1. 统一架构：明确 Ring 3 DBT 与 Ring 0 stage-1 的关系；若保留 Ring 0，
   必须建立“仅可信镜像”的部署/签名边界并改变文档。
2. 完整内核链接 + QEMU boot test 当前 stage-1，保存原始串口日志。
3. Ring 0 ABI：GS/线程/IRQL、XMM 状态、异常/SEH、load-config/security
   cookie、命名设备、更多导入和 IRP major、错误路径。
4. Ring 3 既有路径：命名空间、注册表、线程/定时器/DPC、异步 IRP/cancel、
   PnP/power、DMA/IOMMU/MMIO、WDF/KMDF 最小子集、更多真实驱动分层验收。
5. 每个新 API 继续要求：profile 导入审计、host 回归、OS 内 marker、负向边界、
   支持矩阵与范围声明。
