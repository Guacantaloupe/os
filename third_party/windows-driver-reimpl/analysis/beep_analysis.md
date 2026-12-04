# Beep.sys 逆向分析记录

目标文件：`C:\Windows\System32\drivers\Beep.sys`（40 KB，PE32+ x86-64，NT native，链接器 14.38）
分析工具：MinGW objdump（`-x` / `-d` / `-s`）。镜像基址 `0x1c0000000`。

## 二进制概况

- 仅导入 `ntoskrnl.exe` 的 26 个函数（IoCreateDevice、IoStartPacket、IoCsq* 系列、Ke* 锁/IRQL、Mm 可分页节锁定等），无 HAL/端口 I/O——**x64 上 Beep 不直接操作硬件**，只做请求转发。
- `.text` 仅 0x986 字节（约 33 个函数，含 CRT/GS 辅助），`INIT` 节为入口。
- 设备名字符串（.rdata RVA 0x2140）：`L"\Device\Beep"`。

## 函数映射（RVA → 功能）

| RVA | 功能 | 证据要点 |
|---|---|---|
| 0x1010 | `IRP_MJ_DEVICE_CONTROL` | 比较 IoControlCode：0x10000(SET)/0x10004(WAIT)，其余 `STATUS_INVALID_PARAMETER` |
| 0x1120 | `IRP_MJ_CREATE` | ExAcquireFastMutex(ext+0)；`++(ext+0x38)`==1 时 `MmLockPagableDataSection` 存入 ext+0x40 |
| 0x15e0 | `IRP_MJ_CLOSE` | `--(ext+0x38)`==0 时 `MmUnlockPagableImageSection(ext+0x40)` |
| 0x13b0 | `DriverStartIo` | 清 CancelRoutine（cancel spinlock + xchg）；校验 IOCTL==0x10000；按会话匹配 listener；`IoStartNextPacket(dev,TRUE)` 后完成 IRP |
| 0x1210 | `IRP_MJ_SYSTEM_CONTROL` | 升到 DISPATCH_LEVEL；`CurrentIrp=NULL`；`KeRemoveDeviceQueue` 循环取消所有排队 SET IRP（`STATUS_CANCELLED`）；给 listener 回写 {0,0} |
| 0x1670 | SET IRP 的取消例程 | `Irp==DeviceObject->CurrentIrp` 只放锁；否则 `KeRemoveEntryDeviceQueue` 成功才完成 `STATUS_CANCELLED` |
| 0x16f0 | `DriverUnload` | `IoCsqRemoveNextIrp(csq, -1)` 循环清空 listener 队列（CANCELLED），`IoDeleteDevice` |
| 0x11a0/0x11e0 | CSQ Insert/Remove | 对 ext+0x50 的 LIST_ENTRY 做 InsertTailList/RemoveEntryList（带 int 0x29 完整性检查） |
| 0x1500 | CSQ PeekNextIrp | 遍历队列，`IoGetRequestorSessionId` 与 PeekContext（会话 ID）比较；`-1` 为通配 |
| 0x10f0/0x1390 | CSQ Acquire/ReleaseLock | ext+0x48 自旋锁（`KeAcquireSpinLockRaiseToDpc`） |
| 0x15b0 | CSQ CompleteCanceledIrp | `STATUS_CANCELLED` 完成 |
| 0x175c | DriverEntry | 见下 |
| 0x6010 | GsDriverEntry | CRT 初始化后调用 DriverEntry |

## DriverEntry（0x175c）行为

1. `RtlInitUnicodeString(&name, L"\Device\Beep")`
2. `IoCreateDevice(extSize=0xA0, FILE_DEVICE_BEEP=1, FILE_DEVICE_SECURE_OPEN=0x100, Exclusive=FALSE)`
3. `DeviceObject->Flags |= DO_BUFFERED_IO (0x4)`
4. 初始化 ext：FAST_MUTEX(0x00)、OpenCount=0(0x38)、LIST_ENTRY(0x50)、KSPIN_LOCK(0x48)
5. `IoCsqInitialize(ext+0x60, 六个回调)` — 失败直接返回（原二进制此处泄漏设备对象，重写版已修复并注释）
6. 填充分发表：StartIo=0x13b0、Unload=0x16f0、MJ_CREATE=0x1120、MJ_CLOSE=0x15e0、MJ_DEVICE_CONTROL=0x1010、MJ_SYSTEM_CONTROL=0x1210
7. `IoSetStartIoAttributes(dev, TRUE, FALSE)`（可取消的 StartIo 队列）

## 关键行为契约

- `IOCTL 0x10000`（IOCTL_BEEP_SET，输入 `{ULONG Frequency; ULONG Duration}` ≥ 8 字节）：
  - `Frequency!=0 && Duration==0` → 立即 `STATUS_SUCCESS`（无操作）
  - 其他 → `STATUS_PENDING`，`IoStartPacket` 排队
- `IOCTL 0x10004`（未文档化，"监听器"，输出缓冲 ≥ 8）→ `STATUS_PENDING`，进入 IO_CSQ
- StartIo：从 CSQ 取**同会话**最早 listener，把 `{freq,dur}` 写入其 SystemBuffer，listener 以 `SUCCESS + Information=8` 完成；SET IRP 以 `SUCCESS`（有 listener）或 `STATUS_NOT_FOUND 0xC0000225`（无 listener）完成
- 这就是 x64 上 `Beep()` 的实现方式：内核只转发请求，由音频服务（注册为 listener）发声；无监听者时 Beep 返回"找不到"错误

## 设备扩展布局（0xA0 字节，偏移经反汇编验证）

| 偏移 | 字段 |
|---|---|
| +0x00 | FAST_MUTEX OpenLock（0x38 字节） |
| +0x38 | ULONG OpenCount |
| +0x40 | PVOID PageSection（MmLockPagableDataSection 结果） |
| +0x48 | KSPIN_LOCK ListenerLock |
| +0x50 | LIST_ENTRY ListenerHead |
| +0x60 | IO_CSQ Csq（至 +0xA0） |

## 符号地址表（PDB 实证，第 58 轮补录）

| 符号 | RVA |
|---|---|
| BeepDeviceControl | 00000001`c0001010 |
| BeepRedirectCsqAcquireLock | 00000001`c00010f0 |
| BeepOpen | 00000001`c0001120 |
| BeepRedirectCsqInsertIrp | 00000001`c00011a0 |
| BeepRedirectCsqRemoveIrp | 00000001`c00011e0 |
| BeepCleanup | 00000001`c0001210 |
| BeepRedirectCsqReleaseLock | 00000001`c0001390 |
| BeepStartIo | 00000001`c00013b0 |
| BeepRedirectCsqPeekNextIrp | 00000001`c0001500 |
| BeepRedirectCsqCompleteCanceledIrp | 00000001`c00015b0 |
| BeepClose | 00000001`c00015e0 |
| _report_gsfailure | 00000001`c0001660 |
| BeepCancel | 00000001`c0001670 |
| BeepUnload | 00000001`c00016f0 |
