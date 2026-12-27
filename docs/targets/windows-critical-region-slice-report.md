# `KeEnterCriticalRegion` / `KeLeaveCriticalRegion` 模型切片报告（独立提交）

> 基线起点：`windows-integration-r2` @ `350f32eda9e3aa732e1225025a03137dfd926a04`（在 `DbgPrintEx` 提交之后作为第二个独立提交）

## 1. 先做模型审计的结论（官方语义 vs 本沙箱现状）

1. **官方契约（已核准）**：
   - 官方 WDK `10.0.26100.6584` `km/ntddk.h:9866-9882`：二者均返回 **`VOID`**，带 `_IRQL_requires_max_(APC_LEVEL)`（`APC_LEVEL = 1`、`PASSIVE_LEVEL = 0`，`km/wdm.h:189-191`），0 参数。
   - [Microsoft Learn: Critical Regions and Guarded Regions](https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/critical-regions-and-guarded-regions)：线程在 critical region 内运行时 **user APC 与 normal kernel APC 被禁用，special kernel APC 仍可执行**（guarded region 才禁用全部 APC）；每次 Enter 必须有匹配的 Leave。[Microsoft Learn: KeLeaveCriticalRegion](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-keleavecriticalregion) 说明 `KeLeaveCriticalRegion` 恢复之前被禁用的 normal kernel APC 投递。
   - 也就是说：**`KeEnterCriticalRegion` 不改变线程 IRQL**（仍在 PASSIVE_LEVEL 执行），它改变的是线程的 APC 禁用计数；`KeLeaveCriticalRegion` 退出到计数为 0 时可能触发待投递 APC 的派发。
2. **本沙箱/DBT 现状审计**：
   - `driver_compat_dbt.c` 中 APC 相关代码为 **0**（`grep -i apc` 无匹配）；DBT 解释器、runner 与 `module.c` **没有任何内核/用户 APC 队列或 APC 投递机制**，也没有 per-`ETHREAD`/`KTHREAD` 对象模型（`KeRaiseIrql` 等只操作 context 中的 IRQL 栈计数）。
   - 每个 `.sys` runner 进程在同步 endpoint 请求循环内串行驱动**同一个 guest 实例**（`driver_context` 为该模块 runner 独占），因此 context 拥有者对应**单一串行 guest 执行线程**；不存在跨线程共享同一 context 并发执行 guest 代码的路径。
   - 结论：可以安全实现**有界、带配对与 IRQL 约束的簿记模型**，但必须明确它**只保证计数/配对/IRQL 约束与状态清理，不派发 APC 也不声称禁用了现实中不存在的 APC**。绝不是伪装成完整 APC 支持。

## 2. 本模型下这两个函数的具体保证（文档化语义）

- Context 尾部新增 `critical_region_depth`（`uint32_t`）与 `critical_region_reserved`（必须为 0），context ABI **`30U` → `31U`**；`module_clear_driver_context` 在销毁/中止时清零；`windows_driver_context_valid` 校验 `depth <= 64`、`reserved == 0`。
- `KeEnterCriticalRegion`（VOID）：
  - 检查 `current_irql <= APC_LEVEL (1)`（WDK IRQL 上限约束）：若在 `DISPATCH_LEVEL`（IRQL ≥2）调用则返回 `-1`（hostcall 拒绝 → DBT `HOSTCALL_REJECTED` guest fault，fail-closed，不进入临界区）。
  - 嵌套深度上限固定 `64`（`DRIVER_COMPAT_WINDOWS_CRIT_REGION_MAX_DEPTH`），达到上限再 Enter 返回 `-1` fail-closed。
  - 成功时 `critical_region_depth++`，**`current_irql` 完全不变**（严格符合 NT 不抬 IRQL 的语义）。
- `KeLeaveCriticalRegion`（VOID）：
  - 同样要求 `current_irql <= APC_LEVEL (1)`（高 IRQL 下 Leave 也拒绝且不修改计数）。
  - 防下溢：`critical_region_depth == 0` 时不配对调用返回 `-1`（`HOSTCALL_REJECTED` guest fault），**计数绝不下溢成 `UINT32_MAX`**。
  - 成功时 `critical_region_depth--`，`current_irql` 不变；**当 depth 回到 0 时不投递任何 APC**（沙箱无 APC 队列/投递引擎，这是明确的模型边界而非省略的隐藏动作）。
- 模型不做的事（全部未声称）：无 normal kernel/user/special APC 队列或回调执行、无 `KeAreApcsDisabled`/`KTHREAD` 字段暴露（guest 不能直接读到 `SpecialApcDisable`/`KernelApcDisable` 结构）、无 `FsRtlEnterFileSystem`/`EResource`/`PushLock` 自动包裹关联、无等待原语与临界区的 bugcheck 检查（如临界区内不可等待的 bugcheck 未建模）。

## 3. 测试证据（Host 与 OS 分开）

