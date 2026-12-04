# HpSAMD.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\HpSAMD.sys`（63.9 KB，HP Smart Array 存储迷你端口）`.text` **43050 字节**（本项目已做驱动中代码量最大的一档）。

## 导入表：StorPort 完整集合（11 项，全来自 `storport.sys`）

| 导入 | 用途 |
|---|---|
| `StorPortInitialize` | 注册 HW_INITIALIZATION_DATA |
| `StorPortNotification` | 请求完成 / 下一请求 / 总线变更通知 |
| **`StorPortGetScatterGatherList`** | SRB 的 SG 列表（DMA 前提） |
| **`StorPortBusy` / `StorPortReady`** | 队列忙/闲门控 |
| **`StorPortSynchronizeAccess`** | 与 ISR/DPC 互斥（复位、寄存器访问） |
| `StorPortExtendedFunction` | 扩展功能（如 `StorPortSetDeviceQueueDepth` 等经此入口） |
| `StorPortStallExecution` | 短忙等 |
| `StorPortGetBusData` / `StorPortFreeDeviceBase` | PCI 配置读取与基址释放 |
| `StorPortDebugPrint` | 诊断 |

## 结构判断

标准 **StorPort 迷你端口**，属本项目第 8 个同族样本（stexstor / sisraid2 / sisraid4 / percsas2i / pciide / intelide / mvumis / **HpSAMD**）。
与 mvumis 的差别在于它用满了 StorPort 的 IO 门控与同步原语（`Busy`/`Ready`/`SynchronizeAccess`），
说明其内部有**明确的队列深度控制与复位/寄存器临界区**。

43 KB 代码意味着完整的 SRB 分派、SG 构建、错误恢复与设备队列管理——本轮只取骨架。

## 已知缺口

- HW_INITIALIZATION_DATA 的完整回调集（HwAdapterControl、HwResetBus、HwDeviceControl、HwBuildIo 等）
- SRB 分派的具体命令表（SCSI opcode → 硬件命令）
- SG 列表构建细节与 DMA 描述符格式
- 复位/错误恢复状态机
- 设备队列深度策略（经 `StorPortExtendedFunction`）

## 重写状态

已落地 `src/hpsamd/hpsamd.c`：StorPort 迷你端口骨架（HW_INITIALIZATION_DATA + HwFindAdapter/HwInitialize/
HwStartIo/HwResetBus + SG 列表获取 + Busy/Ready 门控 + SynchronizeAccess 复位临界区）；编译检查通过，0 警告。
## StorPort 回调与 SG/同步地址（PDB 实证，第 51 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| StorPort 回调 | CissStartIO | 00000000`000117d8 |
| StorPort 回调 | CissAdapterControl | 00000000`00014480 |
| StorPort 回调 | CissFindAdapter | 00000000`00014624 |
| StorPort 回调 | CissSetInterruptMode | 00000000`00015c60 |
| StorPort 回调 | CissResetBus | 00000000`00018bfc |
| StorPort 回调 | Default_SimpleModeEnableInterrupts | 00000000`0001a888 |
| StorPort 回调 | Default_SimpleModeDisableInterrupts | 00000000`0001a8a8 |
| StorPort 回调 | Default_SimpleModeInterruptActive | 00000000`0001a8c8 |
| StorPort 回调 | Default_PerformantModeEnableInterrupts | 00000000`0001a8e4 |
| StorPort 回调 | Default_PerformantModeDisableInterrupts | 00000000`0001a904 |
| StorPort 回调 | Default_PerformantModeInterruptActive | 00000000`0001a924 |
| StorPort 回调 | V100_PerformantModeEnableInterrupts | 00000000`0001a940 |
| StorPort 回调 | V100_PerformantModeDisableInterrupts | 00000000`0001a960 |
| StorPort 回调 | V100_PerformantModeInterruptActive | 00000000`0001a980 |
| SG/DMA | RetrieveScatterGatherList | 00000000`00011170 |
| SG/DMA | CissGetMessageInfo | 00000000`00015ba8 |
| SG/DMA | MakeScatterGatherList | 00000000`00018fe8 |
| SG/DMA | _imp_StorPortGetScatterGatherList | 00000000`0001c010 |
| SG/DMA | _IMPORT_DESCRIPTOR_storport | 00000000`0001f038 |
| SG/DMA | _NULL_IMPORT_DESCRIPTOR | 00000000`0001f04c |
| 队列/同步 | SynchronizeTimerShutdown | 00000000`00011328 |
| 队列/同步 | SynchronizeSubmit | 00000000`0001224c |
| 队列/同步 | CissWmiQueryDataBlock | 00000000`0001983c |
| 队列/同步 | _imp_StorPortBusy | 00000000`0001c018 |
| 队列/同步 | _imp_StorPortSynchronizeAccess | 00000000`0001c020 |
| 队列/同步 | _imp_StorPortReady | 00000000`0001c038 |
| 队列/同步 | _imp_StorPortSetDeviceQueueDepth | 00000000`0001c0b0 |
| 队列/同步 | HpSAMD_MaxQueueDepth_Event_GUID | 00000000`0001c160 |
| 设备/Driver | DriverEntry | 00000000`00011008 |
| 设备/Driver | CissBuildIO | 00000000`000110e4 |
| 设备/Driver | GsDriverEntry | 00000000`0001af74 |
