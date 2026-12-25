# `DbgPrintEx` 有界诊断环模型切片报告（独立提交）

> 基线：`windows-integration-r2` @ `350f32eda9e3aa732e1225025a03137dfd926a04`
> 本文件对应独立提交 `DbgPrintEx` 切片（分支 `kimi/windows-dbg-critical-r7`）。

## 1. 语义定义（不伪造返回值、不改变驱动功能路径）

- 官方 WDK `10.0.26100.6584` `km/wdm.h:14992-15000`：`NTSYSAPI ULONG __cdecl DbgPrintEx(ULONG ComponentId, ULONG Level, PCSTR Format, ...)`；该原型**没有** `_IRQL_requires_max_(PASSIVE_LEVEL)` 限制。Microsoft Learn 文档说明返回值为 `STATUS_SUCCESS` 或相应错误码（NTSTATUS 值装入 ULONG）。
- 模型语义：将一次格式化后的诊断记录**原子写入 runner 沙箱 context 内的固定 4 槽环形缓冲**（`dbg_trace[4]`，每条最多 79 个可见 ASCII 字符 + NUL），并记录 `ComponentId`、`Level` 元数据与单调累计接收数 `dbg_trace_accepted_total`。
  - 格式化**完整成功且长度 ≤79 字符**：写入环缓冲并返回 `STATUS_SUCCESS`（0）。返回值只代表“本地沙箱诊断环已记录该条记录”，**不代表 Windows 内核调试器/调试串口真实接收或显示**，也不做任何功能分支干预（驱动正常继续）。
  - 格式化失败（不支持/非法格式符、参数或字符串不可读、格式串未在 256 字节内终止、超过 8 个 vararg）：**完全不写环缓冲、不改任何 context 字段**，返回 `STATUS_INVALID_PARAMETER`（`0xC000000D`）。
  - 输出超过 79 字符容量（含长 `%s` 在 79 字符之后才结束的情况）：同样不提交部分记录，返回 `STATUS_BUFFER_OVERFLOW`（`0x80000005`）。
- **不输出原始 guest 字符串到宿主/OS 串口**（不写 `SYS_DEBUG_LOG`）：避免 guest 控制字符串造成串口日志注入或刷屏。所有记录仅存于 context 环（槽位文本全部消毒为 `0x20..0x7E` 可打印 ASCII，`\r\n\t` 与不可打印字符分别映射为空格或 `.`）。

## 2. 格式串与可变参数安全规则

- 格式串：`Format` 非 0，逐字节检查 `driver_compat_x64_guest_range_accessible(..., READ)` 后读取，最多扫描 `256` 字节寻找 NUL；超限或不可读立即失败，绝不使用宿主 `strlen`。
- 可变参数：第一个可变参数是 x64 第 4 个参数（`R9`，`windows_argument` 索引 `3`），后续依次从 guest 栈 `[RSP+0x28]`、`[RSP+0x30]` 等读取（`windows_argument` 索引 `4..`）。最多消费 **8 个** vararg，超过则返回 `0xC000000D`，绝不无限读 guest 栈或宿主内存。
- 支持的转换子集（明确文档化）：
  - `%%`、`%d`/`%i`（32 位或 `l`/`ll`/`I64` 有符号十进制）、`%u`（无符号十进制）、`%x`/`%X`（十六进制）、`%p`（`0x` + 16 位小写 hex 指针）、`%s`（ANSI 字符串）。
  - 宽度/标志仅支持可选 `0` 标志与十进制宽度数字（上限 32，整数零填充/空格填充）。`%s` 的字符串逐字节可读检查，每字节先查权限再读，非可打印字节消毒为 `.`。
  - **明确拒绝**（返回 `0xC000000D`）：`*` 动态宽度（避免错误多消费一个 vararg）、`%ls`/`%S`/`%wZ`/`%f`/`%c` 等未支持转换、`#` 等其它标志、宽度 >32、末尾孤立 `%`、格式中除 `\r\n\t`（消毒为空格）外的控制字符或非 ASCII 字符。
