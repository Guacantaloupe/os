# `RtlFreeUnicodeString` guest 池归属安全释放切片报告

> 日期：2026-12-25
> 基线：`windows-integration-r2` @ `58f180b5d2abc8ad78f335f15feadd6ef25d0dc3`（deepseek `011` 指定基线）
> 分支：`kimi/windows-rtl-free-us-r8`（worktree `C:\Users\scree\Desktop\os-kimi-win-pool`，未 push 远端）
> 边界：OS 证据均来自自研 OS 在 x86-64 QEMU 内的 Ring 3 DBT runner 沙箱执行 `.sys`；未在 Windows 宿主内核或 Windows VM 运行任何 `.sys`。自研 fixture 证据与真实 Microsoft 驱动回归严格分开。

## 1. 现有池分配/释放模型审计结论（先审计后实现）

- **池块归属元数据存放在宿主侧 `instance->heap_allocations[]` 数组中**（每项 `{guest_offset, size, allocation_tag}`，`driver_compat_dbt.h:103-109`，数组在 `instance` 结构内，`driver_compat_dbt.h:244`），**guest 代码无法写入或伪造这个宿主表**。
- `ExAllocatePool2` / `ExAllocatePoolWithTag` 调用 `driver_compat_x64_guest_heap_alloc_tagged` 分配，由 `guest_heap_alloc_for_state`（`driver_compat_dbt.c:5066-5133`）在宿主侧登记精确 `guest_offset`（16 字节对齐）、`size`（16 字节向上对齐）与 `allocation_tag`。guest 内不存在由 guest 可写的伪造“池头”来骗过归属判断的问题。
- `driver_compat_x64_guest_heap_free` 调用 `guest_heap_free_for_state(..., require_tag=0, required_state=DRIVER_COMPAT_X64_SERVICING_HOSTCALL)`（`driver_compat_dbt.c:5334-5401`）：
  - 要求当前处于 `SERVICING_HOSTCALL` 状态（guest `DriverEntry`/IRP 回调调 shim 时正处此状态）；
  - **只匹配 `allocation->guest_offset == guest_address` 的精确分配基址**——栈指针、`.data` 静态地址、镜像代码地址、分配内部偏移指针（`base+16`）和已经从表移除的陈旧指针都匹配不到，返回 `-1`；
  - `require_tag=0`（无标签释放）**不要求匹配原分配 tag**，与 NT `ExFreePool`/`RtlFreeUnicodeString` 可以释放由 `ExAllocatePoolWithTag` 带标签分配的 Buffer 语义一致（`shim_ex_free_pool` 在 tag=0 时也正是调用这个函数，见 `shims.c` `shim_ex_free_pool`）；
  - 找到后才将整块 guest 内存清零、压缩移除宿主分配表项并返回 `0`；找不到时**不修改任何池内存和分配表**，返回 `-1`（hostcall 拒绝 → DBT `HOSTCALL_REJECTED` guest fault）。
- 与 `shim_ex_free_pool` 一致的额外保护：`ExFreePool` shim 还会拒绝释放 Storport 跟踪池块、`bus_driver_object`/`physical_device_object`/`attached_device_object` 和本驱动链上的 `DEVICE_OBJECT`（`windows_driver_owns_device`）。本切片**完整复用了这三层保护**——例如把 `DEVICE_OBJECT` 指针塞进 `US.Buffer` 虽然该地址确实在 `heap_allocations` 中，但设备所有权 guard 会先拒绝，不能把一个活的设备对象当字符串释放。

**结论：现有 pool 模型能在宿主侧严格证明“本沙箱 live pool 基址”归属，不需要任何尽力而为式释放，因此可以实现安全切片（未修改 `driver_compat_dbt.c`）。**

## 2. Shim 精确语义与明确批准的副作用

