# swenum.sys 逆向分析记录

目标文件：`C:\Windows\System32\DriverStore\FileRepository\swenum.inf_amd64_8b9dd76f362e3ec6\swenum.sys`（57.4 KB 文件，实际代码 <1KB，纯 ntoskrnl + ks.sys）
身份：**软件枚举总线驱动**——KS 总线枚举库的薄 shim，枚举纯软件设备（正在运行）。

## 结论：已完成重写（[x]），无 GAP（全部例程已解码）

## 分发表（DriverEntry 0x8078）

CREATE=0x7110、CLOSE=0x70e0、DEVICE_CONTROL=0x71c0、SYSTEM_CONTROL=0x1130、POWER=0x1020、PNP=0x7260、AddDevice=0x7010、Unload=0x11e0（空操作）。

## 例程

- **AddDevice**：IoCreateDevice(ext=8, type=0x2A) → `KsCreateBusEnumObject("swenum", dev, PDO, NULL, callback, &iface)` → 失败删设备；成功置 DO_POWER_PAGABLE + 清 INITIALIZING
- **CREATE**：`KsIsBusEnumChildDevice` + `KsGetBusEnumPnpDeviceObject` 查询后，仅当 FileObject 标志字（+0x58）非零才转 `KsServiceBusEnumCreateRequest`；否则成功（观察到 0xC0000034 路径）
- **CLOSE**：STATUS_SUCCESS
- **DEVICE_CONTROL**：`0x2A0000`→KsInstallBusEnumInterface、`0x2A0004`→KsRemoveBusEnumInterface、`0x2A4007`→KsGetBusEnumIdentifier；其他 → INVALID_DEVICE_REQUEST
- **PNP**：先查 isChild/pnpDevice；非子设备的 REMOVE 先带完成事件下传再等 KsServiceBusEnumPnpRequest；QUERY_PNP_DEVICE_STATE 时 Information |= 0x20；Ks 返回 NOT_SUPPORTED 时下传；REMOVE 末尾 IoDeleteDevice
- **POWER/SYSTEM_CONTROL**：同样的查询模式；NOT_SUPPORTED 或错误时 PoCallDriver 下传
- **完成例程**（0x11f0）：KeSetEvent + MORE_PROCESSING_REQUIRED

## Ks 导入（ks.sys，手工声明）

KsIsBusEnumChildDevice、KsGetBusEnumPnpDeviceObject、KsCreateBusEnumObject、KsServiceBusEnumCreateRequest、KsServiceBusEnumPnpRequest、KsInstallBusEnumInterface、KsRemoveBusEnumInterface、KsGetBusEnumIdentifier。

## 备注

全部例程已解码，无 GAP。这是"库 shim"类驱动的范本：驱动本身只做查询/转发，语义全在 ks.sys 的总线枚举库里。

## 符号地址表（PDB 实证，第 59 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`c0001010 |
| DispatchPower | 00000001`c0001020 |
| DispatchSystemControl | 00000001`c0001130 |
| DriverUnload | 00000001`c00011e0 |
| guard_check_icall_nop | 00000001`c00011e0 |
| SyncCompletionRoutine | 00000001`c00011f0 |
| _security_check_cookie | 00000001`c0001230 |
| guard_dispatch_icall_nop | 00000001`c0001270 |
| guard_xfg_dispatch_icall_nop | 00000001`c00012a0 |
| load_config_used | 00000001`c0002000 |
| _security_cookie | 00000001`c0003000 |
| _security_cookie_complement | 00000001`c0003008 |
| HotPatchSpareGlobals | 00000001`c0003020 |
| _imp_KsServiceBusEnumCreateRequest | 00000001`c0005000 |
