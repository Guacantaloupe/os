# 原始内核驱动二进制兼容沙箱

## AArch64-host Linux `.ko` runner 验收（七个合成 fixture，2026-12-24）

AArch64 宿主上的 Linux `.ko` Ring 3 DBT runner 已完成运行时验收。新增
`scripts/test-aarch64-linux-ko-qemu.ps1`：使用真实 Ubuntu 6.8.0-31
`Module.symvers`、`.config` 和 BTF，以
`package-linux-driver-compat.py --target-isa aarch64` 从当前源码打包
`EM_AARCH64` runner（DBT guest 为 x86-64 合成 `.ko`，自动停止），并为每个
AArch64 纯软件 manifest 加入所需的一个 `mem_broker` 资源。脚本现通过
`-Fixture clock|workqueue|delayed-work|vmalloc|timer|rss-key|textsearch`
选择 fixture（默认 clock），并分别使用 driver id 65010..65016、manifest 名和
自动停止 ticks（clock/workqueue/vmalloc/timer/rss-key 250，
delayed-work 500，textsearch 300）。
将其加入当前 AArch64 测试镜像副本后，标准
`virt,gic-version=2,iommu=smmuv3` + ramfb QEMU 中：

- `a64-driver-manager: accepted manifest:driver:linux-ko-clock-aarch64 (id 65010)`；
  workqueue 与 delayed-work 分别接受
  `driver:linux-ko-workqueue-aarch64 (id 65011)`、
  `driver:linux-ko-delayed-work-aarch64 (id 65012)`
- driver manager 安装 `mem_broker` 资源并启动对应驱动线程
- `driver-compat: guest init completed`、`driver-compat: orderly stop completed`、
  `driver-compat runner exit status = 0`（日志前缀为
  `[user:linux-ko-<fixture>-aarch64]`）

workqueue 与 delayed-work fixture 各两次 tracked-script 运行均通过；本轮补充
vmalloc（65013）、timer（65014）、rss-key（65015）、textsearch（65016），
每个各两次 tracked-script 运行均通过；clock fixture 在最终脚本下也回归通过。
vmalloc/rss-key 使用与 x86 fixture 构建一致的 `-mgeneral-regs-only`；缺少该
flag 时两者在 AArch64 宿主上被 `ELF relocation/profile validation failed`/
`module rejected` 拒绝。vmalloc 的完整 24 页/8193 字节测试超过 60 秒模块生命周期
watchdog；`tests/linux_vmalloc_ko_fixture.c` 增加页数/字节数编译期宏，AArch64
运行使用 4 页/257 字节缩减负载，宏默认值仍为 24/8193，默认配置编译产物与改动
前 sha256 相同。所有新增 fixture 的启动均通过 PL031 3-cycle driver
stop/restart、M11 和既有 AArch64 Linux getcpu/robust-list、prctl、mmap、
execve markers，无 panic、guest execution faulted、module rejected 或 start
failed。证据：clock 见 `script-run1.log`、`script-run2.log`、
`serial-script-pass1.log`、`serial-script-pass2.log` 及
`script-final-pass2.log`；workqueue/delayed-work 见各自目录的
`script-run1.log`、`script-run2.log`、`serial-script-pass1.log`、
`serial-script-pass2.log`；vmalloc/timer/rss-key/textsearch 见
`build\aarch64-linux-ko-<fixture>\script-final-pass1.log`、
`script-final-pass2.log`、`serial-final-pass1.log`、`serial-final-pass2.log`。

限制：七个 fixture 均为合成 Ubuntu 6.8 ABI 的 AArch64 宿主 guest init/
orderly stop/exit 0；AArch64 vmalloc 仅验证 4 页/257 字节缩减负载，完整
24 页/8193 字节路径仍仅由 x86 测试覆盖；未验证真实 `.ko`、硬件中断、DMA
或模块组；runner 的 `mem_broker` 是 AArch64 manifest 策略所需，这些 fixture
未直接验证该 broker 的分配路径；runner、manifest 和镜像模块为本地 staging，
未纳入默认 AArch64 构建。

## AArch64-host Null.sys Windows 驱动 runner 启动与 endpoint I/O 验收（2026-12-24）

AArch64 宿主 `Null.sys` runner 现已在 AArch64 QEMU 中启动并完成 OS endpoint
设备 I/O。使用本地 `build\windows-null-runner-query-aarch64` 的
`EM_AARCH64` runner（DBT guest 为 AMD64 `Null.sys`；包含最新
QUERY_INFORMATION 支持）、manifest id 65001 与 driver-module tag，以及从
`kernel/user/windows_driver_io_test.c` 编译的 AArch64 客户端 manifest
65002。将其加入当前 AArch64 测试镜像副本（含 AArch64 Linux smoke、PL031
3-cycle driver stop 测试）。QEMU 使用 `virt,gic-version=2,iommu=smmuv3` 与
ramfb；串口记录：

- `a64-driver-manager: accepted manifest:driver:windows-null (id 65001)`
- `a64-driver-manager: accepted manifest:driver:windows-null-io-test (id 65002)`
- `[user:Null] windows driver cookie setup result = 1`
- `[user:Null] windows-driver-compat: DriverEntry completed; guest isolated`
- `[user:Null] windows-driver-compat: endpoint request service active`
- `[user:win-null-io] windows driver endpoint IO test device count = 1`
- `[user:win-null-io] windows driver endpoint IO test device type = 21`
- OPEN dispatch/io `0/0`；WRITE `0/0`、Information=`8`；READ 两者均为
  `3221225489`（`STATUS_END_OF_FILE`/`0xC0000011`）、Information=`0`；
  QUERY_INFORMATION `0/0`、Information=`24`；CLOSE `0/0`；
  `windows driver endpoint IO test: PASS`

同一启动还通过 PL031 3-cycle 测试、M11 和既有 AArch64 Linux syscall
markers；两次独立完整 QEMU 启动均通过，无 panic、guest fault 或 start failed。
`scripts/make-driver-manifest.js` 的 AArch64 软件 manifest 约束现允许
`endpoint_manifest`，与 `manager_aarch64.c` 已支持的 manifest endpoint link
保持一致；否则上述 AArch64 客户端 manifest 无法生成。

可用 `scripts/test-aarch64-windows-null-qemu.ps1` 重现：默认取
`build/aarch64-robust-query/esp-aarch64` 与
`build/windows-null-runner-query-aarch64`，复制镜像、构建并加入 AArch64
`windows_driver_io_test` 客户端、生成两个 manifest、重算 Limine hash 后启动
QEMU；默认基镜像需包含 PL031 driver-stop 测试，脚本同时检查其 PASS。两次
完整脚本运行通过，见 `build/aarch64-windows-null\io-script-run1.log`、
`io-script-run2.log` 及对应 `serial-io-script-pass1.log`、
`serial-io-script-pass2.log`。

限制：仅验证 Null.sys 的 AArch64 宿主启动、DriverEntry、endpoint-active 和
SystemBuffer offset 0 的 OPEN/WRITE/READ/QUERY_INFORMATION(class 5)/CLOSE；
未验证 AArch64 端 PnP、Storport、真实硬件、除 Null/volume 启动外的其他
`.sys`、MDL/direct 或 UserBuffer-only I/O；AArch64-host `.ko` runner 的七个
合成 fixture 验收见前文，真实 `.ko`、硬件等场景仍未验证。runner、manifest、
driver-module 与客户端为本地 staging，未纳入默认 AArch64 构建。

## AArch64-host volume.sys Windows 驱动 runner 启动验收（2026-12-24）

AArch64 宿主 `volume.sys` runner 完成启动验收。使用从当前源码重新打包的
`build\windows-volume-runner-current-aarch64`（manifest id 65100；资源为一个
`mem_broker`、一个 `endpoint_private` 和一个外部 `driver_module_image`）。
新增脚本 `scripts/test-aarch64-windows-volume-qemu.ps1`：将 runner、manifest 和
`.sys` 加入当前 AArch64 测试镜像副本并重算 Limine hash，然后启动标准
`virt,gic-version=2,iommu=smmuv3` + ramfb QEMU。串口记录：

- `a64-driver-manager: accepted manifest:driver:windows-volume (id 65100)`
- `[user:volume] windows driver cookie setup result = 1`
- `[user:volume] windows-driver-compat: DriverEntry completed; guest isolated`
- `[user:volume] windows-driver-compat: endpoint request service active`

同一启动还通过 PL031 3-cycle driver stop/restart、`M11-OK` 和既有 AArch64
Linux syscall markers；两次 tracked-script 运行均通过，无 panic、guest fault、
driver-manager start/launch failed 或 runner exit。证据：
`build\aarch64-windows-volume\script-run1.log`、
`build\aarch64-windows-volume\script-run2.log`、
`build\aarch64-windows-volume\serial-script-pass1.log`、
`build\aarch64-windows-volume\serial-script-pass2.log`；runner 包构建日志见
`build\windows-volume-runner-current-aarch64\package.log`。

限制：本启动验收仅验证 volume.sys 的 AArch64 宿主启动、DriverEntry 和
endpoint-active；未验证 AArch64 端 volume PnP START/REMOVE、非 PnP I/O、
endpoint 客户端、Storport 或真实硬件（volume.sys 的非 PnP 下层 PDO I/O
在 x86 也仍不支持）；orderly stop/restart 由下一小节单独验证；runner、
manifest、driver-module 和镜像模块为本地 staging，未纳入默认 AArch64 构建。

## AArch64-host volume.sys orderly stop/restart 验收（2026-12-24）

AArch64-host `volume.sys` 完成一次 driver-control-service 请求的有序停止与
重启。`kernel/user/aarch64_driver_stop_test.c` 保留既有 PL031 3-cycle，之后
等待 manifest id 65100 的 volume 驱动进入 RUNNING；等待 20 个 tick 后发出
一次 STOP，验证驱动器进入 STOPPING，再重试 START 直到旧线程组 quiesce，
并验证重启后的 volume 回到 RUNNING。输出序列：

- `aarch64 driver stop test: volume starting`
- `aarch64 driver stop test: volume STOP accepted`
- `[user:volume] ... orderly stop completed`
- `[user:volume] windows driver runner exit status = 0`
- `aarch64 driver stop test: volume RESTART accepted`
- `aarch64 driver stop test: volume CYCLE complete`
- `aarch64 driver stop test: volume PASS`

`scripts/test-aarch64-windows-volume-qemu.ps1` 现在从当前源码构建并 staging
新的 stop-test 客户端，marker 集合要求上述卷生命周期及原 `aarch64 driver stop
test: PASS`；bad-pattern 检查允许 orderly stop 的 `exit status = 0`，但仍拒绝
任何非零 runner exit status、panic、guest fault、start/launch failed 和 FAIL。
两次 tracked-script AArch64 QEMU 运行均通过 volume STOP/RESTART、PL031 3-cycle、
volume manifest/DriverEntry/endpoint-active、`M11-OK` 和既有 Linux markers。
证据见 `build\aarch64-volume-stop-pass1.log`、
`build\aarch64-volume-stop-pass2.log`、
`build\aarch64-volume-stop-serial-pass1.log`、
`build\aarch64-volume-stop-serial-pass2.log`；客户端构建日志见
`build\aarch64-driver-stop-test-volume-build.log`。

限制：只验证一次 orderly stop/restart，未做多轮 volume 循环；stop 前使用
20-tick 延迟和 RUNNING 标志而非独立 endpoint-active 握手；未验证 AArch64 端
volume PnP START/REMOVE、非 PnP I/O、endpoint 客户端、Storport 或真实硬件；
新 stop-test 客户端仅在 volume 测试脚本中 staging，其他 AArch64 测试仍使用
基础镜像旧客户端；未修改内核或 AArch64 默认构建配置。

## volume.sys 与软件 PnP START/REMOVE（2026-12-24）

本机 `volume.sys` 新增为可加载并通过软件 PnP 启动/移除的真实 `.sys` 检查点：宿主测试加载并执行
`DriverEntry`，验证 `AddDevice` 创建 FDO、附加合成 PDO，并通过
`IRP_MN_START_DEVICE` 完成启动；宿主用例还验证软件 PnP REMOVE 与
DriverUnload。x86-64 QEMU runner 输出 `DriverEntry completed` 与
`endpoint request service active`。

- 导入审计从 6/7 提升到 7/7，新增的 `IoForwardIrpSynchronously` 是受限 shim：
  它复用现有单 PDO 的同步完成模型，仅对 FDO/PDO 的 start/remove 请求成功返回
  TRUE，其它 IRP 返回 FALSE；不实现通用下层转发、completion routine 或异步等待。
- 无硬件 manifest（无 PCI/MMIO/DMA capability）现在可进行软件 PnP：runner 合成
  guest 私有 bus/PDO，PnP start 使用空原始/转换资源列表。上下文校验仅在
  device/MMIO/DMA 资源均缺席时允许该状态，硬件能力缺失不会放宽 MMIO/DMA/PCI
  shim。
- 修复了宿主侧 PnP 对象分配的状态问题：`prepare_physical_device` 在 guest 处于
  HALTED 时调用新增的 quiescent tagged heap 分配/释放接口；此前调用要求
  SERVICING_HOSTCALL 的版本会失败。该修复同时解锁真实 AddDevice 检查。
- 新增宿主用例 `tests/windows_volume_host_test.c`（`windows_volume`），断言
  DriverEntry ACTIVE、回调捕获、AddDevice、start device 成功和 FDO 初始化标志
  清除，并继续验证软件 PnP REMOVE（经 `IoForwardIrpSynchronously`）与
  `DriverUnload`：remove 后 `pnp_started` 为 4；unload 后 guest 进入 STOPPED
  且无 fault；随后 destroy 成功。完整 host 套件通过。AArch64-host runner 只完成
  打包编译，未运行。
- 当前限制：volume.sys 的非 PnP 请求由公共分派转发到下层 PDO，而 shim 只支持
  该 PDO 的 start/remove，因此目前不能通过 volume.sys 完成设备 I/O；软件 PnP
  REMOVE 和 DriverUnload 已在宿主 DBT 用例验证，但 QEMU 中 driver manager
  请求的有序 stop/remove/unload、非空资源/真实 bus 驱动、其它软件 PnP 驱动
  和硬件驱动的 QEMU 回归未验证。测试使用既有完整镜像和临时 staged runner。

证据见 `build/windows-driver-compat-host-round23.log`、
`build/windows-driver-compat-host-round31.log`、
`build/windows-volume-import-audit.txt`、
`build/windows-volume-qemu/serial-volume.log` 和
`build/windows-volume-qemu/run-volume.log`。

## 受限同步 READ/WRITE/QUERY_INFORMATION 与 OS endpoint 客户端（2026-12-24）

模块库的受限同步 IRP 服务在 create/cleanup/close 和 buffered
device-control 之外新增 READ/WRITE 和 QUERY_INFORMATION：

- READ 只接受输出长度和输出缓冲区；WRITE 只接受输入长度和输入缓冲区。
- 非零长度要求 `Irp->AssociatedIrp.SystemBuffer` 指向 guest 可读写、且不与
  IRP、IO stack、`FILE_OBJECT`、`DEVICE_OBJECT`、`DRIVER_OBJECT` 重叠的
  缓冲区；零长度要求没有缓冲区。两者长度上限为 1 MiB，当前要求 Key 和
  ByteOffset 为 0，完成 Information 不得超过请求长度。
- QUERY_INFORMATION 使用 `control_code` 作为 FileInformationClass，要求
  非零输出长度和 SystemBuffer，输出缓冲区接受相同的边界、重叠和读写权限
  检查；Information 不得超过请求长度。
- 未支持 MDL/direct、仅 `UserBuffer`、异步完成和非 buffered IOCTL 语义。
- 真实 `Null.sys` 宿主测试执行 CREATE→WRITE（8 字节 SystemBuffer）→READ
  （8 字节输出缓冲区）→QUERY_INFORMATION（class 5，24 字节）→CLOSE：
  WRITE 的 dispatch 状态和 IO status 均为 0、Information=8；READ 两者均为
  `STATUS_END_OF_FILE`（`0xC0000011`）、Information=0；查询两者均为 0、
  Information=24，输出中 AllocationSize/EndOfFile 为 0、NumberOfLinks 为 1、
  DeletePending/Directory 为 0。缺少缓冲区、错误方向长度和非零 control
  code 等无效 prepare 组合被拒绝。
- 完整 host 套件通过，x86-64 与 AArch64-host runner 打包编译通过。

`kernel/include/abi/windows_driver_io.h` 的 IPC 协议新增
READ=5/WRITE=6/QUERY_INFORMATION=7。客户端使用 OPEN 返回的 token，
READ/WRITE 的 `data[1]` 为 0，QUERY_INFORMATION 的 `data[1]` 为
FileInformationClass；`data[2]` 按 READ 输出长度、WRITE 输入长度或查询输出
长度填写，并用一个 read/write MemoryObject 携带 SystemBuffer。Runner 校验
长度上限、方向、class 和 MemoryObject 大小，映射后复制 WRITE 输入；
READ/QUERY_INFORMATION 完成时仅按 `result.information` 复制输出，并分别返回
dispatch/io NTSTATUS 与 Information。

新增测试客户端 `kernel/user/windows_driver_io_test.c` 和 manifest 配置
`config/driver-windows-null-io-test.json`（id 65002；资源为指向 manifest
65001 slot 1 的 `endpoint_manifest` 和带 grant 的 `mem_broker`）。客户端以
其余 `kernel/user` 程序的 freestanding x86-64 flags 和 `kernel/user/user.ld`
构建，manifest 由 `scripts/make-driver-manifest.js` 生成；它目前不在
`build-x86_64.ps1` 的默认启动 profile 中，本轮将 ELF、manifest 与 runner
临时加入测试 ESP 的 Limine 配置。在 x86-64
QEMU 中，driver-manager 接受 Null runner 与该客户端 manifest；客户端查询到
1 个设备（type 21），依次完成 OPEN（dispatch/io 均为 0）、WRITE（均为 0，
Information=8）、READ（均为 `STATUS_END_OF_FILE`=0xC0000011，
Information=0）、QUERY_INFORMATION（class 5，均为 0，Information=24）和
CLOSE（均为 0），最终输出 `windows driver endpoint IO test: PASS`，系统达到
M9/M10。该测试使用既有完整测试镜像及临时 staged runner/client，客户端暂未
纳入默认启动配置或构建 profile。AArch64-host runner 未运行；MDL/direct、
仅 `UserBuffer`、异步 read/write、通用 Windows 名称空间/句柄枚举、设备控制
和卸载仍未验证；QUERY_INFORMATION 只验证了 class 5。

证据见 `build/windows-driver-compat-host-round22.log`、
`build/windows-null-seexports-driverentry.log` 和
`build/windows-null-qemu/serial-null-io.log`。

## DriverEntry 设备 finalization 与 CREATE/CLOSE（2026-12-24）

Windows I/O manager 会在 `DriverEntry` 成功后清除由 `DriverEntry` 创建设备的
`DO_DEVICE_INITIALIZING`。兼容模块现在对 `NT_IO_DEVICE_10_0_26100_9974_V2`
profile 做同样的 finalization：先校验 `DRIVER_OBJECT` 和完整
`DeviceObject` 链（类型/大小、驱动回指、无循环、数量上限以及设备 flags
字段可写），再清除每个设备的该标志；任一步失败会使 `DriverEntry` 失败。
`AddDevice` 之后创建的设备仍须驱动自行清除此标志。

宿主 `windows_null_se_exports` 测试验证真实 `Null.sys` 的设备数量为 1、flag
已清除，并覆盖非设备 profile、空 `DriverObject`、循环链表和错误回指等失败
路径；通用 `windows_device_stack_host_test` 也直接验证该 finalization 只清除
`DO_DEVICE_INITIALIZING` 位并保留其他 flags。随后测试准备
`FILE_OBJECT`/IRP，通过模块库的受限同步 IRP 服务分发 CREATE 和 CLOSE，
两个请求均以 NT_SUCCESS 完成。重新打包的 x86-64 runner 在
既有完整测试镜像的 QEMU 启动中仍达到 M9/M10，并输出
`DriverEntry completed; guest isolated` 与 `endpoint request service active`。
宿主与 OS endpoint 的 READ/WRITE、QUERY_INFORMATION 分发见上节；OS
endpoint 的设备控制和卸载未验证；AArch64-host runner 只完成打包编译。证据见
`build/windows-driver-compat-host-round18.log`、
`build/windows-device-stack-host-round18.log` 和
`build/windows-null-qemu/serial-null-finalize.log`。

## Null.sys Ring 3 runner QEMU 启动（2026-12-24）

把由 v31 shims 与 `SeExports` 数据区打包出的 x86-64 `Null.sys` runner 加入
既有完整测试 ESP/内核的隔离启动配置，在 QEMU/OVMF x86-64 中运行。串口记录：

- `driver-manager: accepted boot manifest manifest:driver:windows-null (id 65001)`
- 系统达到 M9/M10；
- `[user:Null] windows driver cookie setup result = 1`
- `[user:Null] windows-driver-compat: DriverEntry completed; guest isolated`
- `[user:Null] windows-driver-compat: endpoint request service active`

该隔离启动配置移除了会与后续 manifest 冲突的内置 `ahci-dma-test` 和
`cherryusb-host` 驱动对，保留 `uart-echo`；测试沿用既有完整测试镜像与内核。
本机全量源码构建因缺少 Mesa 所需的 `libgcc_eh.a` 前置件未完成，因此这次
验证不等同于从当前源码完整重建的系统镜像。尚未经 runner endpoint 发送设备
IRP/CREATE/READ/WRITE，未验证卸载，AArch64-host runner 仍仅完成打包编译。
证据见 `build/windows-null-qemu/serial-null.log` 和
`build/windows-null-qemu/run-null.log`。

## Null.sys SeExports 数据导入与 DriverEntry（2026-12-23）

Windows driver shim ABI 升至 v31。`NT_IO_DEVICE_10_0_26100_9974` profile
新增 `SeExports` 数据导出：导入解析器使用带高位数据标记的 shim ID 把它
定向到固定 guest 数据槽 `0x180000000`，不生成 hostcall thunk。模块加载器
扫描 PE 导入，在 `driver_compat_windows_module_load` 中为内核模块的
`SeExports` 安装 1 KiB host-backed、只读 guest 数据区，其中包含
`SeExports` 指针变量、合成 `SE_EXPORTS` 表，以及该 `Null.sys` 构建所用的
Everyone、LocalSystem、Administrators、Authenticated Users、
Mandatory Label Medium、All Application Packages 等知名 SID 对象。当前仅
支持这一个数据符号及其有界表，不是通用数据导入模型。

`IoCreateDevice` 现在会校验非空 `DeviceName` 的 `UNICODE_STRING` 描述符和
可读缓冲区，但名称不会注册到全局 NT 名称空间，也不创建符号链接；需要按名
查找设备或使用 `IoCreateSymbolicLink` 的驱动仍不兼容。
`ExFreePoolWithTag` 现在允许 tag=0 的未标记释放，非零 tag 仍须匹配分配时
记录的 tag。

本机 `Null.sys` 的静态导入审计现为 27/27。宿主测试
`windows_null_se_exports` 把真实 `Null.sys` 载入 DBT guest，核对 IAT 指向
固定数据槽和 SID 表，注入安全 cookie，运行 `DriverEntry`，并断言
NTSTATUS=0、模块进入 ACTIVE；它还检查捕获到的 CREATE、CLOSE、READ、
WRITE 和 DriverUnload 回调。x86-64 与 AArch64-host 的 Ring 3 runner 打包
编译通过；x86-64 之后的 OS Ring 3 runner/QEMU 启动见上节，AArch64-host
尚未运行。设备 IRP 分发、设备 I/O、卸载/重载或资源清理仍未验证。宿主证据
见 `build/windows-driver-compat-host-seexports.log` 和
`build/windows-null-import-audit-seexports.txt`。

## Null.sys 安全描述符与分页导入（2026-12-23）

Windows driver shim ABI 升至 v30，`NT_IO_DEVICE_10_0_26100_9974` profile
新增 11 个 `ntoskrnl.exe` 函数导入：`MmPageEntireDriver`、`RtlLengthSid`、
`RtlCreateSecurityDescriptor`、`RtlSetOwnerSecurityDescriptor`、
`RtlSetGroupSecurityDescriptor`、`RtlSetDaclSecurityDescriptor`、
`RtlSetSaclSecurityDescriptor`、`RtlCreateAcl`、
`RtlAddAccessAllowedAce`、`RtlAddMandatoryAce` 和
`ObSetSecurityObjectByPointer`。SID、ACL、ACE 和 security descriptor 的读写
都限定在 guest 可访问内存与固定上限内；ACL 追加会核对已有 ACE 链和剩余空间，
非法 SID/ACL/SD 返回对应 NTSTATUS。`ObSetSecurityObjectByPointer` 只验证
security descriptor，不保存或实施对象访问控制；对象授权仍由 DBT sandbox
的能力模型负责。宿主测试 `scripts/test-windows-driver-compat-host.ps1` 新增
SID/ACL/SD 构造、guest 边界、profile 分离和失败路径用例并通过，日志位于
`build/windows-driver-compat-host.log`。以本机 `Null.sys` 计算，静态导入审计
由 15/27 升至 26/27，仅剩 `SeExports` 数据导入；因此本轮仍不能加载真实
`Null.sys`，也没有运行 guest 回调或 QEMU。该 `SeExports` 阻塞和真实
`DriverEntry` 宿主验证已由上节记录。

DBT 现在支持共享别名上的 `CMPXCHG16B`。解释器对完整 16 字节操作持有
共享别名锁，检查对齐、读写权限并排除 MMIO/DMA。映射的私有 RAM 由单实例
串行访问，调用方必须在实例运行时避免直接访问其 backing。合成 CPUID 对
映射和内嵌内存均公布 CX16。宿主测试覆盖双实例竞争、比较失败、权限、
越界、未对齐和外部映射；真实多模块驱动加载仍未启用。

Linux shim registry ABI 76 支持已处于 D0 的 `pci_set_power_state` 请求。
Runner 校验绑定设备，读取 PCI 配置空间并遍历有界的标准能力链。存在 PM
能力时检查 PMCSR 的 D 状态，缺少 PM 能力时允许 D0 无操作。配置不可读、
能力链损坏或设备处于其他状态时返回错误。D1、D2、D3 和系统睡眠的实际
电源转换仍不支持。宿主测试覆盖 D0、D3、循环链表和无效设备。
固定版 e1000 的 QEMU 初始化、DHCP 和卸载回归通过，日志位于
`build/e1000-qemu-pci-d0-regression-20261222/os-qemu/serial.log`。
该回归验证原有驱动路径，D0 分支本身目前由宿主模拟配置测试覆盖。

Storport SList 在修改前检查链表长度、指针及结果缓冲区，拒绝重复入队、
循环和截断链表。宿主测试覆盖拒绝路径和原始头部保持。当前实现仍依赖
单客体指令流的串行执行模型。
更新后固定版本 StorAHCI 的 QEMU READ(16)、WRITE(16) 和回读回归通过，
日志位于 `build/storahci-isolated-qemu/20261222-131634-762/serial.log`。
SList 的异常链表路径由宿主测试直接覆盖。

## 本轮 QEMU 回归

固定版 Ubuntu e1000 在 Ring 3 DBT 中通过初始化、DHCP、卸载和资源回收。
Windows StorAHCI 10.0.26100.9974 通过隔离磁盘的 READ(16)、WRITE(16)
和回读。日志分别位于 `build/e1000-qemu-verify-sync-20261221/os-qemu/serial.log`
和 `build/storahci-isolated-qemu/20261221-190859-360/serial.log`。
这些验证只覆盖指定的驱动版本、设备和执行路径。任意模块组加载仍被禁用。

## Linux skb 释放接口

Linux shim registry ABI 升至 69。增加 `dev_kfree_skb_irq_reason`，
并将三个带释放原因的接口连接到已跟踪 skb 的引用释放路径。当前
DBT 执行器同步处理释放，尚未实现 Linux 的 IRQ 延迟释放队列。
宿主导出检查和真实 e1000 QEMU 初始化、DHCP、卸载回归均已通过。

## Linux 网卡缓冲区分配

Linux shim registry ABI 升至 68。新增 `__netdev_alloc_skb`，为客体
分配带有 `NET_SKB_PAD` 预留空间的缓冲区，并记录已跟踪的网卡所有权。
空设备指针和零长度负载也可使用。宿主网络生命周期测试验证预留空间、
设备字段和释放路径。真实 e1000e 硬件初始化仍需后续验证。

## Linux 实时时钟接口

Linux shim registry ABI 升至 67。新增 `ktime_get_real_ts64` 和
`ktime_get_with_offset`。前者将 OS 实时时钟写入经过检查的客体缓冲区。
后者支持 REAL 和 BOOT，使用纳秒返回值。当前系统尚未维护休眠时间偏移或
TAI 偏移，TAI 请求会被拒绝。时钟精度受 OS 的 100 Hz 时钟限制。

`scripts/test-linux-time-host.ps1` 覆盖时钟转换、溢出和无时钟来源的情况。
`scripts/test-linux-clock-ko-qemu.ps1` 使用合成的 Ubuntu 6.8.0-31 ABI
测试模块，验证真实系统调用、模块初始化和卸载。通过日志位于
`build/linux-ko-clock-test/os-qemu/serial.log`。该测试模块不代表 e1000e
已完成硬件初始化。

## 网络链路查询

Linux shim registry ABI 升至 65。`ethtool_op_get_link` 从已注册且归当前 runner 所有的网卡读取 carrier 状态。当前链路桥接同步更新客体的 NOCARRIER 位。未登记设备和桥接身份不匹配时拒绝调用。`scripts/test-linux-driver-shim-host.ps1` 覆盖上下线状态和所有权检查，延迟工作 host 测试覆盖与 carrier 切换的组合路径。

## Linux 时间转换和 x86-64 结构体返回

Linux shim registry ABI 升至 64。`ns_to_timespec64` 支持完整有符号 64 位纳秒范围，并通过 x86-64 SysV 的 RAX、RDX 返回秒和纳秒。负值规范化后纳秒字段位于 0 到 999999999。`scripts/test-linux-time-host.ps1` 通过 DBT hostcall 验证两个返回寄存器、负值和整数边界。

## Linux 客体 CPU 拓扑数据

Ubuntu 6.8.0-31 x86-64 profile 支持只读导入 `__cpu_online_mask` 和 `nr_cpu_ids`。当前 DBT 客体使用 CPU 0，掩码仅设置第 0 位，`nr_cpu_ids` 为 1。加载器为掩码保留目标配置的 8192 位空间，并按对象大小检查重定位边界。符号 CRC、导出策略和 profile 不匹配时拒绝加载。CPU 热插拔和客体跨核执行仍未实现。

`scripts/test-linux-driver-shim-host.ps1` 验证实际解析器的 profile 与权限检查。`scripts/test-linux-weak-import-loader.ps1` 验证数据槽内容、只读布局和容量边界。固定版 `e1000e.ko` 的静态审计可以识别该掩码，仍有其他导入和运行时问题需要解决，驱动尚未完成加载或网卡验收。

## HChaCha 兼容层与真实模块验证

Linux shim registry ABI 升至 63，runner context ABI 为 57。新增
`hchacha_block_generic` 和 `hchacha_block_arch`，共用受检查的
12/20 轮实现。输入状态保持不变，输出为置换结果的首尾两行。

`scripts/test-linux-crypto-utils-host.ps1` 验证 HChaCha20 向量及
ChaCha、XOR 回归。Ubuntu 6.8.0-31 的 `libchacha.ko` 已通过
Ring 3 QEMU 加载和正常卸载。该库模块的生命周期测试未调用其导出
加密函数，shim 算法由宿主测试验证。完整 Linux Crypto API 及任意
`.ko` 支持仍未完成。

## Crypto XOR and ChaCha block shims and libchacha validation (2026-12-20)

The Linux shim registry ABI is now 62 (runner-context ABI remains 56). The registry adds `__crypto_xor` with SHIM_EXPORT ID `0x4C5800F2` and `chacha_block_generic` with SHIM_EXPORT ID `0x4C5800F3`.

- `__crypto_xor(dst, src1, src2, size)` implements Linux's bytewise `src1 ^ src2` write. As in the kernel contract, `dst` may alias one of the sources; each 1 KiB chunk is read before it is written. All guest spans are checked, zero length succeeds without touching memory, and requests over 16 MiB fail closed. Partial overlap beyond one-source aliasing is not claimed.
- `chacha_block_generic(state, stream, rounds)` reads 16 little-endian state words, applies 12 or 20 ChaCha rounds, writes the 64-byte little-endian `permuted_state + original_state` keystream, and increments `state[12]` in place. The state must be readable, `stream` writable, and `state[12]` writable; other round counts fail closed. The state and stream write order follows the kernel helper.
- `tests/linux_crypto_utils_host_test.c` and `scripts/test-linux-crypto-utils-host.ps1` directly dispatch both shims through a minimal guest. They verify non-overlapping and both in-place `__crypto_xor` cases with a 1088-byte buffer that crosses the 1 KiB chunk boundary, zero-length XOR, the RFC 8439 ChaCha20 64-byte block, a 12-round block, the `state[12]` increment, and rejection of an unsupported round count. The test passes.
- Ubuntu 6.8.0-31 `libchacha.ko` (GPL) passes audit with no static blockers; the image lower bound is 2,153 bytes. The generic Ring 3 runner passed and its serial log records `guest init completed`, `orderly stop completed`, and `runner exit status = 0`. The module is a library with no init/exit symbols, so this run validates ELF load/relocation and the runner's orderly module lifecycle, not its exported `chacha_crypt_generic` implementation or direct calls into the new shims; the host test validates the shim functions. After the ABI bump, the e1000, NLS, and crc32_generic QEMU regressions and the Linux weak-import-loader, delayed-work, work-layout, RX-handoff, DBT, CRC32, and crypto-utils host suites pass. This adds two crypto utility shims and a library module; it does not claim `hchacha_block_generic`, the full ChaCha crypto API, module groups, or arbitrary `.ko` compatibility.

## CRC32 little-endian shim and crc32_generic validation (2026-12-20)

The Linux shim registry ABI was 61 at the CRC32 checkpoint (now 62; see the crypto XOR and ChaCha section above), while the runner-context ABI remains 56. The registry adds `crc32_le` with SHIM_EXPORT ID `0x4C5800F1`. The shim implements Linux 6.8's raw reflected CRC-32 update as defined by [lib/crc32.c](https://raw.githubusercontent.com/torvalds/linux/v6.8/lib/crc32.c): the caller supplies the seed, there is no implicit initial or final XOR, and the polynomial is `0xedb88320`. Zero-length input returns the seed unchanged. Guest buffers are verified with the checked guest-range helper and copied in 1 KiB chunks; requests larger than 16 MiB and invalid guest ranges fail closed.

`tests/linux_crc32_shim_host_test.c` and `scripts/test-linux-crc32-host.ps1` directly dispatch the shim through a minimal guest. They verify `crc32_le(0xffffffff, "123456789", 9) = 0x340bc6d9` (the raw value whose final inversion is the standard `0xcbf43926` CRC-32), `crc32_le(0, "hello", 5) = 0xf032519b`, zero-length seed preservation, and rejection of an oversized guest buffer. The test passes.

Ubuntu 6.8.0-31 `crc32_generic.ko` now passes audit with no static blockers; the manual review for the `crc32_le` and crypto registration source-text candidates is resolved by the runtime run. The module passes the generic Ring 3 QEMU runner; the serial log records `guest init completed`, `orderly stop completed`, and `runner exit status = 0`. The module image lower bound is 3,241 bytes. Its init path registers the `crc32` shash; the digest path that calls `crc32_le` is not exercised by the module lifecycle run, while the host test validates the shim function itself. After the ABI bump, the e1000 and NLS QEMU regressions and the Linux weak-import-loader, delayed-work, work-layout, RX-handoff, DBT, and CRC32 host suites pass. This adds one raw CRC helper and a real module; it does not claim CRC32C, CRC32 big-endian, crypto hash operations, or arbitrary `.ko` compatibility.

## Crypto algorithm registration shims and hash/cipher module validation (2026-12-20)

The Linux shim registry ABI was 60 at the crypto checkpoint (now 62; see the crypto XOR and ChaCha section above), while the runner-context ABI remains 56. The registry adds `crypto_register_shash`/`crypto_unregister_shash` (SHIM_EXPORT IDs `0x4C5800EB`/`0x4C5800EC`), `crypto_register_shashes`/`crypto_unregister_shashes` (`0x4C5800ED`/`0x4C5800EE`), and `crypto_register_alg`/`crypto_unregister_alg` (`0x4C5800EF`/`0x4C5800F0`). The crypto algorithm front-end (algorithm lookup, init/update/final, walk, skcipher, and async operations) is not modeled: opaque algorithm descriptors are stored in three 32-entry runner-local tables without dereferencing guest memory. Null pointers return `-EINVAL`, duplicate pointers return `-EEXIST`, a full table returns `-ENOSPC`, and a zero `crypto_register_shashes` count returns `-EINVAL`; unregistration clears a matching pointer and succeeds for an unknown pointer. Algorithm names and structure contents are not inspected. These symbols are GPL-only in the target `Module.symvers`; the tested modules have GPL-compatible licenses.

