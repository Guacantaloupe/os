# WDM 切片设计：受限设备命名空间与符号链接（待集成基线后实现）

> 状态：**设计提案与测试规格（代码尚未实现，未在 OS 内验证）**。
> 本文选出的第 2 项 shim 垂直切片是：受限 `IoCreateSymbolicLink` / `IoDeleteSymbolicLink`
> 与按名称打开设备的有界沙箱命名空间。
> 受交接约束，本文不修改任何共享内核/ABI 文件；下面第 3 节给出需要改动的最小共享接口方案与影响面，
> 在团队确认集成基线后再按它落代码。

## 1. 为什么选这个切片

- Round 1 已验证了非 PnP WDM 生命周期（DriverEntry→设备/扩展→IOCTL→有序停止→DriverUnload），
  但当时已明确审计出：`shim_io_create_device` 的注释写着“Named devices are validated but not registered
  in a global NT namespace”（`kernel/user/driver_compat_windows_shims.c` 该函数内），
  客户端目前只能通过 `device_index`（链序号）调用 `OS_WINDOWS_DRIVER_IO_OPEN` 打开设备。
- 下一步做注册表、PnP/Power 或更多真实 `.sys` 驱动时，大量驱动/客户端交互以设备链接名（如
  `\DosDevices\...` 符号链接指向 `\Device\...`）为入口；补上这一层能直接扩大可运行的软件驱动面。
- 相比异步 IRP（要重写 runner 的 IRP/缓冲生命周期），**命名空间与符号链接是有界、同步、可串行化的表模型**，
  可以在不推翻现有串行执行模型的前提下闭环，并支持干净的正/负向 guest 与客户端测试。
