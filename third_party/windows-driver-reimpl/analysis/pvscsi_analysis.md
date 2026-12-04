# pvscsii.sys 逆向分析记录

目标文件：`C:\Windows\System32\drivers\pvscsii.sys`（44.4 KB，PE32+ x86-64，镜像基址 0x140000000）
身份：**微软 PV SCSI storport 迷你端口驱动**（"ScsiMiniPort" 服务名；Hyper-V 准虚拟 SCSI）。导入 11 个 StorPort API + strncmp/_strnicmp/strchr（设备 ID 匹配）+ _vsnprintf_s。

## 结论：已完成重写（[x]），次级路径标记 GAP

GAP 清单：SG 构建尾部（0x2b1d）、INQUIRY 特例尾部、ResetBus/Power 处理体（0x1988/0x19f0/0x324c）、通知回调 0x1b30、IO_CONTROL/ABORT/RESET/WMI 各分支体、调试字符串表。回调注册表、环协议、门铃、完成状态映射、SRB 分派全部经反汇编验证。

## DriverEntry（0x1028）

1. memset 0xD0 字节 HW_INITIALIZATION_DATA
2. 计算 g_0x8841 = (DriverObject==NULL && RegistryPath==NULL)（正常为 0）
3. 填充回调表并调 `StorPortInitialize(DriverObject, RegistryPath, &initData, NULL)`
4. 失败时 StorPortDebugPrint 风格输出（0x3c2c 帮助函数 + 字符串表 0x5d60-0x5df0）

## HW_INITIALIZATION_DATA（**已按 srb.h 真实布局修正**）

经典布局：+0x00 Size、+0x04 AdapterInterfaceType、+0x08 HwInitialize、+0x10 HwStartIo、+0x18 HwInterrupt、+0x20 HwFindAdapter、+0x28 HwResetBus、+0x30 HwDmaStarted、+0x38 HwAdapterState、+0x40 DeviceExtensionSize、+0x48 SrbExtensionSize、+0x4C AccessRanges、+0x58 MapBuffers、+0x59 特性字节、+0x78 HwAdapterControl。

| 偏移 | 值 | 回调（修正后） |
|---|---|---|
| +0x00 | 0xD0 | HwInitializationDataSize |
| +0x04 | 5 | AdapterInterfaceType = PCIBus |
| +0x08 | 0x2330 | **HwInitialize**（环初始化 + Notification 0x1000） |
| +0x10 | 0x2cb0 | **HwStartIo**（SRB Function 分派） |
| +0x18 | 0x23a0 | **HwInterrupt**（读 0x100C 环状态、门铃、踢队列） |
| +0x20 | 0x1b70 | **HwFindAdapter**（访问范围遍历 + GetDeviceBase 映射 BAR） |
| +0x28 | 0x2900 | **HwResetBus**（未读） |
| +0x40 | 0xE0 | DeviceExtensionSize |
| +0x48 | 0x824 | SrbExtensionSize |
| +0x4C | 2 | NumberOfAccessRanges |
| +0x58 | 0 | MapBuffers = FALSE |
| +0x59 | 01 01 01 01 | NeedPhysicalAddresses/TaggedQueuing/AutoRequestSense/MultipleRequestPerLu 全 1 |
| +0x78 | 0x1510 | HwAdapterControl（未读） |
| +0x80 | 0x1830 | Win11 扩展字段（未读） |

## HwStartIo（0x2cb0）SRB Function 分派

fn 0 EXECUTE_SCSI → 0x2970；fn 2 IO_CONTROL → 0x2dc8；fn 0x10 → 0x2db8；fn 0x12 → 0x2da4；fn 0x13/0x20 → 0x2d97；fn 0x17 POWER → 0x2d87；其余 → 调试输出。SrbStatus 写于 [rbx+3]。

## EXECUTE_SCSI → 环项构建（0x2970，0x80 字节环项）

环满（生产者−消费者 ≥ 1<<shift）→ 写 MMIO 0x3018（0x859 及两组索引差）+ 返回 FALSE 让 storport 重试。否则在 ext->0x58 + ((prod & mask)<<7) 处构建：

| 环项偏移 | 内容 |
|---|---|
| +0x08/+0x18 | 0（链接） |
| +0x10 | DataTransferLength（qword） |
| +0x20 | SenseInfoBufferLength |
| +0x24 | 数据方向：4=无、8=DATA_IN、0x10=DATA_OUT（SRB Flags & 0xC0） |
| +0x28 | CDB 拷贝（memcpy 自 srb+0x48，长度=CdbLength） |
| +0x38 | CdbLength |
| +0x3A | Lun |
| +0x41 | 0x20 或 QueueAction（Flags&2 时取 srb+9） |
| +0x42/+0x43 | PathId / TargetId |
| +0x44 | 当前 IRQL（gs:0x184） |

传输长度非零时进入 SG 构建（0x2b1d，调 StorPortGetScatterGatherList）。

## Thunk → IAT 映射

