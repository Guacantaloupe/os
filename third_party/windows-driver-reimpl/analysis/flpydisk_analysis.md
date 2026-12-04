# flpydisk.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\flpydisk.sys`（68 KB，**"Floppy Driver"** 10.0.26100.9818）
`.text` 8567 字节。**INF `Class = FloppyDisk`**（唯一一个落在该类的驱动）。内部名 `floppy.sys`。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Floppy Driver"** |
| INF `Class` | **FloppyDisk** |
| 导入范围 | **仅 ntoskrnl**（70 个函数），无第三方依赖 |
| 串表 | 仅 **`\Device\Floppy%d`**（无符号链接、无 SDDL 字面量） |

## 2. 导入表 → 机制（按子系统）

| 子系统 | 导入 | 使能了什么 |
|---|---|---|
| **设备接口** | `IoRegisterDeviceInterface`、`IoSetDeviceInterfaceState` | 按 **FloppyDisk 接口类**发布/启用接口（不是符号链接） |
| **物理内存** | **`MmAllocateContiguousNodeMemory`** / `MmFreeContiguousMemory` | **分配物理连续内存**做 DMA 缓冲——软驱 ISA DMA 要求连续 |
| **MDL/映射** | `MmProbeAndLockPages`、`MmUnlockPages`、`MmMapLockedPagesSpecifyCache` | 用户缓冲锁定并按指定缓存属性映射 |
| **下发给 PDO** | `IoBuildDeviceIoControlRequest`、`IoBuildAsynchronousFsdRequest`、`IoForwardIrpSynchronously` | 三种下行方式：同步控制、异步 FS 请求、同步转发 |
| **线程/同步** | `PsCreateSystemThread`、`KeInitializeSemaphore`/`KeReleaseSemaphore`、`KeSetEvent`/`KeWaitForSingleObject`、`ExInterlockedInsert/RemoveHeadList/TailList`、`KeSetPriorityThread` | 专门的**工作线程**做马达/介质检测，信号量控制并发 |
| **枚举与配置** | `IoQueryDeviceDescription`、`IoGetConfigurationInformation`、`IoCreateSymbolicLink`/`IoDeleteSymbolicLink`、`ZwClose` | 从注册表/硬件树查软驱配置（每控制器驱动数） |
| **分页控制** | **`MmPageEntireDriver` / `MmResetDriverPaging`** | 驱动镜像可在分页池与常驻之间切换（旧式 IA32 内存压力策略） |
| **错误处理** | `IoSetHardErrorOrVerifyDevice`、`__C_specific_handler` | 介质错误弹硬错误；SEH 保护探测 |
| **Wil** | 七件套 | 灰度 + 使用量（第 7 例） |
| 其他 | `KeAcquireSpinLockRaiseToDpc`、`ExAcquireFastMutex`、`IoReleaseCancelSpinLock`、`MmResetDriverPaging`、`RtlInitString`、`RtlCompareMemory` | 锁、取消、字符串比较 |

## 3. 判断

**软盘类功能驱动（不是控制器驱动）**：`fdc.sys` 管控制器，`flpydisk.sys` 管逻辑软驱设备。

1. 在 PDO 上建 FDO，按 **FloppyDisk 接口类**注册并启用接口（`IoRegisterDeviceInterface` + `IoSetDeviceInterfaceState`）；
2. 用 `IoQueryDeviceDescription`/`IoGetConfigurationInformation` 从硬件树取控制器与驱动器编号（`\Device\Floppy%d` 的 `%d`）；
3. `MmAllocateContiguousNodeMemory` 分配**物理连续**缓冲供 ISA DMA；
4. 起**系统线程**做介质检测/马达管理，信号量串行化；
5. 请求经 `IoForwardIrpSynchronously`/`IoBuildDeviceIoControlRequest` 下发给 fdc；
6. 介质错误用 `IoSetHardErrorOrVerifyDevice` 通知 I/O 管理器弹硬错误；
7. `MmPageEntireDriver`/`MmResetDriverPaging`：低内存时整驱可分页。

## 4. 已知缺口

- 与 fdc 之间的内部 IOCTL 集合
- 介质检测（media change）的时序与重试
- 物理连续缓冲的大小与复用策略
- Wil feature id、设备接口 GUID
- 硬错误弹出的具体条件

## 5. 重写状态

已落地 `src/flpydisk/flpydisk.c`：FDO + `\Device\Floppy%d` 命名 + 接口注册/启用 + 连续内存 DMA 缓冲 +
工作线程与信号量 + 同步转发骨架；编译检查通过，0 警告。