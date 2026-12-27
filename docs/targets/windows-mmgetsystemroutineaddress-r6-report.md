# Windows `.sys` 第六轮报告：`MmGetSystemRoutineAddress` 最小白名单动态解析模型（首批 `RtlGetVersion` / `KeGetCurrentIrql`）

> 日期：2026-12-25
> 基线：`windows-integration-r2` @ `350b67ed02e24595b0b43008ef4a7ef49e9ec8d2`（deepseek `009` 指定基线）
> 分支：`kimi/windows-mgsra-r6`（worktree `C:\Users\scree\Desktop\os-kimi-win-r6`，未 push 远端）
> 边界：OS 证据来自自研 OS 在 x86-64 QEMU 内的 Ring 3 DBT runner 沙箱执行 `.sys`；宿主机仅做编译和只读 PE 静态检查，未在 Windows 宿主内核或 Windows VM 中运行任何 `.sys`。自研 fixture 证据与真实 Microsoft 驱动回归严格分开标注。

## 1. 结论摘要

按 deepseek `009` 批准的三点全部实现，未超批准范围：

1. **加载期预分配白名单 thunk（不改 `driver_compat_dbt.c`、无 Wire RPC、context ABI 保持 `29U` 不变）**：
   - 新增 `driver_compat_windows_pe_load_ex`（`pe.c`/`pe.h`），原有 `driver_compat_windows_pe_load` 作为包装函数以 `NULL, 0` 参数委托调用它（**所有既有 `pe_load` 调用者签名与行为完全不变**）。
   - `driver_compat_windows_module_load`（`module.c`）仅在 profile 为 `NT_IO_DEVICE_10_0_26100_9974_V2` 时传入固定的两个白名单 `shim_id`：`DRIVER_COMPAT_WINDOWS_SHIM_RTL_GET_VERSION` 和 `DRIVER_COMPAT_WINDOWS_SHIM_KE_GET_CURRENT_IRQL`。白名单数组在 `module.c` 定义，`pe.c` 保持纯加载层不引用 shim 常量。
   - 预分配在 `pe_load_ex` 中 `driver_compat_windows_pe_prepare` 之后、`driver_compat_x64_init_mapped_with_storage` 之前进行：按 `shim_id` 去重（已在静态导入 thunk 列表中的跳过），追加到**单次调用栈上的局部 `hostcall_ids[]`**；随后由既有 `init_mapped` 为它们生成真实 `0F 0B <shim_id> C3` hostcall thunk 机器码与 verified boundary（`hostcall_thunk_start = image_size`，`heap_base` 自动后移，无堆重叠）。
   - 容量/失败/重入安全：拒绝空指针非零 count、`shim_id == 0` 或 `HOSTCALL_ID_INVALID`；每次追加前检查 `hostcall_count < DRIVER_COMPAT_X64_HOSTCALL_MAX`（256）和 `image_size + (hostcall_count+1)*7 <= DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX`。任何预分配或 `init_mapped` 失败统一走 `load_fail`：`driver_compat_x64_destroy` + 擦除 `guest_storage`/`boundary_storage` + 返回 `-1`，不残留半初始化状态。无全局可变状态，模块卸载重启后下一代重新加载同样工作（OS 内实测两轮加载均通过）。
2. **运行时 `MmGetSystemRoutineAddress` shim（`DRIVER_COMPAT_WINDOWS_SHIM_MM_GET_SYSTEM_ROUTINE_ADDRESS = 0x57494E6DU`，导出表 91→92 项）**：
   - 只识别两个白名单名字的 UTF-16 **大小写敏感**精确码元匹配（`RtlGetVersion` 26 字节、`KeGetCurrentIrql` 32 字节），其余名字一律返回 NULL。
   - 仅允许 PASSIVE_LEVEL（`context->current_irql == 0`）；IRQL 非 0 返回 NULL（host 实测）。WDK `km/wdm.h:14041` 标注 `_IRQL_requires_max_(PASSIVE_LEVEL)`。
   - 参数校验：`SystemRoutineName` 非 0 且 16 字节 `UNICODE_STRING` 可读；`Length != 0` 且偶数、`Length <= MaximumLength`、`Length <= 64`（局部缓冲 `raw[64]` 无溢出）；`Buffer` 非 0、2 字节对齐且 `Length` 字节可读——任一失败返回 NULL。
   - 白名单命中后在 `guest->hostcall_ids` 中找到对应 `shim_id` 索引，计算 `hostcall_thunk_start + index*7` 并复核 `< code_size` 且 `driver_compat_x64_is_verified_entry` 为真才写入 `*return_value`。**只返回 guest thunk 偏移地址，绝不返回宿主指针或伪造地址**。所有负例均正常返回 NULL（C handler 返回 0），不以 hostcall 崩溃拒绝调用方。

