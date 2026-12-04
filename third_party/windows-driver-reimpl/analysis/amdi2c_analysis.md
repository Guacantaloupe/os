# amdi2c.sys 逆向分析记录（符号优先）

目标文件：`C:\Windows\system32\drivers\amdi2c.sys`（44.5 KB，"AMD I2C Controller Driver" 1.2.0.99）
方法：公开 PDB（239 符号）建骨架 → 导入表定通道 → 反汇编补细节。

## 一、身份

**SpbCx 客户端 I2C 控制器驱动**（UTF-16 串 `SPBCx` + `KmdfLibrary` → KMDF 类扩展绑定，与 GPIO 家族的 `GPIOClx` 同机制）。

**导入表（21 项）就是这个驱动的能力清单**：

| 类别 | 导入 | 含义 |
|---|---|---|
| 寄存器映射 | `MmMapIoSpaceEx`, `MmUnmapIoSpace` | 自己映射 MMIO（不像 iaLPSSi 走 ACPI） |
| 传输缓冲 | `MmMapLockedPagesSpecifyCache` | 把请求 MDL 映射给控制器 |
| 时序 | `KeStallExecutionProcessor`(HAL) | I2C 位时序的忙等 |
| 复位通道 | `IoBuildDeviceIoControlRequest`, `IoAllocateIrp`, `IofCallDriver`, `IoFreeIrp` | **向父设备发复位 IOCTL**（对应 `SendDownResetIrp`/`ResetI2CController`） |
| 电源 | `PoRegisterPowerSettingCallback` | 显示器电源设置回调（对应 `OnMonitorPowerSettingCallback`） |
| 识别 | `RtlCompareMemory`, `wcsncmp` | HWID 匹配 |
| 跟踪 | `WppRecorder.sys`（WppAutoLogStart/Stop/Trace）+ `WPP_RECORDER_SF_*` | WPP **Recorder**（内存环形缓冲） |
| 其他 | `IoWMIRegistrationControl`, `RtlCopyUnicodeString`, `RtlInitUnicodeString`, `MmGetSystemRoutineAddress`, `KeInitializeEvent`, `KeWaitForSingleObject`, `ExAllocatePoolWithQuotaTag`, `ExFreePoolWithTag` | |

## 二、回调骨架（PDB 全量，按层分组）

### SpbCx / KMDF 生命周期
| 符号 | 地址 |
|---|---|
| DriverEntry | 0x8344 |
| OnDriverUnload | 0x833c |
| OnDeviceAdd | 0x7cbc |
| OnPrepareHardware | 0x5268 |
| OnReleaseHardware | 0x55d4 |
| OnD0Entry / OnD0Exit | 0x3fc0 / 0x4074 |
| OnDeviceD0EntryPostInterruptsEnabled | 0x42fc |
| OnDeviceD0ExitPreInterruptsDisabled | 0x4400 |
| OnSelfManagedIoInit / Cleanup | 0x57fc / 0x56f0 |
| OnTargetConnect | 0x5d70 |
| OnControllerLock / Unlock | 0x3bec / 0x3d90 |

### 中断
`OnInterruptIsr` 0x4a8c、`OnInterruptDpc` 0x45d0、`OnInterruptEnable` 0x49c4、`OnInterruptDisable` 0x4504

### SpbCx 请求入口
`OnRead` 0x54dc、`OnWrite` 0x5f24、`OnSequence` 0x5964、`OnOther` 0x5008、`OnOtherInCallerContext` 0x50e8、`OnCancel` 0x386c

### 请求解析 / 执行（Pbc* = SpbCx 的 peripheral-bus-controller 助手）
`PbcRequestValidate` 0x689c、`PbcRequestConfigureForIndex` 0x6178、`PbcRequestConfigureForNonSequence` 0x6394、`PbcRequestDoTransfer` 0x672c、`PbcRequestComplete` 0x601c、`PbcTargetGetSettings` 0x6a48

### 控制器硬件层
`ControllerInitialize` 0x1854、`ControllerUninitialize` 0x1d34、`ControllerEnableController` 0x15bc、`ControllerDisableController` 0x136c、`ControllerEnableInterrupts` 0x1704、`ControllerDisableInterrupts` 0x14a4、`ControllerConfigureForTransfer` 0x1260、`ControllerCompleteTransfer` 0x1000、`ControllerProcessInterrupts` 0x1ab8

### I2C 协议层
`I2CXfer` 0x24a4、`I2CXferData` 0x2794、`I2CReadData` 0x2170、`I2CPostXfer` 0x1ff8、`I2CWaitForNoActivity` 0x23d0、`I2CHandleTxAbort` 0x1e78

### 复位路径
`AllocResetIrp` 0x3578、`FreeResetIrp` 0x366c、`ResetI2CController` 0x6c68、`ResetIrpIoCompletion` 0x6d48、`SendDownResetIrp` 0x6f58

### 其他
`GetGeneration` 0x3738、`OnMonitorPowerSettingCallback` 0x4e24、`OnDelayTimerExpired` 0x4128、`WppClassicProviderCallback` 0x8510