- 明确不试图在这一步实现完整 NT Object Manager（全局对象目录、`ObOpenObjectByName`、会话隔离、对象目录 ACL、
  `\??\` 每会话映射）。本文模型叫 **runner 沙箱作用域命名空间（runner-scoped namespace）**，每个驱动
  runner 实例各自持有私有名称表——这决定了两个不同驱动的 runner **不会**共享全局名字冲突，这是与真实
  Windows 全局 `\DosDevices` 命名空间的**显式差异**，支持矩阵必须写清。

## 2. 公开契约依据与 NTSTATUS 常量（已用本机 MinGW `ntstatus.h` 核对）

| 常量 | 值（`ntstatus.h` 实测） | 本切片的适用条件 |
|---|---:|---|
| `STATUS_SUCCESS` | `0x00000000` | 创建/删除符号链接成功 |
| `STATUS_INVALID_PARAMETER` | `0xC000000D` | 空指针参数、不可读 `UNICODE_STRING`、奇数 `Length`、`Length > MaximumLength`、`Buffer` 不可访问 |
| `STATUS_OBJECT_NAME_INVALID` | `0xC0000033` | `LinkName` 为空名、不以 `\` 开头、字符集超出允许集（见下）或目标 `DeviceName` 非本驱动当前设备链成员 |
| `STATUS_OBJECT_NAME_NOT_FOUND` | `0xC0000034` | `IoDeleteSymbolicLink` 或 `OPEN_BY_NAME` 找不到指定链接名 |
| `STATUS_OBJECT_NAME_COLLISION` | `0xC0000035` | `IoCreateSymbolicLink` 的 `LinkName` 在命名空间内已存在（大小写不敏感比较） |
| `STATUS_INSUFFICIENT_RESOURCES` | `0xC000009A` | 名称表已满（上限 16 条/驱动 runner） |

公开 MSDN/WDK 依据：`IoCreateSymbolicLink`（WDM/ntddk）接收 `(PUNICODE_STRING LinkName, PUNICODE_STRING DeviceName)` 返回 `NTSTATUS`；驱动通常在 `DriverEntry` 或 `AddDevice` 中创建设备后建立链接，并在 `DriverUnload`/PnP remove 中先 `IoDeleteSymbolicLink` 再 `IoDeleteDevice`。本切片额外增加的沙箱强约束（明确标注为本 OS 沙箱契约而非全部 NT 原生行为）：
- 驱动只能给**自己 `DriverObject->DeviceObject` 链上的设备**创建符号链接（防止 driver A 假冒映射到 driver B 的设备）。
- `LinkName` 在最小模型中限制前缀 `\DosDevices\`（精确大小写匹配前缀字符串，后续名称段大小写不敏感折叠），允许字符为 ASCII 可打印集 `A-Za-z0-9_\.`（避免未实现的完整 Unicode upcase 表带来假语义），总字符数上限 128（`Length <= 256` 字节且为偶数）。`DeviceName` 只校验匹配本驱动链上已有 `DEVICE_OBJECT` 的名字字符串（不要求 guest 提供全局注册记录，解析时用 shim 内部维护的设备名记录匹配，因为当前 `shim_io_create_device` 只把名字校验完就丢弃了）。
  - **必要的内部最小改动**：`shim_io_create_device` 目前只临时读了一下 `device_name` 的 `UNICODE_STRING` 做合法性检查，没有把设备名字存到 `DEVICE_OBJECT` 或 context。为支持符号链接目标名匹配与按名称解析，需要在 `shim_io_create_device` 创建对象时把设备名（`UNICODE_STRING` 原样字节 + ASCII 折叠名）保存到可信的 per-runner 设备表槽位（见 3.2）。若 `DeviceName` 参数为 `NULL`（匿名设备），该设备**不可**通过按名称链接映射打开，只能按原 `device_index` 打开（行为与现状兼容）。

## 3. 最小共享接口方案与影响范围（需先经团队确认）

### 3.1 `kernel/user/driver_compat_windows_shims.h`（1 处结构扩展 + 导出 ID）

- 在 `driver_compat_windows_driver_context_t` 中增加固定容量数组（不引入动态 host 指针，便于结构体清零、深拷贝快照和 guest/context 不重叠校验）：

```c
#define DRIVER_COMPAT_WINDOWS_NAMESPACE_MAX 16U
#define DRIVER_COMPAT_WINDOWS_NAMESPACE_CHARS_MAX 128U
typedef struct {
    uint8_t active;
    uint8_t reserved[3];
    uint16_t link_name_bytes;   /* UTF-16LE 字节数，<= 256 */
    uint16_t device_name_bytes; /* UTF-16LE 字节数，<= 256 */
    uint32_t target_device_index_hint; /* 仅缓存提示，打开前必须按链重新核验 */
    uint16_t link_name[128];
    uint16_t device_name[128];
} driver_compat_windows_name_link_t; /* 固定 ~528B * 16 ≈ 8.5KB */
```

  并把 `links[16]` 放进 `driver_compat_windows_driver_context_t`（或放在 runner 私有的静态表中，通过 binding context 的独立小指针绑定——**推荐放进 `driver_compat_windows_driver_context_t`**，因为 `module_clear_driver_context` 在 `module_destroy`/`abort` 时统一清零 context，能保证重启/销毁不会残留上一次的名称表！但 `driver_compat_windows_module_stop` 正常返回后、`module_destroy` 前的残留检查可直接检查 `links`）。
  - **同时需要保存 `IoCreateDevice` 的无名/命名映射**：`links` 的 `device_name` 只在 `IoCreateSymbolicLink` 时由 guest 传入；`shim_io_create_device` 不需要额外持久设备名数组——`IoCreateSymbolicLink(DeviceName)` 只需把 `DeviceName` 与**本驱动已存在设备**的关联在创建时如何核实？若 `IoCreateDevice` 没保存名字，`IoCreateSymbolicLink` 无法知道 `\Device\X` 对应哪台设备。
  - 因此增加一个并行的小设备名表 `devices[16]`（`{active, device_object_addr, name_bytes, name[128]}`，在 `shim_io_create_device` 成功时写入，`shim_io_delete_device` 摘除链时清除对应条目，设备上限沿用 `DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX` 但表内最多记录前 16 个或返回 `STATUS_INSUFFICIENT_RESOURCES`——建议设备名表容量与 `DRIVER_COMPAT_WINDOWS_NAMESPACE_MAX` 对齐为 16，超过 16 台命名设备返回资源不足，明确边界）。总 context 增量约 `16*264 + 16*528 ≈ 12.7KB`（host 与 runner 的栈/静态分配均可容纳；`module_instance_disjoint` 和 binding 校验会自动把新字段纳入上下文生命周期检查）。
- **必须递增 `DRIVER_COMPAT_WINDOWS_DRIVER_CONTEXT_ABI_VERSION`**（该宏当前在 `shims.h`，具体值实现时读取后 +1）。这样旧 ABI 预编译 runner/测试若没重编会在 binding 初始化处被拒绝，不会静默用错结构大小。
- 在 `DRIVER_COMPAT_WINDOWS_SHIM_*` 枚举新增 `SHIM_IO_CREATE_SYMBOLIC_LINK`、`SHIM_IO_DELETE_SYMBOLIC_LINK`，加入 `nt_io_device_exports` 表（该表由 80 项增至 82 项；全部注册唯一名由 98 增至 100）。仅在 `NT_IO_DEVICE_10_0_26100_9974_V2` 等含 `IoCreateDevice` 的 profile 注册；纯 `minimal_rtl`/`nt_pool` 表不变。
- 新增两个内部接口供 runner 调用（放在 `driver_compat_windows_shims.h` 声明、`driver_compat_windows_shims.c` 实现）：

```c
/* Resolve a runner-local symbolic link to a device currently on the bound
 * driver's DeviceObject chain and still present in the namespace table.
 * Returns 0 and writes device_index_out on success; returns positive NT status
 * (e.g. STATUS_OBJECT_NAME_NOT_FOUND) for clean lookup misses. */
