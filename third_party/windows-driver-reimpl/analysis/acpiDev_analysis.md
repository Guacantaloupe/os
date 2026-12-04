# AcpiDev.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\AcpiDev.sys`（60 KB，PE32+ x86-64，"ACPI Devices Driver"）
身份：**ACPI 设备驱动**——挂在 ACPI 总线下的功能驱动，为固件描述（DSDT 设备）提供事件通知（_EVT/_Lxx/_Exx 方法求值）与控制接口。
框架：真 KMDF + WppRecorder + **Wil 特性管理全套**（RtlRegisterFeatureUsageProvider / RtlRegisterFeatureConfigurationChangeNotification / RtlQueryFeatureConfiguration 系）。

## DriverEntry（0xb03c）

1. WPP 注册初始化（0x8450/0x852c，GUID {fa95fc2a-4f99-4a1b-9072-7f9a60da09f5}，.rdata 0x4238 实测）——按惯例整块剔除
2. **Wil 初始化（0xb1b0）**：
   - RtlQueryFeatureConfigurationChangeStamp → 取初始戳
   - 0xb340 初始重载（遍历描述符表，RtlQueryFeatureConfiguration 逐项取状态）
   - 0x88f8 刷新
   - 有条件项时 RtlRegisterFeatureConfigurationChangeNotification（变更回调 0x8be0 = 重载）
   - RtlRegisterFeatureUsageProvider（flush 回调 0x8b60 = 记录使用）
   - 失败/卸载路径注销（0x8010：RtlUnregisterFeatureUsageProvider / RtlUnregisterFeatureConfigurationChangeNotification）
3. **Wil 描述符表**在 .rdata **0x4ce0**，每项 0x38 字节：+0x00 状态 dword 指针、+0x18 feature id、+0x1c/1d/1e 条件字节。**文件内容全 0**——表项在文件里是空占位（运行时才填），重写按"结构复刻、内容占位"处理。

## EvtDriverDeviceAdd（0x8170）

- PNP 电源回调：PrepareHardware=**0x8380**（→ 0x9b3c 建设备表）、ReleaseHardware=**0x83e0**（释放 ctx->0x10/ctx->0x20，池标签 **'GEDx'**=0x78444547）
- **WdmIrpPreprocess 注册的是 IRP_MJ_POWER（0x16，0x81f7 立即数实测），不是 SYSTEM_CONTROL**——预处理器 0x1020 先调 0x9e9c 读栈位 +0x10/+0x18（`Parameters.Power.Type`/`.State`），再手工跳过当前栈位（`incb 0x43` + `addq $0x48,0xb8`）走 WdfDeviceWdmDispatchPreprocessedIrp（表槽 0x110）下传。（早前记为 SYSTEM_CONTROL 系笔误，已更正）
- WdfDeviceCreate 后，0x9da4 注册**控制接口 GUID {417c51c2-c0ed-4934-b471-6cc232e3b02b}**（.rdata 0x4258 实测）：DMF 式配置 {0x10028, ctx, 回调表 {0x2180 stub ×2, 0x1bc0 真回调}, ...}。WDM 用 IRP_MN_QUERY_INTERFACE 翻译（同 DisplayMux 模式）。
- 控制接口三槽：两槽为 `xor eax,eax; ret` 空桩（0x2180），第三槽 **0x1bc0**：按「枚举序号」查找表项（比对项 +0x1c），把调用者给定的字节写到项 **+0x18**（Skip 位），返回是否命中。

## ACPI 通道（两函数，全部实测）

- **0x8d0c 发送 'AeiH' 请求**：同步 IOCTL **0x32c020** 到 ACPI 总线 io target。
  - 输入信封 0x10 字节：{+0x00 'AeiH'(0x48696541), +0x04 = 1, +0x08 qword = 0}
  - 输出信封先给 0x14 字节；**唯一可接受的首答状态是 STATUS_BUFFER_OVERFLOW(0x80000005)**（其余状态含成功一律走 0xc014000f）
  - 溢出后：响应 +0x00 必须为 'AeiG'(0x47696541)、+0x04 为需要大小（< 0x14 → 0xc014000f），ExAllocatePool2(**paged**, size, 'GEDx') 重建输出缓冲重发一次（NULL → 0xc0000017）
  - 成功校验三条件：响应 +0x00 == 'AeiG'、+0x04 != 0、bytesReturned == 需要大小；全过才把缓冲与大小交给调用者，否则释放并返回 0xc014000f
  - 调用者（0x91cc）把 +0x04 当作**包个数**使用（`mov 0x4(%r13),%r9d` + 首包在 +0x08），即该 dword 在探测/正式两种响应里语义不同
