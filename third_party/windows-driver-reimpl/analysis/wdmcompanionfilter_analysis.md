# WdmCompanionFilter.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\WdmCompanionFilter.sys`（61.4 KB，"WDM Companion Filter" 10.0.26100.2454，KMDF）
`.text` 4663 字节。

## 导入表（仅 5 项 + WDFLDR）

```
ntoskrnl.exe: DbgPrintEx, RtlInitUnicodeString, IoWMIRegistrationControl,
              MmGetSystemRoutineAddress, RtlCopyUnicodeString
WDFLDR.SYS  : WdfVersionBind/BindClass/Unbind/UnbindClass, WdfLdrQueryInterface
```

与 `GenPass`/`UmPass` 的导入画像几乎相同（少一个 `RtlGUIDFromString`），即**纯 KMDF 胶合驱动**：
没有任何设备/IO/注册表/中断类导入，全部经 WDF 框架 API。

## 结构判断

**WDM 配套过滤器（companion filter）**：以**上层过滤驱动**的身份附加到目标设备栈，
把"配套设备"（companion device）与主设备绑定起来——这是 Win11 引入的机制，
用于让同一物理设备暴露的两个功能各自拥有独立驱动（例如传感器与它的配套控制接口）。

由于导入里没有 IO 相关 API，其可观察契约就是：
1. `EvtDeviceAdd` 建过滤设备、`IoAttachDeviceToDeviceStack` 附加；
2. **继承下层设备的 I/O 模式标志**（DO_BUFFERED_IO / DO_DIRECT_IO）与 DO_POWER_PAGABLE；
3. 所有 IRP 原样下传（含电源与 PNP）；
4. `IoWMIRegistrationControl` 仅用于 WMI 注册（KMDF 内建）。

## 已知缺口

- companion 配对的具体发现机制（是 WDF 设备接口查询还是 INF 指定）
- `MmGetSystemRoutineAddress` 动态解析的目标
- WDF 队列/挂起模型的具体配置
- 是否有 IOCTL 面（导入层面看不到，但不能完全排除经 WDF 队列处理）

## 重写状态

已落地 `src/wdmcompanionfilter/wdmcompanionfilter.c`：上层过滤器（附加 + 标志继承 + 全量下传 + 电源/PnP 处理）；
编译检查通过，0 警告。
## 关键符号地址（PDB 实证，第 56 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| 过滤器/设备 | WdfDeviceInterfaceDereferenceNoOp | 00000001`c0001260 |
| 过滤器/设备 | WdfDeviceInterfaceReferenceNoOp | 00000001`c0001260 |
| 过滤器/设备 | FxDriverEntry | 00000001`c00013a0 |
| 过滤器/设备 | FxDriverEntryWorker | 00000001`c00013d4 |
| 过滤器/设备 | WDF_FILTER_EXTENSION_TYPE_INFO | 00000001`c0005000 |
| 过滤器/设备 | FilterEvtDeviceAdd | 00000001`c0008010 |
| 过滤器/设备 | FilterEvtDeviceProcessQueryInterfaceRequest | 00000001`c0008260 |
| 过滤器/设备 | FilterEvtDriverCleanup | 00000001`c0008360 |
| 过滤器/设备 | DriverEntry | 00000001`c000903c |
| IO/下传 | guard_check_icall_nop | 00000001`c0001260 |
| IO/下传 | WppClassicProviderCallback | 00000001`c0001270 |
| IO/下传 | guard_dispatch_icall | 00000001`c0001990 |
| IO/下传 | guard_dispatch_icall_nop | 00000001`c00019c0 |
| IO/下传 | guard_xfg_dispatch_icall_nop | 00000001`c00019f0 |
| IO/下传 | guard_dispatch_icall$thunk$10345483385596137414 | 00000001`c0003010 |
| IO/下传 | _guard_check_icall_fptr | 00000001`c0007060 |
| IO/下传 | _guard_dispatch_icall_fptr | 00000001`c0007068 |
| IO/下传 | _guard_xfg_check_icall_fptr | 00000001`c0007070 |
| IO/下传 | _guard_xfg_dispatch_icall_fptr | 00000001`c0007078 |
| IO/下传 | _guard_xfg_table_dispatch_icall_fptr | 00000001`c0007080 |
| IO/下传 | WppTraceCallback | 00000001`c00085d0 |
| 配对/接口 | CompanionInterfaceTaskSendSynchronously | 00000001`c0001020 |
| 配对/接口 | WdfDeviceInterfaceReferenceNoOp | 00000001`c0001260 |
| 配对/接口 | WdfDeviceInterfaceDereferenceNoOp | 00000001`c0001260 |
| 配对/接口 | _memset_query | 00000001`c0001f00 |
| 配对/接口 | GUID_WDM_COMPANION_INTERFACE_STANDARD | 00000001`c0004248 |
| 配对/接口 | GUID_WDF_LOADER_INTERFACE_DRIVER_ENTRY_FAILURE | 00000001`c00042a8 |
| 配对/接口 | pfnWppQueryTraceInformation | 00000001`c0005160 |
| 配对/接口 | _imp_WdfLdrQueryInterface | 00000001`c0007018 |
| 配对/接口 | FilterEvtDeviceProcessQueryInterfaceRequest | 00000001`c0008260 |