int driver_compat_windows_shim_resolve_named_device(
    const driver_compat_windows_driver_context_t *context,
    const uint16_t *name_utf16, uint32_t name_units,
    uint32_t *device_index_out);
```

### 3.2 `kernel/user/driver_compat_windows_shims.c`

- `shim_io_create_symbolic_link`（guest `RCX`=`LinkName`, `RDX`=`DeviceName`，NT 标准 ABI）：
  - 校验 `context` 已绑定本驱动 `driver_object`、guest IRQL 合规（符号链接创建/删除应在 `PASSIVE_LEVEL`，即 `current_irql == 0`——按公开 WDM 要求 enforcing `PASSIVE_LEVEL` 是正确的公开语义）；
  - 读取并校验两个 `UNICODE_STRING` 的 16 字节结构（`Length`/`MaximumLength`/`Buffer`），校验 `Length` 偶数、`Length <= MaximumLength`、`Length > 0` 时 `Buffer` 非空且 `guest_range_accessible(..., READ)`；任何 guest 内存不可读返回宿主层 `-1`（走 shim 参数 hostcall fault 保护）还是返回 `STATUS_INVALID_PARAMETER`？与现有 `shim_io_create_device` 风格一致：指针为 `NULL` 或 `UNICODE_STRING` 参数逻辑不合法返回 `STATUS_INVALID_PARAMETER`（写 RAX，返回 0），仅内部结构损坏/不可恢复状态返回 `-1`。
  - 名字格式与前缀检查、ASCII 大小写折叠规范化到 context 临时缓冲（不调用宿主机 locale `towupper`！用纯 ASCII `'a'..'z'` 映射保证跨平台确定性）；
  - 重复链接（`link_name` 已存在，大小写不敏感）返回 `STATUS_OBJECT_NAME_COLLISION`，不修改表；
  - 在 context 设备名表中查找 `device_name`（ASCII 不敏感匹配）且确认对应 `device_object` 仍在 `DriverObject->DeviceObject` 链上（遍历链时带 `WINDOWS_DRIVER_DEVICE_LIMIT` 上限防环）-> 找不到返回 `STATUS_OBJECT_NAME_INVALID`；找到后写入第一个空闲 `links` 槽位；无空槽返回 `STATUS_INSUFFICIENT_RESOURCES`。
- `shim_io_delete_symbolic_link`（guest `RCX`=`LinkName`）：同样 IRQL=PASSIVE 与字符串校验；找到对应 `link_name` 清零该槽位返回 `STATUS_SUCCESS`；找不到返回 `STATUS_OBJECT_NAME_NOT_FOUND`。
- `shim_io_create_device` 在成功把设备挂上链之后写入 `devices[]` 名表槽位（若 `device_name` 非空；若表满则回滚释放该设备并返回 `STATUS_INSUFFICIENT_RESOURCES`）；`shim_io_delete_device` 在确认摘除成功后同步清零该 `device_object` 对应的 `devices[]` 条目（链接残留允许存在但打开时会因目标设备不在链而解析失败——与 NT 悬挂链接在打开时报错的思路一致；不过 runner 的 `module_destroy` 仍会检查 `links` 是否全空，要求驱动在卸载前显式清理链接，强化良好卸载习惯）。

### 3.3 `kernel/user/driver_compat_windows_runner.c` 与 `kernel/include/abi/windows_driver_io.h`

- **不改内核 `main.c`、`syscall.c`、`manager.c`**。复用现有 endpoint IPC 与 Memory Broker 通道。
- 在 `kernel/include/abi/windows_driver_io.h` 增加一个枚举值（向后兼容：现有操作码 1..7 数值完全不变，旧客户端不调用 8 不受影响）：

```c
/* OPEN_NAMED: data[0] = (0 << 32) | OS_WINDOWS_DRIVER_IO_OPEN_NAMED;
 * data[1] = 0, data[2] = UTF-16LE name byte length (2..256, even), carries a
 * read-only or read/write MemoryObject capability containing the UTF-16LE
 * device/symbolic-link name without requiring trailing NUL. Replies use the
 * same format as OPEN (token in key, packed statuses in data[1]). */