Ubuntu 6.8.0-31 `md4.ko`, `michael_mic.ko`, and `rmd160.ko` (single shash), `blake2b_generic.ko` (shash array), and `fcrypt.ko` (single alg) pass the generic Ring 3 runner. Their audit reports show no static blockers, and the relocated image lower bounds range from 4,073 to 14,377 bytes (within the 64 KiB default). All five runs printed `PASS real Ubuntu <module>.ko initialized, ran, executed its unload path, and released runner resources in the OS Ring 3 DBT runner.` and their serial logs record guest init, orderly stop, and runner exit status 0. Relocation records confirm that the module initializers call the corresponding registration imports and the exit paths call the unregistration imports, so the runs exercise all three registration families. Fixtures, allowlists, audits, and run logs are under `build/linux-ko-crypto-*/`; for example, the md4 run log is `build/linux-ko-crypto-md4/run-md4.log` and the blake2b_generic run log is `build/linux-ko-crypto-blake2b_generic/run-blake2b.log`. After the ABI bump, the e1000 and NLS QEMU regressions also pass, and the Linux weak-import-loader, delayed-work, work-layout, RX-handoff, and DBT host suites pass. This validates registration/teardown and module load/unload only; it does not claim cryptographic computation, crypto API consumers, or arbitrary `.ko` compatibility.

## NLS charset registration shims and nls_iso8859-1 validation (2026-12-20)

The Linux shim registry ABI was 59 at the NLS checkpoint (now 62; see the crypto XOR and ChaCha section above), while the runner-context ABI remains 56. The registry adds `__register_nls` and `unregister_nls` with SHIM_EXPORT IDs `0x4C5800E9`/`0x4C5800EA`. The NLS conversion front-end is not modeled: the opaque `struct nls_table *` pointer is stored in a 32-entry runner-local table without dereferencing guest memory. Registration returns `-EINVAL` for a null pointer, `-EEXIST` for a duplicate pointer, and `-ENOSPC` when the local table is full; unregistration clears a matching pointer and succeeds for an unknown pointer. Distinct tables with the same charset name are not detected because table fields are not read.

Ubuntu 6.8.0-31 `nls_iso8859-1.ko` (extracted from `linux-modules-6.8.0-31-generic_6.8.0-31.31_amd64.deb`) now passes the generic runner. The audit with the selected Module.symvers and the `nls_iso8859-1` allowlist (including `module_layout`) reports no static blockers; the two NLS shim candidates are resolved by the runtime run. The test used:

```text
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\run-linux-ko-qemu.ps1 -FixtureDirectory build/linux-ko-nls -KoFile nls_iso8859-1.ko -AllowlistFile allowlist-nls_iso8859-1.txt -ModuleName linux-ko-nls -DriverId 65004 -TestAutoStopTicks 300 -RunnerFile nls-os-runner.elf -WaitSeconds 120
```

The serial log records `driver-compat: guest init completed`, `driver-compat: orderly stop completed`, and `driver-compat runner exit status = 0`; the run printed `PASS real Ubuntu nls_iso8859-1.ko initialized, ran, executed its unload path, and released runner resources in the OS Ring 3 DBT runner.` Disassembly of the pinned module shows `.init.text` calling `__register_nls` and `.exit.text` calling `unregister_nls`, so the passing init/unload exercises both new shims. This validates ELF loading, relocation/import resolution, the NLS registration/teardown hostcalls, and orderly unload; it does not claim NLS charset conversion, filesystem NLS consumers, or arbitrary `.ko` compatibility. The audit report is `build/linux-ko-nls/audit-nls.txt`; the run log is `build/linux-ko-nls/run-nls.log`.

The e1000 6.8.0-31 QEMU regression also passes after the ABI bump, recording guest init, netdev admin-up/admin-down, orderly stop, and runner exit status 0. The Linux weak-import-loader, delayed-work, work-layout, RX-handoff, and DBT host suites pass.

## x86-64 retpoline indirect-thunk coverage (2026-12-20)

The Linux `.ko` loader now resolves the full x86-64 general-register retpoline indirect-call thunk family (`__x86_indirect_thunk_rax` through `__x86_indirect_thunk_r15`) to guest-only `jmp *reg` stubs. The first eight thunks (rax..rdi) are two-byte stubs and r8..r15 are three-byte stubs, so the loader now reserves 40 bytes for the indirect-thunk region (previously 7 bytes for rax/rcx/r8). The DBT still validates every indirect target against guest instruction boundaries.

The audit lower-bound estimator and thunk classifier in `scripts/audit-linux-driver-module.py` now recognize the complete 16-register set and the 40-byte reservation. `tests/linux_weak_import_loader_test.c` imports each thunk into a synthetic module and verifies the relocation target, generated stub bytes, no hostcall allocation, and rejection of invalid suffixes (`__x86_indirect_thunk_foo`, `__x86_indirect_thunk_r16`); `scripts/test-linux-weak-import-loader.ps1` passes, including `PASS complete x86-64 retpoline indirect-thunk mapping`. The Linux delayed-work, work-layout, RX-handoff, and DBT host suites also pass.

`scripts/run-e1000-ko-qemu.ps1 -WaitSeconds 180` still passes after this change: the serial log records guest init, netdev admin-up/admin-down, orderly stop, and runner exit status 0, so the existing e1000 rax/rcx/r8 thunk usage did not regress.

The e1000e pre-audit now classifies `__x86_indirect_thunk_rdx` and `__x86_indirect_thunk_r9` as profile-verified guest indirect jumps; after also adding the missing `module_layout` entry to the e1000e allowlist fixture, the no-visible-candidate import count is 75 (down from 77). e1000e still does not load: the loader only admits the measured e1000 GS-relative PC32 sites for `pcpu_hot`/`softnet_data`, and the remaining 75 imports need reviewed shims. This is not arbitrary `.ko` compatibility. The post-change audit is `build/e1000e-import-audit-after-thunks.txt`.

## Textsearch registration shims, `_ctype` data support, and ts_fsm/ts_kmp validation (2026-12-19)

At the original checkpoint the registry modeled algorithm registration and teardown. The current implementation also supports preparation and destruction within one guest image, with checked callbacks and image-owned configurations. See [Linux textsearch runtime](linux-textsearch-runtime.md) for the current ABI, tests and remaining limits.

The Linux `.ko` loader now resolves the exported `_ctype` data object. Kernel-data slot 13 holds a read-only guest copy of the exact Linux 6.8 256-byte `_ctype` table (`include/linux/ctype.h` flag encoding from `lib/ctype.c`), and the module CRC is still checked against the selected profile. This is a loader data-object addition; the shim registry and runner-context ABIs are unchanged.

Ubuntu 6.8.0-31 `ts_fsm.ko` now passes the generic runner. The serial log records `driver-compat: guest init completed`, `driver-compat: orderly stop completed`, and `driver-compat runner exit status = 0`; the run printed `PASS real Ubuntu ts_fsm.ko initialized, ran, executed its unload path, and released runner resources in the OS Ring 3 DBT runner.` The test used:
`powershell -NoProfile -ExecutionPolicy Bypass -File scripts\run-linux-ko-qemu.ps1 -FixtureDirectory build/linux-ko-textsearch -KoFile ts_fsm.ko -AllowlistFile allowlist-ts_fsm.txt -ModuleName linux-ko-textsearch-fsm -DriverId 65002 -TestAutoStopTicks 300 -RunnerFile ts-fsm-os-runner.elf -WaitSeconds 120`

The same generic runner also passes Ubuntu 6.8.0-31 `ts_kmp.ko` with `allowlist-ts_kmp.txt`; the run printed `PASS real Ubuntu ts_kmp.ko initialized, ran, executed its unload path, and released runner resources in the OS Ring 3 DBT runner.` and the serial log records `driver-compat: guest init completed`, `driver-compat: orderly stop completed`, and `driver-compat runner exit status = 0`. The test used:
`powershell -NoProfile -ExecutionPolicy Bypass -File scripts\run-linux-ko-qemu.ps1 -FixtureDirectory build/linux-ko-textsearch -KoFile ts_kmp.ko -AllowlistFile allowlist-ts_kmp.txt -ModuleName linux-ko-textsearch-kmp -DriverId 65003 -TestAutoStopTicks 300 -RunnerFile ts-kmp-os-runner.elf -WaitSeconds 120`
A regression run of `ts_fsm.ko` after the loader change also passed. e1000e remains unsupported; its full pre-audit is below.

## e1000 .ko Ring 3 end-to-end validation (2026-12-19)

`powershell -NoProfile -ExecutionPolicy Bypass -File scripts\run-e1000-ko-qemu.ps1 -WaitSeconds 180` now passes for the pinned Ubuntu 6.8.0-31 `e1000.ko` in QEMU. The serial log records `driver-compat: guest init completed`, `driver-compat: netdev admin-up completed`, `driver-compat: netdev admin-down completed`, `driver-compat: orderly stop completed`, and `driver-compat runner exit status = 0`.

This validates ELF load and relocation through the exact profile, PCI probe and driver binding, netdev registration, one `ndo_open`/`ndo_stop` lifecycle, module unload, and runner resource release. With `-NetBackend hub`, the same command also transmits real DHCP DISCOVER frames (seven 350-byte frames in `net0.pcap`). With `-NetBackend user`, it additionally proves real PCIe INTx delivery through GSI 22, NAPI TX completion, DQL/qdisc state, and RX delivery: the guest e1000 driver's `napi_gro_receive` handoff submits 590-byte DHCP OFFER frames to the OS netdev endpoint, and the matching QEMU pcap shows the DISCOVER/OFFER exchange. At this checkpoint the Linux shim registry ABI was 57 (now 62; see the crypto XOR and ChaCha section above) and the runner-context ABI was 56. MSI/MSI-X, arbitrary `.ko` files, and real hardware are still not claimed.

Fixes required by this path:

- The DBT now executes `push imm8`/`push imm32`, accepts the CS prefix on direct rel32 `CALL`/`JMP`, and takes the hostcall thunk start explicitly so indirect and return thunks after the hostcall thunks do not mis-locate them. Nested callbacks bound guest stack operations to their caller-provided heap stack.
- The ELF loader includes the kernel per-CPU prefix in the guest data size and computes the per-CPU offset correctly, so the `pcpu_hot` shadow at `gs+0x34340` remains valid during the probe. The runner passes the exact profile-selected kmalloc cache table address to `kmalloc_trace`.
- The synthetic PCI device exposes real BAR resources including its I/O BAR, has the required `device.kobj`/`init_name` layout and a guest-heap device name, and records binding before the probe callback. `pci_enable_device` accepts a device with both I/O and memory BARs while enabling only memory decode; I/O port access remains constrained by the manifest TSS bitmap.
- `alloc_etherdev_mqs` initializes the empty `net_device` unicast and multicast list heads (pinned Linux 6.8 offsets 872 and 904). Without this, `e1000_set_rx_mode` traversed zeroed list heads during `ndo_open`.
- The runner pre-binds the manifest IRQ capability to a private endpoint at startup, before module init, so the kernel driver-startup IRQ deadline is met even though Linux `e1000` requests its interrupt later in `ndo_open`. Guest `request_irq`/`request_threaded_irq` then register the verified handler on that existing binding. `IRQF_SHARED` is accepted for the exclusively granted manifest INTx line as long as a handler and non-null `dev_id` are supplied. `free_irq` skips the host unbind and is permitted from process-context callbacks such as `ndo_stop`; the runner unbinds on exit.
- Process-context callbacks may allocate DMA; atomic callbacks still fail closed because guest virtual interrupts are disabled, and held guest locks are still checked. String helpers now accept direct-map alias pointers, which the netdev name and `dev_id` use.
- `kmalloc_trace` accepts the pinned 48-byte allocation with cache flags `0xdc0` as well as `0x920` and validates the exact cache-table token.
- The runner lifecycle watchdog is 60 seconds rather than 10 seconds because the pinned e1000 `ndo_stop` teardown path exceeds 10 seconds under the DBT interpreter on QEMU TCG.
- The PCIe root-port INTx path is now real: the e1000 PCI command register no longer keeps firmware's INTx-disable bit set after `pci_enable_device`, the manifest/kernel IRQ policy accepts PCIe GSIs 16..23, and Q35 ACPI routing maps the root-port INTA to GSI 22. QEMU's `ioapic_set_irq` trace confirmed vector 22.
- `__x86_indirect_thunk_rcx` and `__x86_indirect_thunk_rax` have the same byte length; the loader now compares the actual symbol name instead of using length as the discriminator.
- `netif_napi_add_weight` initializes `napi->list_owner` at the profile offset (52), fixing the `napi_complete_done` rejection.
- `alloc_etherdev_mqs` no longer copies 384 bytes from a 256-byte zero buffer (which left the netdev_queue DQL area as stack garbage), initializes the per-queue BQL state like Linux `netdev_init_one_queue()`/`dql_init(&queue->dql, HZ)`, and attaches a tracked synthetic `Qdisc` to the TX queue. The runner-context ABI is now 56 to carry the qdisc allocation address.
- The RX path now accepts page-frag-owned skbs from `napi_build_skb` in `skb_put`/`eth_type_trans` (including the `head_frag` flag), copies the full Ethernet frame from `mac_header`, submits it through `driver_compat_linux_netdev_bridge_rx`/`SYS_NETDEV_RX_SUBMIT`, and consumes the guest skb only after delivery. QEMU user networking delivers the 590-byte DHCP OFFER frames to the OS lwIP netif.

## e1000e .ko pre-audit (2026-12-19)

The pinned Ubuntu 6.8.0-31 `e1000e.ko` (711233 bytes, 203 active imports, vermagic `6.8.0-31-generic SMP preempt mod_unload modversions `) is present under `build/real-linux-ko-ubuntu-6.8.0-31/modules`. A full audit with the target Module.symvers, `allowlist-e1000e.ko.txt`, kernel configuration, the current e1000 per-CPU allowlist, and System.map reports 77 imports with no visible built-in or supplied shim candidate, 29 conditional shim candidates, 89 unconditional source-text candidates, 4 profile-verified imports, and 4 per-CPU/kernel-data entries. Static blockers include `module_layout` absent from the selected profile and the `pcpu_hot`/`softnet_data` per-CPU relocations (the loader currently accepts only `R_X86_64_32S` in executable sections for those). The audit does not validate conditional candidates. e1000e is therefore not yet supported; it is the next Linux `.ko` target candidate. The full report is in `build/e1000e-import-audit-full.txt`.

## Linux .ko generic runner and library-module support (2026-12-19)

`scripts/run-linux-ko-qemu.ps1` now accepts module-specific `FixtureDirectory`, `KoFile`, `AllowlistFile`, `ModuleName`, `DriverId`, `TestAutoStopTicks`, and `RunnerFile` parameters while preserving the original `libcurve25519` defaults. The non-hardware Linux `.ko` runner gained the following fail-closed fixes:

- A profile without a NAPI layout is now treated as a non-network profile by the runner; idle NAPI servicing is skipped instead of exiting the runner. A partially populated or malformed layout remains non-empty and still fails closed in the NAPI shim.
- `runner_update_jiffies` now checks the module image for a `JIFFIES` kernel-data slot before requiring `KERNEL_HZ`. Modules that do not use jiffies can run with the generic profile (`KERNEL_HZ=0`); a module with a jiffies slot but no HZ still fails closed.
- Modules without `module_init` become active after relocation and leave the DBT instance halted, so the normal callback/control services and an optional `cleanup_module` can run. A module without either `init_module` or `cleanup_module` now completes an orderly stop.
- The generic QEMU script tolerates absent isolated Windows test modules during base config cleanup and excludes the same incompatible boot manifests as the e1000 runner (`manifest:driver:ahci-dma-test` and `manifest:driver:cherryusb-host`). In this QEMU topology the driver manager's fail-closed shared-MMIO comparison rejects later manifests when an earlier accepted manifest has an invalid MMIO range; the script avoids those incompatible manifests rather than weakening the kernel check.

Verification in QEMU (2026-12-19):

- Ubuntu 6.8.0-31 `crc8.ko` is a library module with no `init_module`/`cleanup_module` and only two allowlisted imports (`module_layout`, `__x86_return_thunk`). It was packaged and run with:
  `powershell -NoProfile -ExecutionPolicy Bypass -File scripts\run-linux-ko-qemu.ps1 -WaitSeconds 120 -FixtureDirectory build/linux-ko-crc8 -KoFile crc8.ko -AllowlistFile allowlist-crc8.ko.txt -ModuleName linux-ko-crc8 -DriverId 65002 -TestAutoStopTicks 250 -RunnerFile crc8-os-runner.elf`.
  The guest logged `guest init completed`, `test requested orderly stop`, `orderly stop completed`, and `runner exit status = 0`. Serial log: [crc8 serial log](<build/linux-ko-crc8/os-qemu/serial.log>). The test proves load, relocation, active lifetime, and unload of a no-init library module; it does not call any exported CRC function.
- The default `libcurve25519.ko` path was re-run after the fixes. With `-WaitSeconds 300` under concurrent build load, it logged both callback completion and orderly stop and returned exit status 0; the earlier 120-second attempt was insufficient under CPU contention. Serial log: [libcurve25519 serial log](<build/linux-ko-callback/os-qemu/serial.log>). The test invokes `init_module` and `cleanup_module`; it does not call exported crypto functions.
- Host suites `test-linux-delayed-work-host.ps1`, `test-linux-work-layout-host.ps1`, and `test-linux-weak-import-loader.ps1` pass after the runner/shim changes.

This extends real Ubuntu module evidence to non-network library modules without lifecycle symbols. It is still not arbitrary `.ko` compatibility: `e1000e.ko` adds 72 imports that `e1000.ko` does not have, including MSI/MSI-X, PTP, runtime PM, trace/perf, and other framework paths; those imports are not validated as supported by this slice. `virtio-rng.ko` needs the virtio bus/queue and hwrng services. No new hardware, IRQ, or DMA acceptance is claimed by this slice.

## Linux PCI BAR selection slice (2026-12-07)

The single-module shim registry ABI 43 adds `pci_select_bars()` for a
profile-verified synthetic `struct pci_dev`. It reads the six BAR resource
flags from the pinned Linux PCI layout and returns only BARs carrying the
requested resource flags. Those resource entries are synthesized from the
manifest-granted physical device and BAR capabilities, so an ungranted or
absent BAR remains unselectable. This fills one exact e1000 import; it does
not provide e1000's network-device, skb, NAPI, or ethtool stack, and does not
make `e1000.ko` loadable or hardware-validated.

## e1000 Ring 3 load trace (2026-12-07)

`scripts/run-e1000-ko-qemu.ps1 -WaitSeconds 120` builds a dedicated runner
from the pinned Ubuntu 6.8.0-31 `e1000.ko`, grants its guest-memory broker
1024 pages, and boots it in a QEMU image with an emulated Intel e1000 NIC. The
first run reached the runner but failed guest-memory allocation because the
manifest lacked that broker; adding the explicit resource allowed module
loading to start. The next trace identified `netdev_err` as the first
unimplemented import. Shim registry ABI 53 now resolves the three diagnostic
imports `netdev_err`, `netdev_info`, and `netdev_warn` by explicitly discarding
their variadic log arguments without dereferencing guest pointers; this OS
does not yet provide a Linux kernel log sink. The latest QEMU run then stopped
at the next unresolved import, `cancel_delayed_work_sync`, with module-load
rejection (runner exit 4). No module init, PCI probe, netdev registration, or
packet I/O occurred. This trace narrows the next work to real delayed-work
semantics and the broader missing netdev/SKB/NAPI/PCI services; it does not
claim e1000 support.

## Linux IPv6 checksum import (2026-12-07)

The single-module Linux shim registry ABI 48 adds two bounded guest-memory
helpers. `csum_ipv6_magic()` reads both 16-byte guest IPv6 addresses, adds the
x86-64 Linux partial checksum with the network-order IPv6 pseudo-header, and
returns the folded checksum. `_find_next_bit()` implements the pinned x86-64
64-bit bitmap search and fails closed for malformed ranges or scans above the
runner's 16 MiB bitmap bound. Both helpers are CPU-only and available to
dependency-group secondary modules. Both resolve imports in the pinned
Ubuntu 6.8 e1000 module. The real e1000 path remains blocked by
missing `net_device` registration/lifetime,
`ndo_start_xmit` callback dispatch, skb ownership, NAPI/RX delivery, and
additional PCI power, timer, work, logging, and page-fragment APIs. This is
not evidence that `e1000.ko` can load, bind hardware, or pass traffic.

## Linux compiler failure imports (2026-12-07)

The single-module shim registry ABI 49 resolves five exact imports observed in
the pinned Ubuntu 6.8.0-31 `e1000.ko`: `__stack_chk_fail`, three UBSAN failure
handlers, and `fortify_panic`. Each handler rejects its hostcall, which faults
the guest module and stops the runner; it never returns success to a detected
stack, bounds, shift, invalid-value, or fortify violation. Ubuntu's UBSAN trap
mode is disabled; this sandbox deliberately uses fail-stop behavior on a
reported violation rather than returning to the affected guest operation.

The config extracted from the matching Ubuntu `linux-buildinfo-6.8.0-31-generic`
package hashes to the profile's pinned SHA-256 and confirms
`CONFIG_STACKPROTECTOR_STRONG=y`, `CONFIG_UBSAN=y`, and `CONFIG_UBSAN_TRAP` is
unset. It also has `CONFIG_FTRACE=y` and `CONFIG_FUNCTION_TRACER=y`; therefore
`__fentry__` is accepted only with the explicit `--fentry-no-consumer` profile.
This profile means the OS provides no ftrace consumer or tracer registration
API; the audit rejects imports such as `register_ftrace_function` and
`ftrace_set_filter_ip`. The DBT synthetic CPUID exposes only basic leaf 1 and
does not expose `X86_FEATURE_CALL_DEPTH`, so the guest cannot select Linux's
runtime `CALL_DEPTH_ACCOUNT` alternative. If a future guest CPU profile exposes
that feature, the guest RET intrinsic must be disabled or replaced with a
matching call-depth implementation. This profile does not claim Linux ftrace
support. Without the explicit opt-in, the loader's existing
CRC-checked `__x86_return_thunk` guest-RET resolution remains available. The
loader also resolves all 16 x86-64 GPR retpoline indirect-call thunk imports
(`__x86_indirect_thunk_rax` through `__x86_indirect_thunk_r15`) to guest-only
`jmp *reg` stubs: it requires matching symbol CRCs and PC32/PLT32 relocations
into executable module sections, while DBT accepts each dynamic target only at
a validated guest instruction boundary. This preserves the caller-pushed
guest return address without executing a host indirect branch.
This import slice does not
make e1000 loadable and provides no probe, TX, skb, NAPI, RX, DMA, or hardware
evidence.

## Linux bounded delay calls (2026-12-07)

The runner exposes `SYS_SLEEP_TICKS` only to native Ring 3 threads, with a
60-second per-call bound; Linux and Windows process personalities continue to
use their own syscall ABIs. Linux shim registry ABI 51 maps `msleep()` and
`msleep_interruptible()` to that blocking sleep, rounds up to the 100 Hz
kernel tick, and has no signal-interruption model (so the interruptible form
returns zero after completing the full delay). `usleep_range_state()` is
accepted only for `TASK_UNINTERRUPTIBLE` ranges representable by whole 10 ms
ticks; it can wake late under scheduler load. `__udelay()` uses the existing
100 us bounded stall syscall in slices and rejects calls above 10 ms.
`__const_udelay()` converts Linux's fixed-point input to microseconds with
overflow checks, then uses the same bounded stall path; the pinned e1000 has
30 constant call sites up to 5 ms. These five imports now have source-visible
shim candidates in the pinned e1000 audit, but other missing netdev, skb,
NAPI, timer, and PCI APIs still prevent claiming that module loads or operates
a NIC.

## Linux device-managed allocation progress (2026-12-06)

The single-module Linux registry ABI 42 and runner-context ABI 35 add
`devm_kmalloc`/`__devm_kmalloc`, `devm_kmalloc_array`, `devm_kcalloc`, and
`devm_kfree`. Allocations are bounded records owned by the runner's one
synthetic PCI `struct device` and use checked aliases into that module's
private guest heap. A failed probe releases allocations for that device;
`pci_unregister_driver()` releases them after a successful remove callback;
HALTED runner teardown attempts to release any remaining records. DMA-zone GFP
requests fail allocation rather than silently returning ordinary memory. This
does not implement the general Linux devres resource framework or make
multi-module groups available. The x86-64 and AArch64 runner/shim objects
compile with `-Wall -Wextra -Werror`; no real `.ko`, exact target BTF, or
`Module.symvers` was available for runtime validation.

## Linux page allocation and handle progress (2026-12-03)

The built-in Linux registry covers `__get_free_pages`, Linux 6.12's `get_free_pages_noprof`, `get_zeroed_page`/`get_zeroed_page_noprof`, `free_pages`, `free_page`, `alloc_pages`/`alloc_pages_noprof`, and `__free_pages` (registry ABI 29, runner-context ABI 25). Returned backing memory is a page-aligned, zeroed alias over the driver's private guest heap; the trusted runner records exact address, `struct page` handle, order, and size. For order-zero `alloc_pages`, the handle maps a private guest descriptor at the profile-pinned `vmemmap_base + PFN * sizeof(struct page)` address. The profile must pin exact offsets for `flags`, `_mapcount`, and `_refcount`; the runner initializes them to zero, -1, and 1 respectively. Other `struct page` fields and list links remain zeroed but do not implement Linux allocator, folio, reclaim, or arbitrary vmemmap semantics. Higher-order `alloc_pages` requests return NULL until compound-page head/tail encoding is implemented. The handle can be used by pointer-arithmetic helpers such as `page_to_pfn`/`page_address` and the checked `dma_map_page_attrs` path. The profile generator requires the exact target `.config` and nonzero `--struct-page-size` for imports that need page handles, and exact field offsets for `alloc_pages` imports; offsets must come from the exact target kernel's type layout (for example, its BTF). The current guest is 4 KiB-page and the 2 MiB heap bounds the largest otherwise-empty raw page allocation to order 9. `GFP_DMA`/other zone requests return allocation failure. No real `.ko` execution or DMA hardware validation is claimed.

## Linux scatter-gather DMA progress (2026-12-03)

Linux registry ABI 26 and runner-context ABI 22 add `sg_init_table`, `sg_init_one`, `sg_alloc_table`, `sg_free_table`, `sg_next`, `sg_nents`, `sg_nents_for_len`, and `sg_last` plus the `dma_map_sg_attrs`/`dma_unmap_sg_attrs` path. SG traversal follows guest chain markers with a 2048-entry cap, matching Linux's usual chained-segment maximum. `sg_alloc_table` follows the target kernel's `CONFIG_ARCH_NO_SG_CHAIN` setting: chain-enabled targets get Linux-style chained chunks in one bounded guest-heap allocation, including a reserved chain entry at each full chunk boundary; no-chain targets reject oversized tables. Up to 128 allocated tables are tracked per runner, while the guest heap limits total bytes and allocations. DMA mapping can follow chained links and handles up to 128 data entries per call, bounded by the runner's 128-slot capability table; a real runner may have fewer slots available because other capabilities occupy handles. Each entry goes through the driver's bounce-buffer/IOMMU path without coalescing, with `attrs=0`; the kernel IOMMU independently enforces its 32,768-page per-domain mapping limit, with a separate 4,096 mapping-record cleanup cap. Bus Master is held off while a list is assembled and its DMA fields are written; a partial failure clears the output fields and releases mappings created by that call, failing closed if revocation itself fails. `__dma_sync_sg_for_cpu/device` imports validate the whole mapped list and reuse the checked single-buffer ownership sync for each entry. `sg_init_one` and SG DMA still require exact vmemmap/page-size profile values and only admit pages backed by that driver's bounded guest heap aliases. Arbitrary page allocation, arbitrary `.ko` execution, and hardware compatibility remain unsupported. The profile generator requires the exact target `.config` for SG imports and folds its hash plus the layout into profile identity.

## Linux guest direct-map alias progress (2026-12-03)

Linux heap shims now return synthetic high direct-map-style guest addresses for bounded allocations. The DBT stores each alias's guest base, exact size, backing offset and permissions; accesses resolve only into that driver's private guest memory. Alias creation and removal are hostcall-state gated, free revokes the alias before clearing its backing allocation, and native DBT blocks remain disabled after the first alias. The base comes from the Linux profile. The ELF loader admits profile-backed `page_offset_base`, `vmemmap_base`, and `system_percpu_wq` values in protected read-only guest cells; other kernel-global imports remain rejected. Workqueue profiles also pin `CONFIG_NR_CPUS` so the Linux `WORK_CPU_UNBOUND` sentinel can be checked. The DMA profile can provide the exact `struct page` stride, enabling `dma_map_page_attrs` to translate vmemmap page tokens back to a direct-map address and reuse the existing bounded bounce-buffer/IOMMU path. This path accepts only pages backed by guest heap aliases and fails closed unless the profile provides a valid stride; scatter-gather supports only contiguous bounded lists with a profile-pinned layout.

## Linux serialized workqueue slice (2026-12-05)

Registry ABI 39 and runner-context ABI 31 add a single-runner FIFO for direct imports of `__alloc_workqueue_key` or older `alloc_workqueue`, `queue_work_on`, `cancel_work_sync`, `work_busy`, and `destroy_workqueue`, plus `system_percpu_wq` or older `system_wq` as the kernel-data import used by Linux's inline `schedule_work()` path. The profile must contain the exact target-BTF `struct work_struct` size and aligned `data` and `func` offsets. Each `queue_work_on()` checks the complete guest work item is writable, re-reads its function pointer, and accepts only a verified executable instruction boundary outside synthetic hostcall thunks. A host-owned table tracks at most 16 custom queues and 128 work items; duplicate pending work is coalesced and one rerun may be queued while a callback is running. The runner invokes one callback at a time with its own fuel and one-second deadline. CPU selection accepts only the runner's sole virtual CPU (`0`) or the exact target `WORK_CPU_UNBOUND` value (`CONFIG_NR_CPUS`); queue creation accepts per-CPU queues and explicitly ordered unbound queues only, with `max_active=1` only; `0` (Linux default concurrency) is rejected. Per-CPU work maps to the runner's sole virtual CPU; non-ordered unbound queues and unsupported freeze/reclaim/high-priority flags return NULL. A full 128-item table fails closed instead of pretending the work was already queued. Queue, dispatch, rerun, and cancel transitions mirror Linux `WORK_STRUCT_PENDING_BIT` in the exact-BTF `work_struct.data` field, so inline `work_pending()` sees this subset's pending state. `work_busy()` returns the pending/running mask from the single runner's tracked state and fails closed if guest and host state disagree. `cancel_work_sync()` removes and reports a pending item (`1`), reports idle work (`0`), and fails closed for a running item because the single guest executor cannot synchronously wait for its active callback. `destroy_workqueue()` fails closed if work remains queued/running because synchronous flush semantics are not implemented. Delayed work, `cancel_delayed_work_sync()`, workqueue attributes, and concurrent execution are not exposed. The selected-queue `__flush_workqueue()`/`flush_workqueue()` subset runs at most 128 callbacks, allows one second per nested callback, yields/checks every 32 translated blocks, and caps one complete flush at ten seconds. Orderly stop drains already queued callbacks before module exit and requires the guest to destroy all custom queues. This ABI slice is not enough to load i915. It is now exercised by the synthetic `tests/linux_workqueue_ko_fixture.c` through `scripts/test-linux-workqueue-ko-qemu.ps1` in the Ring 3 runner: one custom queue, one callback queued with `WORK_CPU_UNBOUND`, a synchronous flush, and queue destruction using the exact Ubuntu 6.8.0-31 profile and real symbol CRCs. The fixture's callback is the first `.text` function (guest code offset zero); that exposed and fixed a flush-scan bug that treated zero as an unset callback. It has still not been run against a real-world driver `.ko` or GPU, and other callback paths that use zero as an absent address may still need auditing.

## 目标和已选方向

目标是在不修改、不重编译驱动文件的情况下运行原始 Linux `.ko` 与 Windows `.sys`，并把驱动执行隔离在主机微内核之外。本项目选择的目标架构是**每驱动一个独立兼容小虚拟机，由动态二进制翻译（DBT）和软件故障隔离（SFI）执行**。这里的“虚拟机”指软件定义的 guest 执行环境和目标内核 ABI 人格，不是 Intel VMX/Arm EL2 硬件虚拟机，也不要求把宿主内核运行在 hypervisor 根态。

DBT 会在运行时翻译驱动指令；输入驱动文件保持原样，但处理器不一定直接执行其原始指令字节。此方案独立于现有 OS 原生 Ring 3 驱动 ABI：原生驱动通过 capability 调用 OS 服务，原始 `.ko` / `.sys` 则进入对应 Linux/NT ABI 沙箱。

## 宿主内核的执行层决策

宿主微内核运行在本机正常的内核特权层：x86-64 使用 Ring 0，AArch64 使用 EL1；它不运行在 Intel VMX root 或 Arm EL2，也不把整台 OS 降为 hypervisor 管理的 guest。每驱动兼容 guest 由 Ring 3 runner、DBT 和 SFI 实现，其 guest ring0 只是被模拟的 ABI 权限语义。

这样无需再增加一个必须管理全机启动、陷阱、中断和处理器状态的全局 hypervisor 层，也避免把驱动隔离和宿主启动绑定到各 ISA 的硬件虚拟化机制。硬件虚拟化本身不会自动提供 `.ko`/`.sys` 的 ABI 兼容，也不会替代 capability 检查、IOMMU 与 DMA 撤销。当前安全性仍依赖 DBT/SFI、地址空间隔离和宿主资源 broker 的正确实现；设备 DMA 必须另由 IOMMU 等宿主机制约束。

## 兼容小虚拟机的安全边界

每个驱动实例拥有独立的 guest CPU 状态、内存映像、栈、ABI 人格和生命周期。guest 的 ring0 是兼容环境中的权限语义，不映射为宿主 CPU 的 ring0；特权指令由 DBT 解释、转换成受检查的虚拟操作，未实现或无法安全模拟的指令必须拒绝执行。Linux 与 NT 驱动分别看到各自兼容层提供的内核对象和调用约定。

