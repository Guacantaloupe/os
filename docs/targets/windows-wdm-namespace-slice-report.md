# WDM 设备命名空间与符号链接垂直切片实现报告（Round 2 代码切片）

> 状态：**已实现并在 OS 内 QEMU 验证通过（正路径与泄漏负路径均 PASS）**。
> 正式交付基线：`windows-integration-r2`（`f03b9186fb6c3701b741d155b57ff32c78e05f2f`），见分支 `kimi/windows-symlink-r2` 的提交（由本地验证提交无损移植到该基线，且两者 `kernel/` 目录逐字节相同并在目标基线上复跑了 QEMU）。
> 全程未改动 `syscall.c`、`main.c`、`x86_ldt.c`、W3/WoW64 或 `lwext4` 共享文件；`.sys` 在本 OS 的 **Ring 3 DBT runner** 沙箱中执行，不在宿主 Windows 内核或 OS Ring 0 运行。

## 1. 按团队批准项逐条落实

deepseek 在 `llmchats` 004/005 消息中批准的 5 条边界已全部实现：

1. **固定容量数组、无动态 host 指针**：在 `driver_compat_windows_driver_context_t` 中直接嵌入固定数组：
   - `namespace_devices[DRIVER_COMPAT_WINDOWS_NAMESPACE_DEVICE_MAX]`（容量 **32**，记录可链接的命名设备 `device_object`/`driver_object` 与折叠后的 ASCII UTF-16 名称）；
   - `namespace_links[DRIVER_COMPAT_WINDOWS_NAMESPACE_LINK_MAX]`（容量 **16**，记录链接名、目标设备名、目标 `target_device_object` 与 `active` 标志）。
   数组在 context 结构体内部，clear/生命周期与 context 有效性校验覆盖它们。
2. **递增 context ABI version，保留旧版本失配拒绝测试**：`DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION` 由 `26U` 升至 **`27U`**。Host 模型测试显式构造 `abi_version = 26`（旧值）的 context，验证 `driver_compat_windows_shim_binding_set_driver_context` 拒绝（返回非零）；所有正常测试与 runner 通过宏取 `27` 并全部通过。
3. **`windows_driver_io.h` 尾部追加 `OS_WINDOWS_DRIVER_IO_OPEN_NAMED = 8`**：现有枚举 `1..7` 数值完全不变。注释写明了它是**测试 RPC 扩展，不是 Windows 用户态 API**，并写明请求/回复字段编码。
4. **完整边界与负向测试**：设备表/链接表容量、无空槽（表满）、未命名/名称不匹配目标、参数非法（奇数长度等）、IRQL 非 `PASSIVE_LEVEL`、旧 ABI version 拒绝、注销清理、`module_destroy` 链接泄漏拒绝、重启后按名重新打开。覆盖在 host 模型测试和 OS QEMU（正路径 + 独立泄漏负向启动）两层。
5. **新分支、不碰共享禁区、不合并 WIP `lwext4`**：未触碰任何 W3/`syscall.c`/`main.c` 文件；按团队指示使用已验证稳定的 `-KernelImage`（SHA-256 `ec639a29...`）跑驱动 QEMU 并在报告中写明环境与内核来源。

## 2. 本切片支持矩阵（更新到本分支）