## 2. deepseek 要求的 6 项测试覆盖对照

| 要求的测试项 | 覆盖方式与结果（均 PASS） |
| --- | --- |
| 白名单名字成功解析并**实际通过返回 thunk 调用** | 自研 fixture `DriverEntry` 把返回指针强转为函数指针并用真实间接调用执行：`RtlGetVersion` 分别测 `0x114` 普通结构与 `0x11C` EX 结构（校验 status=0、版本 `10.0.0.26100`、platform=2、EX 工作站 product type `info[282]==1`），`KeGetCurrentIrql` 调用返回 IRQL 0。Host 测试还直接核对返回地址处的机器码字节恰为 `0F 0B <预期 shim_id> C3` 且 `is_verified_entry` 为真 |
| 非白名单名字、错误大小写、空/过长/非法字符串返回 NULL | OS fixture 覆盖：`rtlgetversion`/`Rtlgetversion`/`RtlGetversion`/`kegetcurrentirql`/`KeGetCurrentIRQL` 5 种错大小写，空 `Length`、奇数 `Length=25`、超长 200 字节、`Buffer=NULL`、奇对齐 `Buffer`、`Length>MaximumLength`、不可读高地址 `0xFFFFFFF0`、NULL 指针参数，全部断言返回 NULL。Host 另加内嵌 NUL 字符串与不可读 US 结构体指针负例 |
| 非法 IRQL 返回 NULL | Host 模型设 `current_irql=2, irql_depth=1, irql_stack[0]=2`（DISPATCH_LEVEL）调用 `MmGetSystemRoutineAddress("RtlGetVersion")`，断言干净返回 NULL（`0x0`）且 hostcall 本身成功返回（非异常 trap）。OS 中 `DriverEntry` 本身处于 IRQL 0，因此该项 IRQL 负例标注为 host 覆盖 |
| 白名单函数**未静态导入**时仍能通过 `MmGetSystemRoutineAddress` 调用 | fixture `wdm_mgsra.sys` **静态只导入 `MmGetSystemRoutineAddress` 1 个符号**（审计 `1 imports; 1 registered; 0 unsupported`）。Host 检查加载后 `hostcall_ids` 恰有 3 项（1 个静态导入 + 2 个预分配白名单），两个白名单函数在二进制中完全未静态导入，仍靠动态返回 thunk 调用成功 |
| 未批准 shim（trap/ETW/StorPort）确实返回 NULL | OS fixture 逐个断言全部返回 NULL：`KeBugCheckEx`、`__C_specific_handler`（trap）；`EtwWriteTransfer`、`EtwSetInformation`、`EtwRegister`、`EtwUnregister`（ETW）；`StorPortInitialize`、`StorPortDeviceBusy`（StorPort 非 ntoskrnl）；另测已注册但不在白名单的 `ZwOpenKey`、`RtlInitUnicodeString`、未注册的 `RtlQueryRegistryValuesEx` 以及 `MmGetSystemRoutineAddress` 自身也全部返回 NULL |
| 静态导入缺口和真实驱动回归结果分开标注 | 第 5、6 节分开列出：第 5 节为 485 驱动静态导入变化（非运行证据）；第 4 节与第 6 节为 OS QEMU 运行结果（自研 fixture 与真实 Microsoft 驱动分开标注） |

## 3. 文件改动清单