### Host 模型（非 OS 运行证据）
- `scripts/test-windows-critical-region-host.ps1` 5 组 PASS（归档证据目录见 R7 汇总 `docs/evidence/windows-critical-region-slice/`）：
  - ABI 31 与深度 65/reserved 非零拒绝；PASSIVE 下 3 层嵌套与解嵌 IRQL 恒为 0；IRQL=1（APC_LEVEL）下 Enter/Leave 允许且 IRQL 保持 1 不变。
  - 负例（VOID 函数 fail-closed）：depth 0 不平衡 Leave 被拒为 `HOSTCALL_REJECTED` 且 depth 仍为 0；DISPATCH_LEVEL(IRQL=2) 下 Enter 被拒（depth 仍 0）、Leave 被拒（depth 保持 1 不递减）。
  - 深度上限：64 次成功、第 65 次拒绝且 depth 仍 64，再完整解嵌 64 次回到 0。
  - 故意留 depth=2 未解嵌时 `module_destroy` 清理后 `critical_region_depth == 0`。

### OS QEMU（自研 fixture，非微软驱动；稳定 `-KernelImage` `ec639a29…b1688`）
- fixture `wdm_crit.sys`（6 导入，含 `KeGetCurrentIrql` 静态导入以交叉验证 context IRQL 状态）SHA-256：`0f8739867e1a5cf5916bf08b32d170b4f1bde8880185ad5a54e3093d7f7074ec`（审计 `6 imports; 6 registered; 0 unsupported`）。
- **正路径（OS QEMU PASS）**：`DriverEntry` 内做 4 层嵌套与非均匀配对（`+2,-1,+3,-3,-1`）并用 `KeGetCurrentIrql()` 在 guest 内断言 IRQL 始终为 0；IOCTL 回调内也做 2 层嵌套临界区并在退出临界区后完成 IRP。Ring 3 客户端验证 XOR IOCTL 正确、负 IOCTL 仍返回 `0xC0000010`（3221225488）、CLOSE 正常；随后控制端 STOP→`DriverUnload`（删设备）→`orderly stop completed`→`exit status = 0`→重启→重启后 IOCTL 再成功。脚本输出 `Windows critical-region positive QEMU PASS`（`exit=0`）。
  - 归档 `positive/serial.log` SHA-256：`ea9ab9dcd91839ff5993cd2b0f6b91b4d77a0265a4d3fc9696c2f4b3cbd7cf67`。

### 负路径（OS QEMU fail-closed PASS）
- 变体 `wdm_crit_unbalanced.sys`（编译加 `-DCRIT_UNBALANCED_LEAVE=1`，在 depth 0 直接调用 `KeLeaveCriticalRegion()`，若模型错误放行才会执行到 `return 0xC0C1EE00`）SHA-256：`2d471b4a921c6f488b1d10f3d8b0f227a169d9c4a402e0114226b8a1101d159b`（5 导入全注册）。
- OS 实测：runner 未打印 DriverEntry 成功，报 `DriverEntry execution failed` 且 **`windows driver guest fault = 7`（`DRIVER_COMPAT_X64_FAULT_HOSTCALL_REJECTED`）**，runner 退出码 `9`（串口 `entry NTSTATUS = 0`、`exit status = 9`），系统其余部分正常到 `M9-OK`/`M10 driver isolation active`，无 kernel panic。脚本输出 `Windows unbalanced KeLeaveCriticalRegion fail-closed QEMU PASS`。归档 `negative/serial.log` SHA-256：`b471981bf8203998bd8388d1b414284d1a338e23ecc65d704abc5fa3b0f7d751`。

复现命令：
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-critical-region-qemu.ps1 -Mode All `
  -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
  -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
  -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' -WaitSeconds 150
```

### Host 与真实驱动交叉回归（ABI 31 同一最终代码树）

- 全量 `scripts/test-windows-driver-compat-host.ps1`：`exit=0`（归档 `cross-regression-full-host-and-real-drivers.log` 中 `full_host_exit=0`）。
- 既有 host 模型在 ABI 31 下重跑全 PASS（`dbg-host-abi31.log` 5 组含 ABI 31 断言、`namespace-host-abi31.log`、`registry-host-abi31.log`、`mgsra-host-abi31.log`）。
- 真实 Microsoft `Null.sys` 与 `volume.sys` OS QEMU（`scripts/test-windows-real-drivers-qemu.ps1 -Mode All`，稳定 `-KernelImage`）：全部 PASS（含 WdBoot fail-closed 边界，脚本整体 `real_qemu_exit=0`）。
  - 归档 `real-null-abi31/serial.log` SHA-256：`e8baba77f14813725d166ba58137cb4e1b43ca4ec3f42155579fc46933530120`
  - 归档 `real-volume-abi31/serial.log` SHA-256：`b8f3a840028aec92a7db36c0c250b2eb68c07b962af8f06b1a4dffff1e41f5bd`
- 真实驱动导入缺口变化（`driver-import-scan-after-r7.json`，静态数据非运行证据）：`DbgPrintEx`（原缺失 180）与 `KeEnterCriticalRegion`/`KeLeaveCriticalRegion`（原各缺失 157）从缺失榜移除。新 Top 缺失前几位为 `IoWMIRegistrationControl`(250)、`RtlFreeUnicodeString`(200)、`ObReferenceObjectByHandle`(190)、`MmMapLockedPagesSpecifyCache`(183)、`_vsnwprintf`(172)。没有新真实驱动因此达到 OS 可运行；OS 跑通生命周期的真实微软驱动仍只有 `Null.sys` 和 `volume.sys`。