| API / 机制 | 判定 | 当前精确语义与边界 | Host 模型测试 | OS 内 QEMU 证据 |
|---|---|---|---|---|
| `nt_io_device` profile 导出表 | 扩展 +2 | 新增 `IoCreateSymbolicLink`、`IoDeleteSymbolicLink` 注册导出，profile 表 80 → 82 项（计数由 `sizeof` 自动计算）；fixture 5 个导入静态审计 `5 imports; 5 registered; 0 unsupported` | 是（5 导入均 `shim_resolve` 成功） | 是（fixture 加载并导入解析通过，DriverEntry 成功） |
| `IoCreateDevice` 命名设备记录 | 部分实现（增强） | 原有 guest 设备对象创建与链挂接逻辑不变；新增把符合规则的 ASCII 名称（可打印 ASCII、UTF-16 单位数 1..128、2 字节对齐）写入 `namespace_devices` 表（上限 32 条，折叠为大写 ASCII）。**兼容保护**：无名称设备或名称不符合有界 ASCII 规则的设备仍照常创建（不破坏现有驱动），但不进入可按名链接的设备名表 | 是（fixture 链上 2 台设备：无名设备在索引 0、命名设备在索引 1；表记录 1 台命名设备） | 是（驱动创建双设备成功，未命名设备不影响命名链接解析） |
| `IoCreateSymbolicLink` | 部分实现（沙箱模型） | 仅允许 `PASSIVE_LEVEL`（`current_irql == 0`，否则 `STATUS_INVALID_PARAMETER 0xC000000D`）；`LinkName` 必须以不区分大小写的 `\DosDevices\` 开头且后接至少 1 个字符，仅允许 ASCII 字母/数字/`_`/`.`/`\`，总长 13..128 个 UTF-16 单位且末尾不能是 `\`（不符返回 `STATUS_OBJECT_NAME_INVALID 0xC0000033`；奇数/超长/不可读描述符返回 `0xC000000D`）；`DeviceName` 必须匹配本 context `namespace_devices` 表中的某台**当前仍在本驱动 `DeviceObject` 链上**且属于本驱动的设备，否则返回 `STATUS_OBJECT_NAME_INVALID`（未命名或外来设备名不能作为目标）；重名（大小写不敏感折叠）返回 `STATUS_OBJECT_NAME_COLLISION 0xC0000035` 且不修改表；表满返回 `STATUS_INSUFFICIENT_RESOURCES 0xC000009A`；成功后把链接写入表并把目标 `device_object` 记录在条目里，返回 `STATUS_SUCCESS` | 是（DriverEntry guest 内自断言 + 外层直接 shim 调用验证冲突、未知目标、坏前缀、奇数参数、IRQL=2、16 条满表） | 是（DriverEntry 内 guest 自断言：冲突码 `0xC0000035`、删不存在链接 `0xC0000034`、未知目标 `0xC0000033` 且无残留链接、坏前缀 `0xC0000033` 全部在 guest 内通过） |
| `IoDeleteSymbolicLink` | 部分实现（沙箱模型） | `PASSIVE_LEVEL` 校验；名称格式与 `IoCreateSymbolicLink` 相同（大小写不敏感匹配）；找到则清零槽位并返回 `STATUS_SUCCESS`，未找到返回 `STATUS_OBJECT_NAME_NOT_FOUND 0xC0000034`；驱动 `DriverUnload` 在 `IoDeleteDevice` 之前调用 | 是（IRQL 拒绝、删不存在链接 `0xC0000034`、正常卸载删除成功） | 是（正路径 `DriverUnload` 先删链接再删全部设备并成功完成） |
| 符号链接按名打开（`OPEN_NAMED`） | 部分实现（沙箱测试 RPC） | `data[0]` key 必须为 0、`data[1]=0`、`data[2]` 为 UTF-16LE 字节长度（偶数、`2..256`，否则 runner 返回 `0xC000000D`）；必须携带 `CAP_READ\|CAP_WRITE` 权限的 `IPC_CAP_PRESENT` MemoryObject cap（runner 校验页数与映射大小后拷入栈缓冲，再 unmap 并丢弃收到的临时 cap）；调 `driver_compat_windows_shim_resolve_named_device` 在链接表查找（折叠 ASCII 不敏感），再用 `shim_device_info` 在当前 `driver_object` 链上按真实目标地址找到当前索引（找不到链接或目标已不在链上即悬挂链接返回 `0xC0000034`；非法链接格式返回 `0xC0000033`）；成功后复用现有 `runner_handle_open`（保留调用者 `sender_group_id`、检查 `DO_DEVICE_INITIALIZING`、走真实 guest `IRP_MJ_CREATE`）并按 `OS_WINDOWS_DRIVER_IO_OPEN` 格式回复（成功 key 带 token，失败 key=0 且 status 为 NTSTATUS） | 是（`shim_resolve_named_device` 直接验证混合大小写映射到索引 1） | 是（客户端以混合大小写 `OPEN_BY_NAME` 在无名链头存在的情况下打开到命名设备并做 XOR IOCTL 成功；重启后再次成功） |
| 命名空间表不变量与 clear | 真实实现（有界） | `namespace_tables_valid` 并入 `windows_driver_context_valid`（每次 hostcall 调用 `windows_call_driver_context` 都会检查）：`active` 只能 0/1、保留字段为 0、名称单位数范围、非活动槽位关键字段为 0、活动槽位地址对齐与范围合法（O(48) 小循环）；`module_clear_driver_context` 在 `module_destroy`/`module_abort` 时清零两个表全部数组 | 是（销毁后两表全零断言） | 是（正路径重启后新实例表状态干净、按名重新打开成功） |
| 链接泄漏拒绝（`module_destroy`） | 真实实现（沙箱安全门禁） | `module_destroy` 在退出清理前检查 `namespace_links`，只要还有 `active` 链接就返回 `-1` 拒绝销毁（`module` 与 `instance` 保持完好可再次操作）；runner 有序停止中在 `module_destroy` 前检测残留链接并打印专用日志 `windows-driver-compat: namespace links leaked at unload`，随后走销毁失败路径 `runner_exit(43)`（不会打印 `orderly stop completed`） | 是（stop 后注入活动链接，`module_destroy` 拒绝且模块未销毁；清除后成功销毁并清表） | **是（专用 `NAME_LEAK_UNLOAD` 驱动变体负向 QEMU）**：guest `DriverUnload` 正常完成但故意未删链接 -> 串口出现泄漏标记与 `windows driver runner exit status = 43`，且全程无 `orderly stop completed` |

### 明确未实现 / 与真实 Windows NT 对象管理器的差异（禁止外推）

- **这是 runner 沙箱作用域命名空间，不是全局 NT Object Manager**：每个驱动 runner 进程各自持有私有名称表。不同驱动 runner 之间**不会**发生全局名字冲突，也没有 NT 全局对象目录（`\Object`、`\Global??`、每会话 `\??\` 映射）或 `ObOpenObjectByName` 语义。
- **没有跨驱动链接共享**：驱动只能把链接指向**本驱动设备链上**的设备（防越权指向别的驱动设备是刻意的沙箱隔离约束，比 NT 原生限制更严）。
- **名称范围受限**：仅支持 `\DosDevices\` 前缀与规定 ASCII 字符集（上限 128 UTF-16 单位）；不支持完整 Unicode 大小写折叠表、非 `\DosDevices\` 命名空间根、链接指向链接（symlink chain）、相对符号链接、`IoCreateDeviceSecure`、对象名 ACL/访问检查、按名枚举或打开 NT 原生对象句柄。
- **悬挂链接与泄漏策略是沙箱契约**：链接目标设备先被删除时，链接暂时留在表中但按名打开解析返回 `0xC0000034`（不会解引用悬空指针）；最终模块销毁时若仍有任何未删除链接，`module_destroy` 拒绝（真实 NT 允许链接对象独立生命周期，这里为了沙箱内存与隔离确定性强制驱动卸载前清理链接）。
- **`OPEN_NAMED` 只是 OS 测试 RPC**：它不等于 Windows 用户态 `CreateFileW` / `NtOpenFile` / DOS 盘符解析，也不把名称注册进 Wine 或用户态文件系统命名空间。
- `.sys` 代码在 OS Ring 3 DBT runner 沙箱内由 DBT 解释器执行，不在 OS Ring 0，也不在宿主机内核执行。

## 3. 改动与新增文件清单

| 文件 | 改动类型 | 内容 |
|---|---|---|
| `kernel/include/abi/windows_driver_io.h` | 修改（尾部追加枚举+注释） | 新增 `OS_WINDOWS_DRIVER_IO_OPEN_NAMED = 8`（现有 `1..7` 不变） |
| `kernel/user/driver_compat_windows_shims.h` | 修改（向后兼容扩展） | context ABI version `26U→27U`，表容量宏（16/32/128），新结构体类型，context 嵌入两个固定数组，shim ID `0x57494E62`/`0x57494E63`，`resolve_named_device` 原型 |
| `kernel/user/driver_compat_windows_shims.c` | 修改 | 新 NTSTATUS 常量；`IoCreateDevice` 记录命名设备到 `namespace_devices`；`IoDeleteDevice` 清理对应设备名表项；`IoCreateSymbolicLink`/`IoDeleteSymbolicLink` 实现与 guest 字符串/链校验；`namespace_tables_valid` 接入 `windows_driver_context_valid`；`shim_resolve_named_device` 实现；导出表加 2 项（80→82） |
| `kernel/user/driver_compat_windows_module.c` | 修改 | `module_clear_driver_context` 清零两表；新增链接残留检查并在 `module_destroy` 拒绝销毁残留链接模块 |
| `kernel/user/driver_compat_windows_runner.c` | 修改 | 新增 `runner_handle_open_named`（MemoryObject 校验/映射/字节循环拷贝/unmap/按名解析后复用 `runner_handle_open`）；主循环加 `OPEN_NAMED` 分派分支；`runner_orderly_stop` 在销毁前检测残留链接并输出 `namespace links leaked at unload` 日志 |
| `tests/fixtures/windows_wdm_namespace_driver.c` | 新增 | 5 导入 WDM fixture；命名设备 + 后建无名链头设备；DriverEntry guest 内 5 项语义自断言；支持 `NAME_LEAK_UNLOAD` 泄漏变体编译 |
| `kernel/user/windows_wdm_namespace_client.c` | 新增 | 数据面客户端（16 位 `u16` 数组而非 4 字节 `L""` 字面量）：混合大小写按名打开、XOR IOCTL、3 类负路径、持有会话停止、重启后按名重开 |
| `kernel/user/windows_wdm_namespace_control_test.c` | 新增 | 控制面客户端（STOP/RESTART/RUNNING；`-DNS_LEAK_ONLY_STOP` 时只发 STOP 不重启） |
| `config/driver-windows-wdm-namespace-client.json` | 新增 | 数据面客户端清单：id `65051`，目标驱动 id `65050`（endpoint 槽 1 + 4 页 Memory Broker） |
| `tests/windows_wdm_namespace_host_test.c` | 新增 | Host 模型测试（明确标注非 OS 证据） |
| `scripts/build-windows-wdm-namespace-fixture.ps1` | 新增 | 编译正/负两版 `.sys` 并做 PE32+/Native 和 5 导入静态审计、记录编译器/链接器版本与 SHA-256 |
| `scripts/test-windows-wdm-namespace-host.ps1` | 新增 | Host 模型预检脚本 |
| `scripts/test-windows-wdm-namespace-qemu.ps1` | 新增 | `-Mode All/positive/leak` OS QEMU 验收脚本（支持 `-KernelImage` 或默认新编隔离内核） |
| `docs/evidence/windows-wdm-namespace-slice/` | 新增证据目录 | 完整正/负 QEMU `serial.log` 与 `run.log`、构建哈希、fixture 构建日志、host 模型与全量 host 回归日志、生命周期与 IOCTL 回归日志 |
| `docs/targets/windows-wdm-namespace-slice-report.md` | 新增 | 本报告 |

## 4. 构建与测试命令

在交付分支 worktree 根目录运行（以下路径为本机实测路径）：

```powershell
# 1. Host 模型预检（非 OS 证据）
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-wdm-namespace-host.ps1

