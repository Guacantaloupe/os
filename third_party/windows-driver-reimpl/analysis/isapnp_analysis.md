# isapnp.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\isapnp.sys`（67.4 KB，"PNP ISA Bus Driver" 10.0.26100.9974）
`.text` 仅 **1706 字节**。

## 导入表（24 项，全部来自 ntoskrnl）

| 类别 | 导入 | 含义 |
|---|---|---|
| 设备/PNP | IoCreateDevice, IoAttachDeviceToDeviceStack, IoDetachDevice, IoDeleteDevice, IofCallDriver, IofCompleteRequest | 总线驱动 + PDO/FDO 栈 |
| 属性/注册表 | IoGetDeviceProperty, IoOpenDeviceRegistryKey, ZwQueryValueKey, ZwClose | **设备资源清单来自注册表**（ISA PnP 的 CSD/逻辑设备配置） |
| **I/O 端口分配** | **RtlInitializeBitMap, RtlClearAllBits, RtlFindClearBitsAndSet, RtlClearBits** | **位图式 I/O 端口/内存窗口分配器** |
| 电源 | PoCallDriver, PoRequestPowerIrp, PoSetPowerState, PoStartNextPowerIrp | 旧式电源 IRP 处理（PoStartNextPowerIrp 说明是 WDM 1.0 风格） |
| 同步 | KeInitializeEvent, KeSetEvent, KeWaitForSingleObject | 同步转发 |
| 其他 | HalDispatchTable, ExAllocatePool2, ExFreePoolWithTag, RtlInitUnicodeString | `HalDispatchTable` 引用（HAL 翻译/端口访问） |

## 结构判断

这是一个**根枚举总线驱动**：从注册表读取 ISA 设备的资源描述，用**位图**管理 I/O 端口空间
（`RtlFindClearBitsAndSet` 分配、`RtlClearBits` 回收），为每个逻辑设备创建 PDO 并响应
`IRP_MN_QUERY_DEVICE_RELATIONS` / `IRP_MN_QUERY_RESOURCE_REQUIREMENTS`；电源路径是
WDM 1.0 形态（`PoStartNextPowerIrp` + `PoRequestPowerIrp`）。

## 已知缺口

- 注册表键/值的确切名字与位图管理的具体位宽（端口号 0x0000-0xFFFF 对应 64Kbit）
- `HalDispatchTable` 被引用的具体用途
- 逻辑设备列表的解析格式（ISA PnP 的 CSD 结构）
- 电源子状态机的完整分支

## 重写状态

已落地 `src/isapnp/isapnp.c`：根设备创建 + 位图端口分配器 + QUERY_DEVICE_RELATIONS/QUERY_RESOURCE_REQUIREMENTS
骨架 + 旧式电源处理；编译检查通过，0 警告。
## 关键符号地址（PDB 实证，第 55 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| 端口位图 | _report_gsfailure | 00000001`40001010 |
| 端口位图 | _imp_ExAllocatePool2 | 00000001`40006000 |
| 端口位图 | _imp_RtlFindClearBitsAndSet | 00000001`40006040 |
| 端口位图 | _imp_RtlInitializeBitMap | 00000001`40006050 |
| 端口位图 | _imp_RtlClearAllBits | 00000001`40006060 |
| 端口位图 | _imp_RtlClearBits | 00000001`400060a0 |
| 端口位图 | _IMPORT_DESCRIPTOR_ntoskrnl | 00000001`40006250 |
| 端口位图 | _NULL_IMPORT_DESCRIPTOR | 00000001`40006264 |
| PNP/设备 | PiPnPFdoCompletion | 00000001`40001050 |
| PNP/设备 | FdoContingentPowerCompletionRoutine | 00000001`40001080 |
| PNP/设备 | PiDispatchPower | 00000001`40001160 |
| PNP/设备 | PipPassPowerIrpFdo | 00000001`400011f0 |
| PNP/设备 | PipSetQueryPowerStateFdo | 00000001`40001250 |
| PNP/设备 | PiPnpDispatchTableFdo | 00000001`40003000 |
| PNP/设备 | PiPowerDispatchTableFdo | 00000001`400030c8 |
| PNP/设备 | GUID_BUS_TYPE_ISAPNP | 00000001`40003240 |
| PNP/设备 | PipDeviceTreeLock | 00000001`40004020 |
| PNP/设备 | _imp_IoAttachDeviceToDeviceStack | 00000001`40006018 |
| PNP/设备 | _imp_IoCreateDevice | 00000001`40006028 |
| PNP/设备 | _imp_IoOpenDeviceRegistryKey | 00000001`40006068 |
| 注册表 | PipRegistryPath | 00000001`40004080 |
| 注册表 | _imp_IoOpenDeviceRegistryKey | 00000001`40006068 |
| 注册表 | _imp_ZwQueryValueKey | 00000001`40006070 |
| 注册表 | _imp_ZwClose | 00000001`40006078 |
| 注册表 | PipGetRegistryValue | 00000001`400073b0 |
