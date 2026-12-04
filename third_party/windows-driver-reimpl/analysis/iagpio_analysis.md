# iagpio.sys 逆向分析记录（符号优先）

目标文件：`C:\Windows\system32\drivers\iagpio.sys`（36 KB，PE32+ x86-64，Intel ACPI GPIO 控制器驱动）
方法：**先用微软公开 PDB 建立符号骨架，再读反汇编填细节**（第 4 轮建立的符号管线）。
公开 PDB：`iagpio.pdb`，190 个符号，**含 C++ 类名与完整函数原型**。

## 一、架构（符号直接给出）

驱动是 **GpioClx 客户端**，用 C++ 实现（`IController` 抽象基类 + `CHTController` 实现 + `ControllerLibrary<T>` 模板策略层），
并额外注册一个 **ACPI MMIO 操作区域（OpRegion）处理器**，让固件通过 ACPI 访问同一片 GPIO 寄存器。

```
DriverEntry(0x381c) ──► WdfDriverCreate ──► GPIOEvtDeviceAdd(0x3af0)
                                              ├─ PrepareGpioRegistrationPacket(0x5fe4)
                                              └─ GpioClx 注册（回调见下）
GpioPrepareController(0x4b10) ── 资源解析 + new CHTController + RegisterOpRegionHandler(0x6a0a)
GpioReleaseController(0x5410) ── DeRegisterOpRegionHandler(0x6a10) + delete
AcpiMmioOpRegionHandler(0x3ef0) ── 固件侧 MMIO 读写入口
```

### GpioClx 回调（C 链接，原型来自 PDB）

| 回调 | 地址 | PDB 原型 |
|---|---|---|
| GpioPrepareController | 0x4b10 | `long(WDFDEVICE, void*, WDFCMRESLIST, WDFCMRESLIST)` |
| GpioReleaseController | 0x5410 | `long(WDFDEVICE, void*)` |
| GpioStartController | 0x5760 | `long(void*, unsigned char /*restore*/, WDF_POWER_DEVICE_STATE)` |
| GpioStopController | 0x5890 | `long(void*, unsigned char, WDF_POWER_DEVICE_STATE)` |
| GpioQueryControllerInformation | 0x4fa0 | `long(void*, CLIENT_CONTROLLER_BASIC_INFORMATION*)` |
| GpioConnectIoPins | 0x42c0 | `long(void*, GPIO_CONNECT_IO_PINS_PARAMETERS*)` |
| GpioDisconnectIoPins | 0x45f0 | `long(void*, GPIO_DISCONNECT_IO_PINS_PARAMETERS*)` |
| GpioReadGpioPins | 0x50c0 | `long(void*, GPIO_READ_PINS_PARAMETERS*)` |
| GpioWriteGpioPins | 0x5b40 | `long(void*, GPIO_WRITE_PINS_PARAMETERS*)` |
| GpioEnableInterrupt | 0x47a0 | `long(void*, GPIO_ENABLE_INTERRUPT_PARAMETERS*)` |
| GpioDisableInterrupt | 0x4440 | `long(void*, GPIO_DISABLE_INTERRUPT_PARAMETERS*)` |
| GpioMaskInterrupts | 0x49c0 | `long(void*, GPIO_MASK_INTERRUPT_PARAMETERS*)` |
| GpioUnmaskInterrupt | 0x59c0 | `long(void*, GPIO_ENABLE_INTERRUPT_PARAMETERS*)` |
| GpioQueryActiveInterrupts | 0x4e50 | `long(void*, GPIO_QUERY_ACTIVE_INTERRUPTS_PARAMETERS*)` |
| GpioClearActiveInterrupts | 0x4180 | `long(void*, GPIO_CLEAR_ACTIVE_INTERRUPTS_PARAMETERS*)` |
| GpioReconfigureInterrupt | 0x5240 | `long(void*, GPIO_RECONFIGURE_INTERRUPTS_PARAMETERS*)` |
| GpioSaveBankHardwareContext | 0x56a0 | `void(void*, GPIO_SAVE_RESTORE_BANK_HARDWARE_CONTEXT_PARAMETERS*)` |
| GpioRestoreBankHardwareContext | 0x55a0 | `void(void*, GPIO_SAVE_RESTORE_BANK_HARDWARE_CONTEXT_PARAMETERS*)` |