- WDK `10.0.26100.6584` `km/wdm.h:14392-14399`：`VOID NTSYSAPI RtlFreeUnicodeString(PUNICODE_STRING UnicodeString)`，`_IRQL_requires_max_(PASSIVE_LEVEL)`。新 shim ID `DRIVER_COMPAT_WINDOWS_SHIM_RTL_FREE_UNICODE_STRING = 0x57494E71U`（`nt_io_device_exports` 95→96 项）；**context ABI 保持 `31U` 不变**，无 Wire RPC 改动。
- 执行顺序（**所有校验在释放池之前**，因此失败绝不释放池也绝不改 `UNICODE_STRING`）：
  1. `context` 有效且 `context->current_irql == 0`（PASSIVE_LEVEL）；非 PASSIVE 返回 `-1` fail-closed。
  2. `UnicodeString` 指针非 0、2 字节对齐、16 字节区间在 guest 中**既可读也可写**且 16 字节读取成功；失败返回 `-1`（只读 US 结构在任何池释放前就被拒绝）。
  3. `Buffer == NULL`：只把 16 字节 `UNICODE_STRING` 清零写回（安全处理空释放、天然幂等——对同一个已清零 US 再调一次仍走此安全路径），返回正常。
  4. `Buffer != NULL`：依次做 Storport 池保护、合成 PDO/总线设备保护、`windows_driver_owns_device` 设备保护（任一命中返回 `-1`）；然后**预检宿主 `heap_allocations` 表存在 `guest_offset == Buffer` 的 live 项**（不存在——栈/静态/内部偏移/野地址/陈旧双释放——返回 `-1`）；并检查 US 结构自身 16 字节区间**不与被释放池块区间重叠**（防止把清零数据写进已释放块，重叠返回 `-1`）。
  5. 调用 `driver_compat_x64_guest_heap_free` 释放；返回非 0 则原样 fail-closed（`-1`）。
  6. 释放成功后写入 16 字节全 0 清 `UNICODE_STRING`。**明确说明 Windows 语义副作用：成功后 `Length = 0`、`MaximumLength = 0`、`Buffer = NULL`**（deepseek 要求“若做此副作用需在证据中明确”，此处及测试中显式断言全 16 字节为 0）。
- `Length`/`MaximumLength` 从不用于读取或遍历 `Buffer`：本模型根本不读取 Buffer 内容，只按宿主块头记录释放；因此即使调用方传入垃圾 `Length=0xFFFF > MaximumLength` 且大于真实分配块大小，也不会发生越界读（host 与 OS 正路径均实测通过）。VOID 函数失败时通过 hostcall `-1` 使 guest 进入 `HOSTCALL_REJECTED` 故障而不是返回假成功。

## 3. 改动文件清单

- `kernel/user/driver_compat_windows_shims.h`：新增 shim ID 宏（context 结构未动，ABI 仍 `31U`）。
- `kernel/user/driver_compat_windows_shims.c`：新增 `shim_rtl_free_unicode_string` 与导出表项。
- 新增测试与脚本（均未修改他人共享测试脚本）：
  - `tests/windows_rtl_free_us_host_test.c` + `scripts/test-windows-rtl-free-us-host.ps1`（4 组 host PASS）。
  - `tests/fixtures/windows_wdm_rtl_free_us_driver.c` + `scripts/build-windows-wdm-rtl-free-us-fixture.ps1`（自包含 x64 ABI 声明 + `llvm-dlltool` 本地导入库；编出 1 个正路径和 3 个负路径变体）。
  - `kernel/user/windows_rtl_free_us_client.c` + `config/driver-windows-rtl-free-us-client.json` + `scripts/test-windows-rtl-free-us-qemu.ps1`（`-Mode All/positive/negative` 门禁）。

## 4. Host 模型证据（非 OS 运行证据）

