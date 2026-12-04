# UmPass.sys 逆向分析记录（符号优先）

目标文件：`C:\Windows\system32\DriverStore\FileRepository\umpass.inf_amd64_06e016c9ffecbf73\umpass.sys`（52 KB）

## 与 GenPass 的关系（实测等价）

三者证据表明 UmPass 与 `genpass.sys` 是同一份源码的两次编译：

| 项 | UmPass | GenPass |
|---|---|---|
| `.text` 字节数 | **4471** | **4471** |
| ntoskrnl 导入 | RtlGUIDFromString / IoWMIRegistrationControl / MmGetSystemRoutineAddress / DbgPrintEx / RtlCopyUnicodeString / RtlInitUnicodeString（hint 0x8fc/0x468/0x60a/0x77/0x891/0x93a） | **完全相同**（连 hint 都一致） |
| 关键串 | **`InterfaceGUIDs`** | **`InterfaceGUIDs`** |

## 契约

读驱动注册表键的 `InterfaceGUIDs`（多字符串）→ 逐个 `RtlGUIDFromString` 解析 → `IoRegisterDeviceInterface`
发布设备接口；其余请求纯透传下传。公开 PDB 同样只有 WPP + KMDF FxStub 符号，无业务函数。

## 已知缺口

- 注册表读取走 WDF 还是 Zw（无 Zw 导入，倾向 WDF 注册表对象）
- 接口发布时机（AddDevice vs PrepareHardware）
- 未知 IOCTL 默认行为（透传 vs 拒绝）
- 与 GenPass 除版本资源外的二进制差异未逐字节比对

## 重写状态

已落地 `src/umpass/umpass.c`（与 genpass 契约等价，池标签/身份已改写）；编译检查通过，0 警告。
## 关键符号地址（PDB 实证，第 56 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| 接口发布 | WPP_439c13537a053e4400028bb9c285f05d_Traceguids | 00000001`c0004250 |
| 接口发布 | WPP_ThisDir_CTLGUID_UmPass | 00000001`c0004260 |
| 接口发布 | GUID_WDF_LOADER_INTERFACE_DRIVER_ENTRY_FAILURE | 00000001`c00042b0 |
| 接口发布 | pfnEtwRegisterClassicProvider | 00000001`c0005110 |
| 接口发布 | pfnEtwUnregister | 00000001`c0005118 |
| 接口发布 | _imp_WdfLdrQueryInterface | 00000001`c0007008 |
| 接口发布 | _imp_RtlGUIDFromString | 00000001`c0007030 |
| 接口发布 | UMPASS_RegisterInterfaces | 00000001`c000822c |
| 设备/PNP | FxDriverEntry | 00000001`c0001290 |
| 设备/PNP | FxDriverEntryWorker | 00000001`c00012c4 |
| 设备/PNP | UMPASS_EvtDeviceAdd | 00000001`c0008010 |
| 设备/PNP | UMPASS_EvtDriverUnload | 00000001`c0008190 |
| 设备/PNP | DriverEntry | 00000001`c000903c |
| 传递 | guard_dispatch_icall | 00000001`c00018a0 |
| 传递 | guard_dispatch_icall_nop | 00000001`c00018d0 |
| 传递 | guard_xfg_dispatch_icall_nop | 00000001`c0001900 |
| 传递 | guard_dispatch_icall$thunk$10345483385596137414 | 00000001`c0003010 |
| 传递 | WPP_ThisDir_CTLGUID_UmPass | 00000001`c0004260 |
| 传递 | _guard_dispatch_icall_fptr | 00000001`c0007070 |
| 传递 | _guard_xfg_dispatch_icall_fptr | 00000001`c0007080 |
| 传递 | _guard_xfg_table_dispatch_icall_fptr | 00000001`c0007088 |
| 传递 | UMPASS_EvtDeviceAdd | 00000001`c0008010 |
| 传递 | UMPASS_EvtDriverUnload | 00000001`c0008190 |
| 传递 | UMPASS_RegisterInterfaces | 00000001`c000822c |