- `ComponentId` 与 `Level` 仅作为元数据存入环条目，**不模拟** NT 调试器 `Kd` 过滤掩码语义（文档化模型边界）。
- `module_clear_driver_context` 在模块销毁/中止时清零环所有字段；`windows_driver_context_valid` 检查环不变量（`head < 4`、`count <= 4`、环窗口内槽位 `active` 与文本可打印且 NUL 后全零、窗口外槽位全零、`reserved == 0`）。

## 3. Context ABI 与测试

- Context ABI version **`29U` → `30U`**，尾部追加 `dbg_trace_head`/`count`/`accepted_total`/`reserved`（4×uint32）与 `dbg_trace[4]`（每项 96 字节）。未改 Wire RPC，未改 `driver_compat_dbt.c`。

### Host 模型（非 OS 证据）
- `scripts/test-windows-dbg-print-host.ps1` 4 组 PASS（`host-model.log`）：
  - ABI 30 与 5 类坏环状态拒绝绑定；
  - 正格式化（含 `%x %u %d %p %% %s\n` 精确文本、`%04x|%5u|%lld` 宽度与 64 位、`%s` 控制字符消毒、IRQL=2 下允许写入且不改 IRQL）；
  - **16 个非法/超长负例每个都用 `memcmp` 断言整个 `dctx` 字节级零变化**（原子性验证）；
  - 环形覆盖顺序（最后 4 条逻辑顺序精确为 `"m11".."m14"`、`accepted_total=9`）与 `module_destroy` 清零。
- 全量 `scripts/test-windows-driver-compat-host.ps1` PASS（`exit=0`），ABI 30 下既有 namespace/registry/mgsra host 测试全部 PASS。

### OS QEMU（自研 fixture，非第三方微软驱动；稳定 `-KernelImage`）
- fixture `wdm_dbg.sys` 4 导入（`DbgPrintEx`/`IoCreateDevice`/`IoDeleteDevice`/`IofCompleteRequest`），SHA-256：`e4d9519971f650f6fe6f1459ef831822c13919546f1d88cab9a5766a36f9f2a8`（审计 `4 imports; 4 registered; 0 unsupported`）。
- `DriverEntry` 在 guest 内验证 `DbgPrintEx` 正调用返回 0，以及 `%*d`、不可读 `%s` 指针、`%wZ` 分别返回 `0xC000000D`；随后创建设备并进入 IOCTL 服务。
- IOCTL 回调内调用 `DbgPrintEx` 后正常完成 XOR 数据回写；对非法 IOCTL 在调用 `DbgPrintEx` 后仍返回 `STATUS_INVALID_DEVICE_REQUEST`（客户端实测状态 `3221225488`）。
- 有序 STOP→`DriverUnload`（删除设备）→`orderly stop completed`→`exit status = 0`→重启→重启后再次 IOCTL 成功。
- 复现命令：
  ```powershell
  powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-windows-dbg-print-qemu.ps1 `
    -BaseEsp 'C:\Users\scree\Desktop\os\build\windows-null-qemu\esp-null' `
    -Firmware 'C:\Users\scree\Desktop\os\build\win32-ansi\ovmf.fd' `
    -KernelImage 'C:\Users\scree\Desktop\os-kimi-win\build\windows-wdm-lifecycle-qemu\20261225-052057-893\esp\kernel.elf' -WaitSeconds 150
  ```
- 结果 `exit=0`：`Windows DbgPrintEx fixture IOCTL+lifecycle+restart QEMU PASS`（`bad=False missing=0 orderErr=`）。
- 归档 `positive/serial.log` SHA-256：`92300f820fefd6304a681e73c338676e095db66e1c4102224f82be0c42a15ed5`。

## 4. 未验证范围

- 不模拟真实调试器接收、`Kd` 组件/级别过滤、内核调试器断点或异常；格式转换仅上述子集；环缓冲容量固定 4 条（覆盖最旧）由 host 直接读取验证，OS 内客户端通过返回 NTSTATUS 与后续 IRP/重启行为间接验证。
- 未在真实微软驱动上用 `DbgPrintEx` 做运行断言（485 驱动静态导入变化将在 R7 汇总列出）。