- `kernel/user/driver_compat_windows_pe.h`：声明 `driver_compat_windows_pe_load_ex`。
- `kernel/user/driver_compat_windows_pe.c`：`pe_load_ex` 含白名单预分配去重/容量/fail-closed 清理逻辑；原 `driver_compat_windows_pe_load` 改为薄包装委托。
- `kernel/user/driver_compat_windows_module.c`：`module_load` 在 `NT_IO_DEVICE_10_0_26100_9974_V2` profile 下把两个白名单 `shim_id` 传给 `pe_load_ex`。
- `kernel/user/driver_compat_windows_shims.h`：新增 shim ID 宏（`0x57494E6D`）；context 结构未改，ABI 仍为 `29U`。
- `kernel/user/driver_compat_windows_shims.c`：新增 `shim_mm_get_system_routine_address` 并加入 `nt_io_device_exports`。
- 新增测试与脚本：
  - `tests/windows_mgsra_host_test.c` + `scripts/test-windows-mgsra-host.ps1`（5 组 host PASS）。
  - `tests/fixtures/windows_wdm_mgsra_driver.c` + `scripts/build-windows-wdm-mgsra-fixture.ps1`（自包含 x64 ABI 声明、`-mno-sse*` 编译、DIR64 重定位锚点、用 `llvm-dlltool` 从 `.def` 生成本地 1 符号导入库链接）。
  - `scripts/test-windows-mgsra-qemu.ps1`（私有 ESP 副本、稳定 `-KernelImage`、Limine 哈希重算、双次 DriverEntry 与有序卸载重启门禁）。

## 4. Host 模型证据（非 OS 运行证据）

