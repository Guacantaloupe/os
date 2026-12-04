# pnpmem.sys 逆向分析记录

目标文件：`C:\Windows\System32\drivers\pnpmem.sys`（52 KB，PE32+ x86-64）
身份：**PNP 内存模块功能驱动**（ACPI 内存设备热添加/热移除）。纯 WDM（仅导入 ntoskrnl）。
镜像基址 `0x1c0000000`。节：.text / fothk / PAGE / INIT（PAGE 含全部 PNP 逻辑）。

## 结构总览

- `DriverEntry`(0x9078)：读注册表 `...\Session Manager\Memory Management` 的 `Memory Removable` DWORD → 全局字节；调 `HalQuerySystemInformation(0xB, 0x40, buf, &out)`（经 HalDispatchTable+0x8，级别 0xB 语义未公开，失败仅写错误日志）；填 PNP/POWER/DEVICE_CONTROL/SYSTEM_CONTROL 分发 + `DriverExtension->AddDevice`。**无 DriverUnload**。
- `AddDevice`(0x7df0)：IoCreateDevice(ext=0x78, type=0x22, 无名) → 注册设备接口 `{3FD0F03D-92E0-45FB-B75C-5ED8FFB01021}` → AttachToDeviceStack → IoInitializeRemoveLockEx(tag 'HpMM',1,20,0x20) → 拷贝 PDO 的 DO_POWER_PAGABLE → 清 DO_DEVICE_INITIALIZING。
- PNP 分发(0x77c0)：remove-lock 保护；次要功能表（.rdata 0x3000，24 项）；REMOVE_DEVICE 不释放锁（由 REMOVE 自己 ReleaseAndWait）。

## 设备扩展（0x78 字节，偏移已验证）

| 偏移 | 字段 |
|---|---|
| +0x00 | ULONG Flags（bit0=见过 usage-notification；bit1=热插拔标记） |
| +0x08 | IO_REMOVE_LOCK |
| +0x28 | LowerDevice |
| +0x30 | 当前电源状态 |
| +0x34 | DeviceState[7]（QUERY_CAPABILITIES 存入） |
| +0x50 | 物理地址范围链表（节点 {Flink,Blink,Base,End} 0x20 字节） |
| +0x58 | NoRemove（与 loader 保留区重叠时置 1） |
| +0x60 | 接口符号链接名 UNICODE_STRING |
| +0x70 | PDO |

## 关键行为

- **START**(0x7b40)：先同步下传（0x76e4=拷贝栈+完成例程 KeSetEvent+等待）；查 devprop `{9E298D3E-2D7D-4DDF-8477-3A07A7406A0F}`,1（BOOLEAN）→ 为真则置 flag bit1 并写 pid 3=TRUE；否则解析 TranslatedResources（类型 3/7 描述符经 `RtlCmDecodeMemIoResource` 解码），与注册表 `Loader Reserved\.Raw` 保留图求交（有交→NoRemove=1 并做差集），`MmAddPhysicalMemory` 逐段添加（**失败减半、成功翻倍的块循环**，下限 0x1000，最终失败写错误日志），成功后启用设备接口；PoSetPowerState(D0)。
- **QUERY_REMOVE**(0x7940)：bit1 置位→直接成功；否则需 `Memory Removable`≠0 且非 NoRemove → 尝试 `MmRemovePhysicalMemory`（失败回滚重加）；否则 STATUS_UNSUCCESSFUL。成功才下传。
- **REMOVE**(0x7a30)：未置 bit0 → PoSetPowerState(D3) 并移除范围；下传 → ReleaseAndWait → Detach → 释放链表 → 禁用+释放接口名 → IoDeleteDevice。
- **CANCEL_REMOVE**(0x7650)：同步下传 + 重新添加范围（撤销 QUERY_REMOVE 的移除）。
- **QUERY_STOP**(0x7a00)：恒 `STATUS_DEVICE_BUSY`。
- **QUERY_CAPABILITIES**(0x78a0)：先同步下传；Version==1 时把 DeviceState[7] 拷入扩展。
- **USAGE_NOTIFICATION**(0x7d00)：有热添范围 → 禁用接口 + **KeBugCheckEx(0x4C, 0x10001, "Memory module can not be surprise removed safely\n", …)**（主动蓝屏：内存被转作转储等特殊用途时无法安全移除）；无范围 → 置 bit0 下传。
- **POWER**(0x11f0)：remove-lock（DELETE_PENDING→NO_SUCH_DEVICE）；`Power.Type==SystemPowerState` 且 SET/QUERY → 带完成例程下传（完成例程释放锁）；`DevicePowerState` 且 SET_POWER 状态升高 → PoSetPowerState 并记录。
- **DEVCTL/SYSTEM_CONTROL**(0x1090)：纯下传。
- 辅助：0x1020=触碰 MmGetPhysicalMemoryRanges 刷新视图；0x721c=两阶段 ZwQueryValueKey；0x40c0=可选预添加回调（当前构建为 NULL，签名 cb(BasePfn, Pages, ContextByte)，ContextByte 来自 devprop `{540B947E-408B-BC45-A8A2-6A0B894CBDA2}`,1 ≤0xFF）。

## 剔除

Wil 特性分级（fothk 节）、ETW 注册、CRT/GS。

## 符号地址表（PDB 实证，第 61 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`c0001010 |
| PmDumpOsMemoryRanges | 00000001`c0001020 |
| PmPnpCompletion | 00000001`c0001060 |
| PmControlDispatch | 00000001`c0001090 |
| PmPowerCallback | 00000001`c00010c0 |
| PmPowerCompletion | 00000001`c0001130 |
| PmPowerDispatch | 00000001`c00011f0 |
| guard_check_icall_nop | 00000001`c00013a0 |
| _GSHandlerCheck | 00000001`c00013b8 |
| _GSHandlerCheckCommon | 00000001`c00013dc |
| _cpu_features_init | 00000001`c0001450 |
| _security_check_cookie | 00000001`c0001520 |
| guard_dispatch_icall | 00000001`c0001560 |
| guard_dispatch_icall_nop | 00000001`c0001590 |
