# fdc.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\fdc.sys`（68 KB，**"Floppy Disk Controller Driver"**）
`.text` 21303 字节。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Floppy Disk Controller Driver"** |
| 导入来源 | **全部来自 ntoskrnl**，无第三方/类驱动依赖 → 单体控制器驱动 |

## 2. 导入表 → 机制（按子系统分组）

| 子系统 | 导入 | 使能了什么 |
|---|---|---|
| **中断** | `IoConnectInterrupt`、`IoDisconnectInterrupt`、**`KeSynchronizeExecution`** | 控制器 ISR + **在 DIRQL 下与 ISR 同步执行**（访问共享寄存器/状态时必须） |
| **请求队列** | `IoStartPacket`、`IoStartNextPacket`、`IoSetStartIoAttributes` | 标准 StartIo 串行队列（软盘一次只能处理一个请求） |
| **马达/定时** | `IoInitializeTimer`、`IoStartTimer`、`IoStopTimer`、`KeInitializeTimer`、`KeInitializeDpc` | 软驱马达需要**延时关闭**，靠定时器驱动状态机 |
| **DMA** | `IoGetDmaAdapter`、`IoAllocateMdl`、`MmBuildMdlForNonPagedPool` | 软驱用 DMA 通道 2（ISA DMA），必须建 MDL 并取适配器 |
| **同步** | `KeAcquireSpinLockRaiseToDpc`、`KeInitializeSpinLock`、`ExReleaseFastMutex`、`ExInterlockedInsertTailList`、`KeSetEvent` | 锁与无锁链表 |
| 电源 | `PoCallDriver`、`PoRequestPowerIrp` | 电源 IRP 转发与自请求 |
| 其它 | `IoAttachDeviceToDeviceStack`、`IoDetachDevice`、`IoDeleteDevice`、`ObfDereferenceObject`、`IoWriteErrorLogEntry`、`IoBuildDeviceIoControlRequest`、`RtlQueryRegistryValues`、`RtlInitUnicodeString`、`RtlFreeUnicodeString`、`RtlAnsiStringToUnicodeString`、`MmResetDriverPaging`、`KeDelayExecutionThread`、`_vsnwprintf`/`_vsnprintf` | 设备栈、错误日志、注册表配置（每驱动器的介质参数）、分页复位、延时与日志格式化 |

## 3. 判断

经典软盘控制器单体驱动：

1. `AddDevice` 建 FDO、附加到 PDO、`IoGetDmaAdapter` 取 DMA 通道；
2. `IoConnectInterrupt` 装 ISR；凡访问控制器状态都在 `KeSynchronizeExecution` 里——**软盘 ISR 与请求路径共享寄存器，必须串行**；
3. 请求走 `IoStartPacket`/`IoStartNextPacket`（一次一个）；
4. 马达计时：请求完成后启动定时器，超时才断电（`IoStartTimer`/`IoStopTimer`）；
5. 注册表读介质参数（每驱动器几何），转成 UNICODE 字符串用于错误日志；
6. 电源经 `PoCallDriver`；自请求用 `PoRequestPowerIrp`。

## 4. 已知缺口

- 控制器寄存器偏移（DOR/MSR/FIFO/CCR）与命令编码
- 各阶段超时值（寻道、旋转、马达关闭）
- 几何/介质参数结构
- DMA 传输的分段与 EOP 处理
- 错误码到 NTSTATUS 的映射表

## 5. 重写状态

已落地 `src/fdc/fdc.c`：FDO + DMA 适配器 + ISR（`KeSynchronizeExecution` 保护）+ StartIo 队列 +
马达定时器 + 电源分发骨架；编译检查通过，0 警告。**骨架级**（21 KB 代码）。