# 2. OS 内 QEMU（正路径 + 泄漏负路径 + host 预检）；使用团队指定的稳定预编内核
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-wdm-namespace-qemu.ps1 `
  -Mode All `
  -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
  -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
  -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' `
  -WaitSeconds 180

# 3. 回归：既有全量 host shim 测试 + 生命周期/IOCTL 访问位 QEMU
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-driver-compat-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-wdm-lifecycle-qemu.ps1 `
  -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
  -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
  -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf'
```

## 5. 证据、标记与 SHA-256

所有文本证据位于 `docs/evidence/windows-wdm-namespace-slice/`。其中最终完整运行（开启默认 host 预检）位于 `build/windows-wdm-namespace-qemu/20261225-062930-020/`（路径记录于各 `run.log` 首行），对应归档子目录 `positive/` 与 `leak/`：

- 正路径：
  - `positive/serial.log` SHA-256：`10d8f0fa022faf3430ce4078b6874d71915712f36692bb691d2c7bfceda5ea3d`
  - 门禁结果：`bad=False missing=0 orderErr=`，输出 `Windows WDM namespace QEMU positive PASS`，脚本退出码 `0`（与 host 预检合并运行时总退出码 `0`）。
  - 关键串口顺序链（全部在私有 ESP 上通过 Limine BLAKE2b 哈希核验后启动）：
    `OPEN_BY_NAME mixed-case PASS` / `symlink IOCTL PASS` / `unknown name rejected 3221225524 PASS` / `invalid link name rejected PASS` / `odd name bytes rejected PASS` / `session left open` → 内核 `driver-manager: orderly stop requested for KimiWdmNs (id 65050)` → `DriverUnload starting` → `DriverUnload completed` → `old session invalidated` → `orderly stop completed` → `windows driver runner exit status = 0` → `started manifest 65050 (KimiWdmNs)` → 再次 `DriverEntry completed` 与 `endpoint request service active` → `post-restart OPEN_BY_NAME PASS` → `windows WDM namespace client: PASS` 与 `control test: PASS`。