OS_WINDOWS_DRIVER_IO_OPEN_NAMED = 8,
```

- runner 主循环收到 `operation == OS_WINDOWS_DRIVER_IO_OPEN_NAMED` 时分派到新函数 `runner_handle_open_named`：
  - 先校验 `session` 不需要（新会话）、`request->cap_flags == IPC_CAP_PRESENT`、`cap_handle` 合法、`cap_rights` 包含 `CAP_READ`、`name_bytes` 为偶数且 `2..=256`、MemoryObject 页数足够容纳 `name_bytes`（沿用现有 `SYS_MEMOBJ_GET_PAGES` 上限检查）；
  - 把名字映射到 runner 临时缓冲（`SYS_MEMOBJ_MAP` 到 `DRIVER_COMPAT_RUNNER_REQUEST_BASE` 或栈上固定 512 字节缓冲——映射到现有 `REQUEST_BASE` 需小心与后续 dispatch 使用的区域是否冲突；最简单是临时映射后**先 `memcpy` 到栈上 `uint16_t name_buf[128]` 再立即 `SYS_MEMOBJ_UNMAP`**，后续 `runner_dispatch` 的 IRP 准备不依赖该映射，零冲突！注意栈缓冲和 `discard_request_capability` 的顺序：`discard_request_capability(request, mapped=1)` 会 unmap runner 地址——由于我们已拷贝到栈上，调用 `discard_request_capability` 后栈数据仍在，干净释放资源）；
  - 调 `driver_compat_windows_shim_resolve_named_device` 解析出 `device_index`；失败时通过 `runner_reply_error` 回复对应 NTSTATUS（如 `0xC0000034` / `0xC000000D`），**不创建会话、不调 guest `IRP_MJ_CREATE`**；
  - 成功时走与 `runner_handle_open` 完全相同的 `runner_handle_open` 逻辑（建议将 `runner_handle_open` 抽出一个按 `device_index` 的内部实现函数 `runner_handle_open_index(const ipc_msg_t *request, uint32_t device_index, uint32_t reply_key_index)`，`OPEN` 与 `OPEN_NAMED` 共用，唯一差异是 `OPEN` 的回包 key 保持原行为：成功 `(token<<32)|OPEN`、错误时 `device_index` 或 `0` 与原代码保持一致——为避免改动现有 `OPEN` 回复键的兼容细节，`runner_handle_open_named` 在解析成功后可以直接构造一个栈上的 `open_request = *request` 并把 `open_request.data[0]` 设为 `os_windows_driver_io_request_key(OS_WINDOWS_DRIVER_IO_OPEN, device_index)`、`cap_handle=-1`、`cap_flags=0` 再调用现有 `runner_handle_open(&open_request, device_index)`，因为 `runner_handle_open` 内部不使用 `request->cap_handle` 做分配（它只用 guest heap 分配 FILE_OBJECT）！这样**几乎零改动复用现有 OPEN 全部逻辑**，回包 operation 字段也是 `OS_WINDOWS_DRIVER_IO_OPEN`——客户端按 `OPEN` 语义检查 `operation` 与 token 即可，文档里写清楚这一点，最简单可靠。）

### 3.4 `module_destroy` / `runner_orderly_stop` 卸载残留门禁

- `runner_orderly_stop` 在调用 `driver_compat_windows_module_destroy` 前，检查 driver context 的 `links` 表是否仍有 `active` 条目：
  - 若有：打印新串口标记 `windows-driver-compat: namespace links leaked at unload` 并按现有有序停止失败路径处理（`orderly stop failed` / abort / 非零 exit）。注意现状 `runner_orderly_stop` 的 `module_destroy` 失败会 `runner_abort_module()` 后 `runner_exit(43)`；把 `links` 残留检查并入 `module_destroy` 的条件返回 `-1` 也能自然走这条 exit 43 路径——推荐放在 `module_destroy` 内（与 MMIO 残留清理检查放在一起），这样 host model 测试和 runner 有序停止**共用同一条泄漏拒绝逻辑**，无需维护两份检查！
  - `module_clear_driver_context` 增加清零新数组，确保 `abort`/`destroy` 后彻底清理。

### 3.5 受影响文件清单汇总（后续实现时只改这些，全部待集成基线后动手）

| 文件 | 改动类型 | 预计规模 | 冲突评估（与在途工作） |
|---|---|---|---|
| `kernel/user/driver_compat_windows_shims.h` | 增枚举/结构体字段/声明，递增 context ABI version | ~50 行 | `shims.h` 当前在 `main` 干净（他人在改的是 `shims.c` 宏），仍需集成后再动 |
| `kernel/user/driver_compat_windows_shims.c` | 增 2 个 shim、context 设备/链接表维护、`module_destroy`（在 module.c）残留检查辅助、`resolve_named_device` | ~250 行 | **与在途 `shims.c` 宏修改位置不重叠**（在文件后部表与中部函数区），但仍应在集成合并后写 |
| `kernel/user/driver_compat_windows_module.c` | `module_destroy` 检查 `links` 残留；`module_clear_driver_context` 清表（若放 context 结构体内） | ~25 行 | 该文件在 `main` 当前未被他人在途修改 |
| `kernel/user/driver_compat_windows_runner.c` | 增 `runner_handle_open_named` + 主循环 1 个 `else if` 分支 | ~75 行 | 同 Round 1 的 `runner.c`（已由你们 integration 合并我的 Round 1，基于集成后版本改，不冲突） |
| `kernel/include/abi/windows_driver_io.h` | 枚举加 `OS_WINDOWS_DRIVER_IO_OPEN_NAMED = 8` 与注释 | ~10 行 | 纯尾部追加，向后兼容 |
| 新增 fixture / 客户端 / host test / 2 个脚本 | 新文件 | 新文件 | 零冲突 |

---

## 4. Host 模型回归测试计划（`tests/windows_wdm_namespace_host_test.c`）

预检驱动用 MinGW DDK + lld-link 编译为真实 PE32+ Native `.sys`，导入增加到 5 个：
`IoCreateDevice`、`IoDeleteDevice`、`IofCompleteRequest`、`IoCreateSymbolicLink`、`IoDeleteSymbolicLink`（在集成后的 profile 上静态审计必须为 `5 imports; 5 registered; 0 unsupported`）。

Host DBT 测试项（输出明确标 `HOST MODEL`）：
1. `IoCreateDevice` 用 `L"\\Device\\KimiWdmNs"`（3rd import 名字段写入 `devices[]`）成功，`DO_DEVICE_INITIALIZING` 被清除。
2. 正常 `IoCreateSymbolicLink(L"\\DosDevices\\KimiWdmNs", L"\\Device\\KimiWdmNs")` -> `STATUS_SUCCESS`。
3. 重复创建同名链接（含大小写变化如 `\dosdevices\KIMIWDMNS`）-> `STATUS_OBJECT_NAME_COLLISION`（`0xC0000035`），且表中仍只有 1 条 active。
4. 非法目标：`\Device\OtherNonexistentDevice` -> `STATUS_OBJECT_NAME_INVALID`（`0xC0000033`）；指向**别的模拟驱动**拥有的设备地址 -> 拒绝（不污染本驱动链）。
5. 非法 `LinkName`：空前缀、不带反斜杠、`Length` 为奇数、`Length > MaximumLength`、非 ASCII 字符 -> `STATUS_OBJECT_NAME_INVALID` 或 `STATUS_INVALID_PARAMETER` 对应分支。
6. 删除不存在的链接 -> `STATUS_OBJECT_NAME_NOT_FOUND`（`0xC0000034`）。
7. `driver_compat_windows_shim_resolve_named_device`：大小写混合名解析到正确 `device_index`；不存在名字返回 `0xC0000034`。
8. **悬挂目标防护**：在链接仍存在时调用 `IoDeleteDevice`（模拟驱动未按顺序删除）-> `module_destroy` 或 stop 门拒绝（或打开解析失败），符合选定契约。
9. **泄漏拒绝卸载**：先 `module_stop` 流程到 `STOPPED`（或按 `module_destroy` 契约），`links` 非空时 `driver_compat_windows_module_destroy` 返回非零拒绝销毁；清理链接后 `module_destroy` 成功。
10. ABI version 失配检查：用旧 `abi_version` 调 `driver_compat_windows_shim_binding_set_driver_context` 必须返回非零（验证 context 结构增大后的版本保护）。

## 5. 真实 OS 内 QEMU 测试计划与证据要求

### 5.1 正路径用例（默认 QEMU 门禁，`-Mode positive`）

数据面 fixture（一个 `.sys`）在 `DriverEntry` 里执行：
- `IoCreateDevice`（命名 `\Device\KimiWdmNs`）；
- `IoCreateSymbolicLink(\DosDevices\KimiWdmNs, \Device\KimiWdmNs)` 必须成功；
- 在 guest 内立刻做自测断言（若失败则返回对应失败 NTSTATUS 使 `DriverEntry` 失败，从而在 QEMU 串口触发 `DriverEntry execution failed` 并被脚本捕获）：
  - 第二次创建同名链接（换大小写）返回值必须等于 `0xC0000035`；
  - `IoDeleteSymbolicLink(L"\\DosDevices\\DefinitelyMissing9999")` 返回值必须等于 `0xC0000034`；
  - 若以上不符，DriverEntry 返回 `STATUS_UNSUCCESSFUL`（`0xC0000001`），测试直接失败——这比只看 runner 外层日志更强地证明 guest 分支语义正确。
- `DriverUnload` 显式 `IoDeleteSymbolicLink(L"\\DosDevices\\KimiWdmNs")`（返回值必须 `0`，失败则触发 guest fault fail-stop）再 `IoDeleteDevice`。

Ring 3 数据面客户端（manifest 授予 runner endpoint cap 0 + Memory Broker cap 1）：
1. 用 `OPEN_NAMED` + 混合大小写名字 `\DoSDeViCeS\kImIwDmNs`（带 MemoryObject 传 UTF-16 字节）请求打开：
   - 期望回包 `operation == OPEN`、非零 token、dispatch/io status 均为 0；
   - 发送现有 XOR/ECHO IOCTL 验证该会话数据通路正常；
   - 打印 `windows WDM namespace test: OPEN_BY_NAME mixed-case PASS`。
2. 负向 `OPEN_NAMED`（均验证未建立会话、可继续用原 token 通信）：
   - 名字 `\DosDevices\NoSuchLink` -> 期望回复 status 为 `0xC0000034`（`STATUS_OBJECT_NAME_NOT_FOUND`），打印 `windows WDM namespace test: unknown name rejected 0xC0000034 PASS`；
   - 奇数长度字节数（如 `name_bytes = 7`）-> 期望 `0xC000000D`（`STATUS_INVALID_PARAMETER`），打印 `windows WDM namespace test: odd name length rejected PASS`；
   - 超出上限的 `name_bytes`（如 `300`）-> 期望 `0xC000000D`。
3. 客户端正常 CLOSE 会话 -> 打印 `windows WDM namespace client: PASS` 并退出 0（或保持会话交给停止回收，沿用 Round 1 模式）。
4. 隔离性补充断言（可通过第二个独立 runner 或 host 检查覆盖）：两个 runner 的 `links` 数组位于各自独立的 runner 进程地址空间，runner A 的 `resolve_named_device` 无法看到 runner B 的链接；在 host 模型测试中显式建立两个独立 `module` 实例（A 有链接、B 无链接），验证在 B 上解析 A 的名字返回 `STATUS_OBJECT_NAME_NOT_FOUND`——证明沙箱间名字隔离（无需额外 OS 多驱动清单，但若要更强可在 QEMU 同跑 Null 与一个名字冲突测试 fixture 验证互不影响；建议同时放 `-RunIsolationPair` 开关测两个同名链接的不同 driver ID runner 各自独立解析到各自设备）。

控制面与重启（复用 Round 1 已验证的 `user:windows-driver-stop-test` 控制端点模式）：
- 确认 `DriverEntry` #1 与 `OPEN_BY_NAME` PASS 后发起 STOP -> 重启 -> 在重启后的 runner 上再次 `OPEN_NAMED` + IOCTL 成功，证明名称表随新实例正确重建（依赖 `module_destroy`/`abort` 清空 context 及全新 runner BSS）。

**必需串口 markers（脚本 required markers 列表）**：
- `driver-manager: accepted boot manifest manifest:driver:windows-wdm-ns (id 65032)`（选用未占用 id，实现时检查全仓库 ID 冲突）
- `windows WDM namespace fixture guest self-checks armed`（可选，由 runner/驱动状态确认；主要靠 DriverEntry 成功后 IOCTL/OPEN 间接证明 guest 断言通过）
- `windows WDM namespace test: OPEN_BY_NAME mixed-case PASS`
- `windows WDM namespace test: unknown name rejected 0xC0000034 PASS`
- `windows WDM namespace test: odd name length rejected PASS`
- `windows WDM namespace client: PASS`
- `windows-driver-compat: DriverEntry completed; guest isolated`（至少 2 次，分别属于初始与重启实例，用顺序链锚定）
- `windows-driver-compat: DriverUnload starting` / `windows-driver-compat: DriverUnload completed`
- `windows-driver-compat: orderly stop completed`
- `[user:...] windows driver runner exit status = 0`（对应 id 65032 的线程标签）
- 重启后的 `windows WDM namespace test: post-restart OPEN_BY_NAME PASS`
- `M9-OK`、`M10 driver isolation active`

**失败判据（badPatterns）**：`KERNEL PANIC`、`windows driver guest fault`、`windows driver runner exit status = [1-9]`（负向泄漏测试专用脚本除外）、`namespace links leaked at unload`（正测）、各测试程序 `FAIL`、缺失上述 markers 或因果顺序链断裂。

### 5.2 负向卸载泄漏用例（独立 QEMU 运行，预期测试整体门禁判“符合预期失败”通过）

用 `-DNAME_LEAK_UNLOAD` 宏编译第二个变体 fixture：其 `DriverUnload` **故意不调用** `IoDeleteSymbolicLink`（仍调用 `IoDeleteDevice`）。
- 触发 manager STOP 后，期望串口出现 `namespace links leaked at unload`（或 `module_destroy` 失败路径）以及 runner 非零退出（如 `windows driver runner exit status = 43`），且出现非零/失败标记而非内核 panic。
- 脚本门禁反向断言：必须出现泄漏拒绝标记、必须出现对应非零 runner exit、不得出现 `KERNEL PANIC`，整体脚本打印 `Windows WDM namespace leak negative gate PASS`。
- 这个负向用例证明“驱动漏删链接会被 runner 拒绝静默清理”是真实生效的，不是纸面规则。

### 5.3 证据与记录要求（与 Round 1 相同或更严）

1. 所有 `.sys` 和 ELF 由宿主交叉编译器生成，记录编译器/链接器版本、DDK 头路径与 SHA-256、每个 `.sys` 与 `.elf` 的 SHA-256、Limine BLAKE2b 哈希重算日志。
2. 提供**本分支集成 commit 新编**的内核与 runner（不能拿旧 kernel.elf 糊弄）；私有 ESP 用 `build/windows-null-qemu/esp-null` 拷贝并替换 kernel.elf 后重算全部哈希。
3. 归档完整 `serial.log`、门禁摘要 `run.log`、host 测试输出、fixture `build.log`（含 `objdump -p` 导入表与 `audit-windows-driver-imports.py` 的 `5 imports; 5 registered; 0 unsupported`）到 `docs/evidence/windows-wdm-namespace-round2/`。
4. 支持矩阵新增行必须写明：
   - `IoCreateSymbolicLink` / `IoDeleteSymbolicLink`：受限沙箱模型实现（PASSIVE_LEVEL、每 runner 私有命名空间、上限 16 条、ASCII 名称折叠、目标限本驱动设备链、卸载残留拒绝 `module_destroy`）；
   - `OPEN_NAMED` 客户端协议：仅本 OS 测试 RPC 扩展，**不是** Windows 用户态 `CreateFileW`/`ZwOpenFile`；
   - 未支持全局 `\Global??`、`\Sessions\...`、符号链接重定向链（symlink -> symlink）、对象目录 ACL、跨驱动链接到非本驱动设备、非 ASCII 大小写折叠；Ring 3 DBT guest 执行而非 Ring 0。