- **0x9760 求值布尔方法**：按设备信息结构 {+0x00 参数 dword, +0x04 字母索引(0='L'/1='E', 查 "LE" 串), +0x10 标志字节} 组名：
  - 标志 != 0 → 方法名 "_EVT"，信封 'AeiI'(0x49696541)，长 0xc：{sig, +0x04='_EVT' 名 dword, +0x08=参数}
  - 否则 _vsnprintf 格式串 0x4568 = `"_%c%02X"`（**5 字节缓冲**，故超一字节的值被截断：0x1234 → "_L12"）组 "_Lxx"/"_Exx"，信封 'AeiB'(0x42696541)，长 8 有效：{sig, +0x04=名前 4 字节, +0x08=0}
  - 同步 IOCTL **0x32c004**，无输出缓冲；失败重试至多 **4 次**，但 0xc0000034(OBJECT_NAME_NOT_FOUND)/0xc000000e(NO_SUCH_DEVICE) 不重试直接退出
  - 返回值 = (status == 0)（`test ebx,ebx; sete al`，0x9957 实测）

## 设备表（0x20 字节/项，逐字段实测）

| 偏移 | 字段 | 来源 / 用途 |
|---|---|---|
| +0x00 | Value dword | 0x9f30 取自第二个集合项 +0x08；缺失时置 0xffffffff |
| +0x04 | Type | 子项 +0x02 的 bit0：1 → 搜 'L' 半区，0 → 搜 'E' 半区 |
| +0x08 | 通知对象（8 字节槽） | 0x94cc 填入，0x9690 作为句柄传给表槽 0x490/0x498 |
| +0x10 | MatchState | 0x998c：1 = 未匹配但被容许（ctx+0x18 非 0 时） |
| +0x11 | Flags | 子项 +0x02 的 bit5 → 置 1 |
| +0x14 | Active | 0x9690 以 `xchg` 写入本次状态（1 启用 / 0 停用） |
| +0x18 | Skip | 1 = 该项不参与驱动；由控制接口 0x1bc0 按序号写入 |
| +0x1c | Index | 枚举序号（0x9f30 写入，0x1bc0 按它查找） |

- 列表块（原上下文 +0x08 处）：+0x00 Count、+0x08 表指针、**+0x80 最近一次命令状态字节**
- 0x998c 匹配：Type==1 搜 [0, ctx+0x28)，否则搜 [ctx+0x28, ctx+0x28+ctx+0x2c)；命中后再校验「半区内偏移 < 对应计数」；未命中且 ctx+0x18==0 → 0xc0000001
- 0x91cc：先调 0x8d0c 取 'AeiG' 包链，按 {+0x00 flags, +0x04 length, +0x08 payload[length]} 步进（下一包 = 当前 + 8 + length）；flags bit0 为 0 且 payload ≥5 且末 4 字节 == '_EVT' 视为 _EVT 能力（末字节为其返回值）；payload 内 "_Lxx"/"_Exx" 名归入两数组（'L' 在前），计数落 ctx+0x28/+0x2c

## 设备模型

- 0x9b3c（PrepareHardware 主体）：从 WDF 集合（[+0x980] 计数 / [+0x988] 取项）筛 **class==2** 的子项，计数 0 → 0xc0000001；按 count×0x20 分配（paged, 'GEDx'，NULL → 0xc000009a）
- 0x9f30：两个并行集合按序号 zip 填表（第二集合项缺失 → Value=0xffffffff / Type=0 / Active=0）
- 0x91cc + 0x904c：解析 'AeiG' 包链（见上），得两值数组 + 两计数 + _EVT 能力
- 0x998c：按值把设备与支持列表匹配（'L' 半区 / 'E' 半区）
- 0x94cc：逐项注册通知（内部体 GAP）
- 0x9690：按布尔启用/禁用全部（表槽 [+0x490]/[+0x498]，`xchg` 写项 +0x14；Skip 项跳过）
- 0x9e9c：**系统电源状态处理**——`Parameters.Power.Type == SystemPowerState` 才动作，按 (State-1) 分派：0（=PowerSystemWorking/S0）→ 启用全部并把列表 +0x80 置 1；1..5（S1..S5/Hibernate/Shutdown）→ 停用全部并置 0；其余（Unspecified/Maximum）忽略

## 重写策略

WDM 直译三支柱：
1. **Wil 特性提供方**：自建 0x38 描述符表（结构复刻、内容占位）+ 注册/重载/刷新/记录四件套；Rtl*Feature* 系列 MinGW 无声明需手工 extern
2. **ACPI 通道**：IOCTL 0x32c020 'AeiH'/'AeiG'（首答只认 0x80000005 + 重建重发）+ IOCTL 0x32c004 _EVT/_Exx（含 4 次重试与两个不重试状态）
3. **控制接口 + 电源钩子**：QUERY_INTERFACE 出 {417c51c2-…} 三槽表；S0 启用 / S1..S5 停用

