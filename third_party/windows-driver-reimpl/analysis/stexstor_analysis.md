# stexstor.sys 逆向分析记录

目标文件：`C:\Windows\System32\drivers\stexstor.sys`（31.4 KB，PE32+ x86-64）
身份：**Promise STEX 存储控制器 storport 迷你端口**（WHQL 副署）。

## 结论：已完成重写（[x]），深层 I/O 例程标记 GAP

## DriverEntry（0x11984）

- 0xCC 字节 HW_INITIALIZATION_DATA（Win11 扩展布局），PCIBus
- 先经 RtlQueryRegistryValues 读 stexstor 参数；g_0x161f0=2、g_0x161d0=(RegistryPath==NULL)
- **扩展大小经型号辅助函数（0x12c6c）动态计算**：DeviceExtensionSize = helper(0)+0x578，SrbExtensionSize = helper(2)+0x450
- 回调：Initialize=0x11f90、StartIo=0x124e0、Interrupt=0x127dc、FindAdapter=0x11c80、ResetBus=0x11fe0、AdapterControl=0x12bb8

## HwFindAdapter（0x11c80）

- `*Again = TRUE`；BAR 映射辅助（0x117cc）→ ext+0x30，失败 → NOT_PRESENT
- ext+0xC8 = 0x78（word）；ConfigInfo：MaximumTransferLength=0x20000
- 按芯片类型（ext+0x84）设 NumberOfPhysicalBreaks：5→0x26、2→0x20、其他→0x21

## HwStartIo（0x124e0）

- SrbStatus==0x55 → BUSY（已处理短路径）
- Lun==0xFF → NO_DEVICE
- **首 SRB 初始化触发**（ext+0xC0==0 时）：SRB 存入 ext+0xB8，执行适配器初始化（0x12db4），按 PathId 调 StorPortReady/DeviceReady；其余 SRB → BUSY
- 忙门控（ext+0xC4 置位时只有 ext+0xD0 停放的 SRB 可通过）
- Function 分派：0 EXECUTE_SCSI→0x125f1、2 IO_CONTROL→0x1267f、7 SHUTDOWN→0x1263b、8 FLUSH→0x125e5、0x13 RESET_DEVICE→0x12781；其他 → INVALID_REQUEST

## GAP 清单

EXECUTE_SCSI 寄存器提交、IO_CONTROL/reset 体、中断体（0x127dc）、AdapterControl 体（0x12bb8）、型号尺寸辅助（0x12c6c）、BAR 映射辅助（0x117cc）、HwInitialize 体（0x11f90）。

## 符号地址表（PDB 实证，第 63 轮补录）

| 符号 | RVA |
|---|---|
| osi_notification | 00000000`00011008 |
| OsiGetCurrentTime | 00000000`00011084 |
| OsdFindBridgeA | 00000000`00011700 |
| GetPCIDeviceInfo | 00000000`000117cc |
| DriverEntry | 00000000`00011984 |
| RaidReturn | 00000000`00011bb4 |
| RaidHwFindAdapter | 00000000`00011c80 |
| RaidHwInitialize | 00000000`00011f90 |
| RaidHwResetBus | 00000000`00011fe0 |
| RaidHwBuildIo | 00000000`00012330 |
| QueryFW4Reset | 00000000`00012458 |
| RaidHwStartIo | 00000000`000124e0 |
| RaidHwInterrupt | 00000000`000127dc |
| osi_reset_iop | 00000000`00012824 |
| RaidHwTimerService | 00000000`00012b74 |
| RaidHwScsiAdapterControl | 00000000`00012bb8 |