### 类层次（符号给出成员函数全表）

`IController`（抽象基类，虚函数）：
`ClearBankStatus / DisableBank / IsMemoryMappedController / IsPinNumberReserved / MaskEdgePin / MaskLevelPin / UnMaskEdgePin / UnMaskLevelPin`

`CHTController : IController`（Cherry Trail 实现）：
`ctor(ULONG, void*, ULONG) / dtor / ClearPinStatus / ConfigureInterrupt / DisablePin / GetInterruptSelectLineNumber /
GpioReadULONG / GpioWriteULONG / IsPinNumberWithinBounds / MaskInterrupt / ReadBankStatus / ReadPinStatus / ReadPinValue /
RestoreGPIOBankContext / SaveGPIOBankContext / SetPinDirectionInput / SetPinDirectionOutput / UnMaskInterrupt / WritePinValue`

`ControllerLibrary<CHTController>`（模板策略层，静态函数）：
`ClearMultiplePinStatus / ClearSinglePinStatus / ConfigurePinDirection / DisableEdgeorLevelPin / EnableEdgeorLevelPin /
IsValidPinNumber / MaskEdgeorLevelPins / ReadMultiplePinStatus / ReadPins / UnmaskEdgeorLevelPin / WritePins`

另有 `operator new(size_t, POOL_TYPE, ULONG tag)`，vftable 在 0x72a8 / 0x7380。

## 二、实测细节

### GpioQueryControllerInformation（0x4fa0）—— 信息块

```
if (info == NULL) return 0xC000000D;                  // STATUS_INVALID_PARAMETER
info->[0x00] = 0x00100001;                            // Version/Flags
info->[0x04] = *(USHORT *)(this->controller + 0x0c);  // TotalPins（控制器对象字段）
info->[0x06] = *(UCHAR  *)(this->controller + 0x10);  // 数量字段（bank 数）
info->[0x0c] = (info->[0x0c] & ~1) | (IsMemoryMappedController() & 1);   // 虚调用 vftable+0x08
info->[0x0c] = (info->[0x0c] & 0xffffffe1) | 0x60;    // bit5|bit6 = 3（2 位字段）
return 0;
```

### GpioReadULONG（0x20c0）—— 带自旋锁的 MMIO 读

```
if (acquireLock) {
    irql = KfRaiseIrql(0xf /*HIGH_LEVEL*/);           // 导入 0x7090
    KeAcquireSpinLockAtDpcLevel(&this->Lock);         // KSPIN_LOCK 在 this+0x9c0（导入 0x7088）
}
value = *reg;
if (acquireLock) { KeReleaseSpinLockFromDpcLevel(&this->Lock); KfLowerIrql(irql); }
WPP 跟踪；return value;
```
`GpioWriteULONG`(0x21b0) 同构。控制器对象里 +0x9c0 是 KSPIN_LOCK，说明对象 ≥0x9c8 字节。

### ACPI OpRegion 处理器（0x3ef0）

原型：`long(unsigned long, void*, unsigned long, unsigned long, unsigned long*, ULONGLONG, void (*)(void*), void*)`
—— 即 `ACPI_OP_REGION_HANDLER`：由 `RegisterOpRegionHandler`(0x6a0a) 注册、`DeRegisterOpRegionHandler`(0x6a10) 注销，
把固件对 OpRegion 的读写重定向到 `CHTController::GpioReadULONG/GpioWriteULONG`。

### WPP 跟踪

`WPP_SF_*` 系列 + `WppInitKm/WppCleanupKm/WppLoadTracingSupport/WppTraceCallback/WppClassicProviderCallback(0x3e30)`，
按项目惯例整块剔除。

## 三、与 amdgpio2 的差异