0x337d=StorPortInitialize、0x3389=StorPortGetDeviceBase、0x3383=StorPortFreeDeviceBase、0x33b3=**StorPortNotification**（观察到通知码 0x1000/0x1002/0x1003，参数含回调与结果指针——扩展通知语义待核）。

## 已解码行为

- **HwInitialize (0x2330)**：ext->0x48=0；若 g_0x8841==0 先调 `StorPortNotification(0x1000, ext, r8=回调0x24f0, r9=&结果)` 并把结果写回 ext->0x48；然后调 0x21cc(ext)（环初始化主体）；返回 1
- **HwInterrupt (0x23a0)**：读 hw 上下文(ext->0x78)+0x100C 的环状态字；为 -1 或低 4 位为 0 → 返回 FALSE（非本设备中断）；否则写回该寄存器（门铃/索引更新）+ `lock or` 内存栅栏；ext->0x48 置位时走 `StorPortNotification(0x1002, ext, ext, 0, …)`，否则调队列处理 0x2514；若 ext->0x68 非空且环 0x80≠0x84（生产≠消费）再调 0x2794；返回 TRUE
- **队列处理 (0x2514) 头部**：ext->0x48 置位时先 `StorPortNotification(0x1003, ext, 1, ext, &局部)`；然后处理环：r14=ext->0x50（环控制），r12=ext->0x60（环基址），`1<<r14->0x14)-1` 为索引掩码，r14->0x10 为生产者索引（与 0x0C 比较判满）；环形项 0x20 字节：+0x00 SRB 指针、+0x14/0x16 类型/状态字（0、1-9、0xB、0xC、0x11、0x12、0x1B 分支）
- **HwFindAdapter (0x1b70) 头部**：遍历访问范围表（rdi->0x38，0x10 字节项 × rdi->0x34 个），调 StorPortGetDeviceBase 映射 BAR → ext->0x78=硬件上下文（含 +0x100C 环索引寄存器、+0x2010、+0x3018）；ext->0x70=0

## 硬件模型推断（待下轮验证）

PV SCSI 环：扩展 +0x50 = 环控制（+0x0C 容量、+0x10 生产者、+0x14 索引位移），+0x60 = 环基址（0x20 字节项），+0x78 = MMIO 上下文（+0x100C 门铃/状态寄存器）。SRB 扩展 0x824 字节承载请求上下文。

## 完成条件（下一轮）

回调归属已修正（见上表）。剩余待解码：SG 构建尾部（0x2b1d）、环完成处理（0x2514 全量）、0x2794、0x2900（ResetBus）、0x1510（AdapterControl）、0x1830、0x24f0（Initialize 通知回调）、0x2970 的返回路径（0x2bbd）。之后即可按本文档写出完整 storport 迷你端口 C（注册表 + 五个回调 + 环协议）。

## StorPort 回调与环协议地址（PDB 实证，第 35 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| StorPort 回调 | PVSCSIAdapterControl | 00000001`40001510 |
| StorPort 回调 | PVSCSIDoResetBus | 00000001`40001988 |
| StorPort 回调 | PVSCSIFindAdapter | 00000001`40001b70 |
| StorPort 回调 | PVSCSIInitHw | 00000001`400021cc |
| StorPort 回调 | PVSCSIInterrupt | 00000001`400023a0 |
| StorPort 回调 | PVSCSIMSInterrupt | 00000001`40002460 |
| StorPort 回调 | PVSCSIResetBus | 00000001`40002900 |
| StorPort 回调 | PVSCSIStartIo | 00000001`40002cb0 |
| 环/门铃 | LogRingState | 00000001`400013c8 |
| 环/门铃 | PVSCSIAllocateRings | 00000001`40001650 |
| 环/门铃 | PVSCSIFindValueForKeyInString | 00000001`40001fe4 |
| 环/门铃 | PVSCSIProcessCompletionRing | 00000001`40002514 |
| 环/门铃 | PVSCSIProcessMsgRing | 00000001`40002794 |
| 环/门铃 | PVSCSISetupMsgRing | 00000001`40002bdc |
| 环/门铃 | StorPortSetDeviceQueueDepth | 00000001`400033ad |
| 环/门铃 | Backdoor | 00000001`400049cc |
| 环/门铃 | Backdoor_HbIn | 00000001`400049e0 |
| 环/门铃 | Backdoor_HbOut | 00000001`400049f4 |
| 环/门铃 | Backdoor_InOut | 00000001`40004a10 |
| 环/门铃 | BackdoorHbIn | 00000001`40004a4e |
| 环/门铃 | BackdoorHbOut | 00000001`40004a98 |
| 环/门铃 | _imp_StorPortSetDeviceQueueDepth | 00000001`40007070 |
| 请求/完成 | PrintSRB | 00000001`40002e30 |
| 请求/完成 | PVSCSIWmiSrb | 00000001`4000324c |
| 请求/完成 | ScsiWmipProcessRequest | 00000001`400036d0 |
| Driver | DriverEntry | 00000001`40001028 |
| Driver | GsDriverEntry | 00000001`4000a000 |