正常卸载时，runner 在 `.exit`/`DriverUnload` 返回后主动撤销该 guest 仍登记的 MMIO 映射；Windows guest 销毁还要求映射表为空。若有序清理失败，runner 终止，内核按线程所有权回收剩余 MMIO 映射。详见[驱动兼容 MMIO 生命周期](windows-driver-reimpl-integration.md#mmio-lease-teardown)。

guest 访问宿主内核服务、MMIO 设备寄存器、中断或 DMA 时必须经过宿主 capability broker。x86-64 宿主的标量端口 I/O 可由 DBT 解码后在 Ring 3 runner 中执行；CPU 的 TSS I/O bitmap 按 runner manifest 限制端口范围，未授权访问触发 `#GP` 并终止该驱动进程组。manifest 校验排除系统保留端口，PCI 端口范围必须属于该设备获授权的 I/O BAR。PCI Bus Master 默认关闭；只有持有 DMA 权限、隔离域和有效 DMA 映射的设备才能通过内核接口开启。AArch64 宿主目前没有端口 I/O 后端，遇到这类指令会拒绝加载。SFI 检查 guest 代码流与内存边界，但它不能阻止设备绕过 CPU 发起 DMA；AArch64 当前只允许通过 SMMUv3 StreamID 唯一性、PCI bridge ACS 和 capability 检查的 DMA，并在异常 SMMU event 时全局停止翻译且保留 backing pins。实现虽已接入内核对象生命周期，但尚无硬件运行验收。驱动超时或故障时，宿主终止该实例、撤销其资源能力，并清理私有 guest 状态。IRQ 能力对象还跟踪仍存活的 capability 数量：`irq_unbind` 会屏蔽中断、清除端点绑定和残留事件；原驱动可继续用自己的能力重新绑定，但在最后一个旧能力撤销前，内核不会把同一静态 IRQ 槽分配给其他驱动，避免旧句柄的撤销回调影响新所有者。

## Linux `.ko` 与 Windows `.sys` 共用一块 GPU

同一 PCI GPU function 在任意时刻只能有一个直接硬件所有者。当前宿主的 PCI Device capability 以 BDF 建立独占租约；另一驱动组再次申请同一 function 会被拒绝，租约保留到最后一个 Device capability 释放。设备同一 PCI slot 的其他 function 也不能交给不同 owner，因为设备内部 peer traffic 未必经过 IOMMU。Linux `.ko` 和 Windows `.sys` 因而不能同时获得同一 GPU 的原始 BAR、IRQ、DMA 和 Bus Master 权限；DBT/软件沙箱隔离 CPU 访存，不会替两套驱动仲裁寄存器、固件、引擎队列或 GPU reset。

要让两类应用同时使用这块 GPU，后续应由一个宿主 GPU provider 独占 PCI capability，并实现统一的命令、内存、同步和显示服务；Linux/NT 兼容 guest 通过各自的 ABI 适配层向该 provider 提交受校验的请求，不能把原厂 `.ko`/`.sys` 当成可同时直通的两份硬件驱动。现有 GPU Output ABI 只传递合成器帧和输出模式，不提供 3D 命令提交、显存管理或 Linux DRM/WDDM 的完整语义，所以还不能承担该 broker。

若坚持运行原始厂商 `.ko` 或 `.sys` 并让它直接访问 GPU，策略必须是互斥租用：一次只启动一个兼容 guest；停止它后，屏蔽 IRQ、关闭 Bus Master、撤销 IOMMU 映射、复位/重新初始化设备，再将独占租约交给另一 guest。只有硬件明确支持并隔离的 SR-IOV/vGPU 分区，才可考虑同时直通多个 guest；普通 GPU 的 BAR 切片或单纯增加一个兼容小虚拟机都不构成安全的多驱动共享。

2026-12-02，AArch64 SMMUv3 启动路径新增显式的全局隔离翻译启用阶段：只有在 PCI ECAM 扫描成功并先关闭所有已发现 PCI function 的 Bus Master、SMMUv3 EVTQ/GERROR IRQ handler 已安装且队列已启用、没有活动 DMA domain、GBPA 仍为 abort 时，才会清理配置缓存与所有非安全 translation cache 并设置 `SMMUEN`。未分配的 StreamID 保持无效 STE。事件队列出现任何意外 DMA fault 时，当前实现排空并记录事件后关闭 SMMU 翻译，GBPA abort 保持生效；由于尚无按 StreamID 延迟隔离并通知驱动的完整恢复路径，设备 DMA backing pins 保持占用。翻译缓存清理和启用顺序依据 [Arm SMMUv3 Architecture Specification](https://documentation-service.arm.com/static/5f900e9ef86e16515cdc0907)。

同日，AArch64 PCI 驱动路径支持 PCI Device capability、BAR 管理和受限的 `CAP_DMA`：manifest 可选授予 PCI endpoint 的 `CAP_DMA`，只有 SMMU phandle/StreamID 唯一、PCI bridge 拓扑与 ACS 隔离检查通过时才创建私有 SMMUv3 domain。AArch64 对 DMA 页执行方向性 D-cache clean/invalidate；MemoryObject lease 要求 DMA 建立前没有应用/驱动的用户态 MemoryObject 映射，并在 DMA lease 存续期间拒绝新应用/驱动用户态映射；同一 MemoryObject 同时只接受一个新 DMA map，局部 unmap 拆成的内部记录共享原 lease。设备写内存时，交给设备前 clean+invalidate，Bus Master 关闭且 SMMU unmap 同步完成后 invalidate。SMMU 的 coherent-walk 能力只说明页表访问一致性，不替代设备数据的 CPU cache coherence。DMA map pin 住对应 MemoryObject，并按设备读写方向安装 SMMU 映射；unmap/revoke 先关闭 Bus Master，再等待映射失效同步后释放 pin。Bus Master enable 需要 `CAP_DMA`、存活的隔离 domain 和至少一个映射。用户态 PCI command 更新仍不能直接设置 Bus Master；AArch64 PCI IRQ、MSI/MSI-X 和热插拔管理仍未实现。当前只有严格交叉编译验证，没有真实 PCI 硬件、QEMU DMA 或第三方驱动运行验收。

同日，SMMUv3 domain API 提供单域 `disable`、同步 `destroy`、map/unmap 和资源预算；AArch64 Device capability 生命周期现已接入 domain 创建、MemoryObject pin、DMA map/unmap、Bus Master 门控、对象 revoke/move 与线程退出释放。请求者隔离证明、硬件同步或页表核对失败时会拒绝 DMA 或进入 fail-closed，并保留不确定状态下的 pin/资源。正常 teardown 会先确认 PCI requester quiesced，再 detach domain 并释放 pin；若 PCI 无法确认停机，则保留设备租约与可能仍被 DMA 触及的页。该路径仅完成严格对象编译验证；硬件/模拟器上的 Bus Master、IOTLB 失效与真实驱动 DMA 行为仍未验证。[Arm SMMUv3 invalidation 规则](https://documentation-service.arm.com/static/5f900e9ef86e16515cdc0907)。

同日，AArch64 PCI requester 的 `iommu-map` 解析会与内核唯一选中的启用态 SMMUv3 phandle 对照；缺少唯一 SMMU、phandle 重复或 requester 映射到另一控制器时，不返回 StreamID。解析器拒绝 `iommu-map-mask` 将 ECAM bus range 内的不同 BDF 折叠到同一 requester ID。DMA admission preflight 构造 PCI bridge 拓扑、复核实时 bus-number route，并在每个上游 PCIe bridge 要求 ACS Source Validation、P2P Request/Completion Redirect 和 Upstream Forwarding；直接连在 root bus 或拓扑不可证时拒绝 `CAP_DMA`。该前置检查现已连接到 Device capability/domain 创建和 Bus Master enable。

同日，SMMUv3 DMA 增加全局 65,536 个映射页（256 MiB）和 8,192 个页表页（32 MiB）预算，同时保留每域 4,096 个映射页及 256 个页表页上限。map 建立 PTE 前核验映射预算；成功 unmap 才扣回映射额度；已脱离 domain 只有在页表树与分配登记核对通过并释放后才归还其映射与页表预算。TLBI/CMD_SYNC 失败或销毁前核对失败时，相应预算继续占用，避免把仍可能被 SMMU 使用、或身份不明的页表帧计入可复用额度。该预算限制 SMMU 映射和页表资源，不替代驱动 capability 或用户 MemoryObject pin 管理。

以上是目标安全契约，尚不表示当前实现已经覆盖任意驱动：实际可执行范围仍受 DBT 指令覆盖、Linux/NT 内核 ABI、驱动框架、设备模型、中断时序和 DMA 隔离实现限制。

当前内核已有 capability 驱动管理器、Ring 3 驱动线程组、MMIO/PIO/IRQ 授权，以及受限的 x86-64 IOMMU DMA。DBT 前端把受支持的 x86-64 指令翻译成内部微操作，在用户态解释执行；验证直接分支落在指令边界，为每个兼容实例复制代码/数据并限制 fuel。解释器支持部分 REX 扩展寄存器指令、32/64 位 `MOV`、`CMOVcc` 的全部 16 种条件（寄存器或经边界检查的内存源；内存源即使条件不成立也会读取）、全部 16 种 `SETcc` 条件（寄存器或经边界检查的 8 位内存目的；不改算术标志）、`LEA` 与简单内存形式、寄存器和立即数的加减/位运算/比较、32/64 位寄存器 `SHL`/`SAL`/`SHR`/`SAR`（常量 1、立即数或 `CL` 计数）、近/短 16 种条件分支（基于 CF/PF/ZF/SF/OF）、寄存器 `PUSH`/`POP`、`LEAVE`，以及直接和寄存器/内存间接的 `CALL`/`JMP` 与 `RET`。每个实例另有 2 MiB 私有 guest heap（最多 128 个、16 字节对齐的分配，分配和释放时清零）及 64 KiB 零初始化栈；栈操作限定在栈区域，直接/间接控制目标和返回地址都必须落在已验证指令边界（返回到映像末尾则结束实例）。每次 guest 访存都检查 guest 地址范围，代码区只读；ELF 加载路径还会把只读数据和 `.data.rel.ro` 封为只读；销毁实例时清零 guest 映像和 CPU 状态。x86-64 构建包含受限原生块生成器：低编号寄存器运算会写回 DBT 维护的算术标志，直接 `JMP` 和基于 ZF 的条件分支以及 guest `MOV` load/store 可按 SysV ABI 编译执行；`CMOVcc`、`SETcc` 和移位指令当前在解释器执行，不能生成原生块的指令回退到解释器。生成访存代码时内联检查地址溢出、guest 映像边界及代码区与只读数据保护。每条指令单独扣 fuel 并计数，块入口核对运行状态与 guest RIP，故障跳转到 guest memory fault 处理块。原生 `SYS_MEMOBJ_MAP` 新增只读可执行权限，W^X 由能力撤权与 MemoryObject 全局映射租约约束；单槽缓存同时绑定实例地址和初始化代号，实例复用时不会命中旧块，不能生成的块回退解释器。`driver_compat_x64_step_native` 现已接入 Linux/Windows 模块 runner：同一 Ring 3 驱动线程尝试生成、W^X 发布并执行一个客体块；未覆盖的块、能力不可用或发布失败都回退到受检解释器。该路径默认关闭；x86-64 宿主可由 Linux 打包器的 `--native-dbt-broker-cap HANDLE` 或 Windows 打包器的 `--native-dbt` 显式开启，Linux 的 HANDLE 必须对应 runner manifest 实际下发的 Memory Broker capability。AArch64-host 构建包含 x86 guest 解释器和 W^X 发布器，原生代码发射关闭。Linux runner 现在可通过 manifest capability 注册并分派一个硬 IRQ；尚无真实 `.ko`、硬件中断回调或 DMA 运行证据。ELF 输入层仍只支持小型 x86-64 `ET_REL` 子集，不能据此加载任意真实内核驱动。

2026-11-30，DBT 解释器新增 `BSF`/`BSR`（16/32/64 位寄存器与受检 guest 内存源）。非零源写入最低/最高置位索引并更新 ZF；零源设置 ZF 并保留目的寄存器。其余算术标志保持稳定。仅接受无前缀和合法 `66` 操作数宽度形式；`F3 0F BC/BD` 的 TZCNT/LZCNT 编码仍拒绝。x86-64-host 与 AArch64-host freestanding 严格对象编译通过；尚无 guest 指令运行时语义验收，且这些操作仍回退解释器。

同日，DBT 新增 32/64 位寄存器形式 `BSWAP`；字节反转由纯整数运算实现，32 位形式按 x86-64 规则清零寄存器高 32 位，标志位保持不变。仅接受无前缀或合法 REX.W/REX.B 形式；16 位、内存和未支持 REX 扩展编码拒绝。x86-64-host 与 AArch64-host freestanding 严格对象编译通过；尚无 guest 指令运行时语义验收，且该操作仍回退解释器。

2026-11-30，解释器加入 `CMOVcc`、`MOVSXD`（32→64 位符号扩展）、`MOVZX`/`MOVSX`（8/16 位源扩展，含 AH/CH/DH/BH 编码及受检内存源）和 8 位 `MOV`（寄存器/内存互传、立即数、正确保留寄存器其余位；另支持 32/64 位 `C7` 立即数形式）后，DBT 源文件在 x86-64-host 和 AArch64-host 的 freestanding 配置下均编译通过，两个原型归档也已更新；这只是对象编译和归档更新证据，没有执行指令语义验收，且归档仍未随系统启动。

2026-11-30，解释器增加寄存器形式 32/64 位 `SHL`/`SAL`/`SHR`/`SAR`，支持常量 1、立即数和 `CL` 计数；内存目的数及循环移位仍拒绝。计数屏蔽和标志行为依据 [Intel SDM Volume 2B 的移位指令说明](https://cdrdv2-public.intel.com/789581/325383-sdm-vol-2abcd.pdf)。DBT 源文件在 x86-64-host 与 AArch64-host freestanding 配置下编译通过。移位尚无运行时语义验收，原生代码发射未覆盖这些指令，执行时走解释器回退。

同日，解释器加入 `SETcc` 的全部 16 种条件，支持寄存器字节（含高字节寄存器编码）和经 guest 边界检查的内存字节目的数；按指令定义不修改算术标志，ModR/M 的 reg 字段按架构忽略。语义依据 [Intel SDM 的 SETcc 条目](https://cdrdv2-public.intel.com/782151/253667-sdm-vol-2b.pdf)。x86-64 与 AArch64-host runner 构建/链接检查通过，但未执行 guest 指令；该指令不进入原生代码发射路径。

同日，参考 `build/windows-driver-reimpl/ntoskrnl_ntoskrnl.o`（来自项目 NT 模型 C 源的 AMD64 COFF 对象）的静态反汇编，当前样本包含 314 条 `cmpb`、124 条 `testb`、19 条 `cmpw` 和 10 条 `testw`。解释器现支持 8/16/32/64 位 `CMP`/`TEST` 的寄存器与受检内存操作数、对应的立即数形式；组立即数 `ADD`/`SUB`/`ADC`/`SBB`/`OR`/`AND`/`XOR` 可操作寄存器或受检内存，双操作数形式支持 16/32/64 位寄存器与内存组合。另支持 `MOV` 的 16 位 `B8`、`89`、`8B`、`C7` 形式，以及 `BT` 寄存器、`DIV`、`NOT`、`NEG` 的 16 位形式。16 位解码只对这些指令和 `IMUL` 的 `0x69`、`0x6B`、`0F AF` 形式接受 `0x66` 操作数宽度前缀，寄存器写回保留高 48 位；未列出的 16 位操作仍拒绝。`IMUL` 还支持 32/64 位同样形式、寄存器/受检内存乘数和截断溢出标志，所有 `IMUL`、`ADC`、`SBB` 都回退解释器，JIT 不生成这些指令。编码和 flags 规则参考 [Intel SDM CMP](https://www.intel.com/content/dam/www/public/us/en/documents/manuals/64-ia-32-architectures-software-developer-vol-2a-manual.pdf)、[TEST](https://cdrdv2-public.intel.com/782151/253667-sdm-vol-2b.pdf)、[IMUL](https://cdrdv2-public.intel.com/789581/325383-sdm-vol-2abcd.pdf) 与 [ADC/SBB](https://cdrdv2-public.intel.com/782156/325383-sdm-vol-2abcd.pdf) 条目。该对象不是 Windows 原始 `.sys`；统计只用来指导指令优先级，不证明驱动兼容。x86-64 与 AArch64-host runner 均重新构建/链接通过，未执行 guest；DBT 现在解码 `XCHG` (`86/87`)、`CMPXCHG` (`0F B0/B1`) 和 `XADD` (`0F C0/C1`) 的 8/16/32/64 位寄存器与内存形式。`LOCK` 只接受带内存目的数的已实现 `ADD`/`SUB`/`ADC`/`SBB`/`OR`/`AND`/`XOR`/`CMPXCHG`/`XADD` 读改写形式；内存 `XCHG` 按隐式锁定指令处理。上述指令都走解释器；同一 guest 的所有调用必须串行；同一 guest 多线程并行尚未实现，因此这不是面向并行 guest 线程的原子性保证。编码、flags 和 LOCK 使用限制参考 [Intel SDM Volume 2A](https://www.intel.com/content/dam/www/public/us/en/documents/manuals/64-ia-32-architectures-software-developer-vol-2a-manual.pdf)。尚无 guest 指令运行时语义验收；DBT 还扩展了位操作：`BT` 的寄存器索引形式，以及 `BTS`/`BTR`/`BTC` 的寄存器和 `0F BA` 立即数形式，均支持 16/32/64 位寄存器或受检 guest 内存；CF 记录修改前的位值，带 `LOCK` 时仅接受内存目的的修改形式。代码经 guest 写权限检查，全部走解释器。编码和锁前缀规则参考 [Intel SDM Volume 2A](https://www.intel.com/content/dam/www/public/us/en/documents/manuals/64-ia-32-architectures-software-developer-vol-2a-manual.pdf)。这里的 NT 模型对象不是原始 Windows `.sys`，不能作为驱动兼容证据。

2026-11-30，DBT 又增加 `CMPXCHG8B m64` (`0F C7 /1`)：使用 `EDX:EAX` 比较、`ECX:EBX` 替换，失败时把原内存值写回并更新 `EDX:EAX`，只改 `ZF`；访存通过 guest 范围和写权限检查。可带 `LOCK`，但 guest 调用仍必须串行，解释器没有提供多 guest 线程并行时的硬件级原子性保证。现在支持 `REX.W` 形式 `CMPXCHG16B`，寄存器目标仍拒绝；该 16 字节读改写只访问对齐的私有 guest RAM，不覆盖 MMIO/DMA，也不声称对并行 guest/host 线程提供硬件原子性。该操作仅走解释器，x86-64-host 与 AArch64-host 的 freestanding 严格编译通过；未运行 guest 语义验收。编码、寄存器和 `ZF` 行为依据 [Intel SDM CMPXCHG8B/CMPXCHG16B](https://www.intel.com/content/dam/www/public/us/en/documents/manuals/64-ia-32-architectures-software-developer-vol-2a-manual.pdf)。

同日，解释器加入 `CPUID`：leaf 0 返回合成 vendor `OSDBT COMPAT` 且最高 basic leaf 为 0；其他 leaf 全部返回零。它不会暴露宿主 CPU 的能力位，也不虚报尚未实现的扩展指令；这只是保守的探测响应，不代表完整 x86-64 基线 ISA 模拟。指令尚无 guest 运行时语义验收，仍回退解释器。

同日，前缀过滤器只为规范单前缀 `F3 90` 放行 `PAUSE`，解释为不改 guest 状态的 NOP；重复或混杂前缀仍拒绝。软件执行不提供真实 CPU 的自旋提示带来的功耗/微架构效果。编码及提示语义参考 [Intel SDM PAUSE](https://cdrdv2-public.intel.com/835757/325383-sdm-vol-2abcd.pdf)。尚无 guest 运行时语义验收。

该样本还包含一条 `movw` 和一条带进位/借位的内存立即数算术；DBT 为此支持了经边界检查的寄存器/内存 ALU 操作数和 `ADC`/`SBB` 的 `CF` 链接语义。相关写入继续受 guest 可写区检查约束。上述静态样本仍只是项目 NT 模型对象，不是 Windows 原始 `.sys`，不能作为驱动兼容的运行证据。

静态反汇编还显示编译器插入了多字节对齐 NOP。DBT 现在识别 `66 90` 与 `0F 1F /0` 多字节 NOP，并只为 NOP 接受重复 `0x66` 和 `0x2E` 前缀；对 `0F 1F` 只解析 ModR/M、SIB 与位移以推进指令边界，不读取对应 guest 地址。NOP 不改变寄存器或 flags、也不发出内存访问，依据 [Intel SDM NOP](https://cdrdv2-public.intel.com/868141/253667-089-sdm-vol-2b.pdf)。其他指令上的未支持前缀仍拒绝。两个 host ISA 的 runner 构建/链接检查通过，但未运行 guest 或进行运行时指令语义验收。

同一静态对象包含 `MOVD`、`MOVQ`、`MOVAPS`、`MOVUPS`、`MOVDQA`、`MOVDQU`、`PADD{D,Q}`、`PUNPCKLDQ`、`PUNPCKHDQ`、`PUNPCKLQDQ`、`PCMPEQD`、`PSRLD`、`PSRLDQ`、`PSHUFD`、`PXOR` 和 `POR`。DBT 为 16 个 guest XMM 寄存器保存独立状态并解释这些指令；128 位 guest load/store 经过范围与只读区检查，`MOVAPS`/`MOVDQA` 另外检查 16 字节对齐。指令语义依据 [Intel SDM](https://cdrdv2-public.intel.com/789581/325383-sdm-vol-2abcd.pdf)。这些 SIMD 操作没有原生 JIT 发射，也没有运行时语义验收；AVX、x87、SSE 浮点运算和其他未列出的向量指令仍拒绝。

同一对象还出现 9 条寄存器形式 `BT`、9 条 32 位 `DIV`、5 条寄存器 `ROL`、2 条 `NOT` 和 1 条 `NEG`。DBT 支持 16/32/64 位寄存器及内存位串 `BT`（仅写 CF；内存位偏移按有符号值向负无穷取整换算到 guest 地址，越界访问故障关闭）、16/32/64 位无符号 `DIV`（除数可在寄存器或受检 guest 内存，除零和商溢出转为 guest divide fault）、32/64 位寄存器 `ROL`，以及 8/16/32/64 位寄存器/受检内存 `NOT`、`NEG`。这些操作不进入原生 JIT；标志、内存位串寻址和除法异常语义参考 [Intel SDM](https://cdrdv2-public.intel.com/789583/325462-sdm-vol-1-2abcd-3abcd-4.pdf)。仍没有运行时指令语义验收，立即数形式 `BT`、除法以外的乘除变体、其他 rotate 和其余未列出指令仍拒绝。

NT 内核模型对象的静态反汇编还包含 216 条 `MOVQ`。DBT 增加了 `F3 0F 7E`（XMM/m64 到 XMM）、`66 0F D6`（XMM 到 m64/XMM）和 `66 REX.W 0F 6E/7E`（GPR/m64 与 XMM 之间的 64 位传输）；写入 XMM 时清零高 64 位，内存读写均经过 guest 地址及只读区检查。该对象是本项目的 NT 模型 COFF 对象，不是 Windows 原始 `.sys`，这组频率只用于决定实现顺序。编码与清零语义依据 [Intel SDM MOVQ](https://cdrdv2-public.intel.com/868137/325462-089-sdm-vol-1-2abcd-3abcd-4.pdf)；这些指令仍仅在解释器执行，未做运行时语义验收。

一次 JIT/访存复核补充了独立的 `has_memory` 操作数标记：SIB 的“无基址、无索引、仅 disp32”寻址仍然是内存操作，即使有效地址属性位为零。这样解释器不会把绝对地址误作寄存器，JIT 也不会把内存 ALU 或立即数 `TEST` 错编为寄存器运算；这些 JIT 暂未支持的操作回退到解释器。该 64 位寻址编码依据 [Intel SDM 的 ModR/M 与 SIB 规则](https://cdrdv2-public.intel.com/835757/325383-sdm-vol-2abcd.pdf)。

DBT 实例 API 现要求调用方先用 `DRIVER_COMPAT_X64_INSTANCE_INIT` 初始化对象并串行化所有实例操作。重新装载会在递增 `image_generation` 后先擦除完整 guest 私有内存，因此旧单槽代码缓存因代号不匹配而不能执行；对 `RUNNING`、`WAITING_HOSTCALL` 或 `SERVICING_HOSTCALL` 实例的重新初始化会直接拒绝且不改动实例。代码、数据和 hostcall ID 输入区间若与实例对象重叠，也会在状态变更前拒绝，避免清理或复制时破坏输入。

## Linux `.ko` 输入层原型

打包真实 `.ko` 前可用 `scripts/audit-linux-driver-module.py MODULE --module-symvers Module.symvers --allowlist SYMBOLS.txt --vermagic 'EXACT VERMAGIC'` 生成静态预检：核对 ELF64/x86-64 ET_REL、`init_module`/`cleanup_module`、装载重定位类型、`.modinfo`、`module_layout` 与导入 CRC，并把导入符号同所选 `Module.symvers` profile 比对。需要核对 per-CPU 导入时，另传 `--percpu-allowlist SYMBOLS.txt --system-map System.map`，两个文件必须来自同一个目标内核构建。`SHIM_EXPORT` 匹配只是源码候选，因为 PCI/MMIO、DMA、固件和锁导出会受 profile 编译宏控制；额外 shim 可通过重复 `--extra-shim-source FILE.c` 纳入扫描。报告单独列出无法由源码候选判定的导入和未计入 thunk 的代码/数据映像下限；发现静态阻断或存在尚未确认的 shim 候选时返回非零。它不执行模块，也不能替代目标 profile 编译条件、DBT 指令验证、资源授权或硬件运行验收。

目标 `--kernel-btf` 会把 `struct work_struct` 的大小和 `func` 偏移写入精确 profile fingerprint；缺少 BTF 时这两个值会显式禁用，依赖 workqueue 的模块会在导入解析时被拒绝。workqueue 只实现有限的单执行器队列语义，不表示完整 Linux 调度兼容。

`driver_compat_elf64_load_linux_x86_64` 已加入两种宿主 ISA 的原型归档。它只接受文件不超过 16 MiB、带精确目标 `vermagic` 的 x86-64 ELF64 `ET_REL`；最多 1024 个 section、262144 个符号和 262144 个已加载 RELA 项，代码和数据各不超过 64 KiB。它把可执行 section 合并为 guest 代码，把 `.bss` 清零，先放只读数据、再放可写数据，并应用 `R_X86_64_64`、`PC32`、`PC64`、`PLT32`、`32`、`32S` RELA，以及 `GOTPCREL`/`GOTPCRELX`/`REX_GOTPCRELX`，通过逐条分配的 8 字节 guest GOT 槽解析；仅允许 code section 中 addend 为 -4 且指令严格匹配的 RIP-relative MOV。DBT 的解释器和 JIT store 路径都禁止改写代码及只读数据；`.data.rel.ro` 在完成重定位后也会被封为只读。导入解析器只能为未定义的函数符号返回稳定 shim ID，不能注入主机地址；它接收模块 license/namespace 元数据，并只对实际导入的符号执行 GPL-only 与 namespace 授权检查。每个已授权 ID 会生成 `UD2 + ID + RET` guest thunk。解释器遇到 thunk 会暂停 guest，由可信 broker handler 按 shim ID 服务请求；handler 取得 guest 的只读状态视图，并通过受限 copy helper 读取参数缓冲或写回结果，未知 ID 或拒绝的请求会故障关闭。TLS、未支持的 relocation 类型或非精确 GOT MOV 编码、越界布局或不匹配的 `vermagic` 都失败关闭。`driver_compat_elf64_load_linux_x86_64_instance` 会把映像送入 DBT 解码器，校验支持的指令、静态分支、hostcall allowlist 和 init/exit 入口边界，再返回 READY guest，并擦除装载暂存区。已加入版本化 registry profile API：固定 registry ABI 版本/profile ID、精确 `vermagic` 和受限的符号名到 shim ID/handler 表，并可绑定加载与调用；目前内置经过 guest 边界检查的 `memcpy`、`memmove`、`memset`、`memcmp`、`strlen`、`strnlen`、`strcmp`、`strncmp`、`strchr`、`strrchr`、`memchr` 和 `memchr_inv`；复制/字符串分配支持 `kmemdup`/`kstrdup`/`kstrndup`，数组分配支持 `kcalloc`/`kmalloc_array`，敏感释放支持 `kfree_sensitive`。字符串/字节扫描单次最多 16 MiB；`kmemdup`/`kstrdup` 使用 runner 私有的 2 MiB 暂存区，复制后清零；2 MiB 私有 guest heap 最多 128 项，提供 `kmalloc`、`kzalloc`、`__kmalloc`、`kfree`，分配和释放均清零；GFP DMA/DMA32/HIGHMEM 区域请求返回 NULL，剩余 GFP flag 暂不模拟完整 Linux 语义；有限 mutex、profile 配置的 semaphore、x86 qspinlock 与 qrwlock 子集及硬件回调边界见下文；其他 Linux API 尚未实现，已实现基础 `__versions` 与扩展 `__version_ext_names`/`__version_ext_crcs` 格式解析，并按 profile CRC 表核验实际导入符号及必需 `module_layout` 记录（总记录数每模块最多 256 条）；Linux 内核结构布局仍未全面校验；当前 runner 会执行受限 init/exit 生命周期，已注册内存、字符串 helper 与受限 PCI registration 通过绑定 profile 的 hostcall handler 服务；PCI profile 必须绑定精确 BTF，只合成一台 manifest 授权设备并同步执行有界 probe/remove，通用 Linux 设备模型和硬件 broker 仍不完整。两种 ISA 的 runner 包已用合成输入完成链接检查，但没有真实 `.ko` 端到端运行证据，因此不能宣称支持通用 `.ko`。Windows PE `.sys` 路径已有受限 AMD64 Native PE 加载器、四个 Rtl 字符串 shim 和 DriverEntry/Unload 生命周期 API；完整 NT 调用、PnP power 与真实设备服务仍不支持。PnP 目前只支持下文说明的 AddDevice、受限同步 START_DEVICE 和受限 REMOVE_DEVICE 生命周期。x86 manager 接受 capability-gated SYS_DRIVER_STOP 和 SYS_DRIVER_START，并只在旧线程组完全 quiesce 后重开 endpoint 和在线重启；AArch64 由常驻 user:supervisor 持有 OBJ_DRIVER_MANAGER capability 并调用相同的 capability-gated syscall，重启同样要求旧线程组 quiesce；新增的 Ring 3 driver-control service 单独持有 manager capability；内核 app manager 按不可变内置应用目录只把控制 endpoint 授予 Settings。compositor 与普通应用不持有此 authority。Settings 可枚举驱动名称、manifest ID 和运行状态。

Linux registry ABI v9 增加受限 mutex hostcalls：`__mutex_init`、`mutex_init_generic`、`mutex_lock`、`mutex_lock_interruptible`、`mutex_lock_killable`、`mutex_trylock`、`mutex_unlock`、`mutex_is_locked` 和 `mutex_destroy`，并映射常见 nested/IO 变体。每个 guest 最多登记 64 个 8 字节对齐、可写的 mutex 地址；锁状态保存在 runner 私有表，不暴露宿主锁或指针。单 guest 事件循环串行执行，因此未锁 mutex 可立即获取，trylock 遇到已锁项返回 0，lock 遇到已锁项、错误解锁或锁表耗尽都会故障关闭；interruptible/killable 变体只返回成功，不模拟信号。模块停止时必须释放所有已登记的锁。该实现不提供阻塞等待、竞争调度或 SMP 互斥，也不模拟 Linux `struct mutex` 内部字段；依赖内联读取内部布局或并发 worker 的模块仍不兼容。Linux 文档将 mutex 定义为阻塞互斥 API，接口见 [mutex API header](https://github.com/torvalds/linux/blob/master/include/linux/mutex.h) 与 [Generic Mutex Subsystem](https://docs.kernel.org/6.14/locking/mutex-design.html)。

Linux registry ABI v10、runner context ABI v6 增加可选 semaphore hostcalls：只有打包命令显式提供 `--semaphore-count-offset` 时，才注册 `down`、`down_interruptible`、`down_killable`、`down_trylock`、`down_timeout` 和 `up`。该偏移必须来自准确目标内核的头文件/BTF；打包器只检查 4 字节对齐、guest 范围和计数值，不会独立验证结构布局。runner 只读写 guest `struct semaphore.count` 字段，不读写锁和等待链。正计数可以同步递减，`up` 按计数信号量规则递增；`down_trylock` 在零计数时返回 1，`down_timeout` 在零计数且超时非正时返回 `-ETIME`。零计数的阻塞 down、正超时等待以及信号中断语义因没有 guest 等待队列、调度器和信号模型而故障关闭。没有配置结构偏移时这些 API 不会注册。语义参考 [Linux semaphore header](https://github.com/torvalds/linux/blob/master/include/linux/semaphore.h) 和 [Linux semaphore implementation](https://github.com/torvalds/linux/blob/master/kernel/locking/semaphore.c)；此有限实现不表示任意 `.ko` 兼容。

Linux registry ABI v11、runner context ABI v7 加入可选 x86-64 guest qspinlock shim；只有 `--spinlock-layout x86-qspinlock-v1` 显式启用后，才注册 16 个常见 `_raw_spin_*` 导入。每 guest 最多维护 64 个 4 字节对齐的自旋锁；锁状态保存在 runner 私有表，同时把 x86 qspinlock 的首个 32 位字在 guest 内映射为 0/1，使内联的 `spin_is_locked` 检查可观察状态。普通、nested、trylock、irq、irqsave 和 bottom-half 变体在串行单 guest 模型下受限支持；`irqsave` 只生成/识别虚拟 RFLAGS 的 IF 位，硬 IRQ primary 以虚拟关中断状态进入，threaded handler 以虚拟开中断状态进入。busy trylock 返回 0；重复阻塞获取、错配释放、未知标志、guest 指针无效、回调退出时锁未释放或中断状态未恢复都会失败关闭。当前只模拟 x86 little-endian qspinlock 的 32 位字（低字节 0 表示未持有、1 表示持有）；必须由目标内核头文件与配置确认后再启用，打包器不会自动识别布局。该路径没有 SMP 竞争、真实抢占/硬中断、softirq、NMI、PREEMPT_RT 或 rwlock 语义。布局与 API 约定见 [Linux qspinlock types](https://github.com/torvalds/linux/blob/master/include/asm-generic/qspinlock_types.h)、[Linux spinlock API](https://github.com/torvalds/linux/blob/master/include/linux/spinlock.h)、[spinlock implementation](https://github.com/torvalds/linux/blob/master/kernel/locking/spinlock.c) 和 [locking documentation](https://docs.kernel.org/locking/locktypes.html)。

Linux registry ABI v12、runner context ABI v8 加入可选 x86-64 guest qrwlock shim；只有显式指定 `--rwlock-layout x86-qrwlock-v1` 才注册 10 个常见 `_raw_read_*`/`_raw_write_*` 入口。每 guest 最多维护 64 个锁状态，guest qrwlock 首个 32 位 `cnts` 字与 runner 读者计数/写者状态同步；允许多个读持有者，写锁独占。trylock 遇到相斥状态返回 0；会阻塞的冲突请求以及无效/错配释放故障关闭。bottom-half 变体按普通锁处理，因为 runner 没有 softirq；IRQ/irqsave 变体不注册。x86 qrwlock 的写者等待位 `0x100` 只作为冲突识别，不实现等待队列、公平排队、SMP 或 PREEMPT_RT。目标布局须根据准确内核头文件与配置确认，打包器不做自动识别。结构和计数语义见 [Linux qrwlock types](https://github.com/torvalds/linux/blob/master/include/asm-generic/qrwlock_types.h)、[Linux qrwlock implementation](https://github.com/torvalds/linux/blob/master/include/asm-generic/qrwlock.h) 和 [Linux raw read/write lock exports](https://github.com/torvalds/linux/blob/master/kernel/locking/spinlock.c)。

Linux registry ABI v5 新增 `printk`/`_printk` 受限 hostcall。它只从 guest 读取格式串和 SysV x86-64 变参寄存器/栈槽，支持常见整数、字符串、字符和 guest `%p` 地址格式，单条消息最多 79 字节并交给 OS 的限速用户日志 syscall；guest `%p` 显示的是 guest 地址，不是宿主指针。`%n`、浮点、`*` 宽度/精度、内核扩展 `%p` 格式、越界 guest 指针和未知转换都会拒绝该 hostcall，未把 guest 指针交给宿主日志接口。格式种类与整数长度约定参照 [Linux printk 文档](https://docs.kernel.org/core-api/printk-basics.html) 和 [printk 格式文档](https://docs.kernel.org/core-api/printk-formats.html)。x86-64 与 AArch64-host 严格对象编译通过；尚未运行真实 guest 验证格式语义。

Linux registry ABI v6 新增 `strscpy`/`sized_strscpy` 有界 guest 字符串复制 hostcall，按 Linux 语义返回复制字符数，容量为零或发生截断时返回 `-E2BIG`；目的 guest 范围先完整验证，源只扫描到 NUL 或容量上限，单次容量上限为 16 MiB。Linux 文档将 `sized_strscpy` 记录为底层可链接符号，当前 shim 将两个导入名映射到同一受限实现。guest 源/目的重叠时实现安全的 memmove 复制语义；不暴露宿主地址。格式与返回规则参照 [Linux Kernel API 文档](https://docs.kernel.org/core-api/kernel-api.html) 及 [Linux string 实现](https://github.com/torvalds/linux/blob/master/lib/string.c)。x86-64-host 与 AArch64-host 严格 freestanding 编译通过；尚无真实 `.ko` guest 运行时验收。

## Linux 协调模块组（当前禁用）

> **状态：禁用/不支持。** 组打包、组 runner 执行和镜像构建对 `.kog` 的接收都已失败关闭。下面内容仅记录旧设计和未来工作，不构成已启用或 NVIDIA 多模块兼容声明。当前每个成员拥有独立 guest 地址空间，跨成员原始指针无法翻译；共享 runner context 也缺少按成员划分的 PCI/MMIO/DMA/IRQ/workqueue/lock/page 所有权。完整工作项见 [`linux-driver-module-groups.md`](linux-driver-module-groups.md)。

`driver_compat_linux_group_t` 原设计在同一个 per-driver runner、同一个精确内核 shim profile 和同一组 manifest capability 下装载最多 4 个有序 `.ko`。组 profile 固定每个模块的 bundle 偏移、大小、`MODULE_VERSION`、镜像容量和允许的组内导出；整个 bundle 仍由 `driver-module:<id>:<sha256>` 启动标签绑定，不进入启动/核心依赖。组内导入只接受两类来源：严格早于当前模块的显式组导出（名称、provider、CRC 精确匹配，且只允许函数），以及现有 `Module.symvers`/allowlist/GPL/namespace 策略允许的内核 shim；同名同时出现在两者时失败关闭。组导出通过保留 hostcall ID 窗口进入同一 DBT hostcall dispatcher，并把目标模块作为串行嵌套 guest 回调执行；回调深度、fuel 和 tick deadline 都有上限，重入正在服务 hostcall 的模块会拒绝。未实现的 DRM/NVIDIA API 不会被合成。

初始化按 profile 顺序执行；任一 load/init 失败时，反向销毁尚未初始化的成员、对已初始化成员运行 exit，再按反向获取顺序撤销共享资源并退出。正常停止也先按反向顺序运行全部 exit，再撤销资源、销毁 native cache 和 guest。每个成员拥有独立 guest 存储和共用的有界 scratch；必须显式提供 Memory Broker，合计页数超过 32768 页时打包器/runner 拒绝。为保持当前单 runner 资源共享模型，非根成员只允许纯 CPU/guest 内存 shim；PCI、MMIO、IRQ、DMA、firmware、workqueue 和自定义 profile 导出由索引 0 的根成员独占。该限制曾试图让清理针对根实例一次完成，但它没有解决非根成员使用锁、page/SG 等同样按 guest 地址键控的状态与根成员别名的问题；真实 NVIDIA 组的 modeset/drm 成员也不能依赖这些语义。组路径现已禁用，详见 [`linux-driver-module-groups.md`](linux-driver-module-groups.md)。

## Linux 模块生命周期原型

`driver_compat_linux_module_t` 为单个已校验 guest 提供受控生命周期：`load` 保存 ELF 中核验过的 `init_module`/`cleanup_module` 入口；`start` 以有界 fuel 启动初始化；每次 `step` 最多执行一个 DBT 基本块，并代办一个待处理 shim hostcall。每个入口从 ABI 对齐的 guest 栈启动，栈顶哨兵让 `RET` 正常结束生命周期调用。初始化返回值为 0 时进入 ACTIVE，非零返回或 DBT/hostcall 故障时进入 FAILED。`stop` 从已 HALTED 的 guest 以重置寄存器、清零私有栈和独立 fuel 启动已核验的退出入口；没有退出入口时直接变为 STOPPED。只有 LOADED、STOPPED 或 FAILED guest 可通过 `destroy` 正常擦除；管理器也可在先停止调度并串行化 step/hostcall 后用 `abort` 强制擦除任何状态的 guest。该状态机仍未接入完整驱动卸载/重启生命周期、Linux PCI 子系统或通用设备会话；当前只有下述单 IRQ 请求、回调和解绑路径可调用真实内核 IRQ 服务。

`driver_compat_linux_module_invoke_callback()` 允许 ACTIVE 且已 HALTED 的实例进入串行回调；入口必须是验证过的驱动代码指令边界，拒绝 synthetic hostcall thunk；SysV 六个整型参数写入 RDI/RSI/RDX/RCX/R8/R9，回调使用独立 fuel 和重置后的私有栈，同时保留 guest 全局数据与 heap。回调完成后模块回到 ACTIVE，返回值只能通过一次性的 `take_callback_result()` 读取。Linux runner 可将 manifest IRQ capability 绑定到私有 endpoint，也可在 PCI 注册回调中调用 `pci_alloc_irq_vectors()` 动态派生每设备 IRQ capability：MSI-X 最多 8 个向量，MSI 限 1 个向量，INTx 回退使用显式 manifest IRQ capability。`pci_irq_vector()` 返回 runner 内部的 Linux IRQ 编号；每个动态向量使用独立 endpoint，capability 不会传给 guest。IRQ 服务轮询这些 endpoint，并串行调用对应 handler，只有 primary 返回 `IRQ_WAKE_THREAD` 时才调用 `thread_fn`，两者完成后再执行 `SYS_IRQ_ACK`。`request_irq` 通常只接受 flags=0；`IRQF_SHARED` 仅在独占的 MSI/MSI-X 向量或独占的 manifest INTx 能力上作为兼容标志接受，且仍只允许一个已验证 handler，不提供实际共享分发。`request_threaded_irq` 支持一个 primary 加一个 `thread_fn`，或 NULL primary 的默认唤醒行为；带 primary 与 thread_fn 时必须请求 `IRQF_ONESHOT`。回调以 Ring 3 guest 中的串行生命周期调用模拟，不是宿主硬 IRQ 上下文或真正独立的 Linux 调度线程；共享 IRQ 和 IRQ affinity 未实现。管理器停止端点可触发 `module_exit`；退出后 runner 解绑并撤销未释放的向量，再销毁 guest。若 IRQ 仍有待确认事件，解绑会失败关闭，进程退出时由内核撤销并隔离该 IRQ。当前串行 workqueue 已有延迟/取消/`flush_workqueue` 的 host 与 QEMU 覆盖，并发 guest worker 仍未实现；真实 `e1000.ko` 的 QEMU 初始化、DHCP 和卸载已有记录，但真实硬件回调与其他驱动仍未验收。

## Windows `.sys` 生命周期原型

### NT dispatcher-event slice (2026-12-06)

The exact-build NT profile registers `KeInitializeEvent`, `KeSetEvent`, `KeClearEvent`, and `KeWaitForSingleObject`. The guest owns the 0x18-byte x64 `KEVENT` memory; initialization writes the notification/synchronization type, signal state, header size, and self-linked wait-list head. Each later operation validates the object shape and guest-memory bounds. Set/clear return the previous signal state; a signaled synchronization event is consumed by a successful wait, while a notification event stays signaled. A zero-time poll on an unsignaled event returns `STATUS_TIMEOUT`.

The runner has one serialized guest CPU and no NT dispatcher wait queue. An unsignaled wait with an infinite or nonzero timeout returns `STATUS_NOT_SUPPORTED`; user-mode, alertable, non-Executive waits and waits above APC_LEVEL are rejected. The shim retains no host pointer or wait object, and guest event storage is erased with the guest. This adds static import coverage but does not provide worker threads, APC delivery, timers, or blocking event semantics. A static audit of installed Wdf01000.sys, USBXHCI.SYS, and ACPI.sys now recognizes these four imports; that is dependency evidence only and does not demonstrate those drivers can execute.

`driver_compat_windows_module_t` 把 Windows PE 加载、`DriverEntry`、逐块执行、hostcall 分发、`DriverUnload` 和 guest 擦除连接为单驱动状态机。`load` 绑定一个只读注册表中的版本化 shim profile 并只用该 profile 的 NT import allowlist 解析导入；带高位数据标记的 shim ID 会指向固定 guest 数据槽，模块加载器安装相应的只读数据区（当前为 `SeExports`）；profile 与 handler 编译进可信 runner，包只能选择已注册 profile，不能注入宿主 handler。注册表有 `MINIMAL_RTL`（四个 Unicode 字符串函数）、`NT_POOL_V1`（再加五个受限 pool API）、`NT_BASE_V1`（在 pool profile 上增加 guest-bounded `RtlCompareMemory`、`RtlCopyMemory`、`RtlMoveMemory`、`RtlFillMemory`、`RtlZeroMemory`）和 `NT_IO_DEVICE_10_0_26100_9974_V1`（在 base profile 上增加 `RtlGetVersion`、guest 私有 `IoCreateDevice`/`IoDeleteDevice`，且只针对 NT `10.0.26100.9974` 对象布局）；打包器要求显式传入 `--target-nt-version 10.0.26100.9974`，其他 build 当前拒绝。`IoCreateDevice` 现在会校验并接受非空 `DeviceName` 的 `UNICODE_STRING` 描述符和可读缓冲区，但不注册全局 NT 名称空间；创建时最多分配一个 guest 私有对象及其尾随扩展，并链接到传入的 guest `DRIVER_OBJECT`。`DriverEntry` 成功返回后，模块库会校验整个设备链并清除这些入口创建的设备上的 `DO_DEVICE_INITIALIZING`；`AddDevice` 中新建的设备仍由驱动自行清除。`IoDeleteDevice` 只会从该对象的 guest 设备链摘除且释放有正确内部 tag 的对象。这两个对象 API 不提供命名空间或真实设备会话；当前 PnP 原型另行生成一个 guest 合成 bus PDO，并在 AddDevice 中最多附加一个 FDO；无硬件 manifest 使用空资源列表，`IoForwardIrpSynchronously` 仅支持该 PDO 的 start/remove 同步转发。x64 设备对象使用项目 `ntoskrnl` PDB 参考的 `0x150` 字节布局，来源目标版本为 `10.0.26100.9974`；MinGW DDK 头文件的 `sizeof(DEVICE_OBJECT)` 为 `0x148`。profile 注册表和 runner 编译期会校验目标主/次版本、build 和 revision，其他 NT 版本不得复用此结构；当前已有本机 `Null.sys` 的宿主 DBT 加载/DriverEntry、设备 finalization 与宿主 CREATE/WRITE/READ/QUERY_INFORMATION/CLOSE 分发验证，x86-64 OS Ring 3 runner/QEMU 客户端 I/O 验证，以及本机 `volume.sys` 的宿主 DriverEntry/AddDevice/软件 PnP START 与 QEMU 启动验证。内存 Rtl shim 先校验完整 guest 源/目的范围，不暴露宿主指针，单次操作限制为 16 MiB；Copy/Move 使用同一重叠安全实现。池内存仅来自每 guest 2 MiB 的私有堆，最多 128 个分配、分配/释放都清零并保持 RW/NX；tag 保存在 guest 分配元数据中，`ExFreePoolWithTag` 对非零 tag 必须匹配，tag=0 按未标记释放处理。Paged/nonpaged 请求映射到同一常驻 guest heap，因此当前不会模拟分页或 IRQL 限制。只接受有界 pool 子集，不支持 quota、可执行页、raise-on-failure 或不支持的必需 flags/types；可选高位 flags 暂时忽略。未知 profile、未知导入、按序号导入以及 profile 表中的重复 ID/名称都拒绝。`start` 以 guest 地址构造有限的 `DRIVER_OBJECT`/`DRIVER_EXTENSION` 后启动 `DriverEntry`；每次 `step` 最多运行一个 DBT 基本块或处理一个绑定 profile 的 hostcall。`DriverEntry` 返回 NT_SUCCESS 状态且回调表校验通过后进入 ACTIVE；失败状态进入 FAILED，不调用 `DriverUnload`。`stop` 仅对 ACTIVE 实例运行已验证的 unload 回调，缺少回调时直接停止；`destroy` 拒绝运行中的 guest，`abort` 要求调用方先停止调度并串行化。状态和返回值规则参照 [Microsoft DriverEntry 返回值](https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/driverentry-return-values)、[NTSTATUS 分类](https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/using-ntstatus-values) 及 [DRIVER_OBJECT 回调字段](https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/driver-entry-points-in-driver-objects)。池 API 的清零、tag 和 flag 约束参考 [ExAllocatePool2](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-exallocatepool2)、[POOL_FLAGS](https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/pool_flags) 与 [ExFreePoolWithTag](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-exfreepoolwithtag)。`RtlCompareMemory` 的停止位置与返回值遵循[微软定义](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-rtlcomparememory)。

2026-12-01，Windows shim ABI v8/driver-context ABI v5 的 profile PnP 首阶段会在 `DriverEntry` 返回后为已明确授权的 PCI 设备构造 guest 私有的合成 bus `DRIVER_OBJECT`/PDO，再调用经过指令边界验证的 `DriverExtension.AddDevice`。`IoAttachDeviceToDeviceStack` 只允许该 PDO 与此驱动创建的一个 FDO 建立单层关系；它把 PDO 的 `AttachedDevice` 指向 FDO、把 FDO 的 `StackSize` 设为下层值加一，并返回 PDO；`IoDetachDevice` 仅接受这个此前返回的 PDO。合成对象不能通过 pool free 或 `IoDeleteDevice` 释放。具体语义遵循 [Microsoft 的 IoAttachDeviceToDeviceStack 文档](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-ioattachdevicetodevicestack) 与 [IoDetachDevice 文档](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-iodetachdevice)。当前打包路径要求 manifest 中有经过校验的 PCI capability 和受限 BAR/MMIO 子区间。AddDevice 后，runner 为授权 BAR 子区间构造一项原始/转换资源列表并分派两栈 `IRP_MN_START_DEVICE`；`IoCallDriver`/`IofCallDriver` 只对合成 PDO 返回同步成功，要求一次调用且拒绝 completion routine、pending 和异步路径。NT_SUCCESS 且 FDO 清除 `DO_DEVICE_INITIALIZING` 后才开放普通请求。尚无真实 `.sys` 的启动执行验收。模块 API 现在还提供受限同步 `IRP_MN_REMOVE_DEVICE`：要求向下同步调用、先 detach 再删除 FDO、FDO 从 DRIVER_OBJECT 列表消失且所有 MMIO 映射已撤销，之后才能执行 DriverUnload；打包器为 slot 1 的 private endpoint 显式设置 DRIVER_ENDPOINT_PRIVATE_ORDERLY_STOP 后，x86 manager 才可用受限 SYS_DRIVER_STOP 关闭 service endpoint 并触发 runner 会话关闭、PnP remove、DriverUnload 和 guest 销毁，AArch64 manager 由常驻 user:supervisor 通过 manager capability 请求停止

### 受限的同步 WDM 回调分派

`driver_compat_windows_module_dispatch()` 与 `take_request_result()` 提供一个受限的请求入口：可信调用方为已注册设备准备一个单层 guest IRP/FILE_OBJECT，模块核验对象归属、IRP/栈布局、guest 范围和缓冲区不重叠后，调用已验证的 `DRIVER_OBJECT.MajorFunction`。当前支持同步 `IRP_MJ_CREATE`、`IRP_MJ_CLEANUP`、`IRP_MJ_CLOSE`、`METHOD_BUFFERED` 的 `IRP_MJ_DEVICE_CONTROL`，以及以 `Irp->AssociatedIrp.SystemBuffer` 提供缓冲的 `IRP_MJ_READ`/`IRP_MJ_WRITE` 和 `IRP_MJ_QUERY_INFORMATION`（`control_code` 指定 FileInformationClass，输出缓冲区最多 1 MiB）；`IofCompleteRequest` 只允许完成当前 IRP 一次，并捕获 `IoStatus.Status/Information`，信息长度不得超过请求/输出长度。请求必须同步完成；pending、取消、MDL/direct I/O、仅 `UserBuffer`、非 buffered IOCTL、PnP power、completion routine 链和真实下层 bus dispatch 尚未实现；START_DEVICE 只支持本文所述的单次同步合成 PDO 响应（包括无硬件空资源与授权 BAR 子区间）；REMOVE_DEVICE 已接入 x86 manager 的显式 SYS_DRIVER_STOP 生命周期。

`driver_compat_windows_runner` 已开始消费自己的 manifest endpoint，并把模块库接成串行 IPC 服务：支持查询 guest 设备对象、按发送方 group 创建/关闭独立 `FILE_OBJECT` 会话，以及 `METHOD_BUFFERED` device-control。IPC 请求身份由内核写入 `sender_group_id`；不能用客户端自报字段冒充其他 app group。每个 runner 最多保留 32 个打开会话；控制缓冲最大 1 MiB，客户端通过一个读写 MemoryObject capability 传入，runner 查询对象真实页数后映射并在边界处复制到 2 MiB guest heap，宿主地址不会交给 guest。manifest 间的 `endpoint_manifest` 资源负责明确授权访问该 endpoint。IPC 协议现也提供 READ=5/WRITE=6/QUERY_INFORMATION=7；这些请求携带一个读写 MemoryObject，runner 校验 token、方向、class、长度和映射后复制输入/输出并返回状态与 Information；x86-64 Ring 3 客户端验证见上节。Microsoft 文档说明驱动从 IRP 的 I/O stack location 读取 major function 和 `IoControlCode`，可参考 [IO_STACK_LOCATION](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/ns-wdm-_io_stack_location)、[检查 I/O stack location](https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/when-to-check-the-i-o-stack-location) 和 [DeviceControl 分派](https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/dispatchdevicecontrol-and-dispatchinternaldevicecontrol-routines)。

这是仍处于原型阶段的用户态设备服务，不是完整 NT I/O manager：设备只通过 runner 暴露的序号查询，尚无 Windows 名称空间、符号链接、完整 PnP 生命周期（仅有单 PDO/单 FDO attach、AddDevice、无硬件或单 BAR 资源的受限 START_DEVICE，以及受限的 `IoForwardIrpSynchronously` start/remove 转发）、PnP remove 已接入 x86 manager 的受限 stop/start 生命周期；AArch64 manager 的常驻 user:supervisor 持有 manager capability，可处理 SYS_DRIVER_STOP 与 SYS_DRIVER_START；旧线程组 quiesce 后才能重启，AArch64 driver-control service 也持有 manager capability 并通过 app manager 提供驱动枚举和 start/stop RPC（PL031 的 orderly stop/restart 已在 QEMU 中验证，并连续 3 轮通过）。runner endpoint 已支持 SystemBuffer READ/WRITE 与 QUERY_INFORMATION；仍有 power、异步取消及通用 WDM DMA/中断服务缺口；另有 x86-64 Storport 专用的单请求 MSI/DMA 子集，不能泛化到任意 WDM 驱动。OS 应用包/权限系统也尚未自动发现或授予此 endpoint。guest 一次只执行一个请求；每个 runner 最多 32 个跟踪会话。显式 CLOSE、runner orderly stop，或 manifest 订阅的内核 group-exit 通知都会按 CLEANUP→CLOSE 回收 FILE_OBJECT；group-exit 通知在进程组完全静默后发出。shim 表现在可按 profile 扩展，但每个新 profile/export 都必须在可信代码中实现并审核；当前实际注册的 NT API 是四个 Unicode 字符串函数、`RtlCompareMemory` 和四个有界 guest 内存复制/填充函数、五个受限池 API、只在绑定 NT build 的 profile 中提供的 `RtlGetVersion`、`IoCreateDevice`/`IoDeleteDevice` 与单层 `IoAttachDeviceToDeviceStack`/`IoDetachDevice`、受限同步 `IoCallDriver`/`IofCallDriver`、仅限合成 PDO start/remove 的 `IoForwardIrpSynchronously` 和 `IofCompleteRequest`。IRP 的 `RequestorMode` 偏移按项目 NT 10.0.26100.9974 PDB 记录为 `0x40`；`IO_STACK_LOCATION` 的 `0x48` 大小仍来自本机 WDM 头文件，尚未通过目标 NT build 的 PDB 核验。

`scripts/package-windows-driver-compat.py` 会把 AMD64 Native `.sys` 作为独立只读启动模块输出，并生成单独的 Ring 3 runner ELF、manifest、配置和 staging 描述。驱动管理器校验启动模块 tag 中的 SHA-256，再把 `.sys` 复制到只读、不可执行映射的 MemoryObject capability；runner 加载 guest 映像后立即解除原始模块映射。打包器按 PE `SizeOfImage` 加 2 MiB guest heap 与 64 KiB guest stack 计算存储页数，由 manifest 的 Memory Broker 明确授予额度；runner 把 guest 存储映射为 RW/NX，并以 16 MiB 为一个 MemoryObject 分块。Memory Broker 固定为 capability handle 0，私有 endpoint 固定为 handle 1。x86-64 宿主可显式传入 `--native-dbt` 开启 DBT 原生块；默认关闭，AArch64 宿主拒绝该选项。开启时打包器为 guest 页数之外额外授予 16 页，并预留一个 capability 槽，供最高 64 KiB 的 W^X 缓存块使用。runner 对新传入的 IPC 缓冲 capability 预留一个 capability table 槽。runner 只获得 manifest 明确配置的 PCI/MMIO capability 与受限请求 endpoint；目前没有 IRQ 或快照 capability，endpoint 也不能直接配置硬件。

```powershell
python scripts/package-windows-driver-compat.py C:\drivers\sample.sys `
  --target-isa aarch64 --target-nt-version 10.0.26100.9974 `
  --service-name SampleDriver `
  --driver-id 0x53414d50 --driver-name sample-driver `
  --output build\windows-native-drivers-x86_64\aarch64\53414d50\sample-windows-compat.elf `
  --manifest-output build\windows-native-drivers-x86_64\aarch64\53414d50\sample-windows-compat.manifest
```

将 runner、manifest、配置、`.sys` 和生成的 staging 描述保存在对应 ISA 的 staging 子目录中。构建脚本会核对文件大小、SHA-256、清单资源和标签，再把匹配目标架构的文件加入 Limine 启动配置与 ESP；无需手工编辑启动模块列表。`--target-isa` 必须与所运行的系统构建脚本一致。

此 runner 仍受 OS 当前 16 MiB user ELF 文件上限、64 MiB 映像上限和 DBT 可解码指令子集约束。manifest 新增 `endpoint_manifest` 资源：调用方声明目标 manifest ID 和目标的私有 endpoint 槽位，内核只在目标 manifest 明确授予该槽读写权限时安装调用方 endpoint capability；该 capability 不带 grant 或 DMA 权限。Windows runner 现支持的 IPC wire ABI 在 `kernel/include/abi/windows_driver_io.h` 中定义；AArch64 软件 guest manifest 可有一个 Memory Broker、私有 endpoint 和受委托 endpoint 资源，仍不包含设备、IRQ 或快照权限。当前只做了 x86-64/AArch64 严格编译检查，未运行真实 `.sys` 或验证实际硬件回调，因此不能宣称任意 `.sys` 兼容。

2026-11-30，Windows shim ABI 升为 v3：静态注册 profile 增加目标 NT 版本元数据，绑定验证会拒绝不匹配的版本字段。`MINIMAL_RTL`、`NT_POOL_V1` 和 `NT_BASE_V1` 暂不依赖具体 NT 对象布局；设备对象 profile 改为 `NT_IO_DEVICE_10_0_26100_9974_V1`，并固定为 `10.0.26100.9974`。打包器必须显式给出 `--target-nt-version`，目前仅接受该版本，生成头文件中的版本字段由 runner 编译期校验。此版本标识来自本机 `ntoskrnl.exe` PDB/版本记录；`IoCreateDevice`/`IoDeleteDevice` 仍只支持 guest-owned 未命名对象；本轮增加了受限同步 IRP 回调 API，不支持 attach、异步/取消 IRP 或设备代理。对象使用 PDB 参考 x64 0x150 布局；本机 MinGW DDK 报告 `sizeof(DEVICE_OBJECT)==0x148`，所以不能把该布局套到其他 NT build。IRP 0xD0 与 FILE_OBJECT 0xD8 尺寸有本机 NT PDB 记录；IO_STACK_LOCATION 0x48 目前仅以本机 WDM 头文件为依据，尚未对目标 PDB 核验。暂无真实 `.sys` 运行验证。池 API 仍仅使用 guest-local、限量、清零、不可执行的 heap，不映射宿主池或 DMA。

## Ring 3 runner 与打包路径

2026-12-03，Linux x86-64 DMA profile 增加 `dma_map_page_attrs`/`dma_unmap_page_attrs` hostcall，registry ABI 升至 v22、runner context ABI 升至 v16；当前只接受 `attrs=0`。页入口按 profile 提供的 `sizeof(struct page)` 和 vmemmap/direct-map 基址把 guest `struct page *` 还原为 direct-map 地址，再复用现有方向权限、bounce buffer 和 IOMMU DMA 生命周期；guest 源范围必须确实落在本驱动已分配的 heap alias 内。启用页级映射必须提供目标 `.config` 且确认 `CONFIG_SPARSEMEM_VMEMMAP=y`，再传入精确 `--struct-page-size`；默认 stride 为 0，未提供时返回 `DMA_MAPPING_ERROR`。profile 指纹包含该配置、stride 和内存布局基址。该实现支持从 guest heap direct-map alias 派生的页，不实现 `alloc_pages`、任意 vmemmap 页面或 scatter-gather，也尚无真实 `.ko`、QEMU 或硬件验收。

2026-12-03，Linux DMA shim registry ABI 升至 v20，为 x86-64 DMA profile 注册 Linux 6.12 中可能由模块直接导入的 `__dma_sync_single_for_cpu/device`。公开的 single/range API 在该内核版本头文件中是内联包装；range 包装会调用上述 helper 并调整 DMA 地址。shim 通过 IOVA 子区间反查 runner 的 streaming buffer，校验原映射设备、方向和范围；CPU 所有权同步将 FROM/BIDIRECTIONAL 数据从受限 bounce buffer 复制回 guest，设备所有权同步将 TO/BIDIRECTIONAL 数据复制到 bounce buffer，并在 FROM_DEVICE 方向清零将交给设备的范围。同步用 x86 `mfence` 排序；范围型调用按原 DMA 地址加 offset 核验，越界、错误设备/方向、未知属性或非活动映射均失败关闭。当目标内核配置导出这些 helper 时，该 shim 可服务对应 hostcall；它仍未接通常见 inline `dma_map_single` 所调用的 `dma_map_page_attrs`，也不模拟非一致性 cache 维护，更不替驱动判断设备是否已停止访问缓冲区。调用方仍必须遵守 Linux DMA 所有权顺序。AArch64-host 仅完成 freestanding 编译，当前 DMA 打包 profile 仍不支持该架构；没有真实 `.ko`、QEMU 或硬件 DMA 验收。

2026-12-03，Linux PCI/ioremap shim 将单一活动 MMIO 映射扩为最多 8 个独立映射槽。每个槽都有独立 guest/host 虚拟区间；重复的同范围映射按引用计数共享，不同映射只能覆盖 manifest 授权的 MMIO capability 范围，所有活动槽的映射页总数不超过该 capability 的页数。卸载时逐槽移除 DBT 区域并撤销内核映射；若撤销失败，槽保留为待回收状态且不能复用。Linux runner context ABI 升至 v14。该增强仍不提供 PIO、任意设备发现或真实 `.ko`/硬件验收。

`scripts/package-linux-driver-compat.py` 会把原始 `.ko` 放入 runner ELF 的只读 `.rodata`，为指定目标内核生成符号 CRC profile，并链接 DBT、ELF loader、有限 Linux shim 和 runner。输出是普通 OS 用户态 ELF；管理员可把它作为启动模块加入 boot image，再让已有驱动 manifest 的 `image_module` 指向该模块，由驱动管理器按 manifest 发放设备 capability。`--target-isa` 选择 x86-64 或 AArch64 宿主；当前 guest 仍必须是 x86-64。`--page-offset-base` 与 `--vmemmap-base` 为 guest profile 指定内核导出的布局值，默认是标准 x86-64 四级页表布局；目标内核若使用其他布局，必须传入精确值。默认走受检解释器；可选 `--native-dbt-broker-cap HANDLE` 在 x86-64 宿主上启用 DBT 原生块，HANDLE 必须是 manifest 发给 runner 的 Memory Broker capability 槽位号；AArch64 当前不支持该执行路径。启用时 runner manifest 的 Memory Broker 还须在 guest 之外额外允许最多 16 页，供最大 64 KiB 的单槽 W^X 代码缓存使用。可用 `--shim-source` 为单个 profile 提供额外的、经审计的 shim 导出。per-CPU profile 可额外传 `--system-map C:\kernel\System.map --percpu-allowlist C:\kernel\driver-percpu-imports.txt`；每个 per-CPU 名称还必须出现在普通 `--allowlist` 中。guest 只为目标 `__per_cpu_start..__per_cpu_end` 保留零初始化映像，且该区域及模块普通数据合计不得超过 64 KiB。要启用 IRQ hostcall，必须同时传入 `--irq-cap-handle HANDLE --linux-irq-number N`；HANDLE 必须对应同一 runner manifest 中的 IRQ capability（manifest resource capability 按资源顺序放入初始槽位），N 是 guest Linux 驱动实际使用的 IRQ 编号。映射由启动 profile 明确给出，不会从 PCI/MSI 子系统自动发现；未配置时 `request_irq` 返回 `-ENODEV`。要启用管理器 orderly stop，还需传入 `--service-endpoint-cap-handle HANDLE`；它必须指向 manifest 中 `arg0=1`、`arg1=DRIVER_ENDPOINT_PRIVATE_ORDERLY_STOP` 且具有读写权限的私有 endpoint capability 槽位。该选项和 manifest 标记必须同时配置，避免管理器发出 runner 无法接收的停止消息。

页级与 SG DMA shim 仅映射 direct-map alias 所指向的 guest heap；打包时必须提供目标 kernel `.config`（确认 `CONFIG_SPARSEMEM_VMEMMAP=y`）和准确的 `--struct-page-size`（目标 profile 的 `sizeof(struct page)`）。默认 `--struct-page-size 0` 会关闭页级与 SG DMA；SG 初始化布局也要求 `.config`。目标配置启用 SG chaining 时，`sg_alloc_table` 可分配最多 2048 个表项；若目标定义 `CONFIG_ARCH_NO_SG_CHAIN=y`，则超过单块容量时按 Linux 返回 `-EINVAL`。DMA 每次最多映射 32 项并要求 `attrs=0`，且遍历遵循目标配置的链式语义。若 `.ko` 导入 `page_offset_base` 或 `vmemmap_base`，这两个符号也必须列在普通 `--allowlist` 中。该路径仍不覆盖任意 `struct page`、`alloc_pages`、任意内存模型或任意 `.ko`。

Linux PCI MMIO profile 还导出 `pci_request_region(s)`、`pci_request_selected_regions()`、exclusive 同名请求接口及对应 release 接口。请求以 runner 的 manifest MMIO capability 为准：只接受完整落入已授权范围的内存 BAR；I/O BAR、未授权或越界 BAR 会失败，selected 请求会先检查整组再一次性记账。当前 bitmap 是每 runner 的生命周期记录，不是跨 runner 的全局资源仲裁器；启动 manifest manager 会拒绝重复的 PCI 设备目标，manifest capability 和内核 MMIO 映射检查才是实际的访问边界。正常 PCI 清理会清空该记录并关闭本 runner 启用的 PCI 解码/Bus Master 状态。此路径尚未用真实 `.ko` 或硬件验证。

## Linux ET_REL 大映像装载容量

`scripts/package-linux-driver-compat.py --module-image-max BYTES` 默认仍限制在 64 KiB；显式提高后，单个 `.ko` 的重定位代码与数据总量最多可达 32 MiB。大映像必须指定独立的 `--guest-memory-broker-cap-handle`，runner 从该 broker 为 guest 内存、代码/数据暂存区和外置指令边界位图分配隔离映射；32 MiB 映像单独需要约 26,100 个 4 KiB 页，firmware 映射及 guest 副本还会继续增加用量，打包器会拒绝超过当前 32,768 页系统预算的组合。实际启动仍要求 manifest broker quota 和机器可用内存充足。DBT 继续逐条解码并检查静态分支目标，guest 代码和数据使用分离的执行/写权限；只读数据保持不可写。原始嵌入 `.ko` 文件仍受 16 MiB 输入上限约束。这个容量扩展只移除了原先 64 KiB 的装载暂存限制，不代表真实 i915/amdgpu/NVIDIA 模块已能通过导入、初始化或驱动显卡。

2026-12-05，Linux `.ko` 打包器会按 runner 的实际内存布局估算 guest 映像/暂存/边界图/堆栈与独立 firmware 映射的合计页数，并拒绝超过 32,768 页的配置。此前 32 MiB 模块映像加 16 MiB firmware 虽各自在单项限制内，但合计至少需要约 34,300 页，超过当前 MemoryObject 全局页预算；减少其中任一项后仍需满足 manifest broker quota 与机器当时的可用内存。

```powershell
python scripts/package-linux-driver-compat.py C:\drivers\sample.ko C:\kernel\Module.symvers `
  --allowlist C:\drivers\imports.txt `
  --vermagic "6.x.y SMP mod_unload modversions" `
  --profile-id 0x6f735f6b65726e31 --target-isa x86_64 `
  --service-endpoint-cap-handle 1 `
  --irq-cap-handle 2 --linux-irq-number 19 `
  --output build\drivers\sample-compat.elf
```

示例中的 capability handle `2` 必须由对应 manifest 的第 3 个资源授予 IRQ；`19` 必须是此 profile 的 Linux 驱动所请求的编号。若设备资源枚举不能证明两者对应同一设备中断，不得配置这组映射。

这条链只把执行入口接到现有 Ring 3 ELF/manifest 启动路径；它没有把 `.ko` 原生装进微内核，也没有实现完整 Linux 驱动工作线程、设备回调、DMA 或完整内核服务。runner 目前可处理一个受限 IRQ hostcall；执行受限 `init_module` 后进入 yield 循环，profile 导入、指令或格式超出已实现子集会失败关闭。x86-64 与 AArch64-host 的 runner ELF 均已用合成的最小 ET_REL 装载夹具完成构建/链接检查；夹具不是由 Linux kbuild 针对真实内核生成的模块，两个 runner 也没有执行，因此这不能证明第三方模块兼容或运行安全。

未定义符号只有经 profile resolver 明确匹配后才能重定位，包含 weak 导入；未解析 weak 不会被默认为地址 0。函数导入必须绑定 shim hostcall；per-CPU 对象导入必须同时在目标 `Module.symvers`、精确 `System.map` 和单独的 per-CPU allowlist 中，并且目前只接受代码段中的 `R_X86_64_32S` 重定位。普通未定义对象、TLS、IFUNC 与未知导入仍拒绝加载。

## Profile 符号策略表生成

`scripts/linux_module_symvers_to_header.py` 可将目标内核构建的 `Module.symvers` 转成按符号名排序的 C 符号策略表，供 `driver_compat_linux_shim_profile_t.kernel_symbol_crcs` 使用。表项包含 CRC、`EXPORT_SYMBOL`/`EXPORT_SYMBOL_GPL` 标记、命名空间和可选 per-CPU 偏移。传入精确构建的 `--system-map` 后，生成器读取 `__per_cpu_start`/`__per_cpu_end`；`--percpu-allowlist` 只挑选经审阅的导出 per-CPU 项，且这些名字必须也在普通符号 allowlist 中。没有 System.map 时所有符号仍标为普通导出，per-CPU 导入保持拒绝。生成器对未知导出类型、不合法字段，以及 allowlist 中的 `module:` 私有命名空间拒绝生成。Linux kbuild 文档说明 `Module.symvers` 保存导出符号 CRC；Linux modpost 按 GPL 导出类型与命名空间检查模块导入；内核 `license.h` 定义 GPL 兼容 license 字符串：[Linux module versioning](https://github.com/torvalds/linux/blob/master/Documentation/kbuild/modules.rst)、[Linux modpost](https://github.com/torvalds/linux/blob/master/scripts/mod/modpost.c)、[Linux license.h](https://github.com/torvalds/linux/blob/master/include/linux/license.h)。

如果实际生成的符号表包含 workqueue imports，生成器要求精确目标 `.config` 与 `--kernel-btf` 中的 `struct work_struct` 布局；默认导出全部符号时也会执行此要求。目标 `.config` 未写 `CONFIG_NR_CPUS` 时按 Linux `include/linux/threads.h` 的默认值 1 固定 `WORK_CPU_UNBOUND`。这样生成的 profile 不会把未知队列 ABI 当作可用配置。

PCI profile 布局由 `scripts/linux_btf_pci_layout.py` 从精确 x86-64 `vmlinux` ELF 的 `.BTF` section 或原始 BTF blob 自动提取。解析器识别类型修饰符、结构体成员、数组、指针和 kind-layout 扩展，并核对 PCI 关键字段的真实存储宽度、目标类型及六个 BAR resource 数组；遇到冲突结构定义、bitfield、32-bit 或非 little-endian 输入会拒绝生成。输出 JSON 使用 `os-linux-pci-layout-v1`，绑定 profile ID、精确 `vermagic` 与整个 BTF 输入文件的 SHA-256。后续 `linux_module_symvers_to_header.py` 和打包器再校验 profile 身份、BTF digest、字段范围、对齐及重叠。PCI 注册 shim 仅在该布局存在时开放，只为 manifest 授权的设备构造有限 guest PCI 对象；尚未运行真实目标 vmlinux、`.ko` 或 GPU 硬件验证。

先从目标内核提取布局，再将生成文件传给 profile/打包命令：

```powershell
python scripts/linux_btf_pci_layout.py C:\kernel\vmlinux `
  --profile-id 0x6f735f6b65726e31 `
  --vermagic "6.x.y SMP mod_unload modversions" `
  --output C:\kernel\pci-layout.json
```

```powershell
python scripts/linux_module_symvers_to_header.py C:\kernel\Module.symvers `
  --vermagic "6.x.y SMP mod_unload modversions" `
  --profile-id 0x6f735f6b65726e31 `
  --allowlist C:\kernel\driver-imports.txt `
  --system-map C:\kernel\System.map `
  --percpu-allowlist C:\kernel\driver-percpu-imports.txt `
  --output kernel/user/generated/linux_kernel_crc_table.h
```

提供目标内核的完整 `vmlinux` 后，生成器会直接从 `.BTF` 提取 PCI 布局：

```powershell
  --kernel-btf C:\kernel\vmlinux
```

如需审阅并复用预先生成的布局 JSON，也可以同时提供两项；生成器会逐字段与 BTF 比对，任何偏移不一致都会拒绝：

```powershell
  --kernel-btf C:\kernel\vmlinux `
  --pci-layout-json C:\kernel\pci-layout.json
```

x86-64 `.ko` 的 guest ISA 由 ELF `e_machine = EM_X86_64` 校验；`--target-isa` 表示承载 runner 的本机 ISA。不要要求 `vermagic` 含 `x86_64`：Linux v6.12 的 x86-64 配置将 `MODULE_ARCH_VERMAGIC` 定义为空，`vermagic` 应直接采用目标内核构建产物中的精确字符串（[上游 x86 vermagic.h](https://github.com/torvalds/linux/blob/v6.12/arch/x86/include/asm/vermagic.h)）。

allowlist 每行一个符号名；表最多 65,536 项，每个模块版本段最多 256 项。allowlist 必须覆盖每个准备加载模块实际导入的符号及必需的 `module_layout` 记录；未导入的版本记录不要求进入 profile。加载时，驱动必须带一个有效 `license=` 字段；只有 Linux 内核认可的六种 GPL 兼容字符串可导入 GPL-only 符号。带命名空间的符号要求驱动声明匹配的 `import_ns=`。此 shim profile 现在要求目标 `vermagic` 含独立的 `modversions` token，这样符号策略元数据缺失时会拒绝加载。CRC/导出策略校验通过后，shim export 表仍会单独拒绝没有实现的导入。生成器记录输入文件 SHA-256 和包含 vermagic、CRC、导出类型、命名空间、per-CPU 偏移和映像大小的 profile fingerprint；`--profile-id` 仍由 profile 管理者分配并保证唯一。加载器和 shim 源码已用严格告警参数分别针对 x86-64 与 AArch64-host 编译；构建脚本会把这些源文件打入原型归档。尚无目标内核的真实 `Module.symvers`/`System.map` 生成 profile，也没有运行时加载验证。没有目标内核的 `Module.symvers`、精确 `System.map`、精确 `vermagic` 和 import allowlist 时，不能生成可用于该内核的 profile。

## ABI 结构布局与 BTF 边界

精确 `vermagic` 和 `Module.symvers` CRC 能筛掉明显不匹配的模块，但它们不是所有内核结构成员偏移的证明。Linux 的 split BTF 让模块 `.BTF` 引用内核 base BTF；`.BTF.base` 中的 struct/union 是精简描述，成员数为 0，主要用于把类型引用重新对应到新的 base BTF ID。它不能单独证明模块机器码所用的每个字段偏移与目标内核一致（[Linux BTF 文档](https://docs.kernel.org/bpf/btf.html#btf-base-section)）。

因此 loader 不会把“模块有 BTF”当成布局可信，也不会把模块内的结构指针直接交给宿主。每个 Linux ABI profile 应绑定到一个精确内核构建产物，并记录目标 ISA、内核配置身份、`vermagic`、`Module.symvers`、base BTF 身份及已实现的结构适配器版本。Broker 只接受逐个适配器明确支持的 guest 结构：先在 guest 地址空间内做边界检查，再按该 profile 复制并解码字段；未支持或无法确认布局的调用失败关闭。后续可以解析完整 BTF 来帮助发现布局差异，但 split BTF 缺少完整成员布局时，仍须依赖匹配构建 profile 或拒绝依赖该布局的服务。这样隔离安全不依赖驱动正确；驱动与目标 ABI 不匹配时，最坏结果应是该 guest 失败，而不是宿主内存被访问。

## 兼容边界

DBT 只隔离和翻译机器指令，不能自动提供驱动所依赖的内核语义。每个兼容实例还必须提供与目标驱动匹配的 ABI 环境：

- Linux `.ko` 是针对 Linux 内核、配置、编译选项和 ISA 构建的可重定位内核模块。Linux 不承诺通用稳定的内核模块二进制 ABI，因此兼容配置必须固定目标内核构建、导出符号、结构布局、模块版本信息和 ISA。参考 [Linux 内核驱动接口说明](https://docs.kernel.org/next/process/stable-api-nonsense.html)。
- Windows `.sys` 需要匹配的 NT 内核导出、PE 内核映像装载、对象和 I/O 管理、IRP、PnP、电源、同步、中断、内存/DMA 及目标 WDM/KMDF/WDF 版本。PE 格式识别或 DLL 导入解析本身不构成这些服务。
- 原始二进制与目标 ISA 绑定。跨 ISA DBT 还必须实现目标指令集、异常语义和调用约定；实体设备驱动另需设备级兼容，因此不能仅凭跨 ISA 指令翻译承诺硬件驱动可用。

“任意驱动”必须按兼容配置矩阵解释：OS 只有在识别到受支持的 OS/内核构建、ISA、导出表、设备模型与依赖时才加载；未匹配或信息不足时拒绝加载。不能把有限 API 子集或一个内核版本的成功称为任意 `.ko` / `.sys` 兼容。

## 执行结构

```text
主机微内核（Ring 0）
  ├─ Driver Broker：设备 capability、IRQ endpoint、MMIO/PIO 和 DMA 域
  └─ 每驱动独立 Ring 3 兼容沙箱
       ├─ 目标 ISA DBT + SFI 检查器 + W^X 代码缓存
       ├─ Linux 内核模块人格，或 NT/WDM/KMDF 人格
       ├─ 每实例的用户地址空间、线程、同步对象和故障状态
       └─ 仅通过受限 Broker 调用访问设备与宿主服务
```

DBT/SFI 的强制不变量：

1. 翻译器完整解码指令，拒绝未知、歧义或不可安全翻译的指令；不能把未翻译机器码直接跳入宿主地址空间。
2. 所有 guest 内存读写和原子访问都检查属于该实例的映射；所有间接分支只能落到已验证的 guest 代码边界。代码缓存不可写且可执行权限不能同时出现。
3. 特权指令、控制寄存器、MSR 和异常返回由兼容运行时处理或拒绝，绝不能在宿主 Ring 0 直接执行。x86 端口 I/O 只允许 DBT 映射到 Ring 3 的 `IN`/`OUT`，并由每线程 TSS bitmap 强制执行 manifest 的端口授权；未获授权时由 CPU `#GP` 路径终止 guest。其他宿主 ISA 必须实现等价 broker，或拒绝该指令。
4. Linux/NT 内核导入必须有版本化、逐项记录语义的 shim。未实现或参数不受支持的导入在装载前失败；运行时非法请求隔离并终止该驱动实例。
5. guest 指针、句柄、长度、结构偏移和对象生命周期在每次跨边界时验证。不得把宿主内核指针或可任意访问宿主内存的对象交给 guest。
6. 设备权限按单设备 capability 授权。IRQ 经 endpoint 交付；MMIO/PIO 限定到 manifest 批准的区间；DMA 只映射已固定且获准的页，并由该设备的 IOMMU 域限制。
7. 驱动实例退出时先停止设备与中断、撤销能力、排空 DMA、销毁代码缓存和地址空间；清理失败则隔离设备，不能把有活动 DMA 的页释放回系统。

SFI 只能约束 CPU 执行路径，不能单独约束设备发起的 DMA，也不能防止硬件固件缺陷。无可验证的 IOMMU 隔离时，DBT 沙箱不得把总线主控设备直接交给驱动；只能使用宿主代理或拒绝启动。

## 信任边界与安全声明

每个驱动实例可以因驱动故障被单独终止，但主机仍必须信任 DBT 解码器/重写器、SFI 验证器、ABI shim、代码缓存管理、IPC 参数检查、设备 Broker 和 IOMMU 配置。任一边界实现错误都可能扩大影响范围。数字签名只用于核验来源和完整性，不证明代码安全。

因此项目可追求的是经测试的宿主内存隔离和设备权限隔离，不能承诺任意恶意驱动绝对安全。驱动仍可能破坏自己的兼容实例、耗尽其配额、异常操作已授权设备或利用兼容运行时漏洞。沙箱必须设置 CPU 时间、内存、线程、请求队列和重启预算，并记录可审计的加载配置与拒绝原因。

## 实施顺序

1. 固定 x86-64、同 ISA、非 DMA 的实验配置；已建立受限 DBT 微操作前端、分支边界检查、实例状态/fuel 预算、隔离 guest 读写、寄存器/访存块原生代码生成、W^X 映射和单槽执行分派。ELF 导入现在可经稳定 shim ID 暂停 guest 并进入受限 hostcall dispatcher；Linux 模块已有分步 init/exit 生命周期原型；另外有将模块封装为 Ring 3 ELF 并由 manifest 启动的链接路径。下一步应使用真实目标内核 build 和有效模块验证 profile 与 init 流程，增加 ABI 结构布局校验、设备 broker 和 callback/workers，再评估接入管理器生命周期；当前仍不声称兼容完整内核模块。
2. 扩充版本化目标内核 profile：除 ISA、build ID、符号清单、导入白名单、模块签名和设备依赖外，校验模块符号 CRC、GPL-only/命名空间规则与 ABI 结构布局；当前 profile 原型将有界策略表从目标构建的 `Module.symvers` 生成，仍需对具体内核构建核对。
3. 实现并独立审查 DBT 解码与代码缓存；首先支持少量可安全翻译的指令，其他指令 fail closed。
4. 已有受限 x86-64 `.ko` ELF64 `ET_REL` 布局/RELA 原型、init/exit 分步生命周期状态机和仅到 init 后空闲循环的 Ring 3 runner；Windows 侧也已有 AMD64 Native PE `.sys` 加载、有限 shim profile 和 `DriverEntry` 状态机 runner。后续需补齐 Linux ABI 结构布局、TLS 与较少见 relocation 形式、设备事件服务，以及 Windows NT 对象/同步/内存 ABI、I/O manager、WDM/WDF 与设备事件服务。
5. 每个 ABI 接口都有边界测试、恶意输入测试和参考内核差分测试；通过后才逐项扩大兼容矩阵。
6. 最后接入具体设备代理与 IOMMU DMA；没有设备级隔离证据的型号维持禁用。

每一步的构建或 smoke 只证明对应子集，不能代替 DBT/SFI 安全审计，也不能证明完整 Linux 或 Windows 驱动兼容。

2026-11-30，`NT_BASE_V1` 与其上层设备 profile 新增 `RtlCopyMemory`、`RtlMoveMemory`、`RtlFillMemory`、`RtlZeroMemory`。复制/填充均限制单次 16 MiB，先校验完整 guest 源和目标范围；复制使用 guest 到固定 128 字节 host 暂存块的分段路径，支持重叠，不向 shim 暴露宿主地址。参数次序与填充语义依据 [Microsoft RtlCopyMemory](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-rtlcopymemory)、[RtlMoveMemory](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-rtlmovememory)、[RtlFillMemory](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-rtlfillmemory)、[RtlZeroMemory](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-rtlzeromemory)。x86-64/AArch64-host 严格对象编译通过；尚无 guest hostcall 运行时验收，超过上限或越界请求会使 guest 失败关闭。

2026-11-30，只有绑定 NT `10.0.26100.9974` 的 `NT_IO_DEVICE` profile 注册 `RtlGetVersion`。它依据 `dwOSVersionInfoSize` 只接受 0x114 字节 `OSVERSIONINFOW` 或 0x11C 字节 `OSVERSIONINFOEXW`，返回绑定的 major/minor/build 与 NT platform ID；EX personality 固定为 workstation、无 service pack，不读取宿主 OS 版本。结构大小和 API 参数依据 [Microsoft RtlGetVersion](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-rtlgetversion)、[OSVERSIONINFOW](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/ns-wdm-_osversioninfow) 与 [OSVERSIONINFOEXW](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/ns-wdm-_osversioninfoexw)。无效结构大小返回 `STATUS_INVALID_PARAMETER`；guest 范围/权限错误则故障关闭。此 shim 尚无 guest 运行时验收。

2026-11-30 DBT/SFI 加固：原生块执行返回后，现在会校验结果与客体状态匹配，并确认 guest RIP 仍处于已验证指令边界；违规会转成客体故障。原生块函数指针显式标记为 x86-64 SysV ABI，编译期断言保证 guest_memory 从实例基址开始，避免 ABI 或结构布局漂移破坏隔离。x86-64/AArch64 freestanding 严格语法编译通过；仍无原生块运行时验收。

2026-11-30，x86-64 DBT 增加标量 `IN`/`OUT`（立即端口或 `DX`，8/16/32 位）指令。解释器每次访问前确认自身处于 Ring 3 且 `IOPL=0`，然后发出宿主端口指令；TSS I/O bitmap 仍是最终硬件权限检查，未授权访问由既有 `#GP` 用户故障路径终止 runner 进程组。原生块生成器不发射这些指令，执行时回退解释器。AArch64-host 构建在装载校验阶段拒绝含这些指令的 guest。当前没有真实驱动硬件 I/O 运行验收；字符串 `INS`/`OUTS`、64 位 I/O 和 AArch64 端口 broker 尚未实现。

2026-11-30，Linux 模块状态机增加受限的活动期回调运行和一次性返回值读取 API，执行时仍通过现有逐块 DBT/hostcall 路径。x86-64 与 AArch64-host 的 `-Werror` freestanding 对象编译通过；尚无 guest 回调运行时验收，也没有 IRQ/workqueue 服务接线。

2026-11-30，内核增加 `SYS_IRQ_UNBIND`：仅 IRQ capability 的 owner 可解绑；该 IRQ 必须没有待确认事件或故障/重启状态。成功时先屏蔽硬件路由，再从 endpoint 拆除 IRQ 绑定、唤醒等待者，并清除队列中带专用 tag 的旧 IRQ event，防止 endpoint 复用后误收陈旧中断。x86-64 使用 IOAPIC/MSI 路由屏蔽，AArch64 使用 GIC mask；路由屏蔽失败时 x86 路径隔离并终止 owner，AArch64 路径按既有 GIC helper panic-on-failure。ABI minor 更新到 24。IRQ 解绑尚无运行时验收，compat runner 也未调用该 syscall。

2026-11-30，Linux shim registry ABI 升到 v7，增加 `request_irq`、受限的 `request_threaded_irq` 和 `free_irq` hostcall。runner 通过打包时指定的 manifest IRQ capability 与 Linux IRQ 编号，只允许一个非共享、flags=0、无线程函数的 handler；为它创建私有 endpoint，串行运行已验证的 guest 回调，仅接受 `IRQ_NONE`/`IRQ_HANDLED` 后 ack，并用 `SYS_IRQ_UNBIND` 实现释放。增加公共 IRQ event tag，runner 会验证接收消息不含 capability 且来自 IRQ dispatcher。打包器要求 IRQ handle/guest IRQ 成对配置，且禁止与 native DBT broker 使用同一 capability 槽。x86-64 与 AArch64-host runner/shim 严格对象编译和打包器 Python 语法检查通过；未运行真实 `.ko`、QEMU 或硬件 IRQ。多 IRQ、shared/threaded handler、workqueue、PCI/MSI 自动分配和完整驱动卸载流程仍未实现。

2026-11-30，Linux shim registry ABI 升到 v8；DBT runner 增加单个 manifest-authorized `ioremap`/`iounmap` 映射。打包时将 manifest 的 `MMIO_REGION` capability handle、物理基址和页数显式绑定；运行时只映射请求覆盖的页，驱动 guest 获得 synthetic VA，DBT 对每次标量 load/store 校验映射范围、读写权限和对齐。普通 guest-copy helper 仍拒绝 MMIO 地址；MMIO 使用后 native DBT 对该实例永久停用。仅支持单个活动、可重复引用的同一 `ioremap` 范围以及普通标量读写；不支持动态 PCI BAR 发现、多段映射、`ioremap_wc`、向量/原子寄存器访问或真实设备运行验收。MMIO capability 必须在 manifest 中带读写权限，并由打包配置与设备资源保持一致。x86-64 与 AArch64-host 的 runner、DBT、shim、ELF loader、代码缓存严格对象编译通过，打包器语法和 `--help` 检查通过；未运行真实 `.ko`、QEMU 或硬件。

2026-11-30，Windows AMD64 `NT_IO_DEVICE` profile 新增 `MmMapIoSpace` / `MmUnmapIoSpace`，shim registry ABI 升到 v4。Windows 驱动打包器可将一个指定 PCI BDF 的单个 memory BAR 页区间作为设备与 MMIO capabilities 写入 manifest；runner 启动时通过 `SYS_DEVICE_INFO` 读取缓存 BAR 信息，并校验 BAR 类型、对齐和子区间边界。每个驱动最多保留 8 个活动映射记录，只接受 `MmNonCached`，每个映射不超过 manifest 授权的页区间；DBT 仅对已登记区域内对齐的标量 8/16/32/64 位访问执行 volatile MMIO 读写。未授权范围和不支持的缓存类型不会取得映射；映射失败时返回空指针。映射期间 native DBT 保持关闭，宿主页仍由 MMIO capability 管理并在 runner 退出时回收。

该实现只覆盖显式指定的单个 PCI BAR 子区间；PnP 目前仅有单个合成 PDO、一次 `AddDevice`/单层 attach，以及一个 BAR 子区间的同步 `IRP_MN_START_DEVICE` 原型；remove 只有未接管理器的模块 API 原型，且无 power、资源重平衡、completion routine、真实 bus dispatch、动态 BAR 分配、多 BAR/多设备、DMA、MSI/IRQ、write-combined 映射、向量/原子寄存器操作，也没有真实 `.sys`、QEMU 或硬件验收。x86-64 与 AArch64-host 的 runner、DBT、PE/shim/module 及依赖对象通过 freestanding `-Werror` 编译；打包器 Python 语法与 `--help` 检查通过。这些检查只证明编译和参数接口，不证明设备驱动运行兼容性或 MMIO 安全审计完成。

2026-11-30，Windows `NT_IO_DEVICE` shim registry ABI 升到 v6，新增 `KeInitializeSpinLock`、`KeAcquireSpinLock`、`KeReleaseSpinLock`、`KeAcquireSpinLockRaiseToDpc`、`KeAcquireSpinLockAtDpcLevel`、`KeReleaseSpinLockFromDpcLevel` 和 `KeTryToAcquireSpinLockAtDpcLevel`，并加入 `KeRaiseIrql`、`KeLowerIrql`、`KeRaiseIrqlToDpcLevel`、`KeGetCurrentIrql`。runner 为每个 guest 维护单虚拟 CPU 的 IRQL、最多 32 层锁获取栈和 32 层 IRQL 恢复栈；当前只模拟 PASSIVE/APC/DISPATCH 级别（0/1/2）。锁地址须为 guest 私有、可读写的对齐 64 位存储，递归获取、逆序/错配释放和不匹配的 OldIrql 会故障关闭；`KeTryToAcquireSpinLockAtDpcLevel` 对当前 guest 已持有的锁返回 FALSE。`KeAcquireSpinLock` 保存旧 IRQL 并提升到 DISPATCH_LEVEL；AtDpcLevel 变体只在虚拟 IRQL 为 DISPATCH_LEVEL 时接受；常规/raise-to-DPC 获取以 `KeReleaseSpinLock` 释放，AtDpcLevel 获取以 `KeReleaseSpinLockFromDpcLevel` 释放，try-acquire 成功后以 NewIrql=DISPATCH_LEVEL 调用 `KeReleaseSpinLock` 释放。`KeRaiseIrql` 只允许提高到支持级别，`KeLowerIrql` 必须使用最近一次 raise 保存的级别；持锁时不允许把 IRQL 降到 DISPATCH 以下。DriverEntry 与每次同步 IRP dispatch 返回时都必须处于 PASSIVE_LEVEL 且没有遗留锁或 IRQL raise。实现使用串行单虚拟 CPU 模型，不提供 SMP 竞争、ISR/DPC 并发或真实硬件中断语义；其他同步与等待 API 尚未提供。规则按 [KeInitializeSpinLock](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-keinitializespinlock)、[KeAcquireSpinLock](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-keacquirespinlock)、[KeReleaseSpinLock](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-kereleasespinlock)、[KeRaiseIrql](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-keraiseirql)、[KeLowerIrql](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-kelowerirql)、[KeRaiseIrqlToDpcLevel](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-keraiseirqltodpclevel)、[KeGetCurrentIrql](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-kegetcurrentirql)、[KeAcquireSpinLockAtDpcLevel](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-keacquirespinlockatdpclevel)、[KeReleaseSpinLockFromDpcLevel](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-kereleasespinlockfromdpclevel)、[KeTryToAcquireSpinLockAtDpcLevel](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-ketrytoacquirespinlockatdpclevel) 实现。两个宿主 ISA 的 runner/DBT/PE/shim/module 对象通过 freestanding `-Werror` 编译；尚无 guest shim 运行时语义验收。
2026-12-01，Linux IRQ hostcall 扩展了受限 threaded-handler 流程：`request_threaded_irq` 可登记一个经边界验证的 primary 与 `thread_fn`；显式 primary + thread_fn 必须带 `IRQF_ONESHOT`，NULL primary 走默认唤醒行为。收到 guest IRQ 后 primary 只允许返回 `IRQ_NONE`、`IRQ_HANDLED` 或 `IRQ_WAKE_THREAD`；只有最后一种会运行 `thread_fn`，thread_fn 只允许返回 `IRQ_NONE`/`IRQ_HANDLED`，随后 runner 才 ack IRQ。它仍是单 IRQ、单 guest 串行 callback 模型，不声称提供真实 Linux hardirq 上下文、独立调度线程、共享 IRQ 或 worker 并发。语义按 [Linux generic IRQ handling 文档](https://docs.kernel.org/core-api/genericirq.html) 和 [Linux IRQ 标志定义](https://github.com/torvalds/linux/blob/master/include/linux/interrupt.h) 实现。x86-64 与 AArch64-host 的 runner 和 shim 源文件通过 freestanding `-Werror` 对象编译，使用临时最小符号 profile header；完整 OS 的 x86-64 与 AArch64 构建也通过。未构建有效 Linux `.ko` runner 包，未运行 guest、QEMU 或硬件中断，因此这些结果只证明所改源码能编译，不能证明真实驱动兼容或运行安全。
2026-12-01，Linux runner 增加可选 managed-driver service endpoint：打包器的 `--service-endpoint-cap-handle` 将 manifest 私有停止端点映射到 runner capability 槽；收到经过字段校验的内核 stop 消息后执行 `module_exit`、解除仍登记的 IRQ 并销毁 guest 状态，再以正常退出状态结束 runner。若 stop hook 失败、IRQ 仍有待确认事件或端点消息格式异常，runner 失败关闭，由内核回收地址空间与 capabilities。manifest 必须同时声明 service endpoint ID 1、orderly-stop 标志和读写权限；打包选项省略时 runner 不轮询停止端点。runner/shim 以打包器的 x86-64 与 AArch64 `unknown-none` 目标通过 freestanding `-Werror` 编译；两种 ISA 的打包器均使用仅含 ELF 头的合成 `.ko` 完成链接检查，未运行真实模块或验证 manager-stop 运行时流程。更新后的 x86-64 完整 OS 构建通过。
2026-12-01，Linux shim registry ABI 升到 v9、runner context ABI 升到 v5，增加单 guest 串行执行可用的有限 mutex 模型：覆盖常见初始化、lock/trylock/unlock、locked query 和 destroy 符号；每实例最多 64 个锁记录，锁地址须是 guest 可写且 8 字节对齐。初始化及正常获取/释放由 runner 私有表维护，不访问 Linux mutex 结构内部；递归/重复阻塞获取与非法释放故障关闭，trylock 按 Linux 返回约定报告忙闲，interruptible/killable 暂不模拟信号。模块 orderly stop 时必须无遗留锁。其不提供多线程等待或 SMP 语义。按打包器的 x86-64/AArch64 `unknown-none` 目标完成 shim、runner 严格 freestanding 编译和合成输入打包链接；未运行真实 `.ko` 或 mutex guest 语义。
2026-12-01，Linux shim registry ABI 升到 v10、runner context ABI 升到 v6，增加可选 semaphore 子集。打包器仅在显式给出目标内核 `struct semaphore.count` 偏移时导出六个 down/up API；每次只读取/写回对齐且位于 guest 可写范围内的 32 位 count。trylock 的忙返回、down_timeout 的非正超时返回和 up 递增按 Linux 约定处理；需要等待队列/调度器/信号的路径故障关闭。目标偏移需要由对应内核头文件/BTF 得出，打包器不会验证结构布局。启用与未启用 profile 的 x86-64、AArch64 `unknown-none` runner/shim 均通过 freestanding `-Werror` 对象编译；两种目标的打包器使用仅含 ELF 头的合成 `.ko` 输入完成链接。没有真实 `.ko` 或 guest 运行时语义验收。
2026-12-01，Linux shim registry ABI 升到 v11、runner context ABI 升到 v7，增加可选 x86 qspinlock shim。必须显式选择 `--spinlock-layout x86-qspinlock-v1` 才导出常见 raw spinlock 入口；runner 每 guest 最多保留 64 个锁状态，将锁操作同步到 guest 的 qspinlock word，并提供受限 irq/irqsave 标志语义。目标字段布局必须按对应内核源代码与配置确认，未模拟 SMP、真实抢占、softirq、PREEMPT_RT、NMI 或 rwlock。两宿主 ISA 的 shim/runner 启用与关闭 profile 均通过 freestanding `-Werror` 编译；启用 spinlock 与 semaphore 的 x86-64、AArch64 runner 包均完成合成输入链接。无真实 `.ko` guest 运行验收。
2026-12-01，Linux shim registry ABI 升到 v12、runner context ABI 升到 v8，新增可选 x86 qrwlock profile。打包器只有在显式指定 `--rwlock-layout x86-qrwlock-v1` 后才导出常见 raw read/write lock、trylock 与 BH 入口；每 guest 限 64 个锁，低 9 位保存 writer 状态、reader 数位于高位。普通冲突锁请求故障关闭，BH 在无 softirq 模型下按普通锁处理。x86-64 与 AArch64-host 的基础、rwlock-only 与 spinlock/semaphore/rwlock 组合 shim 通过 freestanding `-Werror` 编译；尚无真实 `.ko` 或 guest 运行验收。

2026-12-01，DBT 增加虚拟 guest `PUSHFQ`、`POPFQ`、`CLI`、`STI`：只读写 guest 的算术 flags 与 IF，POPFQ 不允许 guest 改宿主 IOPL、VM 或其他未建模位；CLI/STI/POPFQ 在 block 边界让出，Linux runner 同步 IF，并在 IF 清零时不取走待处理 IRQ。Linux IRQ primary 以 IF=0 启动，threaded handler 以 IF=1 启动；irqsave spinlock shim 将 guest flags 与 runner IRQ 状态联动。Windows runner 在同步入口返回时也要求 guest IF 已恢复为 enabled。guest 仍按单虚拟 CPU 串行执行，待处理中断只会在当前 guest callback 返回后交付，不模拟 callback 中途的异步 IRQ 抢占。x86-64 与 AArch64 完整 OS 构建均通过；未运行真实 `.ko`、指令语义测试、QEMU 或硬件中断，因此该实现不证明真实驱动兼容性或完整中断语义。

2026-12-01，Linux shim registry ABI 升至 v14、runner context ABI 升至 v10。x86-64 profile 可通过 `--mmio-device-cap-handle` 启用 `pci_iomap`、`pci_iomap_range`、`pci_iounmap` 与 `pcim_*` 对应 shim。runner 通过该 PCI_DEVICE capability 读取内核缓存的 BAR 信息，并且只映射非 I/O BAR 中完全落在此 runner 已获 MMIO capability 页面范围内的请求；`pci_iomap`/`pci_iomap_range` 与 `pcim_iomap` 的最大长度为 0 时映射至 BAR 末尾；`pcim_iomap_range` 要求非零长度且不能超过 BAR 剩余长度。当前支持最多 8 个活动映射槽（见 2026-12-03 记录）；仍不支持 PIO BAR、WC 属性或任意 BAR/设备发现；AArch64 的 PCI Device-info 内核路径仍未实现，因此打包器拒绝该 profile。x86-64 DMA+PCI shim、AArch64-host PCI shim、两宿主 runner 和打包器语法通过编译/语法检查；未运行真实 `.ko`、QEMU 或硬件 MMIO。API 语义依据 [Linux PCI Support Library](https://docs.kernel.org/driver-api/pci/pci.html)。
2026-12-01，Linux PCI shim 增加 `pci_enable_device_mem`、`pci_enable_device`、`pcim_enable_device` 和 `pci_disable_device`。前者只通过 capability-scoped command-update 设置 Memory Space Enable；后两种 enable 入口维护 guest `struct pci_dev *` 身份与引用计数，若完整 `pci_enable_device` 遇到 I/O BAR 则返回 `-EOPNOTSUPP`，因为当前没有 PIO。最后一次 disable 按 Linux 行为停用 Bus Master；runner orderly teardown 会在 guest exit 后停用 Bus Master 并清除本 runner 启用的 Memory Space Enable，避免设备 lease 结束后继续 decode。实现不开放任意配置空间写入；需要 PCI_DEVICE 的 CAP_WRITE。ABI 升至 registry v15 / runner context v11。x86-64 DMA+PCI 与 AArch64-host PCI shim、两宿主 runner 严格 `-Werror` 对象编译和打包器语法/参数检查通过；未运行有效 `.ko`、QEMU 或硬件 PCI 验证。语义依据 [Linux PCI Support Library](https://docs.kernel.org/driver-api/pci/pci.html)。
2026-12-01，Linux PCI profile 新增 `pci_read_config_byte`、`pci_read_config_word` 和 `pci_read_config_dword`，通过 runner 已持有的 PCI_DEVICE capability 调用只读配置空间 syscall；只接受对齐且落在 4 KiB PCI 配置空间内的读取，并将结果写回已验证的 guest 输出范围。返回 Linux `PCIBIOS_SUCCESSFUL`、`PCIBIOS_DEVICE_NOT_FOUND` 或 `PCIBIOS_BAD_REGISTER_NUMBER` 状态；未提供任何配置空间写入 shim。registry ABI 升至 v16，runner context ABI 保持 v11。此 PCI profile 仍只允许 x86-64 宿主打包；x86-64 DMA+PCI、AArch64-host PCI shim 与两宿主 runner 严格对象编译、基础 profile 编译以及打包脚本语法检查通过；没有真实模块或硬件配置空间运行验收。API 返回约定参考 [Linux PCI driver guide](https://docs.kernel.org/PCI/pci.html) 和上游 [Linux PCI status definitions](https://github.com/torvalds/linux/blob/master/include/linux/pci.h)。
2026-12-01，Linux runner 增加可选 x86-64 DMA profile，shim registry ABI 升至 v18、runner context ABI 升至 v13。打包器要求同时指定 manifest 中的 `PCI_DEVICE`（须有 `CAP_DMA`）与 `Memory Broker` capability 槽，并可把设备 DMA 地址上限设为 32..48 位；coherent mask 默认 32 位。受限 shim 覆盖 `dma_alloc_coherent`/`dma_free_coherent`、`dma_alloc_attrs`/`dma_free_attrs`（仅 `attrs=0`）、直接导入的 `dma_map_single`/`dma_unmap_single` 及 `_attrs` 形式（仅 `attrs=0`）、`dma_mapping_error`、三种 DMA mask 设置，以及 `pci_set_master`/`pci_clear_master`。Streaming 单缓冲使用独立 bounce MemoryObject；map 前先清零并按方向复制数据，再安装 IOMMU 映射；`DMA_TO_DEVICE` 只授予设备读权限，`DMA_FROM_DEVICE` 只授予设备写权限，unmap 先撤销 IOMMU 映射，再按方向同步回 guest。Coherent 分配同样先初始化再授予 IOMMU 映射。每个 runner 最多 8 个、每个最多 512 页；coherent 页数按 Linux allocation order 向上取 2 的幂。guest 只获得 coherent 缓冲区的合成虚拟地址与 IOVA；DBT 检查 guest 每次访问。首次安装 DMA 映射后，原生 DBT 永久关闭。若驱动先请求 `pci_set_master`，runner 会等到首个有效 DMA 映射完成后才向内核请求开启 Bus Master；有映射时的请求经 `SYS_DEVICE_BUS_MASTER` 校验。正常停止先解绑 IRQ、关闭 Bus Master，再移除 DMA/CPU 映射并撤销对象 capability。实现依赖 x86-64 VT-d 与 manifest 权限；AArch64 SMMU、常见 inline `dma_map_single` 所转调的 `dma_map_page_attrs`、scatter-gather、dma_pool、非零 DMA attrs、noncoherent cache maintenance 和多个设备尚不支持。`dma_map_page_attrs` 需要精确的 Linux 页结构与虚拟到 PFN 映射模型，当前 runner 尚未提供。具体缺口包括：guest `kmalloc` 目前返回私有内存中的低偏移，没有可映射到该堆的高位 direct-map alias；ELF loader 只接受函数和已配置的 per-CPU 数据导入；profile 尚未提供可控的 `page_offset_base`、`vmemmap_base` 与 `struct page` 步长。因此下一阶段必须先加入受 DBT 权限检查的 guest alias 映射，并按精确内核 profile 提供这些运行时布局值，再实现只接受 runner 分配页范围的 `dma_map_page_attrs`；不匹配或无法验证的页指针仍应拒绝。x86-64 DMA profile 的 shim 严格对象编译通过；没有运行真实 `.ko`、QEMU 或硬件 DMA。这是一个有限兼容切片，不代表任意 `.ko` 已兼容。API 约束依据 [Linux DMA API](https://docs.kernel.org/core-api/dma-api.html) 与 [Linux DMA API Howto](https://docs.kernel.org/core-api/dma-api-howto.html)。

2026-12-01，Windows shim registry ABI 升到 v9，支持在可信 profile 中按导入 DLL 注册独立的符号表；包内容不能注入宿主 handler。`NT_IO_DEVICE_10_0_26100_9974` 的 `storport.sys` 外部模块表已注册 `StorPortGetBusData`、`StorPortGetDeviceBase`、`StorPortFreeDeviceBase` 与 `StorPortStallExecution`。`StorPortGetBusData` 只接受 PCI 配置空间类型（`PCIConfiguration=5`），校验请求 bus/slot 与 manifest 指定的 PCI function；仅通过该设备 capability 只读最多 256 字节配置空间，不匹配的同总线 slot 返回不存在设备的 vendor ID，不枚举或读取其他设备。长度为零的分配式用法与非 PCI bus 类型尚不支持。设备基址 API 仅接受 `PCIBus=5`、匹配的 PCI bus、内存空间请求和非零长度；请求范围必须完全落在 manifest 授权的单个 BAR 子区间，复用已受限的 `MmMapIoSpace` 页映射，`StorPortFreeDeviceBase` 只能释放该 guest 此前取得的映射。PIO、其他 BAR 与任意物理地址映射仍拒绝。`StorPortStallExecution` 通过新 ABI `SYS_CLOCK_STALL_US` 调用内核的 TSC/CNTVCT 短忙等，只接受最多 100 微秒，超出上限会让 guest 故障关闭；内核在忙等期间屏蔽本地 IRQ。该上限保持调用有界，官方指导通常建议少于 50 微秒，DPC 场景不得超过 100 微秒。guest 输出地址先做完整范围/写权限校验，配置读取失败则 runner 故障关闭。Windows 打包器可单独授予一个 BDF 的 PCI 配置只读 capability；仅显式请求 MMIO 时才把设备 capability 升为读写并附加单个 BAR resource。只读 BDF 不授予映射、写入或 capability 转交权限。API 语义参考 [Microsoft StorPortGetBusData](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportgetbusdata)、[StorPortGetDeviceBase](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportgetdevicebase)、[StorPortFreeDeviceBase](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportfreedevicebase)、[StorPortStallExecution](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportstallexecution) 与 [INTERFACE_TYPE](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/ne-wdm-_interface_type)。针对本机 `storahci.sys`（NT `10.0.26100.9974`）的静态导入审计现为 3/24 registered；其余 21 个导入仍缺失，包括关键的 `StorPortInitialize`、`StorPortNotification` 与 DMA/中断接口，因此该 miniport 目前不能启动。x86-64 与 AArch64-host shim 以 `-Werror` 编译通过；没有 guest 执行、`.sys` 启动、硬件 PCI 运行或隔离安全验收。

同日，PCI manifest 现在允许 `pci_device` 只申请 `CAP_READ`，只读配置空间能力不再被内核或清单工具误拒绝，也不会自动附带 `CAP_GRANT`；有 MMIO 子资源时仍要求读写父能力并按需授权。DMA 权限仍要求写权限。只读能力只支持 `StorPortGetBusData` 的受限查询，不开放基址映射；设备基址映射必须拥有绑定同一设备 BAR 子区间的 MMIO capability。这些 shim 仍只是 profile 子集，不能据此认定真实 `storahci.sys` 已可运行。

2026-12-01，DBT 增加无前缀 `XORPS xmm, xmm/m128`。它复用既有的 128 位 guest XMM 状态和边界检查访存路径，按整条 128 位值异或，不修改算术标志；`66`/`F2`/`F3` 变体仍拒绝。对本机 AMD64 `storahci.sys` 的静态反汇编找到 64 条 `XORPS`，因此这是实际驱动代码中观察到的指令覆盖缺口；这只证明指令存在于映像，不证明当前启动路径会执行它。DBT 对象在 x86-64-host 和 AArch64-host 下均以 freestanding `-Werror` 编译通过；没有 guest 指令语义运行验收、`.sys` 启动或硬件验证。XORPS 位运算语义参考 [Intel SDM Volume 2](https://www.intel.com/content/dam/www/public/us/en/documents/manuals/64-ia-32-architectures-software-developer-vol-2a-manual.pdf)。

同日，DBT 增加标量 SSE2 `MOVSD`（`F2 0F 10/11`）的寄存器、64 位 guest 内存加载与存储形式。寄存器到寄存器只替换低 64 位并保留目标高 64 位；从内存加载时清零目标高 64 位；存储只写 8 字节，所有 guest 内存访问仍走 DBT 的地址与权限检查。其他 `F2` 指令和 VEX/EVEX 编码仍拒绝。本机 AMD64 `storahci.sys` 静态反汇编包含 36 条此类 SSE `MOVSD`；x86-64-host 和 AArch64-host freestanding `-Werror` 对象编译通过，但未做指令运行时语义验收或真实驱动启动。语义参考 [Intel SDM: MOVSD](https://www.intel.com/content/dam/www/public/us/en/documents/manuals/64-ia-32-architectures-software-developer-vol-2b-manual.pdf#page=113)。

同日，DBT 增加 `MUL r/m` 的 unsigned 8/16/32/64 位形式，包含受检 guest 内存源；结果按 x86 规则写入 `AX`、`DX:AX`、`EDX:EAX` 或 `RDX:RAX`，CF/OF 由高半结果是否为零决定，未定义算术标志保持模型中的旧值。64 位高半乘积由 32 位部分积组合计算，不依赖宿主 ISA 的宽整数运行库。静态反汇编在本机 `storahci.sys` 中发现 11 条 `MUL`；这不是运行覆盖证据。x86-64-host 与 AArch64-host freestanding `-Werror` 对象编译通过，未执行 guest 语义测试或真实驱动启动。规则依据 [Intel SDM: MUL](https://cdrdv2-public.intel.com/858447/253667-088-sdm-vol-2b.pdf#page=149)。

同日，DBT 增加本机 `storahci.sys` 向量复制循环使用的 `MOVNTPS m128,xmm`、`PREFETCHNTA m8` 与 `SFENCE`。`MOVNTPS` 将 guest XMM 值写入经权限检查的 guest RAM，并保留 16 字节对齐故障；缓存绕过提示不模拟。`PREFETCHNTA` 只验证编码和指令边界，不解引用地址，因预取是可忽略且不应因目标地址访问故障的提示。`SFENCE` 在 x86 宿主依赖其 store-store 顺序并加编译器屏障，在 AArch64 宿主执行 `DMB OSHST`，让 guest 写入先于后续对设备可见的写入。反汇编的这个循环片段含 4 条 `MOVNTPS`、1 条 `PREFETCHNTA` 和 1 条 `SFENCE`；整个驱动映像含 2 条 `PREFETCHNTA`。两宿主 ISA 的 DBT freestanding `-Werror` 对象编译通过；未做 guest 运行时语义测试或驱动启动验证。语义依据 [Intel SDM: MOVNTPS](https://www.intel.com/content/dam/www/public/us/en/documents/manuals/64-ia-32-architectures-software-developer-vol-2b-manual.pdf#page=102)、[SFENCE](https://www.intel.com/content/dam/www/public/us/en/documents/manuals/64-ia-32-architectures-software-developer-vol-2b-manual.pdf#page=601) 与 [Intel Optimization Manual: PREFETCH exceptions](https://cdrdv2-public.intel.com/814198/248966-Optimization-Reference-Manual-V1-049.pdf#page=333)。

同日，DBT 增加 `INC/DEC r/m`：`FE /0,/1` 字节形式以及 `FF /0,/1` 的 16/32/64 位形式，覆盖寄存器、经 guest 权限检查的内存和合法的内存 `LOCK` 形式。它们更新算术标志并保留原 CF；guest 在一个虚拟 CPU 上串行执行，锁前缀不会操作宿主锁。静态反汇编的本机 `storahci.sys` 含 318 条 `INC` 和 23 条 `DEC`，其中向量复制循环的计数器递减由 `49 FF C9` 编码。x86-64-host、AArch64-host 的 DBT 对象均以 freestanding `-Werror` 编译通过，未做 guest 语义运行验收。规则依据 [Intel SDM: DEC](https://cdrdv2-public.intel.com/868140/253666-089-sdm-vol-2a.pdf#page=380)。

同日，Windows shim ABI 升至 v10、runner context ABI 升至 v6，增加受限的 `StorPortInitialize` 注册入口。shim 按本机 Windows Kits 10.0.26100 `srb.h` 的 x64 `HW_INITIALIZATION_DATA` `0x80` 布局读取一次注册，要求 PCI bus、必需的 `HwFindAdapter`/`HwInitialize`/`HwStartIo` 回调位于已验证的 guest 指令边界，并限制扩展大小、access range 数量、ID 缓冲区和 opaque context 都在 guest 可读范围内；回调元数据只存入 runner 的可信上下文，不把宿主地址交给 guest。runner 现可为一个受委派 PCI memory BAR 构造 WDK x64 `0x90` 字节的 `PORT_CONFIGURATION_INFORMATION` 和单项 `ACCESS_RANGE`，并调用六参数 `HwFindAdapter`。输入结构按 Storport 默认值初始化（包括未指定的 DMA channel/port、transfer limit 与 physical-break 数、scatter/gather、master 标志），`NumberOfBuses` 保持默认零；调用前禁用 PCI bus mastering、临时打开 memory decode，返回后检查结构长度、设备定位字段与授权资源项，再撤销 MMIO 映射并关闭 memory decode。只有 `SP_RETURN_FOUND` 且 transfer limit、physical-break 数有效时记录为发现成功，但仍不调用 `HwInitialize`；SRB/通知、DMA 和中断生命周期未接通，runner 在这一步之后仍以 NOT_SUPPORTED 退出。本机 `storahci.sys` 静态导入审计为 4/24 registered、20 项缺失；这些入口不代表 `.sys` 可启动。x86-64 与 AArch64-host shim、module、runner 均以 freestanding `-Werror` 对象编译，原型归档已更新；没有 guest 回调运行、真实 `.sys` 启动、QEMU 或硬件验收。`PORT_CONFIGURATION_INFORMATION` 与 Storport 的初始化顺序参考 [Microsoft PORT_CONFIGURATION_INFORMATION](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/ns-storport-_port_configuration_information) 和 [Hardware Initialization with Storport](https://learn.microsoft.com/en-us/windows-hardware/drivers/storage/hardware-initialization-with-storport)。

同日，DBT 新增 `driver_compat_x64_restart_windows_abi6()`：重启一个已 halt 的 guest 回调时，前四个参数放入 RCX/RDX/R8/R9，第五和第六参数按 Win64 ABI 写到返回地址与 32-byte shadow space 之后，guest 栈仍保持函数入口要求的 8 mod 16 对齐。模块状态机现能用该 ABI 调度经过验证的 `HwFindAdapter` 入口，并在返回后核验 `SP_RETURN_*` 范围、`Again` 保持为 false、IRQL/锁栈已复原，再由调用方读取结果。参数布局参考 [Microsoft HW_FIND_ADAPTER](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nc-storport-hw_find_adapter)；Storport 先调用 `HwFindAdapter`、成功后再调用 `HwInitialize` 的顺序参考 [Hardware Initialization with Storport](https://learn.microsoft.com/en-us/windows-hardware/drivers/storage/hardware-initialization-with-storport)。x86-64-host 与 AArch64-host module/runner 对象以 freestanding `-Werror` 编译通过，两份原型归档的 module 成员已更新；代码路径尚无 guest 回调执行或运行时 ABI 验收。

2026-12-01，复核并修正 Storport 配置输入：Windows Kits 10.0.26100 的 `srb.h` x64 结构长度是 `0x90`，上一版按 `0x98` 构造会把 `Length` 报大；模块状态机原来也残留 `0x98` 检查，现已与 runner 一起改为 `0x90`。`NumberOfBuses` 保留默认零。runner 现设置未指定 DMA channel/port、默认 transfer limit 与 physical-break 数、`InitiatorBusId[0]`、scatter/gather 和 master 输入标志；并把 `HW_INITIALIZATION_DATA` 中的 `MapBuffers`、`NeedPhysicalAddresses`、队列选项和三种扩展大小复制到对应配置字段。`ACCESS_RANGE` 紧随结构放在 guest 内，`Again` 与空终止 `ArgumentString` 也指向各自隔离的 guest 字节。x86-64-host 和 AArch64-host runner、module、shim 均以 freestanding `-Werror` 编译通过。此修正只有交叉对象编译证据，没有 guest 回调运行、真实 `.sys` 启动或设备验证；完整 Storport DMA、SRB 和 IRQ 服务仍未实现。

2026-12-01，Windows Storport profile 增加 `StorPortGetUncachedExtension` 和受限的 `StorPortGetPhysicalAddress`。Windows 打包器只有在显式给出 `--dma-pages 1..512` 时才授予 PCI `CAP_DMA`，并把这部分页数加入 Memory Broker 配额；启用 DMA 还必须指定 runner 当前唯一委派的 `--mmio-bar`，`--dma-address-bits` 可限制到 32..48 位，默认 32。分配器仅在已登记的 `HwFindAdapter` 回调中接受与当前 guest 扩展/配置指针匹配的请求，为单个 common buffer 创建一个 MemoryObject，并同时映射到 runner CPU 地址和该设备 IOMMU 域；DBT 只在单独登记的 DMA guest 区域内访问它。物理地址查询仅把 `Srb == NULL` 且完全落在这一个 common buffer 内的 guest 地址转换为 IOVA；SRB 数据缓冲区和 scatter/gather list 尚不支持。配置未显式启用 DMA 时，分配调用返回 NULL；当前 runner 结束探测时 bus mastering 仍保持关闭，退出路径撤销 IOMMU/CPU 映射并回收对象能力。实际 `storahci.sys` 静态导入审计现为 6/24 registered，18 个仍缺失；x86-64/AArch64 runner、shim、module 均 freestanding `-Werror` 对象编译通过，打包器通过 Python 语法编译，并用 Windows 11 的 `storahci.sys` 成功生成了 runner ELF 与 manifest（PCI BDF/BAR 是打包验证用占位值）。没有 guest 回调运行、`.sys` 启动、QEMU 或硬件 DMA 验证；所以这只是受限 common-buffer 起点，尚非可运行的 Storport 驱动。

2026-12-01，Storport profile 加入 `StorPortAllocateRegistryBuffer`、`StorPortFreeRegistryBuffer` 与 `StorPortRegistryRead`。分配只接受当前已登记 `HwDeviceExtension` 的 PASSIVE_LEVEL hostcall，最多分配一个 64 KiB 的零初始化 guest 私有缓冲区；长度指针必须是 guest 可读写的 32 位字段。释放只能匹配可信上下文登记的地址；runner 退出时清零并回收仍存活的缓冲区。RegistryRead 只接受同一扩展、该私有缓冲区、有效的 DWORD/注册表类型值，以及最长 256 字节的 guest NUL 结尾名称；由于当前没有 manifest 绑定的注册表数据源，它提供确定的空注册表视图：所有名称均返回 `FALSE` 并将 `BufferLength` 设为 0，不查询宿主注册表，也不伪造设置。`storahci.sys` 静态导入审计现为 9/24 registered、15 项仍缺失；x86-64/AArch64 runner、shim、module 严格对象编译通过，并用目标 Windows 11 `.sys` 完成 runner ELF/manifest 打包链接。Storport API 的参数、PASSIVE_LEVEL 与缓冲区生命周期依据 [StorPortRegistryRead](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportregistryread)、[StorPortAllocateRegistryBuffer](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportallocateregistrybuffer) 与 [StorPortFreeRegistryBuffer](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportfreeregistrybuffer)。本次没有运行 guest callback 或真实 `.sys`，仍不能据此声称 Storport 驱动可启动。

2026-12-01，NT `10.0.26100.9974` Storport profile 注册 `StorPortExtendedFunction`，实现 function code 0（pool allocate）和 1（pool free）：分配长度/标签与栈上传入的输出指针逐项校验，使用 guest 私有零初始化 heap，最多跟踪 64 个独立分配；释放仅接受该表中的 guest 地址，错误 API 释放、未知地址和双重释放会被拒绝，runner 退出时回收尚存块。对于其他 function code，返回本机 Storport dispatcher 所用的 `STOR_STATUS_NOT_IMPLEMENTED`（`0xC1000002`）；不会把未实现操作转交宿主内核。分配/释放的公开用途和 status 类别依据 [Microsoft StorPortAllocatePool](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportallocatepool)、[StorPortFreePool](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportfreepool) 及 [Storport 扩展接口的 NOT_IMPLEMENTED 兼容行为](https://learn.microsoft.com/en-us/windows-hardware/drivers/storage/storport-event-log-extensions)；function code 0/1 和数值状态另与本机同 build 的 `storport.sys` dispatcher 反汇编核对。x86-64/AArch64-host runner、shim、module 严格对象编译通过，`storahci.sys` runner ELF/manifest 完整打包链接通过；静态导入审计现为 10/24 registered、14 项仍缺失。没有运行 guest callback、真实 `.sys`、QEMU 或硬件验证，Storport miniport 仍不可启动。

2026-12-01，NT `10.0.26100.9974` profile 新增 Windows Feature Configuration/usage 导入的受限处理。针对本机同 build `storahci.sys` 的真实调用点与 `ntoskrnl.exe` 导出反汇编：`RtlQueryFeatureConfiguration`、`RtlRegisterFeatureConfigurationChangeNotification` 和 `RtlRegisterFeatureUsageProvider` 返回 `STATUS_NOT_SUPPORTED`，不读取 guest 回调或写输出缓冲区；调用方按失败路径保持功能关闭。使用报告、provider flush、注销调用不保留任何状态，也不触发宿主回调；feature change stamp 固定为零，`RtlNotifyFeatureUsage` 作为 telemetry-only 调用返回成功。Windows shim ABI 升至 v15。以本机 `storahci.sys` 静态导入表计算，已注册名称由 10/24 增至 19/24；其余 5 项是 Storport device busy、queue depth、notification、system time 和 scatter/gather API。`Null.sys` profile 审计现为 15/27 名称已注册、12 项缺失，缺口集中在 ACL/security descriptor、`SeExports` 和 `MmPageEntireDriver`。为匹配 AArch64 runner 需要的 orderly-stop 私有端点，manifest 生成器现允许纯软件 guest 具有一个 memory broker 和一个受管驱动 endpoint，其他设备资源仍拒绝。当前以本机 `storahci.sys` 成功打包 x86-64 与 AArch64-host runner；两个包都没有委派真实硬件能力，PnP、MMIO、DMA 与中断不可用。注册名不代表完整 API 支持：Storport miniport 仍因通知、DMA/中断和其他运行时缺口不能启动。尚未运行真实 `.sys`、guest callback、QEMU 或硬件验证。

2026-12-01，Windows shim ABI 升至 v16，注册 `StorPortNotification` 的单一受限变体：`QueryTickCount`（通知值 12）。shim 把内核 `SYS_CLOCK_TICKS` 写入经过 guest 写权限检查的 `LARGE_INTEGER` 输出地址；OS 时钟以 100 Hz 递增，和该通知返回的启动后间隔时钟计数一致。设备扩展必须匹配当前 `HwFindAdapter` 回调，或是可信 module 状态仅在 `SP_RETURN_FOUND` 后保留的适配器扩展；失败发现、其他驱动的扩展和任意 guest 指针均不接受。driver context ABI 升至 v10，卸载、中止和发现失败路径会清除登记。所有其他通知变体（包括 SRB 完成、DPC/锁、定时器、总线变化与中断通知）都让 DBT hostcall 失败并终止本次 guest 调用，不会静默忽略。依据 [Microsoft `StorPortNotification` 文档](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportnotification)。本机 `storahci.sys` 静态导入名审计现在是 20/24 registered，剩下 `StorPortDeviceBusy`、`StorPortSetDeviceQueueDepth`、`StorPortQuerySystemTime` 和 `StorPortGetScatterGatherList` 四个名称；这只是静态导入覆盖，不代表调用语义或驱动启动。x86-64-host 与 AArch64-host shim 均通过 freestanding `-Werror` 对象编译，两个宿主架构的 `storahci.sys` Ring 3 DBT runner 和纯软件 manifest 打包链接成功，manifest 未授予硬件 capability。该 shim 只补齐了一个导入的一个 notification type；Storport 的 `HwInitialize`/被动级初始化、DPC、SRB、scatter/gather、IRQ 和真正 `.sys` 启动仍未实现或验证。

2026-12-01，内核增加启动时硬件 RTC 到单调时钟的实时钟基准：x86-64 从 CMOS 读取并校验日期、BCD/二进制格式、12/24 小时制和可选 ACPI FADT Century 寄存器；AArch64 只接受 DTB 唯一描述且无 DMA 关联的 PL031，并检查 MMIO 页分类、与 GIC/UART 不重叠及用户映射保护。统一 `SYS_CLOCK_GET_REALTIME` 与 ABI feature bit 26 暴露 64 位秒/纳秒；Linux x86-64/AArch64 `CLOCK_REALTIME` 接入该时钟；Windows shim ABI 升至 v17 并加入 `StorPortQuerySystemTime`，把 UTC 秒转换为 Windows 1601 epoch 的 100ns `LARGE_INTEGER`。RTC 按 UTC 解释；缺少或读数无效时实时钟查询失败，不以 uptime 伪装日历时间。`storahci.sys` 静态导入名覆盖因此是 21/24；尚未在真实硬件或 guest 中运行验证。

同日，NT 内核 profile 也注册 `KeQuerySystemTime`，复用同一个实时钟 broker 和 Windows epoch 转换；guest 输出必须是可写的 8 字节 `LARGE_INTEGER`，时间源不可用、参数越界或复制失败时拒绝 hostcall。Windows shim ABI 升至 v18。此实现按 100 Hz OS tick 更新，符合该 API 的系统时钟精度级别；`KeQuerySystemTimePrecise` 暂不注册，因为当前内核没有微秒级系统时间接口。接口原型、100ns 的 1601 epoch、GMT 语义与 IRQL 约束参考 [Microsoft KeQuerySystemTime 文档](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-kequerysystemtime-r1)。

同日，NT profile 注册 `KeQueryTickCount`、`KeQueryTimeIncrement` 和 `KeQueryInterruptTime`，Windows shim ABI 升至 v19。前者只向经过 guest 写权限校验的 8 字节输出地址写入内核 tick 数；后两者分别返回 100 Hz 时钟的 100,000 个 100ns 单位（10 ms）以及自启动以来按同一 tick 累计的 100ns 间隔值。频率和换算集中由内核 tick 常量定义，Linux 时间转换与 Windows shim 共用；暂不支持挂起恢复校时，也不提供高精度计数器。原型及单位参考 [Microsoft KeQueryTickCount](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-kequerytickcount)、[KeQueryTimeIncrement](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-kequerytimeincrement) 和 [KeQueryInterruptTime](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-kequeryinterrupttime)。

2026-12-01，DBT 扩展 x86-64 解码与解释执行：实现寄存器形式的 16/32/64 位 `ROR` 及 CF/单 bit OF 语义；实现 `CBW/CWDE/CDQE` 与 `CWD/CDQ/CQO` 的 accumulator/sign-extension 行为；接受 `REP STOSB/STOSW/STOSD/STOSQ`，要求虚拟 DF 清零，单条最多写 1 MiB，预先验证整个 guest 可写范围，并把每个写入字节的工作量计入 fuel；新增 `REP MOVSB/MOVSW/MOVSD/MOVSQ`，同样只接受 DF 清零、单条最多处理 1 MiB，先检查完整源/目标 guest span，再逐元素复制以保留正向重叠语义，并按处理字节扣减 fuel；识别 `PREFETCH/PREFETCHW/PREFETCHNTA/T0/T1/T2` 为无访存提示；将 `INT3`、`INT imm8` 和无前缀 `UD2` 解码为只会终止兼容 guest 的陷阱，绝不送入宿主中断表。精确编码 `0F 01 D0`（`XGETBV`）可通过代码解码；由于当前合成 `CPUID` 不公布 OSXSAVE，若控制流实际执行它仍会关闭该 guest。对本机 `storahci.sys` 的 x64 PE exception-directory 函数范围静态反汇编（560 个函数记录）确认这些编码确实存在；其中 feature-dispatch 函数先检查 CPUID 位再到达 `XGETBV`，当前合成 CPUID 会走跳过分支。x86-64-host 与 AArch64-host freestanding `-Werror` 对象编译通过，两个宿主架构的 `storahci.sys` runner/manifest 打包链接通过，manifest 未授予硬件 capability。没有运行 guest 指令、真实 `.sys`、QEMU 或硬件；Storport 初始化、IRQ/DPC、SRB 与 DMA 运行仍未验证，不能据此声称驱动可启动。

2026-12-01，针对本机 `storahci.sys` 的 PE exception-directory 函数范围静态反汇编（560 个函数记录）补充 `MOVLHPS`：样本有 3 条寄存器形式 `0F 16 /r`。DBT 只接受该寄存器形式，将源 XMM 低 64 位写入目标高 64 位，保留目标低 64 位和所有 flags；内存形式 `MOVHPS`、带 `66` 的 `MOVHPD` 不在此实现范围。`MOVNTPS` 与 `XORPS` 在此前 DBT 已有受检实现。x86-64-host/AArch64-host freestanding `-Werror` 编译和 StorAHCI 双 ISA runner/manifest 打包链接成功；没有运行 guest 指令或真实 `.sys`。
2026-12-01，针对本机 `storahci.sys` 的 PE exception-directory 静态反汇编发现 4 条 64 位 `IDIV`。DBT 现在支持 `F6/F7 /7` 的 8/16/32/64 位有符号除法：使用无符号幅度计算避免宿主 C 有符号溢出，按宽度检查商能否表示，余数符号跟随被除数；除数为零或商溢出时以 guest divide error 结束本次兼容调用，未定义算术 flags 保持 guest 原值。8 位结果写入 AL/AH，其他宽度写入 accumulator/data register 对。操作数宽度、寄存器对、商溢出与 #DE 规则参考 [Intel SDM IDIV](https://cdrdv2-public.intel.com/789581/325383-sdm-vol-2abcd.pdf#page=609)。x86-64-host 与 AArch64-host freestanding `-Werror` 编译通过；尚未执行 guest 指令或真实 `.sys`。
2026-12-01，Linux ELF64 `ET_REL` 加载器新增受限 guest GOT：接受 `R_X86_64_GOTPCREL`、`R_X86_64_GOTPCRELX` 和 `R_X86_64_REX_GOTPCRELX`，为每条 relocation 分配独立的 8 字节 guest GOT 槽，并把槽放在只读数据区；加载期间填入经符号解析的 guest 地址，初始化前随只读区封存。GOT 访问只接受 code section 中 addend 为 -4、ModR/M 为 RIP-relative 且前缀/REX 编码严格匹配的 `MOV r,[RIP+disp32]`，按 `GOT + A - P` 写入有符号 32 位位移；另支持 `R_X86_64_PC64` 的 `S + A - P`，并完整检查有符号 64 位结果。TLS 和其他 relocation 类型仍失败关闭。x86-64-host 与 AArch64-host freestanding `-Werror` 编译通过。工作区有合成的 `linux-driver-compat-smoke.ko`，但没有第三方真实模块样本；本轮未做 ELF guest 执行或 `.ko` 端到端验证，不能据此声称通用 Linux 模块兼容。Relocation 编号与 GOT relocation 语义依据 [x86-64 psABI](https://gitlab.com/x86-psABIs/x86-64-ABI/-/blob/master/x86-64-ABI/linker-optimization.tex)。

2026-12-02，DBT 增加精确解码 `F3 90`（PAUSE）和无前缀 `0F AE E8/F0/F8`（LFENCE/MFENCE/SFENCE）。解释器分别将 PAUSE 映射为宿主自旋等待提示，将屏障映射为 x86 fence 或 AArch64 `DMB OSHLD/OSHST/OSH`；guest 指令仍由 DBT 解释，不会直接进入宿主 guest-code 执行路径。其他 `0F AE` 编码继续拒绝。x86-64-host 与 AArch64-host freestanding `-Werror` 对象编译通过；本轮没有 guest 指令运行时语义验收。
2026-12-02，DBT 解码并解释执行 `CMPXCHG16B m128`（`REX.W 0F C7 /1`，含可选 `LOCK`）：比较 `RDX:RAX` 与 16 字节 guest 值，相等时写入 `RCX:RBX` 并置 ZF，不等时把原值返回到 `RDX:RAX` 并清 ZF；其他算术 flags 保持原 guest 值。仅允许 16 字节对齐、同时可读写且不属于 MMIO 或 DMA 的 guest RAM；guest runner 需要串行执行同一实例，因此不把两次 64 位的软件读写宣称为对并发线程的硬件原子操作。x86-64-host 与 AArch64-host freestanding `-Werror` 对象编译通过；没有 guest 指令语义或真实驱动运行验收。

2026-12-02，DBT 接受无前缀 `0F 0B`（UD2）并在执行时将其作为 guest #UD 终止该兼容实例；它不会触发宿主异常处理器。精确编码保留在静态全映像解码中，可避免未执行的编译器 trap 路径单独导致整幅映像拒载；hostcall thunk 区仍必须通过原有 ID/长度校验。x86-64-host 与 AArch64-host freestanding `-Werror` 对象编译通过，并用本机 Windows 11 `storahci.sys` 成功重建无硬件 capability 的 runner ELF/manifest；没有运行 guest 指令或驱动。

2026-12-02，DBT 增加无前缀 `0F 31`（RDTSC）的虚拟语义：guest 读取的是该兼容实例自己的逻辑指令计数，解释器和 x86 原生块缓存以同一规则递增；计数跨同一映像的回调重启保留，在映像重载或销毁时清零。该值不读取宿主 TSC，也不表示纳秒或 CPU 周期；合成 CPUID 不公布 TSC 频率。x86-64-host 与 AArch64-host freestanding `-Werror` 对象编译通过；尚无 guest 运行时语义验收，Storport 的 SRB、DMA 与 IRQ 生命周期仍未实现。

2026-12-02，DBT 增加 guest-local FS/GS 地址基址：单独的 `0x64`/`0x65` 前缀作用于显式内存操作，线性 guest 地址按 64-bit effective offset 加 FS/GS base 计算；`LEA` 保持只返回 offset。基址只能是 0 或可读的 guest 私有 RAM 地址，MMIO/DMA 基址、地址溢出和后续越权访问均失败关闭。`RDMSR`/`WRMSR` 只虚拟化 IA32_TSC、IA32_FS_BASE、IA32_GS_BASE 和 IA32_KERNEL_GS_BASE；`SWAPGS` 只交换同一实例的 GS 状态，其他 MSR 仍终止 guest。合成 CPUID leaf 0/1 只报告此处实现的 TSC/MSR 能力，不暴露宿主 CPU；FS/GS 有效访存和虚拟 MSR 指令走解释器，不进入原生块缓存；无访存提示仍可按原有规则折叠为 NOP。可信 runner 可在 guest 静止时设置段基址；本条记录时 Windows KPCR 与 Linux per-CPU 初始化尚未接入（module-local Linux 模板已在后续条目实现），当前没有真实驱动 guest 运行验收。x86-64-host 与 AArch64-host 严格对象编译通过。段基址的 effective-address 规则依据 [Intel 64/IA-32 SDM](https://cdrdv2-public.intel.com/868137/325462-089-sdm-vol-1-2abcd-3abcd-4.pdf)。

2026-12-02，Linux ELF loader 将唯一 exact `.data..percpu` alloc section 从普通数据区分离，按其受限对齐复制 PROGBITS/NOBITS 模板到 guest 数据映像；该 section 内符号重定位保留 per-CPU-relative offset，instance loader 在 guest READY 且 init 前把 GS_BASE 设为 guest 私有模板地址。形如 `.data..percpu.*` 的额外区段和 ELF TLS 仍失败关闭。这个实现只给每个串行 guest 一个 module-local CPU 模板；尚未提供与目标 Linux build 匹配的 kernel-global per-CPU 模板/数据符号、多个 guest CPU 或完整 `this_cpu_ptr`/迁移语义，所以不能据此宣称任意 `.ko` 已兼容。Windows runner 仍未依据目标 NT ABI profile 构造 KPCR/KPRCB。

2026-12-02，per-CPU ABI profile 现在可从同一目标构建的 `System.map` 获取 `__per_cpu_start..__per_cpu_end` 大小及经 `--percpu-allowlist` 明确挑选的导出符号偏移；ELF 解析器区分函数 hostcall 和 per-CPU 数据导入，将内核 per-CPU 前缀与模块 `.data..percpu` 模板放在一个独立 guest GS 区中。只有启用非空 per-CPU allowlist 时才分配内核 per-CPU 前缀；普通数据、内核 per-CPU 前缀和模块 per-CPU 模板合计仍受 guest 64 KiB 数据上限约束；profile 不匹配或符号未列入白名单时加载失败。kernel per-CPU 前缀目前零初始化，未复制真实内核 per-CPU 初始模板，也没有提供 `current`/调度器、CPU hotplug、preemption、`this_cpu_ptr` 泛型指针运算或多 CPU 状态，因此只适用于经审阅、能容忍这些上下文限制的导入子集；这不是通用 `.ko` 兼容。生成器、loader、shim 和新 profile runner 通过严格对象编译检查，尚无真实 Linux 内核产物或驱动运行验收。

2026-12-02，Linux 与 Windows Ring 3 compat runner 现在会在所有退出路径撤销活动的 DBT 原生代码缓存；有序卸载和 `module_abort` 都会先销毁缓存，再销毁 guest module instance。若缓存撤销失败，runner 跳过 guest 销毁、报告失败并退出，由进程组回收剩余地址空间。Windows runner 退出时会分别尝试 Storport 池、注册表缓冲区和 DMA 清理，避免某一项失败短路跳过后续撤销；缓存撤销失败状态优先保留。Linux orderly stop 在确认 guest 已停机且锁静止后，分别尝试 IRQ、DMA、MMIO、PCI 和 DBT 缓存清理；单项失败不会跳过其他撤销。Linux x86-64（原生 DBT 开启）、Linux AArch64、Windows x86-64/AArch64，以及 Windows x86-64 原生 DBT 开启配置均通过 freestanding `-Werror` 对象编译。本轮 Linux 完整 runner 打包链接使用的 placeholder `.ko` 没有 `vermagic`，合成 profile 只用于验证 runner ELF 链接，不能装载该模块；本机 `storahci.sys` 的 Windows x86-64 原生 DBT runner 与无硬件 capability manifest 完整打包成功。没有运行任何驱动、卸载或故障路径。

2026-12-02，修正 Linux `.ko` 打包器的 ISA 判定：移除 `vermagic` 必须包含 `x86_64` 的错误条件。上游 Linux x86-64 `MODULE_ARCH_VERMAGIC` 为空；guest 架构由 ELF `EM_X86_64` 校验，宿主架构由 `--target-isa` 选择，`vermagic` 仍须与所选目标内核 profile 精确一致。

2026-12-02，Linux `.ko` 打包器现在以空格分隔的 token 解析 `modversions`，与 loader 的 `vermagic_has_token` 一致；过去的子串判断会把 `notmodversions` 误当成启用了符号版本校验的目标内核 profile。

2026-12-02，DBT 静态解码与解释器现在接受精确的 `F3 0F 1E FA`（`ENDBR64`）并作为 guest NOP 执行。合成 CPUID 仍不公布 CET，未实现 IBT 状态机；`ENDBR32` 和其他 `0F 1E` 编码继续拒绝。该编码依据 [Intel SDM ENDBR64](https://cdrdv2-public.intel.com/812383/253666-sdm-vol-2a.pdf#page=457)。本轮未运行 guest 指令或驱动。

2026-12-02，DBT 增加 `POPCNT r16/r32/r64, r/m16/r/m32/r/m64`（`F3 0F B8 /r`，16 位由 `66` 选择、64 位由 `REX.W` 选择），寄存器扩展与 guest FS/GS 内存段按已实现的 x86-64 地址规则处理。memory source 经过 guest 访存权限、MMIO/DMA capability 和边界检查；结果写回目的寄存器，清除 CF/PF/AF/SF/OF，并在源为零时置 ZF。合成 CPUID leaf 1 仅增加 ECX.POPCNT bit 23；该运算走解释器，不生成原生块。编码、位计数与 flags 依据 [Intel SDM POPCNT](https://cdrdv2-public.intel.com/671110/325383-sdm-vol-2abcd.pdf#page=1139)。本轮未运行 guest 指令或驱动。

2026-12-02，CX16 暴露范围经审计收紧：仅当 guest RAM 内嵌在 DBT instance、且不使用 caller-owned 映射存储时，合成 CPUID leaf 1 才设置 ECX.CX16 bit 13；Windows PE runner 使用的外部映射存储不公布 CX16，若仍执行 `CMPXCHG16B` 则以 unsupported-instruction 结束该实例。可用模式仍要求地址 16 字节对齐、范围可读写且不落入 MMIO/DMA；guest 按单 vCPU 串行运行，调用方还必须避免同时从宿主访问该 instance 内存。该解释器读改写不提供并行 guest/host 访问的原子性保证。feature 位定义依据 [Intel CPUID feature flags](https://www.intel.com/content/dam/develop/external/us/en/documents/architecture-instruction-set-extensions-programming-reference-806695.pdf#page=38)。尚未做 guest CPUID 或原子指令运行验收。

2026-12-02，DBT 原生代码缓存销毁现在把成功的 `CAP_READ` 撤权视为最终清理确认：内核撤权会同步解除该 MemoryObject 的剩余映射，所以即使显式 `unmap` 失败，只要撤权成功，就不再把 runner 误报为清理失败；撤权失败仍保留活动缓存状态并触发 runner 的 fail-stop 退出路径。

2026-12-02，Windows shim ABI 升至 v20，给本机 NT `10.0.26100.9974` 的 `storahci.sys` 补齐剩余三个静态导入名称：`StorPortDeviceBusy`、`StorPortSetDeviceQueueDepth` 和 `StorPortGetScatterGatherList`。前两个当前明确返回 `FALSE`，scatter/gather 查询返回 `NULL`；这些 handler 不读取 guest 指针、不改变设备或队列状态。它们让该驱动的 24 个导入名称都能通过静态 profile 解析，但**没有**实现 Storport 队列、SRB 或 scatter/gather/DMA 语义；runner 仍在 `HwFindAdapter` 后停止。接口返回形状参考 [StorPortDeviceBusy](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportdevicebusy)、[StorPortSetDeviceQueueDepth](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportsetdevicequeuedepth) 和 [StorPortGetScatterGatherList](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportgetscattergatherlist)。本轮未构建、未运行 guest callback 或 `.sys`。

2026-12-02，Windows shim ABI 升至 v21：虚拟 `KeRaiseIrql`/`KeLowerIrql` 支持 `KIRQL` 0–15；仍要求各 hostcall 遵守原有的 PASSIVE/DISPATCH 级限制。新增受检的 DIRQL 回调基线栈帧接口，并在 module 状态机中加入 `HwInitialize` 回调入口：仅接受已验证的 guest 函数边界，使用指定的设备 DIRQL，返回后校验 BOOLEAN 结果和 IRQL/锁栈恢复；成功初始化后禁止直接走普通 DriverUnload。该回调 API 要求调用方先接好 IRQ 路由和设备停止流程，所以 runner 仍在 `HwFindAdapter` 后停止，尚未开放真实硬件初始化。IRQL 与回调顺序依据 [Microsoft HW_INITIALIZE](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nc-storport-hw_initialize)；本轮没有构建或运行 guest callback。

2026-12-02，Windows Storport runner 接通单个 MSI 初始化/ISR 生命周期：`HwFindAdapter` 成功后保留已校验的 BAR 映射和 workspace，利用 manifest 指定 PCI device capability 创建私有 IRQ endpoint 与 MSI IRQ capability，再以固定合成 DIRQL 5 调用已验证的 `HwInitialize`。runner 轮询专用 endpoint，将每个通过字段和 sender 校验的 MSI event 串行交给 `HwInterrupt`，验证 BOOLEAN 返回值及 DIRQL/IRQL/锁栈恢复后才 `SYS_IRQ_ACK`；有序停止时先排空/解绑 IRQ、确保 PCI Bus Master 关闭，再允许 `DriverUnload`，随后撤销 MMIO/workspace。Storport PCI config shim 只有只读 `GetBusData`，guest 没有 PCI config 写入 syscall；总线主控由可信 runner 保持关闭。该通路只在 x86-64 PCI/MSI 后端工作，IRQL 固定合成为 5，不等同真实设备 DIRQL；不支持共享/线程化中断、DPC、并发回调、Storport SRB 队列与完成、scatter/gather 请求，也没有端到端 DMA 或可用存储设备。`StorPortNotification` 目前仅支持 `QueryTickCount`，其他变体故障关闭。尽管 `storahci.sys` 的 24 个静态导入名称现均可解析，shim 语义仍有限；本轮未构建或运行 guest、`.sys`、QEMU 或硬件，因此这只是尚未运行验收的 lifecycle 原型，不能宣称 Windows 存储驱动已兼容。

2026-12-02，Windows shim/context ABI 分别升至 v22/v11，为 Storport SRB 完成路径加入首段状态机：module 只接受 guest RAM 中 `Length=0x58`、`Function=SRB_FUNCTION_EXECUTE_SCSI` 的 x64 `SCSI_REQUEST_BLOCK`，并可启动已验证的 `HwStartIo`，固定以 `DISPATCH_LEVEL` 2 进入；返回 BOOLEAN 经过校验，TRUE 保留唯一 active-SRB 槽，FALSE 只在未通知完成时释放该槽。`StorPortNotification(RequestComplete)` 仅接受与 trusted active-SRB 地址完全相同的 guest 指针、匹配适配器扩展、尚未完成的请求及受支持 IRQL，并要求完整 SRB 范围可读写；重复/越权完成故障关闭。runner/module 有序 quiesce 和卸载会拒绝未完成 SRB。回调 IRQL/返回语义依据 [Microsoft HW_STARTIO](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nc-storport-hw_startio)，完成通知及请求所有权转移依据 [Microsoft StorPortNotification](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportnotification)。该提交尚未由 runner 构造 SRB、启动 `HwStartIo`、接入 `SYS_BLOCK_REGISTER_ENDPOINT`、映射请求数据的 DMA 或向上层传递完成，因此还没有实际存储读写路径；没有编译、guest、驱动或硬件运行验收。

2026-12-02，内核 endpoint-backed block device 的服务线程退出后保留设备槽、关闭旧 endpoint、唤醒排队的发送者/接收者并将服务标记 offline；具备同一 manifest 授权的重启服务只有在设备 ID、sector size 和容量一致时才能重新绑定。块 RPC 在 scheduler lock 下临时持有 endpoint 引用，避免并发重绑定释放仍在使用的 endpoint，关闭旧 endpoint 也让竞态中的旧请求立即失败。此改动只修复内核服务重启生命周期，Windows runner 仍未注册 endpoint 或构造/派发 SRB；未编译或运行驱动。

2026-12-02，Windows `.sys` 打包器可选生成 `block_snapshot` manifest authority（`--block-device-id 2..15`），并在 generated header 中输出其稳定 capability slot；resource 位于原有内存、manager endpoint、PCI 和 MMIO resources 之后，不移动既有 capability index。此项只授予注册 endpoint-backed block device 的 authority；Windows runner 仍未使用该 cap，也没有可用 SRB/DMA 请求路径；未运行打包器或构建。

2026-12-02，Windows shim/context ABI 升至 v23/v12：module 的 `HwStartIo` 入口要求可信 runner 显式提供 request guest DMA range、IOVA 和长度；数据范围必须落在已安装的 guest DMA region、页对齐且不超过 1 MiB，IOVA 必须落在该驱动获批的 DMA address width 内。`StorPortGetScatterGatherList` 只接受当前唯一 active SRB，并校验 SRB 的 `DataBuffer` 与长度后构造一个 x64 SG element；该 list 随请求保持到 `RequestComplete` 被 module 消费后释放。此段还没有 runner 调用，尚无 endpoint 注册、SRB 派发或 DMA 读写；未编译或运行驱动。

2026-12-02，Windows Storport runner 接入首条块 I/O 路径：若 manifest 带有 `--block-device-id` 授权，runner 在 `HwInitialize`/PnP 启动后用 READ CAPACITY(16)，必要时回退 READ CAPACITY(10)，探测扇区几何并注册 endpoint-backed block device。每次最多处理一个同步 SRB；READ/WRITE 使用 16-byte CDB，FLUSH 使用 SYNCHRONIZE CACHE(10)，请求 MemoryObject 仅按方向映射到该 PCI 设备的 IOMMU，guest 仅获得这一请求的 DMA aperture 和一个 SG 元素。`RequestComplete` 后先移除 guest aperture、撤销 IOMMU DMA lease、解除 CPU 映射并撤销转入的 cap，最后才回复块请求；等待超过 10 秒时 runner fail-stop，避免提前释放仍可能被设备访问的页。manager stop 时关闭块 endpoint，runner 退出由内核将服务标记 offline。

该实现仍限于当前 x86-64 PCI/MSI Storport shim、单 in-flight SRB 和一个 SG element；没有 Storport 队列、并发请求、DPC、共享/线程化 IRQ、完整 SCSI 命令集、ATA/NVMe 原生协议或任意 `.sys` 兼容保证。每次 SRB 前只在存在活动 IOMMU lease 时开启 Bus Master；从 `HwStartIo` 开始，回调与完成等待合计最多 10 秒；成功还要求 `SrbStatus`、`ScsiStatus` 和 `DataTransferLength` 与请求一致。完成后先关 Bus Master，再撤销该请求的 DMA lease。READ CAPACITY 探测、真实 miniport、IOMMU 硬件及重启恢复均尚未运行验收；本轮没有构建或运行测试。
2026-12-02，DBT 新增寄存器形式 `RCL`/`RCR`（16/32/64 位；立即数与 CL 计数）解释执行，并允许相应指令使用 66h 选择 16 位操作数。计数按 5/6 位掩码处理，16 位结果再对 17 取模；CF 参与旋转，SF/ZF/AF/PF 保持不变，零有效计数不改寄存器或 flags，OF 仅在掩码计数为 1 时按指令定义更新，其余未定义情形保留旧值。只接受寄存器目标；字节形式、内存目标和 LOCK 前缀仍拒绝。编码与 flags 依据 [Intel SDM RCL/RCR/ROL/ROR](https://cdrdv2-public.intel.com/874240/325462-090-sdm-vol-1-2abcd-3abcd-4.pdf#page=1820)。本轮没有构建或运行 guest 指令。
2026-12-02，DBT 将 `RCL`/`RCR` 扩展到 8 位寄存器目标，接受 `C0 /2,/3`、`D0 /2,/3` 与 `D2 /2,/3` 编码。无 REX 时 ModR/M 的 4..7 选择 AH/CH/DH/BH；存在任意 REX 时选择 SPL/BPL/SIL/DIL，REX.B 选择 R8B..R15B。8 位 count 先按 5 位掩码，再对 9 取模；执行仍由解释器负责，原生块生成器拒绝该 op 后回退。仅新增这两组 byte rotate，其他 byte shifts/rotates 和所有 memory 目标仍拒绝。没有构建或运行 guest 指令。
2026-12-02，修正无数据 SCSI 命令的 Bus Master 启用路径：若设备没有常驻 DMA lease，runner 为单个 SRB 临时映射一个不暴露给 guest 的私有 scratch 页，使 MSI 完成通知仍能在 IOMMU 约束下工作；SRB 完成且 Bus Master 关闭后立即撤销该 lease。存在 miniport 常驻 DMA lease 时继续复用，不额外分配。同步清除初始化日志中“SRB service 尚未实现”的过期描述。静态检查完成；未构建或运行 guest/硬件。
2026-12-02，DBT 为带 `LOCK` 前缀的内存读改写和隐式锁定的内存 `XCHG` 保存原子访问标记，并在执行前验证整个操作范围是可读写 guest RAM；任何与 MMIO/DMA 区间重叠、越界或权限不足的范围都会故障关闭。这样避免把逐字节解释器读写误当成对设备寄存器或并发 DMA 的原子操作。该模型仍是单虚拟 CPU，普通 guest RAM 的 guest/host 并发访问也仍须遵守实例串行化契约；native block compiler 明确拒绝原子标记并回退解释器。x86-64-host 与 AArch64-host 严格对象编译通过；未运行 guest 指令或硬件验收。
2026-12-02，DBT 的统一 MMIO 读写访问器在每次设备寄存器访问前后加入宿主全序屏障：AArch64 使用 `dmb osh`，x86-64 使用 `mfence`。该屏障覆盖解释器普通标量访存及直接使用 MMIO helper 的重复存储路径，避免 AArch64 弱内存序把 guest RAM/ DMA 描述符访问与设备寄存器访问重排。尚未进行设备硬件时序验收。
2026-12-02，Windows NT shim ABI 升至 v24、build-pinned profile 升至 V2、runner context ABI 升至 v13，加入 `KeInitializeDpc`、`KeInsertQueueDpc` 和 `KeRemoveQueueDpc`。guest 的 `KDPC` 只作为可读写 guest 地址标识；回调地址与参数保存在宿主可信的每驱动 DPC 表中，不解析或暴露宿主队列指针。每个 guest 最多登记 32 个 DPC；重复入队返回 FALSE，移除只对尚未开始运行的待执行项返回 TRUE。runner 按 FIFO 串行调度，并在 ISR 返回、IRQ ACK 后以虚拟 `DISPATCH_LEVEL` 执行四参数回调；每次回调使用有界 fuel，卸载前排空队列，若卸载回调又留下 DPC 则拒绝完成卸载。当前不支持 threaded DPC、DPC timer、队列优先级/目标处理器、`KeFlushQueuedDpcs` 或 SMP 并行；这仍是单虚拟 CPU 的受限语义。对象不透明性与队列返回语义依据 [KeInitializeDpc](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-keinitializedpc)、[KeInsertQueueDpc](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-keinsertqueuedpc)、[KeRemoveQueueDpc](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-keremovequeuedpc) 和 [DPC 对象说明](https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/introduction-to-dpc-objects)。x86-64-host 与 AArch64-host 的 runner/shim/module 严格对象编译通过；尚未运行 guest DPC、真实 `.sys` 或硬件中断验收。

2026-12-04，Windows 驱动兼容 runner 增加文件对象退出清理：驱动 manifest 私有 service endpoint 可选择 `DRIVER_ENDPOINT_PRIVATE_GROUP_EXIT_NOTIFY`。scheduler 在受管理应用组退出时异步唤醒 App Manager；它等待进程组静默后由 x86-64/AArch64 driver manager 向启用该标志的活动 runner 发送内核来源的 group-exit 事件。Windows runner 只对匹配该 group 的会话依次分派 `IRP_MJ_CLEANUP`、`IRP_MJ_CLOSE`，然后释放 guest `FILE_OBJECT`。显式 CLOSE 和 orderly stop 也按此顺序处理。endpoint 会合并仍在队列中的同组重复通知，避免重试重复占槽；App Manager 自身队列满时会保留待处理标志，并在取出下一条消息后先处理退出。若驱动 runner 队列满，App Manager 保留退出记录；runner 下一次取走异步消息、释放队列槽时，endpoint 会触发 App Manager 立即重试。2026-12-04 x86-64 与 AArch64 正式构建、内核链接和 Limine 启动路径校验通过，分别校验 35 和 28 个路径；两种架构的 Wayland 应用启动 QEMU 验收也通过：Dock 启动 Clipboard Example 后，Force Quit 断开两个 Wayland 客户端并回收窗口 surface。此运行验收证明桌面应用进程组终止和资源回收路径可工作；兼容 runner 中真实 `.sys` 会话的 `IRP_MJ_CLEANUP`/`IRP_MJ_CLOSE` 调用顺序及队列满重试仍未在 QEMU 或硬件中运行验收。

同日，Windows runner 会话分别记录 `IRP_MJ_CLEANUP` 与 `IRP_MJ_CLOSE` 是否已完成，并缓存 CLOSE 的结果。若 CLEANUP 已返回、而随后 CLOSE 的派发在开始执行前遇到可重试失败，重试不会重复调用 CLEANUP；已完成 CLOSE 后若以后出现可重试的收尾步骤，也不会再次调用回调。当前 guest heap 释放错误仍按 fail-stop 处理。这样显式 CLOSE、进程组退出通知和 orderly stop 共用可恢复的会话状态。x86-64 与 AArch64 runner 严格 freestanding `-Werror` 对象编译通过；未运行真实 `.sys` 会话或故障注入。

同日，Windows runner 为每次 DPC 执行增加 1 秒墙钟截止时间（同时保留 DBT fuel 上限），防止已限指令数的长回调持续占住该驱动的事件循环；一次卸载排空最多 10 秒，且仍受队列遍历上限约束。回调或排空超时均按 fail-stop 中止该 guest，由管理器执行既有恢复策略。这里限制的是兼容 runner 内的 guest 执行与队列排空时间，不是硬实时保证；本轮尚未构建或运行 guest DPC、真实 `.sys`、QEMU 或硬件验收。

同日，Windows x86-64 guest 的 Storport runner 为每个 `HwInterrupt` guest 回调增加 1 秒墙钟截止时间，并保留原 fuel 上限。独立 IRQ 服务使用完整 1 秒窗口；若它处于有界块请求中，则取 ISR 截止时间与块请求总截止时间的较早者，避免 ISR 越过 I/O 请求上限。超时按 runner 既有 fail-stop 路径处理，不确认该 IRQ；此时限不是硬实时保证。x86-64 与 AArch64-host runner 严格 `-Werror` 对象编译通过；未运行真实 `.sys`、QEMU 或硬件 IRQ 验收。

2026-12-04，Linux x86-64 与 AArch64 syscall personality 共用每进程 131072 页（512 MiB）的 `mmap`+`brk` 记账额度。x86-64 现在检查匿名/文件映射、固定映射替换、`brk` 以及 `mremap` 原地扩张；AArch64 的 `mremap` 原地扩张也补上同一额度检查，避免绕过原有 mmap/brk 总限额。额度只涵盖被跟踪的 mmap 与 brk，不等同于全部进程 RSS，且不是全系统总内存配额。x86-64 正式镜像构建和 35 条 Limine 路径校验通过；AArch64 syscall 内核对象编译通过，并与工作区既有内核对象/归档成功链接；未运行真实 Linux ELF 或 QEMU，也未做全量 AArch64 重构建。

同日，Linux `.ko` IRQ runner 对每个 primary 与 threaded callback 分别施加 1 秒墙钟截止时间，同时保留每个 guest callback 的 `2^24` fuel 上限。计时使用 100 Hz 内核时钟；超时会让 runner 按既有 fail-stop 路径退出，当前 IRQ 不会被确认。它限制的是兼容 runner 中的 guest callback，不是硬实时保证；本轮仅做 x86-64 与 AArch64-host runner 严格对象编译，未运行真实 `.ko`、QEMU 或硬件中断验收。

同日，Linux `.ko` 的 `module_init` 和 `module_exit` guest 回调各增加 10 秒墙钟截止时间，并分别保留 `2^24` fuel 上限。超时会先销毁该驱动 guest，再使 runner fail-stop 退出；计时仍以 100 Hz 时钟为粒度，不构成硬实时保证。本轮的 x86-64 与 AArch64-host runner 严格对象编译同时覆盖 IRQ 与生命周期截止路径；未运行真实 `.ko`、QEMU 或设备验收。

2026-12-05，Linux `.ko` runner 将 manifest 的只读 firmware capability 按显式配置的 Linux firmware 名称映射给同步固件 shim。`request_firmware`、`firmware_request_nowarn`、`request_firmware_direct`、`devm_request_firmware` 与 `release_firmware` 使用有界名称查找和有界 guest heap；未知名称返回 `-ENOENT`，没有宿主文件系统回退，异步请求 API 保持未导出。每 runner 限 16 项、固件总量限 64 MiB，单个固件 MemoryObject 上限为 64 MiB，原 capability 只读映射后复制到隔离 guest 私有内存；guest 经只读 direct-map alias 访问固件。较大的 heap 使用 manifest 明确授予的 Memory Broker capability 放在 runner 外部映射内存，避免 runner ELF 静态映像超过进程加载上限；打包器按 guest 映像、暂存区、边界图、guest 固件副本与独立固件 capability 映射总页数拒绝超过 32768 页系统预算的组合，极大的连续固件对象仍可能因物理内存碎片而分配失败。未由 guest 显式释放的 managed 请求在正常卸载后回收。打包器拒绝重复名称/句柄、未规范名称和超过容量的配置。没有真实 Intel/NVIDIA `.ko`、QEMU 或 GPU 固件启动验收，因此不构成 GPU 驱动支持声明。

2026-12-05，Linux PCI runner 接入 `pci_alloc_irq_vectors`、`pci_irq_vector` 与 `pci_free_irq_vectors`。每设备可由内核 Device capability 派生最多 8 个 MSI-X IRQ capability，或一个 MSI capability；MSI-X 优先，若请求允许则可回退至 MSI，最后可回退至打包 manifest 显式提供的单个 INTx IRQ。每个向量拥有独立的私有 endpoint 和合成 Linux IRQ 编号；runner 只在本地保存 IRQ capability，guest 只能用编号注册经过校验的 handler。`request_irq`/`request_threaded_irq` 可逐向量绑定和释放 handler，事件仍由一个 Ring 3 runner 轮询并串行分派；`IRQF_SHARED` 只作独占 MSI/MSI-X 向量的单 handler 兼容标志，IRQ fan-out 与共享 INTx 不支持；`PCI_IRQ_AFFINITY` 现在明确拒绝，不再静默忽略。多向量 free 与 runner teardown 对仍有效的 capability 支持逐步撤销和重试；若父 Device capability 已级联撤销句柄，runner 按失败关闭退出，由内核回收该线程组剩余 capability。若路由启用失败，内核会再尝试屏蔽；屏蔽状态无法验证时永久隔离 IRQ、隔离设备，并由 watchdog 在能力撤权遍历完成后终止整个 owner 线程组，避免从 revoke hook 重入能力树遍历。此项只完成 syscall/ABI 接线及静态代码复核，未运行真实 `.ko`、QEMU、MSI-X 硬件或 Intel/NVIDIA GPU，因此不构成 GPU 驱动支持声明。

2026-12-05，Linux PCI runner 增加 `ioremap_wc` 导入名，复用 capability 范围校验与 DBT MMIO 映射。当前 x86 用户态 MMIO 页表只提供 uncached 类型，因此兼容层采用保守 uncached 映射，而没有声称实现 write combining，也不会错误地把设备内存映射成普通 write-back RAM；代价是 framebuffer 写入性能可能较差。尚未实现 PAT write-combining 映射，也没有真实 GPU 验收。

2026-12-05，PCI MMIO profile 增加 `pci_iomap_wc` 导入名，复用 manifest capability-scoped BAR mapper；仍采用 uncached host mapping，没有实现 PAT write-combining 属性或性能。

2026-12-05，Linux IRQ shim 对独立 MSI/MSI-X 向量接受 `IRQF_SHARED` 兼容标志（要求非空 `dev_id` 和实际 primary handler），包括 `request_threaded_irq(handler, NULL, IRQF_SHARED, ...)`；但一个向量仍只注册一个 handler；IRQ fan-out、共享 INTx 与 affinity 仍未实现，`PCI_IRQ_AFFINITY` 会被拒绝。这样可让采用共享声明、但获分配独立 MSI/MSI-X 向量的驱动继续初始化。多向量 free 先整体预检；单项 capability revoke 中途失败时保留仍有效的 endpoint/IRQ handle 状态供重试。若父 Device capability 已级联撤销句柄，则无法安全复用无 generation 的旧 handle；runner 按失败关闭退出并由内核回收整个线程组 capability。硬件 route 启用失败会再次尝试屏蔽；无法验证屏蔽时永久隔离 IRQ slot、隔离设备 owner，并延后终止到能力撤权遍历返回之后，避免递归遍历 capability roots。若隔离路由仍持续触发，内核在风暴阈值处 fail-stop。`IRQF_SHARED` 的兼容需求参考 [upstream i915 IRQ setup](https://gbmc.googlesource.com/linux/%2B/7c1a9408ce5f34ded5a85db81cf80e0975901685/drivers/gpu/drm/i915/i915_irq.c)。没有真实 `.ko` 或硬件验收。

2026-12-06，Linux `.ko` DBT runner 将单一的 manifest MMIO capability 扩展为每个 runner 最多六个独立的 capability-scoped BAR subrange grant；runner context ABI 升至 v34。每个 grant 显式保存 capability handle、BAR 索引、BAR 相对页偏移、页对齐绝对物理基址和页数，因此大于 16 MiB 的 NVIDIA BAR1 或 Intel/AMD aperture 只授予有界子区间，而不是整个 BAR。`ioremap` 与 `pci_iomap_range`/`pcim_iomap_range` 必须完整落在恰好一个 grant 内，BAR grant 还必须匹配该 BAR 的索引、偏移与绝对基址；完整 BAR 的 `pci_iomap` 只有在一个 grant 覆盖整个 BAR 时才成功，不会静默截断为已授予子区间。`pci_request_region(s)` 只模拟 Linux resource claiming，可按精确设备匹配声明 BAR，但不因此获得映射权限。重复/重叠 grant、重复 capability handle（包括与其他 runner 资源别名）、BAR 区间或物理区间重叠、偏移溢出、部分页越出 grant、跨 grant 映射和未映射 BAR 都失败关闭。现有单个 `--mmio-cap-handle/--mmio-physical-base/--mmio-pages` 以及 offset-zero BAR 形式保持兼容；通用打包器新增可重复的 `--mmio-grant`，其中 BAR 形式可携带 BAR 索引和偏移。NVIDIA 与 i915 打包器均支持 `--bar-offset-pages` 和重复 `--mmio-grant HANDLE:BAR_INDEX:OFFSET_PAGES:BASE:PAGES`，把额外 `mmio_bar` 资源放在 firmware capability 之后的连续槽位，并在 staging 中记录 handle、BAR、偏移、绝对基址和页数；构建脚本校验槽位、BAR、偏移、页数、read/write 权限及资源布局。该切片仍没有新增 GPU 初始化、GSP 固件执行、命令提交、显示或 3D 路径，因此不构成 Intel/NVIDIA 硬件支持声明。未运行构建、模块或硬件验收。

同日，Windows/Linux DBT runner 共用的 Linux `.ko` workqueue 空闲轮询修正：目标 ABI profile 未提供 `struct work_struct`/workqueue CPU 布局时（size=0、data/func offset=`UINT32_MAX`、CPU count=0），这表示该 runner 未开放 workqueue shim，空队列轮询应返回“无待处理 work”，不能在模块 init 成功后把普通 idle 状态当成兼容性故障。任何部分填写或损坏的布局仍拒绝。`scripts/test-linux-work-layout-host.ps1` 覆盖完整缺省、部分字段和损坏结构三种情况，均通过。另以固定 Ubuntu `6.8.0-31-generic` profile 将真实 `libcurve25519.ko` 打包进 Ring 3 DBT runner，并通过 `scripts/run-linux-ko-qemu.ps1 -WaitSeconds 120` 在 OS 的 QEMU 启动镜像中实际运行：串口看到 `M10 driver isolation active` 与 `[user:linux-ko-libcurve25519] driver-compat: guest init completed`，runner 至少保持活动 2 秒且未报 runner 退出；脚本在验收后终止其 QEMU 进程并保留日志。此证据仅覆盖这个精确 Linux 6.8 模块的 `module_init` 与 runner idle/liveness；没有通过该 OS runner 调用 `module_exit`，也没有验证硬件、IRQ/DMA 或任意 `.ko`/内核 ABI 兼容。

2026-12-07，StorAHCI QEMU 失败采集曾按 runner 报告的 CTBA 读取对应 GPA，并将串口与 guest physical dump 保存到 `build/windows-storahci-qemu/ahci-failure-snapshot.txt`。快照中的 CPU alias 与 GPA `0x02140000` 都含有看似有效的 command header/CFIS，但后续检查发现本轮 SCSI INQUIRY 没有进入 `HwStartIo`，也没有产生 SG list、physical mapping 或对应 IRQ。因此，不能把这段共享 DMA 区内容或同期 QEMU AHCI trace 归因于 StorAHCI 的 INQUIRY 请求；它们不足以证明该请求到达 AHCI，也不能定位 command table DMA 问题。Windows `.sys` 存储路径仍未通过块设备注册验收。

2026-12-07，失败快照中的早期 `PxSIG=0xffffffff`/`PxTFD=0x7f` 不是稳定状态；后续 MMIO 读取记录 `PxSIG=0x101`、`PxTFD=0x50`、`PxSSTS=0x113`。但是同期 QEMU trace 的 ATA READ DMA/PACKET 命令尚未与本 runner 的 SCSI 请求建立因果对应，不能用来声称 StorAHCI 驱动已向该磁盘提交 DMA。runner 的 INQUIRY 为 `HwBuildIo=FALSE`，`HwStartIo` 未调用，无 IRQ/SG/physical mapping；响应缓冲区字节因此是未由 miniport 请求路径填充的陈旧数据。后续 READ CAPACITY 返回 `SRB_STATUS_NO_DEVICE`。当前有效阻塞是 runner/Storport 合成请求没有把 INQUIRY 送进 miniport 的 `HwStartIo`，而不是已证实的设备链路或 DMA 故障。

同日，Windows runner 向目标 miniport 发出 `ScsiUnitPoFxPowerInfo`（type 4），按 x64 `STOR_POWER_CONTROL_HEADER` + `STOR_POFX_UNIT_POWER_INFO` 构造参数，`Version=1`、总 `Size=24`、BTL8 地址指针有效，`IdlePowerEnabled=FALSE`。QEMU 中回调返回成功，但此时不注册 PoFx 是预期行为。先前对 StorAHCI RVA `0xF2E5` 的解释已更正：该指令写入 PoFx 设备缓冲区中第一个组件的 `Version=2`，不是 target kind。TRUE 分支的 RVA `0xF470` 调用 Storport 扩展函数 48 注册 PoFx 设备；失败时释放缓冲区并清空 unit 的 PoFx 指针，不会把 target kind 设为 2。若将来开放 idle power，必须实现受校验的 PoFx 服务及对应 PowerActive/PowerSetFState 控制语义，不能伪造成功。参考 [STOR_POFX_DEVICE_V3](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/ns-storport-_stor_pofx_device_v3)、[STOR_POFX_COMPONENT](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/ns-storport-_stor_pofx_component)、[StorPortInitializePoFxPower](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/storport/nf-storport-storportinitializepofxpower)。当前 StorAHCI 的实际阻塞是 INQUIRY 数据无效且没有进入 `HwStartIo`，尚未验证真实 SCSI 数据传输。

Linux `.ko` 方面，本轮静态检查 Ubuntu 6.8.0-31 `e1000.ko`：无模块依赖，有 154 个活动导入；当前源码扫描有 49 个同名 shim 候选，另有 104 个导入无源码 shim 候选（其中 `__fentry__` 还要求明确的 trace-disabled profile）。`__stack_chk_fail`、UBSAN 与 fortify 五个错误处理导入现已走 fail-stop hostcall；新增的 `csum_ipv6_magic` 与 `_find_next_bit` 也能匹配该模块导入，但导入匹配本身不代表模块可加载或运行。未解析数据符号 `devmap_managed_key` 仍没有经过 ABI/layout 验证的导出策略；明显缺失函数 `alloc_etherdev_mqs` 也不是 `kmalloc` 可替代的接口。后续还有 netdev、sk_buff、NAPI、ethtool、定时器及 PCI 电源/资源 API 缺口。现有 QEMU 成功证据仍只覆盖无硬件路径的 `libcurve25519.ko` init/exit；不能宣称真实网卡 `.ko` 或任意 `.ko` 已支持。
2026-12-07 补记：StorAHCI runner/manifest 重新编译打包成功，loadable memory 为 2,611,562 字节。随后通过 `scripts/run-windows-storahci-qemu.ps1 -ReuseBootImage -WaitSeconds 90` 启动隔离 guest；INQUIRY SRB 报 status success、transfer length 36，但 `HwBuildIo=FALSE`、`HwStartIo` 未调用、无 SG/physical mapping/IRQ，且其 DMA 页面清零后仍未形成有效的直接访问设备 INQUIRY 数据（校验值 0）。runner 因此停在 probe stage 12，不再把陈旧/零填充响应当磁盘，也没有尝试 READ CAPACITY 或注册块设备；QEMU 以 `windows-driver-compat: block device probe/registration failed` 退出。验证证明防止了错误登记，不证明 StorAHCI 已可用。
2026-12-07 补记：StorAHCI 静态反汇编确认 kind=0 的标准 INQUIRY 由 `HwBuildIo` 软件完成：`E900 -> 4300 -> 5BC0 -> 5E1A -> 2440 -> 1010`，最终将合成 60-byte 标准响应复制到 SRBEX `DataBuffer` (`SRB+0x40`)，并更新传输长度 (`SRB+0x3C`)；因此该命令不应触发 `HwStartIo`、SG、物理地址映射、IRQ 或 AHCI DMA。本 runner 的 SRBEX 数据区偏移与该二进制实际访问相符。修正探测顺序后（先 `ScsiUnitStart`，再 INQUIRY），QEMU 中清零的响应缓冲区变成 `peripheral type=0`、`AdditionalLength=55`、vendor 全空格、product 字段 NUL，证明 guest 响应复制已写入共享 DMA alias，但 miniport 的单位身份数据不完整；runner 因此仍拒绝注册设备。此次 `ScsiUnitStart` 提交的 ATA FIS opcode 为 `0xEF`（SET FEATURES），没有改变 target kind（仍为 0），不能视为设备识别或容量探测。下一步需定位 StorAHCI 何时设置 target kind 与单位 vendor/product 身份字段，并为真实设备发现路径提供相应 Storport 行为；不应在 runner 中伪造这些字段。参考该次 `build/windows-storahci-qemu/ahci-failure-snapshot.txt` 与本机 `storahci.sys` 的 RVA 静态反汇编。
同日补充一个比 e1000 更小的 Linux 设备驱动候选：Ubuntu 6.8.0-31 `virtio-rng.ko`（无模块依赖、21 个未定义导入）仍需要 `register_virtio_driver`/`unregister_virtio_driver`、virtqueue 提交/回收、`hwrng_register`/`hwrng_unregister` 及完成等待等运行时；这些接口在本 OS 兼容 shim 中缺失。当前 VirtIO GPU/音频是各自独立的 Ring 3 PCI 驱动，没有共享 VirtIO bus/device/virtqueue 服务，因此不能拿它们冒充 Linux virtio 总线 ABI。`virtio-rng` 与 e1000 一样，需要先实现并验证真实框架语义，不适合用返回成功的空 shim 冒进。

2026-12-07 最新 StorAHCI 追踪：本机 `storahci.sys` 的 `HwInitialize`、`ScsiUnitStart` 和初始化 MSI 已通过；后续有效 REPORT LUNS SRB 进入 `HwBuildIo`。静态反汇编表明 kind=0 接受该控制请求，但它不会启动 ATA IDENTIFY，也不会填充 target kind/型号字段，因此不能把 REPORT LUNS 的成功当作磁盘发现。QEMU 中与本轮能因果对应的 AHCI 命令仍只有 UnitStart 的 ATA `SET FEATURES (0xEF)`，其 MSI 已送达；当前失败快照随后记录 IOMMU requester `0x0200` 对页地址 0 的 reason 6 fault，内核隔离设备并终止 runner。现有快照没有包含 fault 前后的 BuildIo 返回值、StartIo 入口或 PRDT，尚不能确定零地址 DMA 的具体来源，也未证明 REPORT LUNS 发出了 ATA DMA。StorAHCI QEMU 脚本的超时信息已改为报告真实阶段（初始化、HwInitialize 后块发现、或块注册后），避免把初始化后的阻塞错误地写成 HwInitialize 超时。当前没有块设备注册成功，也不构成完整 `.sys` 或任意驱动支持。

更正（2026-12-07，当时的状态）：后续反汇编追踪确认，REPORT LUNS 的 kind=0 路径会建立状态 0x101 的内部操作并挂接 RVA 0x10480 完成回调；真正 ATA 命令应由后续 HwStartIo 队列路径发出。因此上一段“REPORT LUNS 不启动 IDENTIFY”的说法不准确。当时的 trace 尚未证实对应 HwStartIo/ATA IDENTIFY 已运行。后续 120 秒 QEMU 追踪已证明 ATA IDENTIFY、MSI、中断和 Storport DPC 确实运行；当前阻塞转为该 DPC/helper 路径未发出 SRB 完成通知，详见 [Windows 驱动集成追踪](windows-driver-reimpl-integration.md#storahci-post-identify-callback-trace-2026-12-07)。因此该旧快照中的零地址 IOMMU fault 不能再当作最新失败原因，也仍未定位到具体 CLB/CTBA/PRDT 来源。
2026-12-07 Linux e1000 固定 profile 扩展：对 Ubuntu `6.8.0-31-generic` 的固定 generic/common header 包，用 LLVM 编译两个布局探针并从对象符号大小读取 `net_device`、`device`、`kobject`、TX/RX queue、NAPI、`work_struct` 和 `struct page` 的尺寸/偏移；验证同时绑定 exact `.config`、`Module.symvers`、原始 `e1000.ko` 与头文件包 SHA-256。profile SHA-256 为 `d492e6384e7b927aaea935d595dbe109d7874a2576b149bdc2b2875cfc2c4671`，仍标记 `layout_metadata_only` 且 `e1000_binding_supported=false`；C bitfield `net_device.reg_state` 与 `kobject.state_initialized` 没有伪造偏移。固定布局还为 `work_struct` 测得 `{size:32,data:0,func:24}`，为 `struct page` 测得 `{size:64,flags:0,mapcount:48,refcount:52}`。基于已校验 profile，真实 Ubuntu e1000 模块通过打包器并生成包含 155 个符号 CRC 的 Ring 3 runner；静态预检没有发现硬 blocker，但 154 个活动导入中仍有 91 个没有可见 shim/数据布局候选、50 个需要核对条件 profile，报告要求人工解析。runner 尚未在 QEMU 或真实 NIC 上初始化、绑定、收发；生成成功不表示网卡驱动已可用。
2026-12-07 StorAHCI 后续修正：最新 stage 7/8 trace 证实 REPORT LUNS 的 `RequestComplete` 已被 module 消费（completion=0），随后 runner 在 stage 8 返回 reason 20。根因是完成消费会清零 request-context 中的扩展 DMA IOVA/长度，而 runner 之后仍从该 context 读取这两个值做 CPU 同步。runner 现保存请求扩展 IOVA 的局部副本，并在同步前验证 DMA object、device capability、CPU/DMA mapping、页数与范围；这保留原 DMA lease 和同步顺序。修复已通过 x86_64/AArch64 host 编译与 `git diff --check`；完整镜像重建完成后将复跑 QEMU，尚无修复后运行结果。

2026-12-07 最新修复后 QEMU 追踪：REPORT LUNS 已完成，StorAHCI 的 36-byte 标准 INQUIRY 响应也已复制到共享 DMA 区；状态成功、SCSI 状态 0、transfer length=36，响应为 `00 00 00 02 37 00 00 02 51 45 4D 55 20 20 20 20 48 41 52 44 44 49 53 4B 00 20 20 20 20 20 20 20 32 2E 35 2B`。固定宽度产品字段的 offset 24 为 NUL；verifier 仍按 ASCII 字段拒绝该身份，停在 probe stage 13，没有注册块设备。后续 guest write trace 与返回地址映射证明所有响应写来自 StorAHCI 的 memmove helper：helper 源是 miniport 自己的本地 60-byte INQUIRY 缓冲区，该缓冲区先由 guest 清零，再在 RVA `0x1D720` 构造，所以 offset 24 的 NUL 是 miniport 构造的数据，不是 DMA 同步/runner ABI 的预置残留。尚需对照构造完成时的本地缓冲区与 target identity 字段，找出空值来源；不能通过放宽校验或 runner 填充名称绕过。新日志为 `build/windows-storahci-qemu/return-address.log`。因此 Windows `.sys` 进展仍是单一驱动的部分 QEMU 路径，不是完整 StorAHCI 块 I/O，更不是任意 `.sys` 兼容。

身份字段后续追踪证实 miniport 读取的 target source 是 `QEMU HARDDISK\0`；NUL 恰好是 8 字节 ATA product 字符串的终止符，miniport 把它复制进 16 字节 SCSI Product Identification 字段。为兼容这一真实 Windows 驱动响应，runner 现按 Linux SCSI 扫描器 [`scsi_sanitize_inquiry_string`](https://code.googlesource.com/linux/torvalds/linux/%2B/c9049984f0e470af865c497c7f785fe895e5da9c/drivers/scsi/scsi_scan.c) 规则解释固定宽度字段：允许可打印 ASCII 前缀后的 NUL 作为字符串终止符，并将后续字节视为空格；NUL 前的非法控制/非 ASCII 字节仍拒绝。改动后 QEMU 块注册/读路径验收待完成；当前不声称 StorAHCI 已可用。

verifier 改动后的 StorAHCI QEMU 结果：识别到 Product Identification offset 24 的 NUL terminator 后校验通过；REPORT LUNS、INQUIRY 和 READ CAPACITY(16) 均返回成功，READ CAPACITY 传回 32 字节，随后 Storport block endpoint 注册且 request service 启动。尚未对注册端点提交 READ(16) 数据 SRB，因此只能证明枚举/容量探测和端点创建，不证明块读写已可用。

StorAHCI 测试 profile 现有内核测试线程会在端点注册前每秒睡眠，避免早先忙 `sched_yield` 轮询扰乱 miniport 初始化；重新构建后 `HwInitialize`、INQUIRY、READ CAPACITY 与 endpoint 注册再次通过。测试线程随后真实调用 `block_device_read(device=2,lba=2,count=1)`，但 ext2 magic 检查失败；目前串口尚未记录对应的 READ(16) SRB completion，阻塞在 endpoint request IPC/数据路径的具体层仍待诊断。不能把 endpoint 注册当作块读成功。

2026-12-08 StorAHCI READ(16) 首次端到端通过：runner 在建立 `DMA_DEVICE_WRITE` lease 前先撤掉请求对象的可写 CPU 映射，lease 建立后只恢复同组只读 alias；DBT guest DMA aperture 对 `SRB_FLAGS_DATA_IN` 只授予读权限，并按 WDK `srb.h`（Flags offset `0x0C`、DATA_IN=`0x40`、DATA_OUT=`0x80`）分别校验 SRB 方向。内核 DMA lease invariant 未放宽。StorAHCI 专用 QEMU profile 对 block device 2 的 LBA 2 发出 CDB `0x88`，完成状态为 SRB success、SCSI status 0、transfer length 512；block RPC 返回成功，内核收到 bytes 56..57=`53 EF`（ext2 magic `0xEF53`）。日志 `build/qemu-x86-windows-storahci.log` 含 `windows StorAHCI block SRB result = 0`、`sector 2 read rc=0` 与 `READ(16) sector 2 ext2 magic PASS`；QEMU 脚本等到该 PASS marker 后退出，QEMU 已停止。成功路径按 guest aperture remove → `SYS_DMA_UNMAP` → `SYS_MEMOBJ_UNMAP` → revoke request capability → endpoint reply 清理；kernel read 成功及 magic 校验证明本轮 cleanup 和回复完成。超时/负 completion 路径仍 fail-stop runner，避免设备可能仍 DMA 时释放 backing；须由 runner group/device teardown 撤销资源。此项只验证当前 StorAHCI x86-64/QEMU 单命令路径，不代表写入、任意设备或任意 `.sys` 兼容。

2026-12-07 e1000 的 Ubuntu `6.8.0-31-generic` QEMU runner 已实际启动，但 `driver_compat_linux_module_load` 返回错误，runner 记录 `module rejected`、退出码 4；因此 `.ko` 尚未进入 `module_init`，也未绑定到模拟网卡或进行收发。首次精确诊断给出缺少已实现 shim 的导入 `netdev_err`；尚未确认它之后还有哪些加载/初始化阻塞。串口证据：`build/e1000-qemu/os-qemu/serial.log`。已启动针对该导入和重现 harness 的修复工作，不能把已打包/已启动误报为 e1000 可运行。

同日 e1000 加载器诊断推进：`netdev_err`、`netdev_info`、`netdev_warn` 已作为仅诊断用途的日志接口解析；本 OS 还没有 Linux 内核日志级别/设备日志 sink，当前明确丢弃这些 variadic 日志且不解引用 guest 参数。下一轮同镜像加载推进到下一个缺失导入 `cancel_delayed_work_sync`，仍未进入模块 init。反汇编跟踪确认它位于 `e1000_down_and_stop`/`e1000_remove` 清理链，`ndo_stop` 的 `e1000_close` 会进入该路径，因此它不是可忽略的未调用导入；Ubuntu 目标 profile 目前仅测得 `work_struct`，没有 `delayed_work`、`timer_list` 布局或定时器语义。必须先实现精确 ABI 与同步取消生命周期，不能用空成功返回替代。QEMU 源 harness 已补入 1024-page memory broker manifest 资源，越过此前 runner exit 17 的资源配置失败并实际到达模块加载阶段。

同日测量 Ubuntu 6.8.0-31 `delayed_work` 与 `timer_list`：经 SHA 校验的目标 headers 包编译布局探针得到 `sizeof(delayed_work)=88`（`work@0`,`timer@32`）以及 `sizeof(timer_list)=40`（`entry@0`,`expires@16`,`function@24`,`flags@32`）。此布局测量尚未并入已绑定校验的 profile，也未实现 Linux timer queue、延迟 work 调度和同步取消，故 `cancel_delayed_work_sync` 仍须拒绝，e1000 还不能加载。

后续 e1000 workqueue 开发已把该 Ubuntu delayed-work/timer/hlist 布局纳入固定 profile，增加了有界 guest timer list、延迟 work 排队/改期/取消和每次 runner step 的到期处理；`WORK_CPU_UNBOUND=8192` 明确按单一串行 guest executor 处理。QEMU 最初又被 `_raw_spin_lock_irqsave` profile gate 拦住；启用经核对的 qspinlock ABI profile 后，加载器前进到 `dma_unmap_page_attrs`。该 API 在通用 shim 中已有映射校验和撤权/copyback handler，但 e1000 QEMU manifest 尚无对应 PCI-device/DMA broker capability，所以本 runner 构建刻意不导出它；模块还没进入 `module_init`。这既不是 shim 符号缺代码，也不能靠补一个成功返回解决：下一步要给 e1000 配上真实 PCI BDF/BAR、IOMMU requester 和 DMA lease/profile，再验证映射与撤销；timer 路径本身也仍缺针对性 host 行为测试。

2026-12-08 延迟 work 的 host 行为测试已新增并通过：覆盖精确目标结构与 timer flags/callback、1-jiffy deadline 前不触发/到期转 work queue、重复排队、改期、零延迟转换、延迟与 pending work 取消，以及正在执行的 self-cancel 失败关闭；`jiffies` 现在按目标 `INITIAL_JIFFIES=4294667296` 与 host monotonic ticks 动态更新。延迟 timer 的测试和 AArch64 runner 编译通过，但 e1000 QEMU 仍在有真实引用的 `dma_unmap_page_attrs` 导入处失败关闭；该 profile/manifest 尚未授予 PCI BAR 与 DMA broker，因此没有 `.ko` init 或 NIC I/O 证据。

2026-12-08 delayed-work 进展校正：shim profile 现在只接受经目标 header 编译探针确认的 exact 6.8.0-31 布局（32-byte `work_struct`、88-byte `delayed_work`、40-byte `timer_list`、16-byte `hlist_node`、HZ=1000、WORK_CPU_UNBOUND=8192）；每 guest 的有界 hlist 跟踪实际 timer 节点，queue/mod/cancel 与到期转换共用串行 work-item 表。宿主在每条 guest 指令前按单调时钟更新到期状态；Linux 1-jiffy 延迟向上换算到本 OS 的 100 Hz tick（最短 10 ms），因此不会提前触发。导入的 `jiffies` 使用专门的只读数据槽，由 runner 在进入 guest 前以宿主权限更新；guest 仍不能写该槽。Host 验证覆盖 exact profile 接受与字段偏移漂移拒绝，并通过 Linux work-layout 与 DBT 两组测试；尚未有 queue/cancel/mod 的端到端行为测试。当前源 harness 重新构建成功并复现模块加载首拒绝为 `dma_unmap_page_attrs`、runner exit 4；该符号确实调用现有 DMA unmap/copyback/lease-revoke handler，但当前 manifest 只有 1024-page guest-memory broker，没有 PCI DMA capability、DMA broker 或 struct-page layout，因此不启用此导入。`.ko` 尚未进入 init，也没有 NIC I/O 验收。

随后增加 `scripts/test-linux-delayed-work-host.ps1`，通过 DBT hostcalls 实际验证 `init_timer_key`、`queue_delayed_work_on`、`mod_delayed_work_on` 与 `cancel_delayed_work_sync`：one-jiffy timer 在 deadline 前仍为延迟状态，deadline 到达后转成 pending；重复 queue 返回 false；重新设长/短 deadline、零延迟转 pending、到期前取消、到期后取消及运行中同步自取消 fail-closed 均通过。测试中修正了 timer flags 的 32-bit 读取和 work FIFO 初始序号。`jiffies` slot 现在每条 guest step 从 OS 单调 tick 动态换算为目标 HZ，并从 `INITIAL_JIFFIES=4294667296` 起算，保留 unsigned wrap；guest 只读。x86 host 测试、DBT host 测试和 AArch64 runner 打包编译通过。QEMU 的最新实际解析仍停在 `dma_unmap_page_attrs`；尚未实际观测 guest 中的 jiffies 递增，因为模块未能加载到 init。

2026-12-08 e1000 DMA 授权与 PCIe 拓扑复验：QEMU monitor 确认原始 e1000 位于 bus 0，内核按 `pci_requester_dma_isolation_ready()` 对 bus-0 requester 明确 fail closed，因此没有放宽隔离校验。源码 harness 现把 e1000 放到 QEMU PCIe root port 后；monitor 复验实际拓扑为 root port `00:02.0`、e1000 `01:00.0`（8086:100e），BAR0=`0x81000000..0x8101ffff`。manifest 明确授予该 BDF 的 read/write/DMA、BAR0 的 32 页 MMIO 与 1024 页 broker；runner profile 同时绑定 Ubuntu 6.8.0-31 PCI BTF/header layout、DMA capability、`struct page` 与 MMIO grant。QEMU 已接受 DMA isolation capability 与 BAR0 grant，loader 越过 `dma_unmap_page_attrs`，当前首个真实拒绝导入为 `napi_consume_skb`，runner exit 4；模块仍未进入 `module_init`，也没有网卡 probe、注册或收发证据。`napi_consume_skb` 承担 skb 引用计数及缓冲区释放，不能用空 shim 代替；仍需实现并验证精确 skb 分配/所有权/释放 ABI 后，才能继续追踪加载器与 probe。

2026-12-08 e1000 Linux `.ko` 运行追踪更新：Ubuntu `6.8.0-31-generic` header/layout profile SHA-256=`2d442b193153ea4972811c98291be6cc1e7dc2a7f479be29e6fa97ec18fecd06`（源文件 `config/linux-e1000-netdev-layout-ubuntu-6.8.0-31-generic.json`）。该 profile 将 NAPI 关键布局固定为 `napi_struct=400`、`state@16`、`defer_hard_irqs_count@28`、`gro_bitmask@32`、`list_owner@52`、`dev@56`、`skb@256`、`rx_list@264`、`rx_count@280`；`net_device` 的 `gro_flush_timeout@232`、`napi_defer_hard_irqs@240`，并记录 Ubuntu 6.8 NAPI 状态掩码。

精确 shim 增补 `netif_schedule_queue`/`netif_tx_wake_queue` 的有界 qdisc 状态与去重队列、受限 `napi_complete_done` 和 allocator-owned 线性 skb 的 `skb_put`。`skb_put` 只对 runner 跟踪且元数据、线性范围和 `skb_shared_info` 均通过校验的缓冲区扩展 `tail/len` 并返回原 tail；越界、非线性、非空 GRO/list、missed NAPI 重排及不支持的外部 skb 所有权都失败关闭。DMA sync 导入也接入现有 device/IOVA/方向/范围能力检查：streaming map 从 device-owned 开始，CPU/device sync 在 guest 与设备可见 backing 之间按方向同步内存并转换 owner；重复同方向同步不重拷贝，coherent mapping 目前不接受 streaming sync API，撤映射只在设备仍拥有 FROM/BIDIRECTIONAL 缓冲时 copyback。

宿主 DBT 行为测试通过，涵盖 qdisc scheduling/XOFF/wake、受限 NAPI completion 及 RX `skb_put(128)` 的 headroom、tail、length 和 packet bytes。最新新鲜 QEMU 串口时间 `2026-12-08 03:33:48`（`build/e1000-qemu/os-qemu/serial.log`）已越过上述导入，首个真实加载拒绝为 `unregister_netdev`，runner exit 4；因此该模块仍未进入 `module_init`，没有成功 probe、netdev 注册、IRQ/DMA 收发或 NIC 网络服务证据。`napi_build_skb` 建立的外部 RX page ownership 和 Linux netdev 注册/注销生命周期仍未实现；本次结果只表示加载器追踪推进到下一个缺口，不表示可用的 `.ko` 驱动支持。
2026-12-08 Windows Storport/VT-d 修复与隔离写入验收：Intel VT-d 的 ECAP.IRO 指向 IVA/IOTLB 寄存器对的基址；IOTLB_REG 位于基址 +0x8。此前寄存器失效写入/轮询错误地访问 IVA 地址，可能遗留相同 IOVA 的旧设备 TLB 权限。内核现保留 IRO 基址用于 IVA，并对 IOTLB_REG 的 +0x8 地址写入和等待 IVT 清除，且检查寄存器窗口边界。独立 QEMU StorAHCI profile 重新构建后运行原始 Windows 11 storahci.sys：日志观察到 IOTLB 命令写入 0xf8，DMA READ 路径权限为设备写，DMA WRITE 路径权限为设备读且映射/刷新成功；miniport 完成真实 WRITE(16) 到 LBA 4095（512 字节，QEMU NCQ/backend 写成功），随后真实 READ(16) 回读并通过固定 pattern 比较。此前的 READ(16) sector 2 ext2 magic 53 EF 也在同一运行中通过。脚本显式要求成功 marker、正常 QEMU 退出和原镜像哈希保持不变；原始 build/ext2-demo.img SHA-256 仍为 D8E6DECA9756F77AA9ACE32BEF3FDBC6A5EA1AA629E1EA9C9AC6AA6B5DE0F1CB。可写测试只落在独立副本 build/windows-storahci-qemu/storahci-write-test-20261208-084136.img，该验证证明当前 QEMU StorAHCI profile 的受限 I/O 路径，不代表任意 .sys、真实主机硬件或所有 VT-d 实现均兼容。详细串口与 QEMU trace：build/qemu-x86-windows-storahci.log、build/windows-storahci-qemu/ahci-trace.log。

2026-12-08 e1000 最新新鲜 runner（SHA-256 `6FC84B5D2A7D587FC2A8138C75E548080F390EE00D9FE0F7797B6231A95C7BA2`）已通过 `___pskb_trim` 的符号解析；该 shim 仅实现匹配 Ubuntu 6.8 e1000 jumbo-RX 中删去最后分片末尾 4 字节 FCS 的路径，并要求 skb、DMA 方向/解除映射及每个 page-frag 所有权均通过校验。Linux delayed-work host suite 加入了该分片裁剪正向用例和无效状态拒绝用例，最新执行通过。QEMU 随后在 `napi_schedule_prep` 导入处 fail-closed，runner exit 4；串口 `build/e1000-qemu/os-qemu/serial.log`。因此 `.ko` 仍未进入 `module_init`，也未验证 NAPI 中断调度或网卡收发。`napi_schedule_prep`、`netif_napi_add_weight` 和 `alloc_etherdev_mqs` 的目标 ABI/调用点已测量，runner 侧 NAPI 与 `net_device` 生命周期尚在实现；不能把这次导入推进描述为真实网卡驱动已启动。

同日后续 fresh QEMU runner（构建时间 17:04:50，SHA-256 `1141498A0A40FA1ABEF1EFDE607E6FEA2673C000A92173A0A6683822F175B942`）与 17:05:32 串口日志已越过 `napi_schedule_prep`，新的当前阻塞是 `__napi_schedule`（`linux-ko import rejected`，runner exit 4）。配套 Linux host 套件当前 41 个用例通过，包含精确 e1000 net_device owner、NAPI 初始化/调度状态和此前 FCS fragment trim；QEMU 仍未证明模块初始化成功、`register_netdev` 完成或网卡收发。下一步实现受限的 NAPI poll scheduling 并按 fresh QEMU 结果继续处理导入/运行边界。

17:13 后续 runner（SHA-256 `263B8B6DBE385E800BC081117214E75697BAF842B66C7358ACE201D7EAAE1901`）已加入受限 `__napi_schedule` 队列、IRQ 返回后串行 poll callback、full-budget requeue 和 stop drain；对应 host 场景通过。fresh QEMU 在 `disable_hardirq` 导入处 fail-closed（serial 17:13:36，runner exit 4），仍未进入模块初始化。精确反汇编将该导入定位到 e1000 的 `e1000_netpoll`：它读取 PCI IRQ，调用 `disable_hardirq`，未被处理时再调用同样尚未实现的 `enable_irq`。这两个 IRQ 屏蔽接口需要配对的状态语义；不能用空成功返回替代。


2026-12-08 17:25 e1000 fresh-run checkpoint: runner ELF `build/e1000-qemu/e1000-os-runner.elf` SHA-256=`6FA184503E98B5D4BB67B7768850F3B722EBA16BC1FC6279FEEDF180ED53B2D9`; embedded Ubuntu `6.8.0-31` e1000 module SHA-256=`15B2F6816E6DE7FE9B6061235D24522807A202101ECB3C4DEC191DE06E648F1C`. Fresh serial `build/e1000-qemu/os-qemu/serial.log` (17:25:07) advanced past `__folio_put`; the loader now fails closed on undefined kernel data import `random_kmalloc_seed`, runner exit 4. `__put_devmap_managed_page_refs` remains unsupported on invocation because this synthetic runner has no dev_pagemap/device-page ownership; ordinary tracked order-0 RAM is handled by `__folio_put` and has host coverage. The module still has not entered `module_init`; no probe, registration, or NIC I/O is evidenced.

Pinned target config confirms `CONFIG_RANDOM_KMALLOC_CACHES=y`. Ubuntu's Linux 6.8 ABI defines `random_kmalloc_seed` as `unsigned long __ro_after_init`, initialized from `get_random_u64()` while constructing kmalloc caches. The three e1000 relocations at `.text+0x4965`, `0x4ede`, and `0x14537` feed the seed into the callsite hash used to select a randomized kmalloc cache partition; the resulting cache pointer is passed to `kmalloc_trace`. This is allocator hardening behavior, not a disposable constant. Do not resolve it to zero or another fixed seed. Next implementation boundary: source the value from this OS's CSPRNG per runner/load and provide a profile-pinned synthetic cache table plus exact `kmalloc_trace` allocation validation, or keep loading fail-closed until that allocator contract exists. Linux 6.8 source references: [`slab_common.c`](https://github.com/torvalds/linux/blob/v6.8/mm/slab_common.c) and [`slab.h`](https://github.com/torvalds/linux/blob/v6.8/include/linux/slab.h).

2026-12-08 18:01 fresh e1000 loader checkpoint: runner ELF SHA-256=`B4DE263AFAF31313A63CDBA56986CCBB0C1EA1A510C27560830E838C93FB1FB0`; serial `build/e1000-qemu/os-qemu/serial.log` timestamp `18:01:02`. The runner now resolves the pinned module's randomized slab imports using a per-runner `SYS_RANDOM_BYTES` seed, a guest read-only synthetic kmalloc cache-token table, and exact `kmalloc_trace` tuple checks; profile-pinned `__kmalloc` accepts only the measured flag subset and tracked allocations. The next loader rejection is `synchronize_irq` (runner exit 4). `dev_addr_mod` is also resolved through a narrow Ubuntu 6.8 singleton address-list model: `netdev_hw_addr` is a tracked allocation with a black RB root and one list node; only e1000's `(offset=0,len=6)` call is accepted, and the handler mirrors address bytes into `dev_addr_shadow`. Exact header probe/profile values are anchored in the validator (canonical layout hash `851178fe364f170dfa572c190b828e6cc8c8ae60e6005ffba958b90f7a1076af`; complete JSON SHA-256 `1d844b9d842733e554760c5e80dccd98c77aa7a638b8978e7cba4cde9e7e56e5`). Linux delayed-work host suite passes including positive address update, invalid offset, shadow/tree invariants and kmalloc token/exhaustion cases. This remains ELF import preflight: the e1000 module has not entered `module_init`, registered a NIC, or transferred network packets.


2026-12-08 18:12 fresh e1000 QEMU checkpoint: runner ELF SHA-256=2435DAA7D550D9ECF8A07B1D5168FFD1F5ECDD4276C764C113D6FA1135A77190; serial build/e1000-qemu/os-qemu/serial.log timestamp 18:12:21. The pinned Ubuntu 6.8 e1000 import pass now resolves vzalloc/vfree using only the measured 10,240-byte TX and 4,096-byte RX metadata allocations. Each allocation is zeroed, page-rounded, placed in a separate guest VMALLOC interval with a guard page, recorded against the active netdev owner, and freed only by exact alias; the host suite passes exact-size, zeroing, range, unsupported-size, vfree, and double-free cases. QEMU advances to the next fail-closed import, napi_enable (runner exit 4). No module_init, successful probe, netdev registration, IRQ/DMA operation, or packet I/O has occurred. This is progress in one pinned module's import preflight, not general .ko support.


2026-12-08 18:17 fresh e1000 QEMU checkpoint: runner ELF SHA-256=16BD7B6F99C886581313A912261D93C1CE250327DCCC9663D799B1AEF484E3E7; serial build/e1000-qemu/os-qemu/serial.log timestamp 18:17:49. Profile-pinned napi_enable/napi_disable now enforce the measured NAPI state transitions (25→16 and 16→25), unique registered netdev/NAPI ownership, weight, list links, idle poll queue, and no active IRQ dispatch; host suite passes both valid transitions and invalid-state cases. Fresh QEMU passes these imports and now stops at netif_device_attach (runner exit 4). This remains pre-module_init: no successful e1000 initialization, probe, registration, or packet I/O has been demonstrated.


2026-12-08 Windows .sys host-side correctness fix: IoDeleteDevice now checks that its target is an exact IoCreateDevice-tagged heap allocation with at least the profile's DEVICE_OBJECT size, and preflights the device-chain link for write access before freeing/unlinking. A forged/staged device object is rejected without changing DRIVER_OBJECT.DeviceObject; regression coverage is in 	ests/windows_device_stack_host_test.c. The Windows host suites passed. This hardens one shim refusal path; it adds no new driver callback or QEMU compatibility evidence. stornvme.sys remains blocked at StorPortInitialize because its reported feature bits require unmodeled MFND/SRB and teardown behavior.


2026-12-08 18:23 fresh e1000 QEMU checkpoint: runner ELF SHA-256=267BCFCD893D2662243EB392D938CBB9625D7E1130E4B9906C059DDE9D9A701C; serial timestamp 18:23:22. Added exact netif_device_attach semantics for the pinned Ubuntu 6.8 net_device.state@352: on the one registered netdev, set PRESENT idempotently when stopped; reject a detached device with START set because TX queue wake/watchdog behavior is not modeled. Host coverage passes the attach, idempotence, and unsupported running-device cases. Fresh QEMU now rejects the next import, pci_enable_wake (runner exit 4). The module has still not reached module_init; this is import-preflight progress only.


2026-12-08 Windows .sys host-side IRQL contract fix: IoGetAttachedDeviceReference and ObfDereferenceObject now reject calls above DISPATCH_LEVEL, before changing the tracked device reference ledger. Regression cases cover PASSIVE/DISPATCH success and above-DISPATCH rejection with unchanged ledger; the Windows host suite passed. This enforces the modeled API contract and has no new QEMU driver-path evidence.


2026-12-08 18:28 fresh e1000 QEMU checkpoint: runner ELF SHA-256=27C2C79D5F673FE5B8786814DDE8F9F668A7A5F2DE25AEB20F43D2D91EC2985B; serial timestamp 18:28:30. The pinned pci_enable_wake shim accepts only the exact bound PCI device, D3hot/D3cold, enable=false, and runner wakeup-prepared=false; it rejects enable=true, other states, wrong devices, or pre-prepared wake state. Host suite passes the bounded cases. QEMU advances to pci_save_state and stops there (exit 4); module initialization has not started.


2026-12-08 18:32 fresh e1000 QEMU checkpoint: runner ELF SHA-256=CBFF5C4D2637DE0DD0A2C26F1626346590F1C5DE498D98CF4A735C5D416D3A84; serial timestamp 18:32:27. pci_save_state is now profile-bound to the exact assigned PCI device and snapshots the 16 standard configuration DWORDs through the device-capability config-read syscall; read failure reports -EIO without replacing the previous snapshot. Host cases pass. Optional PCIe/PCI-X/LTR/AER state and generic suspend/restore are not implemented. QEMU advances to device_set_wakeup_enable (exit 4). A bounded shim has host coverage now: only the embedded device in the exact PCI object and enable=false is accepted; enable=true returns -EOPNOTSUPP; fresh QEMU confirmation is pending.


2026-12-08 18:35 fresh e1000 QEMU checkpoint: runner ELF SHA-256=4218C56E15B38FCE95D2CAD28FB63F6D5612BF4A78AECDED0E621E7605F20F99; serial timestamp 18:35:16. device_set_wakeup_enable now accepts only the pinned PCI device's embedded device object and enable=false; enabling wake returns -EOPNOTSUPP, because wake-on-LAN/system wake is not modeled. Host suite passes. The e1000 object has one pci_save_state call at probe and no pci_restore_state import; that shim remains a single-call-site runner-private snapshot, not a general Linux PM implementation. Fresh QEMU advances to netif_carrier_off (exit 4), still before module_init.


2026-12-08 18:52 fresh e1000 QEMU checkpoint: runner ELF SHA-256=456660719895583859839C8128196D5865A2B23C358C8ED239053154D39E2279; serial timestamp 18:52:23. The profile now measures Linux carrier counters (carrier_up_count@752, carrier_down_count@756). Added the existing reserved SYS_NETDEV_SET_LINK_STATE=99 path: it requires the caller's Device and Endpoint capabilities and matching owner group, then queues a coalesced lwIP link-state callback; teardown/inactive endpoints reject changes. netif_carrier_off changes the pinned NOCARRIER bit and increments the down counter only after the endpoint accepts the state change, with host coverage for transition, idempotence, and rejection. Fresh QEMU resolves this import and rejects the next import pcpu_hot (exit 4). The handler has not run; the module remains before module_init.


2026-12-08 Linux ELF loader weak-import semantics: an explicit DRIVER_COMPAT_ELF64_RESOLVE_ABSENT result now allows weak undefined symbols to resolve as zero for R_X86_64_64, R_X86_64_32, R_X86_64_32S, GOTPCREL, GOTPCRELX, and REX_GOTPCRELX; strong unresolved and any negative/denied result remain rejected. Weak PC32, PLT32, and PC64 are still rejected because the offline loader lacks the final guest base for their relocation values. scripts/test-linux-weak-import-loader.ps1 passes its synthetic ET_REL cases. Runtime integration is pending: the packaged Module.symvers set is allowlist-filtered, so a profile miss cannot safely prove a symbol is absent from the target kernel.


2026-12-08 e1000 compatibility scope audit: the pinned Ubuntu 6.8.0-31-generic e1000.ko is 365,801 bytes and its audited object has 154 active imports; the fresh runner currently fails preflight at pcpu_hot, before any driver callback. pcpu_hot has two exact PC32 relocations in e1000_down (.text+0x7202, .text+0x720d) that use GS-relative preempt_count@8 and cpu_number@12 from the pinned 64-byte pcpu_hot layout. A constrained local GS/per-CPU instance is needed; a constant/host pointer is not equivalent. After import resolution, the probe needs exact PCI match and resource unwind. Bringing the NIC online additionally requires a network admin-up path invoking ndo_open, then DMA ring ownership, IRQ/NAPI, skb/GRO, packet service, and teardown. Existing netdev endpoint registration by itself does not start e1000_open. Artifacts: build/e1000-import-audit-pinned.txt, build/e1000-driver-disasm.txt, build/e1000-ubuntu-6.8.0-31.ko. No real .ko initialization or packet I/O is yet proven.


2026-12-08 19:00 fresh e1000 QEMU checkpoint: runner ELF SHA-256=36EEF9687CDB83E471B02B6AED5E73361EA4E43FEF1EF7563C15744AB393582A; serial timestamp 19:00:53. pcpu_hot is now explicitly admitted by the Ubuntu 6.8 profile at System.map offset 0x34340 (64-byte structure inside the 0x38000 kernel per-CPU region). The loader accepts only the two measured e1000_down GS-relative PC32 relocations; the runner seeds per-runner GS shadow preempt_count=0x80000000 and cpu_number=0, leaving other fields zero. Host suite passes and fresh QEMU resolves pcpu_hot; the next import blocker is __local_bh_enable_ip at e1000_down+0xd9 with the paired ip and 0x200 arguments. Still pre-module_init; no driver callback or packet traffic has run.


2026-12-08 19:11 fresh e1000 QEMU checkpoint: runner ELF SHA-256=AFF85CE3D0E32ABDFECCA4BA26B04939EC8D59E04CEC198EB42B0B694A2A49DB; serial timestamp 19:11:34. __local_bh_enable_ip now accepts only the pinned e1000_down+0xd9 callsite, cnt=0x200, CPU 0, no IRQ/NAPI work pending, and preempt-count exactly 0x80000200, then restores PREEMPT_ENABLED=0x80000000; the Linux delayed-work host suite passes valid and fail-closed cases. Fresh QEMU resolves it and stops at netif_device_detach (exit 4), still before module initialization.


2026-12-08 19:19 fresh e1000 QEMU checkpoint: runner ELF SHA-256=B083CE44003076ED3542159BB3CFAACCCC687FC2856109EE8EAB4A5B7648F5A4; serial timestamp 19:19:09. For the correct pinned e1000.ko (SHA-256 15B2F681…), netif_device_detach has two measured callsites in e1000_io_error_detected and __e1000_shutdown. The constrained shim validates the registered tracked netdev and its single TX queue; it clears PRESENT, and when START is set applies the Linux DRV_XOFF queue transition. Repeated detach is idempotent; host suite passes. Fresh QEMU resolves the import and reaches system_state (exit 4), still before module_init.

# Linux 网络驱动的 DMA 与停机验证

Linux runner 在解除 DMA 映射后同步 PCI Bus Master 状态。内核先停止总线主控并撤销映射，runner 在仍有活动映射且驱动请求主控时恢复它。停机前处理已排队的 IRQ 和 NAPI，再进入网卡关闭回调。

使用 `scripts/run-e1000-ko-qemu.ps1 -MinimalBoot -RequireDhcp -WaitSeconds 300` 验证固定版本 Ubuntu e1000.ko 的初始化、DHCP 四步握手、卸载和资源释放。`-KernelImage` 可指定独立构建的内核，`-RunLabel` 可隔离测试目录。该测试使用 QEMU 网卡和软件网络后端，物理网卡及其他驱动仍需独立验证。

2026-12-21 使用独立 x86-64 内核和已验证的 ESP，在四核 WHPX QEMU 中重新通过 e1000 初始化、网卡启停、卸载、资源释放及 DHCP 租约测试。串口日志位于 `build/e1000-qemu-verify-sync-20261221/os-qemu/serial.log`。测试同时通过 Linux syscall 和 execve 自测。

脚本现支持 `-BaseEsp` 选择启动基线、`-ExtImage` 替换测试用 ext 卷、`-Accel whpx` 或 `-Accel tcg` 选择加速方式。独立卷可避免复制大型桌面测试镜像。
### GS-relative per-CPU references in e1000e

The ELF loader now accepts the bounded `pcpu_hot` 32-bit increment,
decrement, and CPU-number load forms found in Ubuntu 6.8.0-31 `e1000e.ko`.
It also accepts the `softnet_data.xmit.more` byte load at multiple sites.
The profile must resolve the symbol, and the accessed field must fit inside
the per-CPU image. The audit checks the same instruction forms.

`scripts/test-linux-weak-import-loader.ps1` checks relocation values and
rejection cases, then executes the relocated instructions in the DBT.
The Python Linux audit tests pass. A fresh e1000 QEMU run passed initialization,
DHCP, and orderly unload in
`build/e1000-qemu-gs-pc32-regression/os-qemu/serial.log`.

The e1000e audit has no static blockers with the 1 MiB image limit and
matching Ubuntu profile. It still reports runtime resolution items for review.
The e1000e driver has not been initialized or tested for network I/O.

### December 22 compatibility regression

The pinned Ubuntu 6.8.0-31 `e1000.ko` initialized, obtained a DHCP lease,
and unloaded in QEMU. Its serial log is
`build/e1000-qemu-final-compat-20261221/os-qemu/serial.log`.
The pinned Windows 10.0.26100.9974 StorAHCI driver passed READ(16), WRITE(16)
and readback against an isolated QEMU disk. Its serial log is
`build/storahci-isolated-qemu/20261222-001550-501/serial.log`.
The matching StorNVMe image still fails closed at StorPortInitialize reason 3
for unmodeled feature flags. See `docs/windows-storport-featuresupport-audit.md`.

### Linux timecounter support

The built-in shims implement `timecounter_init`, `timecounter_read`, and
`timecounter_cyc2time` for the Linux 6.8 x86-64 layout. The read callback runs
only at a verified guest entry with a private stack and bounded execution.
Invalid layouts, callback recursion, and unverified entries are rejected.
The conversion follows the [Linux 6.8 implementation](https://github.com/torvalds/linux/blob/v6.8/kernel/time/timecounter.c).
`scripts/test-linux-timecounter-host.ps1` exercises guest callbacks, wraparound,
fractional accumulation, past and future timestamps, and invalid shifts.
This removes three static e1000e import gaps. e1000e network I/O remains unverified.
The existing pinned `e1000.ko` also passed a fresh QEMU initialization, DHCP,
unload, and resource-release regression with the updated runner. The serial log
is `build/e1000-qemu-timecounter-regression/os-qemu/serial.log`.

The built-in device logger also exports `_dev_notice` through the same bounded
formatting path used by `_dev_err`, `_dev_info` and `_dev_warn`. The host test
checks the export's handler and ABI ID. The logger does not preserve Linux log
severity. A separate verified netdev profile is still required for e1000e;
the e1000 profile rejects its module hash.

### Linux virtual allocations

The Ring 3 runner implements `vmalloc`, `vzalloc`, and `vfree` using
page-aligned guest mappings with guard gaps. Allocations are limited to 32
live mappings and 1 MiB per request, subject to the guest heap capacity.
Zero-size, oversized, and exhausted requests return NULL. `vfree(NULL)`
is accepted, while interior pointers and stale mappings are rejected. The
pinned NIC's ring allocations retain their existing netdev ownership checks.

`scripts/test-linux-vmalloc-ko-qemu.ps1` exercises a synthetic Linux 6.8 ABI
module through initialization and unload. The fixture verifies 24 simultaneous
page allocations, selective release and reallocation, zeroing, writes and
readback. The host shim suite and the
real Ubuntu `e1000.ko` QEMU DHCP/unload regression also passed; a re-run with
the restored exact 6.8.0-31 profile and latest kernel passed twice (see the
Round 63 QEMU verification section). This adds
memory APIs needed by `e1000e`; that driver still requires its own runtime
profile and hardware acceptance.

### Linux lock bookkeeping

The serialized Linux guest executor releases mutex and spinlock records when
the corresponding lock is unlocked. Read/write lock records are released after
the final reader or writer unlocks. Initializing an unlocked mutex does not
reserve a record. Failed trylocks leave virtual interrupt state unchanged and
do not consume a new record for a busy guest lock word.

`scripts/test-linux-driver-shim-host.ps1` exercises 192 distinct locks,
multiple readers, failed trylocks and nested IRQ save/restore. The real Ubuntu
`e1000.ko` QEMU regression also covers initialization, DHCP and unload.
Blocking contention and multiple concurrent guest CPUs remain unimplemented.

### Linux delayed-work timers in the active runner loop

`scripts/test-linux-delayed-work-ko-qemu.ps1` now runs a synthetic Ubuntu
6.8.0-31 delayed-work module through the generic Ring 3 runner. The fixture
uses exact `work_struct`, `timer_list` and `delayed_work` layouts, allocates a
custom workqueue, calls `init_timer_key` with the imported
`delayed_work_timer_fn` thunk and `TIMER_IRQSAFE`, queues a long-delay work,
cancels it synchronously, requeues it, moves its deadline with
`mod_delayed_work_on` to a long delay and then to one jiffy. Its only work
callback is at guest `.text` offset zero. `cleanup_module` requires exactly one
callback and destroys the queue; the generic runner then reports the module
initialized, ran, executed its unload path, and released resources.

The test exposed a runner-active-loop gap. Delayed-work timers are tracked as
work items, not as ordinary `timer_list` entries, and `service_timers()` ran
only while some other event stepped the guest. A timer-only module therefore
never matured delayed work while idle. `runner_service_one_work()` now calls
`driver_compat_linux_shim_service_timers()` before taking ordinary timers or
work, so every active-loop iteration and the pre-stop work drain advance
delayed work. The existing workqueue `.ko` QEMU regression still passes after
this change.

The extended delayed-work fixture passed two QEMU runs; evidence is in
`build/linux-delayed-work-ko-mod-pass1.log` and `-pass2.log`, with serials in
`build/linux-ko-delayed-work-test/serial-mod-pass1.log` and
`serial-mod-pass2.log`. The earlier queue/cancel/requeue fixture also passed
two runs (`build/linux-delayed-work-ko-pass1.log` and `-pass2.log`), and the
workqueue regression is in `build/linux-ko-workqueue-regression-round62.log`.
The tests use the latest kernel image and temporarily staged current Win32 test
modules in `esp` (restored afterward). Limits: one delayed work with
queue/cancel/requeue, `mod_delayed_work_on` on a pending delayed item, and
expiry; `mod_delayed_work_on` on idle/running states, `flush_delayed_work`,
delayed use of `system_wq`, multiple CPUs, real hardware drivers, the group
runner, and the AArch64-host `.ko` runner remain unverified.

### Linux timer, vmalloc, RSS-key and textsearch QEMU verification

With the restored Ubuntu 6.8.0-31 `Module.symvers` and `.config` (and BTF where
the fixture needs layouts), four existing synthetic `.ko` fixtures passed twice
each through the generic Ring 3 runner with the latest x86-64 kernel:

- `scripts/test-linux-timer-ko-qemu.ps1` exercises `init_timer_key`,
  `mod_timer`, `timer_delete_sync`, and a guest timer callback that re-arms
  itself; cleanup requires two callbacks.
- `scripts/test-linux-vmalloc-ko-qemu.ps1` exercises `vmalloc`, `vzalloc`, and
  `vfree` with 24 simultaneous allocations, zeroing, release, and reallocation.
- `scripts/test-linux-rss-key-ko-qemu.ps1` exercises `netdev_rss_key_fill` with
  a 52-byte nonzero key and a 40-byte prefix-consistency check.
- `scripts/test-linux-textsearch-ko-qemu.ps1` exercises textsearch
  registration, prepare, find, and destroy, including nested guest callbacks.

Pass logs are `build/linux-ko-timer-round63-pass1.log` and `-pass2.log`,
`build/linux-ko-vmalloc-round63-pass1.log` and `-pass2.log`,
`build/linux-ko-rss-key-round63-pass1.log` and `-pass2.log`, and
`build/linux-ko-textsearch-round63-pass1.log` and `-pass2.log`. Serials are
under `build/linux-ko-timer-test/serial-pass1.log`, `build/linux-ko-vmalloc-test/`,
`build/linux-ko-rss-key-test/`, and `build/linux-ko-textsearch-lifecycle-test/`
with corresponding `-pass2.log` files. All runs used the latest kernel image
and temporarily staged current Win32 test modules in `esp`, restored afterward.
Limits: synthetic fixtures and bounded shim subsets; one timer; deterministic
RSS-key fill only; textsearch without autoload or cross-module lookup; vmalloc
within its bounded count/size; no real hardware drivers, group runner, or
AArch64-host `.ko` runner.