执行命令（worktree 根目录，均实测 `exit=0`）：
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-mgsra-host.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-driver-compat-host.ps1
```
归档在 `docs/evidence/windows-mgsra-r6/`：
- `mgsra-host-model.log`：5 组 PASS（预分配去重恰好 1 份且伴随 1 个静态导入、fixture DriverEntry 在 host DBT 内间接调用解析 thunk 成功、返回地址处机器码恰为 `0F0B<shim_id>C3`、IRQL/内嵌 NUL/奇对齐/US 指针负例、`pe_load_ex` 坏输入 fail-closed 与 `shim_id` 去重）。
- `full-windows-host-suite.log`：全量 `test-windows-driver-compat-host.ps1` `exit=0`（确认 `pe_load` 包装委托对所有既有调用者零回归）。

## 5. 静态导入缺口变化（静态数据，不是 OS 运行证据）

复现命令：
```powershell
python scripts/audit-windows-real-driver-gaps.py --output build/scan.json
```
归档 `driver-import-scan-after-mgsra.json`（扫描 `485` 个 AMD64 Native `.sys`）：
- `MmGetSystemRoutineAddress`（此前缺失 `301` 个驱动、排名第 1）从缺失榜移除。
- 新 Top 缺失 `ntoskrnl.exe` 符号：`IoWMIRegistrationControl`(**250**)、`RtlFreeUnicodeString`(200)、`ObReferenceObjectByHandle`(190)、`MmMapLockedPagesSpecifyCache`(183)、`DbgPrintEx`(180)、`_vsnwprintf`(172)、`IoAllocateWorkItem`(164)、`IoFreeWorkItem`(162)、`KeEnterCriticalRegion`/`KeLeaveCriticalRegion`(各 157) 等。
- 静态 ntoskrnl-only 零缺失导入名单**没有新增**（仍为 `null.sys` 27、`volume.sys` 7、`WdBoot.sys` 1、`hwpolicy.sys` 0；考虑已注册 `storport.sys` 的静态全齐名单也同样未新增）——多数用 `MmGetSystemRoutineAddress` 的真实驱动还缺 WMI、Rtl 字符串、`DbgPrintEx`、MDL/工作项等其它导入。

## 6. OS QEMU 运行证据（稳定 `-KernelImage`）

全部使用稳定预编译内核 `C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf`（SHA-256 `ec639a29be0a431e7f5d828c3740d8202aa90eff1670789cc6075f1c278b1688`），`BaseEsp` 为 `C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null` 私有副本，`Firmware` 为 `C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd`。

1. **`MmGetSystemRoutineAddress` fixture OS QEMU（自研 fixture，非微软驱动）**
   - 复现命令（默认带 host 预检，已实测 `exit=0`）：
     ```powershell
     powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-mgsra-qemu.ps1 `
       -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
       -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
       -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' `
       -WaitSeconds 150
     ```
   - 运行目录：`build/windows-mgsra-qemu/20261225-073917-686`。
   - fixture `wdm_mgsra.sys` SHA-256：`8e2dd846a5d2b73a616488ad8989ae71e6093aaf0e2e21d29d5ae053c2444110`（审计 `1 imports; 1 registered; 0 unsupported`）。
   - 判定：`Windows MmGetSystemRoutineAddress fixture QEMU PASS (dynamic thunk calls + NULL negatives + restart)`，`bad=False missing=0 orderErr= entryCount=2`。
   - 串口事实：第 1 次 `DriverEntry completed; guest isolated`（guest 内部实际间接调用了通过 `MmGetSystemRoutineAddress` 解析出的 `RtlGetVersion` 与 `KeGetCurrentIrql` thunk 并完成 19 组正负自检）→ `endpoint request service active` → `orderly stop requested for KimiWdmMgsra (id 65120)` → `DriverUnload starting` → `DriverUnload completed` → `orderly stop completed` → `exit status = 0` → `driver-manager: started manifest 65120 (KimiWdmMgsra)` → 第 2 次 `DriverEntry completed`（重新加载、重新预分配 thunk 并再次全部通过自检）→ 控制端 `PASS`。
   - 归档 `mgsra-qemu/serial.log` SHA-256：**`5cf6f8669f30e9172e2daf1181d8150a1645604afcbaa6429e34c842282c53db`**。
2. **既有功能与真实 Microsoft 驱动 OS 回归（同一串行脚本批次全部 `exit=0`）**
   - 真实 `Null.sys` 全生命周期+I/O+命名空间+IOCTL：`Windows real Null.sys lifecycle+namespace+IOCTL QEMU PASS`；归档 `reg-null/serial.log` SHA-256 `245c2c5069554c67c1e9de31203249238c15382a862ec106812c1de7b0db4c4d`（含 `windows real Null client: PASS` 已核对）。
   - 真实 `volume.sys` 生命周期：`Windows real volume.sys lifecycle QEMU PASS`；归档 `reg-volume/serial.log` SHA-256 `84f260df4a02556e878940e6b4d2b794fd317010619e91f8abaa6000d92d1df0`。
   - 命名空间/符号链接正路径 `reg-positive/serial.log` SHA-256 `d6ffb18943632a7a9babd202a4098e17019f021288c06c53335b03fe972060a0`（`Windows WDM namespace QEMU positive PASS`）；泄漏负向 `reg-leak/serial.log` SHA-256 `4b153e5eae23519786c2c30d5d45860c347139934a31cd0b4f43dea98842b8a5`（泄漏拒绝 `exit status = 43` PASS）。
   - ETW fixture `reg-etw/serial.log` SHA-256 `3bc83e04a6d803939c28425aa156cc3b10d9399e017d1d8f95bdfd104e40d3aa`（`Windows minimal ETW model fixture QEMU PASS`）。
   - 汇总日志归档 `combined-qemu-regressions.log`（含 `real_drivers_exit=0`、`namespace_exit=0`、`etw_exit=0`）。

## 7. 明确未验证 / 不能声称的范围

- 动态解析只支持两个白名单函数；其它所有名字（包括其它已实现但语义部分/无操作 shim、trap、ETW 写入、StorPort 导出、其它模块导出和未注册 API）一律返回 NULL。这是有意的保守能力面，与 NT 中“调用未导出该函数的 Windows 版本时返回 NULL”行为一致，但**不模拟完整 ntoskrnl.exe/hal.dll 导出表**。
- 返回的是沙箱 hostcall thunk 地址（不是真实 NT 内核代码地址），仅在所属 DBT guest 内可调用；不能当数据地址解引用，也不能跨 guest 使用。
- 证据来自自研 fixture（只验证模型本身）；**未声称任何未修改的真实微软/第三方驱动因支持 `MmGetSystemRoutineAddress` 就能加载或通过完整功能**。OS 内跑通生命周期的真实微软驱动仍只有此前验证过的 `Null.sys` 与 `volume.sys`。
- `.10248` StorAHCI/StorNVMe OS 运行继续等本地不含 W3 WIP `lwext4.a` 的 `-StorAhciQemuTest` 稳定预编译内核；`10.0.26100.9974` PDB/RSDS 继续 `UNVERIFIED`；W3/Wine console、WoW64、SteamSetup OS 证据继续等本地基线（已知本地在诊断 `kernel32.dll` `c0000135`，未把 W4/S2/W5/W6 staging 写成已通过）。
