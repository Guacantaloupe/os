# MSPQM (mspqm.sys) — MS Proxy Quality Manager — 分析

来源：黑盒静态分析。版本 10.0.26100.9818。纯 WDM + ks.sys（无 WDF、无 AddDevice 以外的 PNP 自管理）。

字符串：代理质量管理器 GUID `{97EBAACB-95BD-11D0-A3EA-00A0C9223196}`；.guids 节 GUID `{D16AD380-AC1A-11CF-A5D6-28DB04C10000}`。

## 1. DriverEntry（INIT 0xa010 → 0x8078）

- 0xa044：__security_init_cookie（默认 0x2B992DDFA232 → 否则 __fastfail(6)；~cookie → 0x3008）
- 0x8078：
  - `DriverObject->DriverExtension->AddDevice = 0x7010`（PAGE stub）
  - `DriverObject->MajorFunction[0] (+0x68) = KsNullDriverUnload`（IAT 0x5018；按观测照抄）
  - `MF[+0x120] = KsDefaultDispatchPower`（idx 0x16=IRP_MJ_POWER，依 x64 MajorFunction@+0x68 布局）
  - `MF[+0x128] = KsDefaultForwardIrp`（idx 0x17=IRP_MJ_SYSTEM_CONTROL）
  - `MF[+0x148] = KsDefaultDispatchPnp`（verbatim；按 idx 0x18 语义存疑，照抄观测值）
  - `KsSetMajorFunctionHandler(drv, 2)`、`(drv, 0xE)`（IAT 0x5010，同 MSPCLOCK）
  - 返回 STATUS_SUCCESS

## 2. PAGE 函数

| 地址 | 大小 | 说明（观测） |
|---|---|---|
| 0x7010 | 0xf7 | AddDevice stub：栈帧 + 清零 + 分支（细节 GAP） |
| 0x7110 | 0x17a | 质量属性处理（KsPropertyHandler/KsDispatchSpecificProperty 路径） |
| 0x7290 | 0x67 | 小回调（spin lock/event 域） |
| 0x7300 | 0x1f7 | 主分发：KsAllocateObjectHeader + 分发表 |
| 0x7500 | 0x10d | IRP 完成/取消（KsCancelIo、IofCompleteRequest） |
| 0x7620 | 0x189 | 可取消队列管理（KsAddIrpToCancelableQueue/KsRemoveIrpFromCancelableQueue） |
| 0x77b0 | 0x6a | fast mutex 临界区小回调 |

## 3. .text

0x1010-0x10c6：thunk/初始化件；0x1050+ 属性集存取（GAP：质量报告内部格式）。

## 4. 全局

- .data 0x3000/0x3008：security cookie / 补码
- 无 lookaside、无 ETW、无 IOCTL、无 SDDL

## 5. 重写要点

- 同 MSPCLOCK 骨架：cookie + DriverExtension->AddDevice=PAGE stub + 3 个 KsDefault* MF + KsSetMajorFunctionHandler(2)/(0xE)
- 属性/队列回调按观测签名留桩（GAP）

## 电源/IOCTL 分派地址（PDB 实证，第 45 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| 电源管理 | _imp_KsDefaultDispatchPnp | 00000001`40005008 |
| 电源管理 | _imp_KsDefaultDispatchPower | 00000001`40005028 |
| 电源管理 | _imp_KsSetDevicePnpAndBaseObject | 00000001`40005078 |
| 电源管理 | PnpAddDevice | 00000001`40007010 |
| IOCTL/设备 | _imp_KsSetMajorFunctionHandler | 00000001`40005010 |
| IOCTL/设备 | _imp_KsFreeDeviceHeader | 00000001`40005030 |
| IOCTL/设备 | _imp_KsCancelIo | 00000001`40005060 |
| IOCTL/设备 | _imp_KsAllocateDeviceHeader | 00000001`40005070 |
| IOCTL/设备 | _imp_KsSetDevicePnpAndBaseObject | 00000001`40005078 |
| IOCTL/设备 | _imp_KeLeaveCriticalRegion | 00000001`40005098 |
| IOCTL/设备 | _imp_IofCompleteRequest | 00000001`400050a8 |
| IOCTL/设备 | _imp_IoCreateDevice | 00000001`400050b8 |
| IOCTL/设备 | _imp_IoAttachDeviceToDeviceStack | 00000001`400050d0 |
| IOCTL/设备 | _imp_IoDeleteDevice | 00000001`400050d8 |
| IOCTL/设备 | _imp_KeEnterCriticalRegion | 00000001`400050e8 |
| IOCTL/设备 | _uma_functions | 00000001`40005100 |
| Driver | GsDriverEntry | 00000001`40008010 |
| Driver | DriverEntry | 00000001`40008078 |