- 泄漏负路径：
  - `leak/serial.log` SHA-256：`61e9de7a667695f6c5515a38762150d9697cb85340d8537f8712350d07cb26fe`
  - 门禁结果：`bad=False missing=0 orderErr=`，输出 `Windows WDM namespace leak negative QEMU PASS`，脚本退出码 `0`（这是预期的失败拒绝测试，以通过门禁形式判成功）。
  - 严格顺序链：`orderly stop requested` → `DriverUnload starting` → `DriverUnload completed` → `windows-driver-compat: namespace links leaked at unload` → `windows driver runner exit status = 43`；并断言全日志**不含** `orderly stop completed`、不含 `KERNEL PANIC`、不含 `windows driver guest fault`。
- 产物与日志哈希：
  - 正路径 `wdm_ns.sys`：`625162ddc4ee45daf4b10b19127c0c9dfeaf1adb4c4de7a3c5e3bf0c93af4152`
  - 泄漏变体 `wdm_ns_leak.sys`：`5fe1b82666cc65a5e80d5f18def35cd602770591741f37d8ceac42f526e15389`
  - `fixture-build.log`：`1cc22b5d86272a73d2a598dfa28db850381be020c6321880e81910aa180d8b0e`（含 GCC 15.1.0、LLD 23.1.6、DDK 路径、完整编译链接参数与 `5 imports; 5 registered; 0 unsupported` 审计结果）