| 维度 | amdgpio2 | iagpio |
|---|---|---|
| 实现语言 | C | **C++**（类/模板/vftable） |
| 控制器抽象 | 无（直接读写） | `IController` + `CHTController` + `ControllerLibrary<T>` |
| 固件通道 | 仅 HWID 识别 | **ACPI OpRegion 处理器**（双向） |
| 并发保护 | 未见 | **KSPIN_LOCK（对象 +0x9c0）+ HIGH_LEVEL** |
| 跟踪 | DbgPrint | **WPP** |
| 信息块 | QuerySet/Basic 两个回调 | 单一 `GpioQueryControllerInformation`，值 0x00100001 |

## 四、已知缺口

- `CHTController` 的具体寄存器偏移/位域（ReadPinValue/WritePinValue/SetPinDirection*/ConfigureInterrupt 的实现体）未逐指令取全
- TotalPins / bank 数的**实际数值**来自控制器对象字段（+0x0c/+0x10），未回溯到构造参数
- `PrepareGpioRegistrationPacket`(0x5fe4) 的包内字段未逐项展开
- ACPI `_AEI`/`_DSD` 等固件属性读取路径（`GetAcpiHardwareInstance` 0x1000 / `GetAcpiValue` 0x1110）的请求格式未细读
- OpRegion 处理器里对"寄存器地址在不在本控制器范围"的判定未细读

## 五、重写状态

已落地 `src/iagpio/iagpio.c`：按 PDB 原型复刻 18 个 GpioClx 回调 + 三个类层次（C 结构 + 函数指针表模拟虚表）+ 带锁 MMIO 访问器 + ACPI OpRegion 处理器骨架；编译检查通过，0 警告。

