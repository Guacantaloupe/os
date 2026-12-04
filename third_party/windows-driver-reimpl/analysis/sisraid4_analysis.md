# sisraid4.sys 逆向分析记录

目标文件：`C:\Windows\System32\drivers\sisraid4.sys`（80.9 KB，PE32+ x86-64，Win7 DDK 时代构建）
身份：**SiS 1184/1185 PCI RAID5/6 storport 迷你端口**（vendor 0x1039，WHQL 副署）。SiSRaid2 的大块头同族。

## 结论：已完成重写（[x]），深层 I/O 例程标记 GAP

## DriverEntry（0x1e64c）——双注册（与 SiSRaid2 同构）

- 0x88 字节 HW_INITIALIZATION_DATA，VendorId=`"1039"`，DeviceId=`"1184"` → `"1185"` 两次 StorPortInitialize，返回较差者
- 回调：Initialize=0x155f8、StartIo=0x1d478、Interrupt=0x1b500、FindAdapter=0x16c9c、ResetBus=0x1518c、AdapterControl=0x132d0、**AdapterState=0x12e28**（SiSRaid2 无此槽）
- DeviceExtensionSize=**0x7848**（RAID5/6 大上下文）、LuExt=8、SrbExt=**0x10B8**、6 访问范围、MapBuffers 槽=2
- initData+0x80 扩展回调 0x1d1e0（未读）

## HwFindAdapter（0x16c9c）

- `*Again = FALSE`；StorPortGetBusData 读 PCI 配置 4 字节 → ext+0x754C
- 内嵌匹配签名：`88 CC 8A D7` + `A1 76 F6 C1 C8 E5 E9 68`（类 GUID 模式，立即数构建）

## HwStartIo（0x1d478）

- 预置 SrbStatus=1；按 TargetId<<8 读 per-target 字节（ext+0x3958/0x3959）
- **双字节忙门控**：ext+0x7680 与 ext+0x7681 同时为 0 → SRB_STATUS_BUSY
- Function 分派：0 EXECUTE_SCSI→0x1e547、2 IO_CONTROL→0x1d84d、7 SHUTDOWN→0x1d5b1、8 FLUSH/0x10 ABORT→0x1e5d7、0x12 RESET_BUS→0x1d570、0x13 RESET_DEVICE/0x17 WMI/0x18 LOCK_QUEUE/0x21 SET_LINK_TIMEOUT→0x1d559/0x1d549；其他 → INVALID_REQUEST

## GAP 清单

EXECUTE_SCSI 寄存器提交、IO_CONTROL 载荷、reset/power 各处理体、中断体（0x1b500）、AdapterControl/AdapterState 体、扩展回调 0x1d1e0、HwInitialize 体（0x155f8）。

## StorPort 回调与 SRB 分派地址（PDB 实证，第 38 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| StorPort 回调 | AHCIAdapterControl | 00000000`000132d0 |
| StorPort 回调 | AHCIHwinitialize | 00000000`000155f8 |
| StorPort 回调 | AHCIDisableInterruptsCallback | 00000000`0001a474 |
| StorPort 回调 | AHCIEnableInterruptsCallback | 00000000`0001a6e0 |
| StorPort 回调 | AHCIInterrupt | 00000000`0001b500 |
| StorPort 回调 | AHCIStartIO | 00000000`0001d478 |
| 队列/忙门控 | AHCIWaitingAdapterReady | 00000000`0001320c |
| 队列/忙门控 | StorPortDeviceReady | 00000000`0001f9ca |
| 队列/忙门控 | StorPortReady | 00000000`0001fa2a |
| 队列/忙门控 | StorPortDeviceBusy | 00000000`0001fa42 |
| 队列/忙门控 | _imp_StorPortDeviceReady | 00000000`00022020 |
| 队列/忙门控 | _imp_StorPortReady | 00000000`00022060 |
| 队列/忙门控 | _imp_StorPortDeviceBusy | 00000000`00022070 |
| SRB 分派 | AHCIWaitForCommandComplete | 00000000`000116b4 |
| SRB 分派 | AHCIRemoveSrb | 00000000`00019584 |
| SRB 分派 | AHCIProcessPlugoutDeviceRequest | 00000000`00019a14 |
| SRB 分派 | AHCIAutoRequestSenseDPC | 00000000`0001b340 |
| SRB 分派 | AHCIWmiSrb | 00000000`0001e7f4 |
| SRB 分派 | ScsiWmipProcessRequest | 00000000`0001f1c0 |
| SRB 分派 | StorPortCompleteRequest | 00000000`0001fa1e |
| SRB 分派 | _imp_StorPortCompleteRequest | 00000000`00022058 |
| Driver | DriverEntry | 00000000`0001e64c |
| Driver | GsDriverEntry | 00000000`00025008 |

## 第 79 轮：版本资源串交叉核对

本轮对全部 71 个已完成驱动批量读取 `VS_VERSION_INFO` 的 `FileDescription`，与 STATUS 中的形态判定逐条比对。
三个驱动需要按资源串修正表述：

| 驱动 | 资源串实测 | 对原判的影响 |
|---|---|---|
| amdxata | **Storage Filter Driver** | 原判"AMD SATA 电源过滤"方向正确，但应明确它是**存储过滤驱动**（挂在下层端口驱动之上），不是自建栈的端口驱动 |
| sisraid4 | **SiS AHCI Stor-Miniport** | 原判"RAID5/6 迷你端口"漏掉 **AHCI** 这一关键属性——它按 AHCI 寄存器模型编程，而非纯私有 RAID 命令集 |
| portcfg | **Port Device Class Configuration Filter Driver** | 原判"端口命名/仲裁驱动"不完整：它是**端口设备类的配置过滤驱动**，仲裁只是其副作用之一 |

方法论：**导入表能推断"机制"，但不能单独确定"形态"**——同一套 IRP/自旋锁代码既可能属于类驱动、过滤驱动或迷你端口。
必须与三样东西交叉验证：① 版本资源串 `FileDescription`；② INF 的 `Class`/`ClassGuid`；③ 注册表值名。
第 78 轮的 sermouse 与第 79 轮这三个驱动，都是靠资源串纠正的。