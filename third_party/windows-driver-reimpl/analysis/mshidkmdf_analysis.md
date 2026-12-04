# mshidkmdf.sys — Pass-through HID to KMDF Filter — 分析

来源：黑盒静态分析。版本 10.0.26100.1150。纯 WDM + HIDCLASS（名字含 KMDF 但实际不导入 WDFLDR；它是给 KMDF 堆栈用的 HID 透传小端口）。

导入：HIDCLASS.SYS（HidNotifyPresence 0x6000、HidRegisterMinidriver 0x6008）；ntoskrnl（IoForwardIrpSynchronously 0x6018、PoStartNextPowerIrp 0x6020、KeBugCheckEx 0x6028、IoFreeIrp 0x6030、IofCallDriver 0x6038、IoAllocateIrp 0x6040、PoCallDriver 0x6048）。

## 1. 节布局

| 节 | RVA | 内容 |
|---|---|---|
| .text | 0x1000 (0x8b7) | cookie 检查 + IRP 栈拷贝/转发助手 + IRP 构造 |
| PAGE | 0x7000 (0x1f4) | AddDevice 0x7010、PNP 分发 0x7140、create no-op 0x71f0 |
| INIT | 0x8000 | DriverEntry 0xa010、cookie init 0x8044（rdtsc 变体）、init 0x80ac |

## 2. DriverEntry（0x80ac）

- 0x8044 = __security_init_cookie **rdtsc 变体**：cookie==0 或 ==默认 0x2B992DDFA232 → rdtsc 重播种（xor &0x4000 地址），低 16 位清 0；~cookie → 0x4008
- `rep stos` 0x1c qword 清零 DriverObject+0x70..+0x150（MajorFunction 大部分置 0，交由 HidRegisterMinidriver 回填）
- MF[+0x120] = 0x10c0（电源分发：PoStartNextPowerIrp + 栈拷贝 + PoCallDriver）
- MF[+0x148] = 0x7140（PNP 分发：栈拷贝 + IofCallDriver；对 {0x30,1} 描述符特判调 0x1300）
- DriverExtension->AddDevice(+0x8) = 0x7010
- MF[+0x68] = 0x71f0（IRP_MJ_CREATE no-op：`ret 0`）
- 栈上构建 HID_MINIDRIVER_REGISTRATION：Revision=1、DriverObject、RegistryPath、DeviceExtensionSize=0x30、DevicesArePolled=FALSE（0x3c/0x3d/0x3f 清零）
- `HidRegisterMinidriver(&reg)`（0x6008）

## 3. AddDevice（0x7010）

- 从 PDO(+0x40) 取 HID 设备扩展 +0x10（fdi）；清零 fdi +0x4/+0xc/+0x14/+0x1c
- fdi+0x28 = FDO；fdi+0x00 = `0x10030`；fdi+0x20 = 0x1050（HidNotifyPresence thunk）
- `IoAllocateIrp(StackSize = lowerStackCount+1, TRUE?)`（0x6040；参数来自下栈 +0x4c 计数 +1）
- 成功 → 自减 0xb8（PendingCount?），取下一个栈 -0x48 区域：decb 0x43；0x30(rax) = `0xC00000BB`；call 0x13c0（IRP 初始化体，GAP）；清零新栈 +0x20；新栈 +0x8 = 0x3140（rdata 描述符）；MajorFunction = 0x81b（IRP_MJ_INTERNAL_DEVICE_CONTROL 0xF? verbatim 0x81b）；+0x10 = 0x10030；+0x18 = fdi
- `IoForwardIrpSynchronously`(0x6018) 下发
- fdo+0x30 < 0 → 清零 fdi 0x30 字节
- `IoFreeIrp`（0x6030）；FDO Flags btr 0x7（~DO_EXCLUSIVE 语义位 7 清除，观测 btrl $7）

## 4. .text 助手