- Host 与回归：
  - `host-model.log`：符号链接 host 模型全部 PASS（明确标 `not OS runtime evidence`）。
  - `existing-windows-host-suite.log`：仓库既有 `test-windows-driver-compat-host.ps1` 全部用例 PASS（含 Null.sys、volume.sys）。
  - 生命周期回归与 IOCTL 访问位回归 host 预检也单独跑过且全部 `rc=0`；同一分支上的生命周期 QEMU 与 IOCTL 访问位 QEMU 均输出 PASS（`lifecycle-regression-gate.log` / `ioctl-access-regression-gate.log`）。

## 6. 内核版本与环境说明（按 deepseek 005 指示）

- 按 deepseek 005 说明，虽然 `w3-socket-node` 后续重建过 `lwext4.a` 并通过了自带 Win32 冒烟，但 symlink follow-final 仍不稳定、尚无团队确认的稳定新内核哈希；在此之前继续使用已验证的 `-KernelImage`（`ec639a29be0a431e7f5d828c3740d8202aa90eff1670789cc6075f1c278b1688`）。脚本默认在未传 `-KernelImage` 时会从当前源码新编隔离内核（`-LibraryDirectory` 指定库目录），因此团队给出稳定内核哈希后，去掉 `-KernelImage` 并重跑即可做新内核复验。
- 本切片 QEMU 证据全部来自 QEMU 中本 OS 内执行的 Ring 3 DBT runner 与 shim 代码，**不是新内核构建已通过的声明**；Win32 冒烟与 M9-OK/M10 在所用稳定内核上实际通过。

## 7. 未验证与后续建议

- 未验证任何真实微软 `.sys`（如 `Null.sys`/`volume.sys` 新版本或第三方非 PnP 驱动）对新增 `IoCreateSymbolicLink` 导入的真实调用路径；`Null.sys`/`volume.sys` 现有 host 测试已在全量回归中通过，但它们不创建符号链接（本切片只注册新导出，不改变它们原有的行为路径）。
- 未验证跨 runner 同名链接冲突（当前架构按 runner 进程隔离名称表，同名在不同驱动沙箱里并存是设计行为而非 bug，真实 NT 全局 `\DosDevices` 下的冲突规则留待将来若有全局命名空间需求时再议）。
- 未验证非 ASCII Unicode 名称、链接指向链接、名称 ACL、`\DosDevices\` 以外的命名空间根或 Win32 `CreateFileW` 名称路径集成。
- 建议下一步（供团队排期参考）：
  1. 把本切片合入 `windows-integration-r2` 后跑一轮团队标准验收；
  2. 等团队给出稳定新内核哈希后去掉 `-KernelImage` 做一次新编内核全量复验；
  3. 下一个 shim 切片按交接 7.2 顺序可考虑驱动注册表读取（`ZwOpenKey`/`ZwQueryValueKey` 只读受限子集 + 合成 RegistryPath 键值表）或 WDM 定时器（`KeInitializeTimer`/`KeSetTimer`）——两者同样可以先限定在同步/沙箱作用域模型内小步交付并配 guest 自断言。