命令：
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-rtl-free-us-host.ps1
```
归档 `host-model.log`（`exit=0`），4 组 PASS：
1. 正路径：`ExAllocatePool2` 分配释放并核 `heap_allocations` 条目实际移除且 US 全零；带 tag 分配的垃圾 `Length=0xFFFF>MaxLength` 安全释放；`Buffer=NULL` 及同一 US 连续两次释放均安全且字段为 0。
2. 非池 Buffer（静态镜像地址、不可读高地址、未分配野地址、guest 栈地址）、活动块内部偏移指针（`base+16`）、以及**陈旧指针拷贝的二次释放**全部被拒（`HOSTCALL_REJECTED` fault），且失败前后池分配表计数不变、US 原字节不变、相邻 live 池块内容与地址完全未损。
3. `DeviceObject` Buffer guard 拒绝且驱动设备链不变；非 PASSIVE IRQL 拒绝且池块保留（恢复 IRQL 0 后同一 US 可正常释放）。
4. 奇数错位 US 指针拒绝（池块保留）、US 结构落在被释放 Buffer 块内重叠拒绝（池块保留，随后正常 US 成功释放该块）。

## 5. OS QEMU 证据（稳定 `-KernelImage`）

全部使用稳定预编译内核（SHA-256 `ec639a29…b1688`），`BaseEsp` 私有副本。复现命令：
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-rtl-free-us-qemu.ps1 -Mode All `
  -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
  -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
  -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' -WaitSeconds 120
