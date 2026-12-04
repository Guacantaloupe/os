# vhdmp.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\vhdmp.sys`（600+ KB，**"VHD Miniport Driver"** 10.0.26100.8875）
`.text` **394551 字节**（本项目最大，略超 usbhub）。INF：`vhdmp.inf` → **Class = SCSIAdapter**。

## 1. 形态（一个重要的"名不副实"）

| 证据 | 实测 |
|---|---|
| `FileDescription` | "VHD Miniport Driver" |
| INF `Class` | **SCSIAdapter** |
| 导入 DLL | ntoskrnl(**142**) + HAL + WMILIB + USBD |
| **关键缺席** | **没有 `storport.sys`**！ |

所以它**不是 StorPort 迷你端口**（本项目的 10 个 StorPort 驱动都导入 storport）。
它用 `IoStartPacket`/`IoStartNextPacket`/`IoSetStartIoAttributes` 自建 StartIo 队列——
是**经典磁盘驱动形态**，由 classpnp 之上直接暴露 SCSI 语义。

## 2. 导入表 → 机制（按族）

| 族 | 代表导入 | 说明 |
|---|---|---|
| **Power Framework（PoFx）** | **`PoFxRegisterDevice`**/`Unregister`、`PoFxStartDevicePowerManagement`、`PoFxActivateComponent`/`IdleComponent`、`PoFxCompleteIdleState`/`CompleteIdleCondition`、`PoFxCompleteDevicePowerNotRequired`、**`PoFxCompleteDirectedPowerDown`**、`PoFxReportDevicePoweredOn`、`PoFxSetDeviceIdleTimeout` | **完整的组件级电源管理**（现代驱动才有），含 Directed Power Down |
| **SFIO 流标识** | **`IoAllocateSfioStreamIdentifier`**/`IoFreeSfioStreamIdentifier`/`IoGetSfioStreamIdentifier` | 给 I/O 打**流标识**（用于优先级/带宽/QoS） |
| 活动 ID | `IoGetActivityIdIrp` | ETW 关联 ID |
| 经典磁盘 | `IoStartPacket`/`IoStartNextPacket`/`IoSetStartIoAttributes`、`IoBuildPartialMdl`、`MmProbeAndLockPages` | StartIo 队列 + 部分 MDL + 锁页 |
| 幂等/队列 | `KeInitializeQueue`/`KeInsertQueue`/`KeRemoveQueue`/`KeRundownQueue`、`IoInitializeWorkItem`/`IoTryQueueWorkItem`/`IoQueueWorkItemEx` | 工作队列 |
| 进程上下文 | `IoGetRequestorProcess`、`KeStackAttachProcess`/`KeUnstackDetachProcess`、`MmUnlockPages` | 按请求方进程挂靠（VHD 文件是某进程打开的） |
| **持久状态** | **`RtlGetPersistedStateLocation`** | 系统持久化状态位置（跨重启保存 VHD 元数据） |
| 便携性判断 | `RtlCheckPortableOperatingSystem`/`RtlSetPortableOperatingSystem`、`RtlIsStateSeparationEnabled` | 便携 OS / 状态分离特性门 |
| 其它 | 快互斥、排队自旋锁、可合并定时器、`KeFlushQueuedDpcs`、`ZwPowerInformation`、Wil 七件套、ETW | — |

## 3. 串表 → 隐藏的功能面

```
\REGISTRY\MACHINE\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Virtualization\Replication\CTDiagnostics
CtMaxDirtyMemThresholdPercent   CtMinMasterBufferSize
CtMaxFlushBufferSize            CtLogPerfOpts
\?\UNC       \??\UNC\          \Device\       \DosDevices\
\Device\Srv2
BlobCache
```

**`CT*` 参数 = 容器/复制跟踪（Copy Tracking）**：脏内存阈值百分比、主缓冲下限、刷写缓冲上限——
这是 **Storage Replica / 变更跟踪**的调参面。配合 `\?\UNC` 与 `\Device\Srv2`（SMB 服务器），
说明它支持 **VHD 文件放在 SMB 共享上**（Hyper-V 的 VHD-over-SMB 场景）。

## 4. 判断

**VHD/VHDX 磁盘驱动**：

1. 把 VHD 文件当块设备暴露（SCSI 语义），自建 StartIo 队列；
2. 支持 **UNC/SMB 路径**（`\?\UNC`、`\Device\Srv2`），配合 `KeStackAttachProcess` 在**文件属主进程上下文**里做 I/O；
3. **PoFx 组件级电源**：VHD 设备可以独立进入低功耗；
4. **SFIO 流标识**用于 I/O 优先级；
5. **CT 参数**控制变更跟踪的内存使用（复制/备份场景）；
6. `RtlGetPersistedStateLocation` 为 VHD 状态提供跨启动持久化位置。

## 5. 已知缺口

- VHD/VHDX 磁盘格式解析（BAT、元数据区）
- StartIo 的 SCSI 命令分派表
- CT（变更跟踪）的位图结构与脏页阈值算法
- UNC 路径的凭据/重定向处理
- PoFx 组件划分

## 6. 重写状态

已落地 `src/vhdmp/vhdmp.c`：StartIo 队列 + PoFx 组件注册/空闲/完成路径 + SFIO 流标识分配 +
CT 参数读取 + UNC 路径判定 + 进程挂靠骨架；编译检查通过，0 警告。**骨架级**（395 KB 只取主干）。