- 0x1010：__security_check_cookie → KeBugCheckEx(0xF7, cookie, rsp^cookie)
- 0x1050：HidNotifyPresence 转发 thunk
- 0x1070/0x10c0/0x1140/0x117c：IRP 栈拷贝（0x38 字节 movups×3 + movsd，源栈 → 下一栈）+ IofCallDriver / PoCallDriver 分发；0x10c0 前调 PoStartNextPowerIrp
- 0x11f0..0x12a5：IRP 构造/处理（IoAllocateIrp/IoFreeIrp/IoForwardIrpSynchronously）
- 0x1300：HID 报告描述符处理：读 {Size==0x30, Version==1, Count@+0x18, Buffer@+0x8}，调用后清零（GAP：报告转换体）

## 5. 全局

- .data 0x4000/0x4008：security cookie / 补码（rdtsc 播种）

## 6. 重写要点

- DriverEntry：rdtsc cookie 变体 + MF 清零 + 3 个 MF 写入 + AddDevice + HidRegisterMinidriver(Rev=1, ExtSize=0x30, Polled=FALSE)
- AddDevice 按观测序列（fdi 常量 0x10030、栈常量 0xC00000BB/0x81b/0x10030、IoAllocateIrp(lower+1)）重写；0x13c0 IRP 初始化与 0x1300 报告体 GAP

## HID 桥与 IRP 分派地址（PDB 实证，第 43 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| HID 桥 | _report_gsfailure | 00000001`c0001010 |
| HID 桥 | HidKmdfNotifyPresence | 00000001`c0001050 |
| HID 桥 | HidKmdfPassThrough | 00000001`c0001070 |
| HID 桥 | HidKmdfPowerPassThrough | 00000001`c00010c0 |
| HID 桥 | GUID_WDF_HID_INTERFACE_STANDARD | 00000001`c0003140 |
| HID 桥 | _imp_HidNotifyPresence | 00000001`c0006000 |
| HID 桥 | _imp_HidRegisterMinidriver | 00000001`c0006008 |
| HID 桥 | HIDCLASS_NULL_THUNK_DATA | 00000001`c0006010 |
| HID 桥 | _IMPORT_DESCRIPTOR_ntoskrnl | 00000001`c0006088 |
| HID 桥 | _IMPORT_DESCRIPTOR_HIDCLASS | 00000001`c000609c |
| HID 桥 | _NULL_IMPORT_DESCRIPTOR | 00000001`c00060b0 |
| HID 桥 | HidKmdfAddDevice | 00000001`c0007010 |
| IRP/IOCTL | guard_dispatch_icall | 00000001`c0001300 |
| IRP/IOCTL | guard_dispatch_icall_nop | 00000001`c0001330 |
| IRP/IOCTL | guard_xfg_dispatch_icall_nop | 00000001`c0001360 |
| IRP/IOCTL | guard_dispatch_icall$thunk$10345483385596137414 | 00000001`c0002010 |
| IRP/IOCTL | _imp_IoForwardIrpSynchronously | 00000001`c0006018 |
| IRP/IOCTL | _imp_IoFreeIrp | 00000001`c0006030 |
| IRP/IOCTL | _imp_IofCallDriver | 00000001`c0006038 |
| IRP/IOCTL | _imp_IoAllocateIrp | 00000001`c0006040 |
| IRP/IOCTL | _guard_dispatch_icall_fptr | 00000001`c0006060 |
| IRP/IOCTL | _guard_xfg_dispatch_icall_fptr | 00000001`c0006070 |
| IRP/IOCTL | _guard_xfg_table_dispatch_icall_fptr | 00000001`c0006078 |
| 设备/PNP | HidKmdfPowerPassThrough | 00000001`c00010c0 |
| 设备/PNP | _imp_PoStartNextPowerIrp | 00000001`c0006020 |
| 设备/PNP | HidKmdfAddDevice | 00000001`c0007010 |
| 设备/PNP | HidKmdfPnp | 00000001`c0007140 |
| Driver | GsDriverEntry | 00000001`c0008010 |
| Driver | DriverEntry | 00000001`c00080ac |