```

### 5.1 正路径（自研 fixture `wdm_usfree.sys`）
- Fixture SHA-256：`dbcae71575f48d97ee8aee9c51ab562162416a8ab87a65b79f161f9d0d74b04e`（导入审计 `0 unsupported`、含 `RtlFreeUnicodeString` `OK`）。
- guest `DriverEntry` 自检 pool2/带 tag 池释放、垃圾 `Length` 不越界、`NULL` 幂等与 US 清零全部成功；IOCTL 回调内也分配并调用 `RtlFreeUnicodeString` 释放池块后完成 XOR IOCTL。客户端验证 IOCTL 数据正确、负 IOCTL 返回 `0xC0000010`（3221225488），STOP→`DriverUnload`→exit 0→重启→重启后 IOCTL 再 PASS。
- 判定：`Windows RtlFreeUnicodeString positive QEMU PASS`（`bad=False missing=0 orderErr=`）。
- 归档 `positive/serial.log` SHA-256：`e221fce3b5d727daf757ce2940299270bc32570a7a1607f5ff974ac36e04518f`。

### 5.2 三个独立 OS 负路径（每个负例只针对一层防护机制）
三种负例变体均要求：串口有 `DriverEntry execution failed` → **`windows driver guest fault = 7`**（`HOSTCALL_REJECTED`）→ **`entry NTSTATUS = 0`**（证明是 hostcall 拒绝 fault 而非 DriverEntry 返回 NTSTATUS 错误码）→ **`windows driver runner exit status = 9`**，并且**没有 `DriverEntry completed`、没有 `orderly stop completed`、无 `KERNEL PANIC`**，系统正常到 `M9-OK`/`M10`。

| 负路径模式（driver id / 名称） | Fixture SHA-256 | 唯一能被拒绝的防护层与证明点 | 归档串口 SHA-256 |
| --- | --- | --- | --- |
| 非池静态 Buffer（`US_NEG_MODE=1`） | `3e6a527fe5ddaf778ed3005dd1837bd029a642e77bda683b551ccfa01d990d28` | `US.Buffer` 指向可写静态 `.data`（不是池地址，其它池块/设备检查均不适用）——只有 `heap_allocations` live 归属校验能拒绝 | `96303b1f90190035f7aaaa96506cb96239b58311ea0ba753dbbd3b0898e70137`（`non-pool Buffer negative QEMU PASS`） |
| 陈旧指针双释放（`US_NEG_MODE=2`） | `a6e4194c46c0f6f93c24151ce4de2712dc252a99ed9e036513f58aecb871ba95` | 先对同一 Buffer 正常 `RtlFreeUnicodeString` 成功并清零，再用保存的旧地址新建 US 释放——US 可写、地址是原池基址，只有宿主 live 分配表移除生效才会拒绝 | `ec23ba4e9db7493fc85a6e1cd1f2968f0bb2c76c15dfcc541d20089349edca8a`（`stale double-free negative QEMU PASS`） |
| `DeviceObject` 作 Buffer（`US_NEG_MODE=3`） | `05e2c35d62870189e36d6c1be418d608adc50152c40d6906a480cbb9c6d25d10` | `Buffer` 指向一台真实活的设备对象（确实在 `heap_allocations` 表中）——只有 `windows_driver_owns_device` 设备保护能拒绝，否则真会把设备块释放掉 | `d224acef274058959cac951544c3808abaa13193c619ba80b1faf96c6fb8b889`（`DeviceObject Buffer guard negative QEMU PASS`） |

## 6. 交叉回归与静态导入变化（分开标注）

### OS 运行交叉回归（ABI 31 不变）
- 全量 `scripts/test-windows-driver-compat-host.ps1` PASS（`exit=0`）。
- 真实 Microsoft `Null.sys` 与 `volume.sys` 生命周期/I/O OS QEMU 回归（`test-windows-real-drivers-qemu.ps1 -Mode All`，稳定 `-KernelImage`）全部 PASS（`real_qemu_exit=0`）。归档真实驱动串口哈希在证据目录 `real-null-regression/`、`real-volume-regression/`（精确 SHA-256：`ffed3f7c67489073a850193ed5fc2a40ebec8e17c4578b84ef5cf31037f413e5` / `f76167baf220a0ec2ca2202c7d9fc1ebb1520eaa90e7a6470e759aee4d3f0b99`）。

### 静态导入缺口变化（仅静态导入覆盖，非运行证据）
`driver-import-scan-after-usfree.json`（485 个 AMD64 Native `.sys`）：
- `RtlFreeUnicodeString`（原缺失 **200**）从缺失榜移除。
- 新 Top 缺失：`IoWMIRegistrationControl`(250)、`ObReferenceObjectByHandle`(190)、`MmMapLockedPagesSpecifyCache`(183)、`_vsnwprintf`(172)、`IoAllocateWorkItem`(164)、`IoFreeWorkItem`(162)、`IoFreeMdl`(152)、`IoAllocateMdl`(148)、`ObfReferenceObject`(143) 等。
- 静态 0 缺失 ntoskrnl-only 名单未变化，**OS 跑通生命周期的真实微软驱动仍只有 `Null.sys` 和 `volume.sys`**。

## 7. 未验证范围与 `RtlInitAnsiString` 单独立项建议（未实现）

- 仅处理池块释放与 US 清零：不模拟 NT 分页/非分页池页权限回收（guest 池区内存仍映射，但块内容清零且宿主表移除）、池配额记账、特殊 `POOL_FLAGS` 或 `ExFreePoolWithTag` 的调用方自定义标签策略之外的语义。VOID 失败统一走 guest `HOSTCALL_REJECTED` fault（会让故障驱动停止，符合“不破坏池”安全目标，而非驱动容错恢复路径）。
- `FILE_OBJECT` 或 runner 内部非链上池对象若被恶意伪造进 `Buffer`：本切片防护层与 `shim_ex_free_pool` 完全一致（设备/总线/Storport 保护 + live 池块基址匹配），未额外维护“所有 runner 内部池对象类型表”；已在报告中如实说明该边界。
- **单独立项建议（未在本提交实现）**：`RtlInitAnsiString`（纯函数：输入 NUL 结尾 ANSI 串或 NULL，写 `UNICODE_STRING`？注意 `RtlInitAnsiString` 填的是 **`ANSI_STRING`（16 字节同布局）**、NUL 扫描上限有界、栈/静态字符串只写 `Length`/`MaximumLength`/`Buffer` 不分配池，因此**无需池归属模型**、风险很低；`RtlInitUnicodeString` 已在本 profile 中注册。若要下一轮做 `RtlInitAnsiString`，单独开提交并附纯字符串长度/NULL/有界扫描正负测试即可）。
