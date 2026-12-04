# SiSRaid2.sys 逆向分析记录

目标文件：`C:\Windows\System32\drivers\SiSRaid2.sys`（44.9 KB，PE32+ x86-64，Win7 DDK 时代构建，镜像基址小）
身份：**SiS 96x/118x PCI RAID storport 迷你端口**（vendor 0x1039，WHQL 副署）。

## 结论：已完成重写（[x]），深层 I/O 例程标记 GAP

## DriverEntry（0x181e0）——双注册

- 构建 0x88 字节 HW_INITIALIZATION_DATA（经典布局），VendorId=`"1039"`、DeviceId=`"1182"`，调 StorPortInitialize
- 再用 DeviceId=`"0182"` 调第二次——**一次注册一个设备 ID**，返回两者较差状态
- 回调：Initialize=0x14074、StartIo=0x17450、Interrupt=0x16828、FindAdapter=0x14160、ResetBus=0x13b2c、AdapterControl=0x12574
- DeviceExtensionSize=0x1668、LuExt=8、SrbExt=0x2E8、6 访问范围、MapBuffers 槽=2（原样复刻）、其余特性字节=1、initData+0x80 还有一个扩展回调（0x17330，未读）

## HwFindAdapter（0x14160）

StorPortGetBusData 读 PCI 配置偏移 0（vendor/device dword → ext+0x814）；与 6 个 ID 比较：`0x1801039/0x1811039/0x1821039/0x1831039/0x11821039/0x11831039`（SiS 96x/118x 全家族）；不匹配 → NOT_PRESENT。

## HwStartIo（0x17450）

- 队列门控：ext+0x1440（计数）≥ ext+0x1660（上限）−1 → SRB_STATUS_BUSY + RequestComplete
- Function 分派：0 EXECUTE_SCSI→0x17a13、2 IO_CONTROL→0x178ae、7 SHUTDOWN→0x176ff、8 FLUSH→0x178a6、0x10 ABORT→0x178a6、0x12 RESET_BUS→0x176be、0x13 RESET_DEVICE→0x17512；其他 → INVALID_REQUEST
- RESET_DEVICE：按 TargetId 走 per-target 表（ext+0x992，步长 0x50）与 per-LUN 表（ext+0x9C4，LUN 扩展 0x258）

## GAP 清单

EXECUTE_SCSI 寄存器提交、IO_CONTROL 载荷、SHUTDOWN/FLUSH/ABORT/RESET 各处理体、中断处理体（0x16828）、AdapterControl 体、initData+0x80 扩展回调（0x17330）、HwInitialize 体（0x14074）。

## 复用价值

storport 模板第二次应用成功（pvscsi → SiSRaid2），从反汇编到编译通过仅一轮。SiSRaid4（80.9KB，同族）可直接套用本文件结构。

## StorPort 回调与队列门控地址（PDB 实证，第 46 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| StorPort 回调 | AtapiAdapterControl | 00000000`00012574 |
| StorPort 回调 | AtapiHwInitialize | 00000000`00014074 |
| StorPort 回调 | AtapiInterrupt | 00000000`00016828 |
| StorPort 回调 | AtapiStartIo | 00000000`00017450 |
| StorPort 回调 | SetControllerInterrupt | 00000000`00017c30 |
| PCI/队列 | IsDeviceReady | 00000000`00017d00 |
| SRB | StorPortCompleteRequest | 00000000`00018796 |
| SRB | _imp_StorPortCompleteRequest | 00000000`00019048 |
| Driver | DriverEntry | 00000000`000181e0 |
| Driver | GsDriverEntry | 00000000`0001c008 |
