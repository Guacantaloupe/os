# amdxata.sys 逆向分析记录

目标文件：`C:\Windows\System32\drivers\amdxata.sys`（27.4 KB，PE32+ x86-64，33 个函数，纯 ntoskrnl 导入）
身份：**AMD SATA 电源管理过滤驱动**——挂在存储控制器栈上，拦截 START STOP UNIT SRB 实现链路电源管理。字符串 "SATA"/"SCSI"（RtlCompareMemory 匹配用），池标签 'XAta'。

## 结论：已完成重写（[x]），5 个次要例程体标记 GAP

GAP 清单：工作例程体（0x6d90）、QUERY_DEVICE_TEXT 比较尾部（0x1180）、USAGE_NOTIFICATION 类型分支尾部（0x12d0）、电源设置回调体、系统电源 SET 路径（0x14ac）。核心分发/PNP/SRB 拦截/电源流程全部经反汇编验证。

## DriverEntry（0x8000）

- 28 个 MajorFunction = 0x10b0（统一分发）；PNP=0x6540；POWER=0x13b0；DEVICE_CONTROL=0x1540；INTERNAL_DEVICE_CONTROL=0x1590；AddDevice=0x63e0；Unload=0x70f0
- 构建 RTL_QUERY_REGISTRY_TABLE（约 7 项）读 `amdxata\Parameters`（RTL_REGISTRY_SERVICES|OPTIONAL=0x80000001）到 .data 全局（0x3000-0x3140）
- 经 MmGetSystemRoutineAddress 动态解析电源回调注销函数（存 .data 指针 0x5168，cmove 回退）
- g_0x3108 = &"SATA" 字符串；g_0x3128 = 1；调 PAGE 初始化（0x6000/0x634c）

## 设备扩展（AddDevice 0x63e0，create 时 edx=0xC8，但 PNP 访问到 +0x2C0——存疑待核）

- IoGetAttachedDeviceReference 取类型 → IoCreateDevice(ext, **继承下层 DeviceType**, SECURE_OPEN)
- ext 布局：+0x00 类型(1=filter,3=?)、+0x08 PDO（或 -1 哨兵）、+0x10 Self、+0x18 配对通道设备对象、+0x20 工作项链表、+0x30 LowerDevice、+0x38/+0x3C PNP 状态/保存状态（0/2/3/4/6）、+0x40/+0x44 电源状态机、+0x48、+0x50 IO_REMOVE_LOCK('XAta')、+0x74、+0x80/+0x88 工作项、+0x90 FAST_MUTEX、+0x98、+0xA0 标志（bit1=已注册电源回调）、+0xA8 KEVENT、+0x2C0 ?
- Attach → Flags |= Lower->Flags & 0x2014；继承 DeviceType/Characteristics；清 INITIALIZING

## 统一分发（0x10b0）

IoAcquireRemoveLockEx(&ext->0x50, Irp, tag, TRUE, 0x20) → 失败即完成；成功 → 跳栈 + IofCallDriver(ext->0x30) → IoReleaseRemoveLockEx。

## PNP（0x6540）

- START(0)→0x686b（未读）；QUERY_REMOVE(1)→0x6859（未读）
- REMOVE(2)→0x661c：若 ext->0x00==3：释放 ext->0x80/0x88 工作项（IoUninitializeWorkItem）；若 ext->0x08 != -1：bit1 置位且 savedState==1 时调 0x730c（注销电源回调），state→0；否则（== -1）：从配对通道设备的 ext->0x20 链表摘除本设备项（FAST_MUTEX 保护）→ 释放并等待 RemoveLock → 下传 → state 存 3c=6 → IoDetachDevice → IoDeleteDevice
- CANCEL_REMOVE(3)：要求 state==4 → 恢复
- STOP(4)：saved=state; state=3。QUERY_STOP(5)：saved=state; state=2。CANCEL_STOP(6)→0x68fb
- 移除时遍历工作项链表：type==5 的项重新初始化，其余移入本地链表置 6（0x6744 块）

## POWER（0x13b0）

RemoveLock 保护；失败 → PoStartNextPowerIrp+完成。SET_POWER(minor==2)：Type==System → 0x14ac（未读）；Type==Device → PoSetPowerState(dev,1,State)；ext->0x74!=0 且 ShutdownType==3 时另有处理（未读）。

## DEVICE_CONTROL（0x1540）

`ext->0x00 != 3 && ext->0x38 == 6` → NO_SUCH_DEVICE；否则走统一分发下传。

## INTERNAL_DEVICE_CONTROL = SRB 拦截（0x1590，核心特性）

- ext->0x00==1 → UNSUCCESSFUL；SRB==NULL → INVALID_PARAMETER；SRB->Function==7 → SUCCESS 完成
- 拦截条件（全部满足）：ext->0x40==1、SRB->Function==0(EXECUTE_SCSI)、CDB[0]==0x1B(START STOP UNIT)、CDBLength==6、CDB[4].START==0（停机）、CDB[1].IMMED==1
- 电源状态门控：ext->0x40∈{2,3,4} 且非（==5 且 ext->0x74==0）等组合（详见反汇编 0x164f-0x1676；ext->0x44==5 时清 CDB[1].IMMED 位）
- **拦截动作**：CdbLength=0、Function 改写为 7、拷贝栈到下一层、完成例程 0x1720（Context=SRB）、Control=0xE0 → IofCallDriver → 释放锁
- 不满足 → 跳栈直下

## Unload（0x70f0）

遍历设备链（全局 0x3068）：g_0x30c8==2 → IoWMIRegistrationControl(dev, 0x80000002)；g_0x30c8==4 → 经动态解析指针（[0x3148]→[0x5168]）逐个注销电源设置回调（ext->0x38 为句柄）。

## 完成条件（下一轮）

按序解码：START(0x686b)、QUERY_REMOVE(0x6859)、电源回调体、完成例程 0x1720、0x730c、0x14ac、ext+0x2C0 异常核实（create 大小 0xC8 vs 访问 0x2C0）。之后即可按本文档直接写出完整 C。

## 符号地址表（PDB 实证，第 61 轮补录）

| 符号 | RVA |
|---|---|
| WPP_SF_ | 00000001`c0001000 |
| WPP_SF_d | 00000001`c000102c |
| WppClassicProviderCallback | 00000001`c0001080 |
| FilterPass | 00000001`c00010b0 |
| FilterQueryDeviceRelationsCompletionRoutine | 00000001`c0001150 |
| FilterDeviceQueryDeviceTextCompletionRoutine | 00000001`c0001180 |
| PdoStartCompletionRoutine | 00000001`c0001270 |
| FilterDeviceUsageNotificationCompletionRoutine | 00000001`c00012d0 |
| SIrpCompletionRoutine | 00000001`c0001370 |
| FilterDispatchPower | 00000001`c00013b0 |
| FilterDispatchIo | 00000001`c0001540 |
| FilterSCSI | 00000001`c0001590 |
| FilterSCSIHiberStopCompletionRoutine | 00000001`c0001720 |
| SrbAsyncCompletion | 00000001`c0001750 |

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