已落地：`src/acpidev/acpidev.c`（编译检查通过，0 警告）。

## 已知缺口

- Wil 描述符表文件内容全 0（运行时填充），feature id 列表未知
- 控制接口的 KMDF 注册机制（DMF 式配置块的精确语义）
- WDF 集合/通知注册的内部路径（[+0x980]/[+0x988] 等偏移为 WDF 上下文布局）；子项集合在 WDM 侧无对应可枚举来源
- 'AeiG' 包 payload 为不透明 ACPI 对象（Package/Buffer/String），只复刻「包链 + 名字扫描 + _EVT 尾标」契约
- _EVT 能力字节落到表项哪个字段不可复现（重写中记为 INFERRED）
- FxStub/WPP 按惯例剔除

## ACPI 通道与事件表地址（PDB 实证，第 37 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| ACPI 通道 | AcpiDevicePreprocessPowerIrp | 00000001`40001020 |
| ACPI 通道 | AcpiGedSetWakeInterruptStatus | 00000001`40001bc0 |
| ACPI 通道 | WPP_ThisDir_CTLGUID_AcpiDevicesTraceGuid | 00000001`40004238 |
| ACPI 通道 | WDF_ACPI_DEVICE_EXTENSION_TYPE_INFO | 00000001`40005000 |
| ACPI 通道 | WDF_ACPI_GED_INTERRUPT_CONTEXT_TYPE_INFO | 00000001`40005068 |
| ACPI 通道 | AcpiDeviceDriverUnload | 00000001`40008010 |
| ACPI 通道 | AcpiDeviceEvtDeviceAdd | 00000001`40008170 |
| ACPI 通道 | AcpiDevicePrepareHardware | 00000001`40008380 |
| ACPI 通道 | AcpiDeviceReleaseHardware | 00000001`400083e0 |
| ACPI 通道 | wil_details_EvaluateFeatureDependencies | 00000001`400088f8 |
| 事件/设备表 | AcpiDevicePreprocessPowerIrp | 00000001`40001020 |
| 事件/设备表 | FxDriverEntry | 00000001`40001770 |
| 事件/设备表 | FxDriverEntryWorker | 00000001`400017a4 |
| 事件/设备表 | AcpiGedSetWakeInterruptStatus | 00000001`40001bc0 |
| 事件/设备表 | WdfDeviceInterfaceReferenceNoOp | 00000001`40002180 |
| 事件/设备表 | WdfDeviceInterfaceDereferenceNoOp | 00000001`40002180 |
| 事件/设备表 | _guard_iat_table | 00000001`40004148 |
| 事件/设备表 | WPP_ThisDir_CTLGUID_AcpiDevicesTraceGuid | 00000001`40004238 |
| 事件/设备表 | GUID_GED_INTERFACE_STANDARD | 00000001`40004258 |
| 事件/设备表 | GUID_WDF_LOADER_INTERFACE_DRIVER_ENTRY_FAILURE | 00000001`400042b8 |
| 功率/电源 | AcpiDevicePreprocessPowerIrp | 00000001`40001020 |
| 功率/电源 | AcpiGedSetWakeInterruptStatus | 00000001`40001bc0 |
| 功率/电源 | AcpiGedDevicePreprocessPowerIrp | 00000001`40009e9c |
| Wil | wil_details_RecordCachedUsage | 00000001`400012ac |
| Wil | wil_details_RecordFeatureUsageReporting | 00000001`40001400 |
| Wil | _cpu_features_init | 00000001`40002230 |
| Wil | wil_details_featureDescriptors_a | 00000001`40004ce0 |
| Wil | wil_details_featureDescriptors_z | 00000001`40004ce0 |
| Wil | g_wil_details_featureUsageProvider | 00000001`40005180 |
| Wil | g_wil_details_featureUsageCached | 00000001`400051a0 |
| Wil | g_wil_details_recordFeatureUsage | 00000001`400051a8 |
| Wil | g_wil_details_featureChangeNotification | 00000001`400054e0 |
| Wil | g_wil_details_isFeatureStagingInitialized | 00000001`400054e8 |
| Driver | FxDriverEntry | 00000001`40001770 |
| Driver | FxDriverEntryWorker | 00000001`400017a4 |
| Driver | AcpiDeviceEvtDeviceAdd | 00000001`40008170 |
| Driver | DriverEntry | 00000001`4000b03c |
