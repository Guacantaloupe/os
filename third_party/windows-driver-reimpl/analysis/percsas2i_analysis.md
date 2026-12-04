# percsas2i.sys 逆向分析记录

目标文件：`C:\Windows\System32\drivers\percsas2i.sys`（58.4 KB，PE32+ x86-64，镜像基址 0x1c0000000）
身份：**Dell PERC / LSI SAS RAID storport 迷你端口**（WHQL 副署）。

## 结论：已完成重写（[x]），深层 I/O 例程标记 GAP

## DriverEntry（0xf000）——单次注册

- 0xD0 字节 HW_INITIALIZATION_DATA（Win11 扩展布局），PCIBus
- 回调：Initialize=0x1ea0、StartIo=0x40c0、Interrupt=0x7180、FindAdapter=0x1000、ResetBus=0x82f0、AdapterControl=0x1b90、扩展回调（+0x80）=0x3a20
- DeviceExtensionSize=**0x8A40**、SrbExt=0x678、2 访问范围、特性字节 0x1010101、MultipleRequestPerLu=1、ReceiveEvent=0、initData+0xB8 还有扩展字段 0x20

## HwFindAdapter（0x1000）

- `*Again = FALSE`；StorPortGetBusData 读 **0x100 字节** PCI 配置到局部缓冲
- vendor/device 字与 0x1c000c150 处的 0x20 字节项表逐项比较（PERC/LSI SAS ID 表）

## HwStartIo（0x40c0）

- SrbExtension 按 ext+0x21E8 掩码对齐
- **一次性首 SRB 钩子**（ext+0x8510）：触发后清零
- 校验辅助 0x464C（FALSE 拒收）
- **SRB_FUNCTION_POWER(0x24) 电源路径**：状态 4-6 置电源标志；Type==4 时经 ext+0x188->0x28 间接回调并停放 SRB（ext+0x8A30），ext+0x8A18 置 1
- **分派掩码 0xF5**：仅 fn&0xF5==0 且 ≠0x0A 通过（EXECUTE_SCSI=0、IO_CONTROL=2、FLUSH=8）；其余 → INVALID_REQUEST
- SrbExt 标志位置位且队列限额 >1 时走 per-target 表（ext+0x66E0，TargetId<<6 步长 0x40）

## GAP 清单

EXECUTE_SCSI 提交体、IO_CONTROL/FLUSH/POWER 各体、中断体（0x7180）、AdapterControl 体（0x1b90）、扩展回调 0x3a20、PCI ID 表内容、首 SRB 钩子体（0x76c4）、校验辅助（0x464c）。

## 符号地址表（PDB 实证，第 63 轮补录）

| 符号 | RVA |
|---|---|
| MegaSASFindAdapter | 00000001`c0001000 |
| MegaSASPnPControl | 00000001`c0001b90 |
| AbortPendedCommands | 00000001`c0001dac |
| MegaSASInitialize | 00000001`c0001ea0 |
| WaitForFwareReadyWithRetry | 00000001`c0001f98 |
| TimeForFwareReadyInitWithRetry | 00000001`c0002010 |
| InitializeAdapter | 00000001`c00020e4 |
| CheckFirmwareReady | 00000001`c000247c |
| MemFastZero | 00000001`c00025a8 |
| MemFastMove | 00000001`c00025fc |
| CDB_GetInfo | 00000001`c0002638 |
| CDB_SetStartLBA | 00000001`c0002778 |
| CDB_SetBlockCnt | 00000001`c0002814 |
| GetRegistrySettings | 00000001`c0002870 |
| ParseArgumentString | 00000001`c0002a70 |
| WaitForCmdStatus | 00000001`c0002b58 |