## 类与回调地址表（PDB 实证，第 31 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| GpioClx 回调 | GPIOEvtDeviceAdd | 40003af0 |
| GpioClx 回调 | GPIOEvtDriverUnload | 40003d80 |
| GpioClx 回调 | GpioClearActiveInterrupts | 40004180 |
| GpioClx 回调 | GpioConnectIoPins | 400042c0 |
| GpioClx 回调 | GpioDisableInterrupt | 40004440 |
| GpioClx 回调 | GpioDisconnectIoPins | 400045f0 |
| GpioClx 回调 | GpioEnableInterrupt | 400047a0 |
| GpioClx 回调 | GpioMaskInterrupts | 400049c0 |
| GpioClx 回调 | GpioPrepareController | 40004b10 |
| GpioClx 回调 | GpioQueryActiveInterrupts | 40004e50 |
| GpioClx 回调 | GpioQueryControllerInformation | 40004fa0 |
| GpioClx 回调 | GpioReadGpioPins | 400050c0 |
| GpioClx 回调 | GpioReconfigureInterrupt | 40005240 |
| GpioClx 回调 | GpioReleaseController | 40005410 |
| GpioClx 回调 | GpioRestoreBankHardwareContext | 400055a0 |
| GpioClx 回调 | GpioSaveBankHardwareContext | 400056a0 |
| GpioClx 回调 | GpioStartController | 40005760 |
| GpioClx 回调 | GpioStopController | 40005890 |
| GpioClx 回调 | GpioUnmaskInterrupt | 400059c0 |
| GpioClx 回调 | GpioWriteGpioPins | 40005b40 |
| GpioClx 回调 | GPIOClx_BIND_INFO | 40008550 |
| GpioClx 回调 | GpioClxExportedInterfaces | 400088a0 |
| CHTController | CHTController::CHTController | 400015cc |
| CHTController | CHTController::~CHTController | 400018f0 |
| CHTController | CHTController::`scalar | 40001900 |
| CHTController | CHTController::`vector | 40001900 |
| CHTController | CHTController::ClearPinStatus | 40001a20 |
| CHTController | CHTController::ConfigureInterrupt | 40001bf0 |
| CHTController | CHTController::DisablePin | 40001e90 |
| CHTController | CHTController::GetInterruptSelectLineNumber | 40001fec |
| CHTController | CHTController::GpioReadULONG | 400020c0 |
| CHTController | CHTController::GpioWriteULONG | 400021b0 |
| CHTController | CHTController::IsPinNumberWithinBounds | 400022c0 |
| CHTController | CHTController::MaskInterrupt | 400024e0 |
| CHTController | CHTController::ReadBankStatus | 400026a0 |
| CHTController | CHTController::ReadPinStatus | 40002840 |
| CHTController | CHTController::ReadPinValue | 40002980 |
| CHTController | CHTController::RestoreGPIOBankContext | 40002aa4 |
| CHTController | CHTController::SaveGPIOBankContext | 40002ed8 |
| CHTController | CHTController::SetPinDirectionInput | 40003050 |
| CHTController | CHTController::SetPinDirectionOutput | 40003210 |
| CHTController | CHTController::UnMaskInterrupt | 40003410 |
| CHTController | CHTController::WritePinValue | 400035d0 |
| CHTController | CHTController::`vftable' | 400072a8 |
| IController | IController::`scalar | 40001940 |
| IController | IController::`vector | 40001940 |
| IController | IController::ClearBankStatus | 40001980 |
| IController | IController::DisableBank | 40001e00 |
| IController | IController::IsMemoryMappedController | 400022a0 |
| IController | IController::IsPinNumberReserved | 400022b0 |
| IController | IController::MaskEdgePin | 40002480 |
| IController | IController::MaskLevelPin | 40002480 |
| IController | IController::UnMaskEdgePin | 400033b0 |
| IController | IController::UnMaskLevelPin | 400033b0 |
| IController | IController::`vftable' | 400071f0 |
| ControllerLibrary<CHTController> | ControllerLibrary<CHTController>::operator | 40003e60 |
| ControllerLibrary<CHTController> | ControllerLibrary<CHTController>::`scalar | 40003ea0 |
| ControllerLibrary<CHTController> | ControllerLibrary<CHTController>::`vector | 40003ea0 |
| ControllerLibrary<CHTController> | ControllerLibrary<CHTController>::ClearMultiplePinStatus | 40003f8c |
| ControllerLibrary<CHTController> | ControllerLibrary<CHTController>::ClearSinglePinStatus | 40004004 |
| ControllerLibrary<CHTController> | ControllerLibrary<CHTController>::ConfigurePinDirection | 4000405c |
| ControllerLibrary<CHTController> | ControllerLibrary<CHTController>::DisableEdgeorLevelPin | 400040c0 |
| ControllerLibrary<CHTController> | ControllerLibrary<CHTController>::EnableEdgeorLevelPin | 40004114 |
| ControllerLibrary<CHTController> | ControllerLibrary<CHTController>::IsValidPinNumber | 40005c94 |
| ControllerLibrary<CHTController> | ControllerLibrary<CHTController>::MaskEdgeorLevelPins | 40005d10 |
| ControllerLibrary<CHTController> | ControllerLibrary<CHTController>::ReadMultiplePinStatus | 40005da4 |
| ControllerLibrary<CHTController> | ControllerLibrary<CHTController>::ReadPins | 40005df8 |
| ControllerLibrary<CHTController> | ControllerLibrary<CHTController>::UnmaskEdgeorLevelPin | 40005eb4 |
| ControllerLibrary<CHTController> | ControllerLibrary<CHTController>::WritePins | 40005f30 |
| ControllerLibrary<CHTController> | ControllerLibrary<CHTController>::`vftable' | 40007380 |
| ACPI OpRegion | GetAcpiHardwareInstance | 40001000 |
| ACPI OpRegion | GetAcpiValue | 40001110 |
| ACPI OpRegion | AcpiMmioOpRegionHandler | 40003ef0 |
| ACPI OpRegion | RegisterOpRegionHandler | 40006a0a |
| ACPI OpRegion | DeRegisterOpRegionHandler | 40006a10 |
| ACPI OpRegion | _imp_DeRegisterOpRegionHandler | 40007000 |
| ACPI OpRegion | _imp_RegisterOpRegionHandler | 40007008 |
| Driver/设备 | DriverEntry | 4000381c |
| Driver/设备 | GPIOEvtDeviceAdd | 40003af0 |
| Driver/设备 | GPIOEvtDriverUnload | 40003d80 |
| Driver/设备 | PrepareGpioRegistrationPacket | 40005fe4 |