## 三、结构观察

1. **分层清晰**：SpbCx 请求 → Pbc* 解析/校验 → I2C* 协议 → Controller* 硬件层；复位是独立旁路（`SendDownResetIrp` 用 `IoBuildDeviceIoControlRequest` 发给父栈）。
2. **时序用忙等**：`KeStallExecutionProcessor` + `I2CWaitForNoActivity`，没有用定时器做位时序（`OnDelayTimerExpired` 是请求级延迟，不是位时钟）。
3. **显示器电源联动**：`PoRegisterPowerSettingCallback` → `OnMonitorPowerSettingCallback`，可能在息屏时降低 I2C 频率/进低功耗。
4. **WPP Recorder**：不是普通 WPP，而是 `WppRecorder.sys` 的环形缓冲（`WppAutoLog*`），崩溃时可回放（`imp_WppRecorderReplay`）。

## 四、已知缺口

- 控制器寄存器偏移/位域（`ControllerInitialize`/`ConfigureForTransfer`/`ProcessInterrupts` 的 MMIO 写序列）未逐条取全
- `GetGeneration`(0x3738) 的世代判定依据（HWID 表 vs PCI revision）未读
- 复位 IOCTL 的 code 与请求体（`AllocResetIrp`/`SendDownResetIrp`）未读
- `Pbc*` 系列与 SpbCx 私有结构的交互字段未展开
- 显示器电源回调的具体动作（降频阈值）未读

## 五、重写状态

已落地 `src/amdi2c/amdi2c.c`：按 PDB 名称复刻三层回调骨架（SpbCx 入口 / Pbc 解析 / Controller+I2C 硬件层）+ 复位旁路 + 电源回调注册 + WPP Recorder 占位；编译检查通过，0 警告。

## 四层回调地址表（PDB 实证，第 30 轮补录）

| 层 | 符号 | RVA |
|---|---|---|
| SpbCx entry | OnCancel | 4000386c |
| SpbCx entry | OnOther | 40005008 |
| SpbCx entry | OnOtherInCallerContext | 400050e8 |
| SpbCx entry | OnRead | 400054dc |
| SpbCx entry | OnSequence | 40005964 |
| SpbCx entry | OnWrite | 40005f24 |
| Pbc helpers | PbcRequestComplete | 4000601c |
| Pbc helpers | PbcRequestConfigureForIndex | 40006178 |
| Pbc helpers | PbcRequestConfigureForNonSequence | 40006394 |
| Pbc helpers | PbcRequestDoTransfer | 4000672c |
| Pbc helpers | PbcRequestValidate | 4000689c |
| Pbc helpers | PbcTargetGetSettings | 40006a48 |
| I2C protocol | I2CHandleTxAbort | 40001e78 |
| I2C protocol | I2CPostXfer | 40001ff8 |
| I2C protocol | I2CReadData | 40002170 |
| I2C protocol | I2CWaitForNoActivity | 400023d0 |
| I2C protocol | I2CXfer | 400024a4 |
| I2C protocol | I2CXferData | 40002794 |
| Controller HW | ControllerCompleteTransfer | 40001000 |
| Controller HW | ControllerConfigureForTransfer | 40001260 |
| Controller HW | ControllerDisableController | 4000136c |
| Controller HW | ControllerDisableInterrupts | 400014a4 |
| Controller HW | ControllerEnableController | 400015bc |
| Controller HW | ControllerEnableInterrupts | 40001704 |
| Controller HW | ControllerInitialize | 40001854 |
| Controller HW | ControllerProcessInterrupts | 40001ab8 |
| Controller HW | ControllerUninitialize | 40001d34 |
| Reset path | AllocResetIrp | 40003578 |
| Reset path | FreeResetIrp | 4000366c |
| Reset path | ResetI2CController | 40006c68 |
| Reset path | ResetIrpIoCompletion | 40006d48 |
| Reset path | SendDownResetIrp | 40006f58 |
| Power/notify | OnD0Entry | 40003fc0 |
| Power/notify | OnD0Exit | 40004074 |
| Power/notify | OnDelayTimerExpired | 40004128 |
| Power/notify | OnDeviceD0EntryPostInterruptsEnabled | 400042fc |
| Power/notify | OnDeviceD0ExitPreInterruptsDisabled | 40004400 |
| Power/notify | OnInterruptDisable | 40004504 |
| Power/notify | OnInterruptDpc | 400045d0 |
| Power/notify | OnInterruptEnable | 400049c4 |
| Power/notify | OnInterruptIsr | 40004a8c |
| Power/notify | OnMonitorPowerSettingCallback | 40004e24 |
| Power/notify | OnPrepareHardware | 40005268 |
| Power/notify | OnReleaseHardware | 400055d4 |
| Power/notify | OnSelfManagedIoCleanup | 400056f0 |
| Power/notify | OnSelfManagedIoInit | 400057fc |
| Power/notify | OnTargetConnect | 40005d70 |
| Power/notify | OnDeviceAdd | 40007cbc |
