# iaLPSSi_GPIO.sys 逆向分析记录（符号优先）

目标文件：`C:\Windows\system32\drivers\iaLPSSi_GPIO.sys`（36 KB，"Intel(R) Serial IO GPIO Controller Driver" 1.1.250.0）
方法：公开 PDB 建骨架（155 符号）→ 反汇编填细节 → ETW/串表补契约。

## 一、身份与支持的硬件（实测）

`CheckSupportedHardware`(0x1000) 从 .rdata 两份 **0x66 字节属性描述模板** 出发做硬件匹配，模板内容就是支持的 ACPI 硬件 ID：

| 模板 | VMA | 内容 |
|---|---|---|
| A | .rdata 0x33a0 | **`ACPI\INT33C7`**（Bay Trail LPSS GPIO） |
| B | .rdata 0x33c0 | **`ACPI\INT3437`**（Broadwell LPSS GPIO） |

失败时的 UTF-16 串是 `"Supported Hardware not found"`；另有 `"Incorrect IO Base address"`（0x33e0 起），
说明控制器基址来自 ACPI 而非 PCI BAR。

## 二、驱动形态

```
DriverEntry(0x9000)
 └─ GPIOEvtDeviceAdd / GpioLptLpEvtDeviceAdd(0x8000)
     ├─ CheckSupportedHardware(0x1000)      // ACPI\INT33C7 / ACPI\INT3437
     ├─ CheckSupportedOs(0x131c)            // RtlVerifyVersionInfo + VerSetConditionMask
     └─ GpioClx 类扩展注册（"GPIOClx" + "KmdfLibrary" 两条 UTF-16 串，与 amdgpio2 同路径）
```

**导入表**（10 项）：
`IoWMIRegistrationControl, EtwRegister, EtwWrite, EtwUnregister, RtlCompareMemory, RtlVerifyVersionInfo,
VerSetConditionMask, MmGetSystemRoutineAddress, RtlInitUnicodeString, RtlCopyUnicodeString` + WDFLDR。

**注意：没有 `MmMapIoSpace`** —— 本驱动不自己映射寄存器，靠 ACPI 提供的 IO 基址（`IOAddr`/`IOLen` 是它 ETW 事件的字段名）。

## 三、GpioClx 回调（全 12 个，符号直给）

| 回调 | 地址 |
|---|---|
| GpioLptLpEvtDeviceAdd | 0x8000 |
| GpioLptLpEvtDriverUnload | 0x8338 |
| GpioLptLpPrepareController | 0x1aa0 |
| GpioLptLpReleaseController | 0x2048 |
| GpioLptLpStartController | 0x20f8 |
| GpioLptLpStopController | 0x21b8 |
| GpioLptLpQueryControllerBasicInformation | 0x1dfc |
| GpioLptLpConnectIoPins | 0x139c |
| GpioLptLpDisconnectIoPins | 0x18fc |
| GpioLptLpReadGpioPins | 0x1ec8 |
| GpioLptLpWriteGpioPins | 0x228c |
| GpioLptLpControllerSpecificFunction | 0x16c8 |

另有 `CheckSupportedHardware`(0x1000)、`CheckSupportedOs`(0x131c)。

## 四、控制器信息块（GpioLptLpQueryControllerBasicInformation 0x1dfc，实测）

```
info->[0x00] = 0x00100001;                        // Version/Flags
info->[0x06] = 0x20;                              // 数量字段（bank 数）
info->[0x04] = 0x60;                              // TotalPins = 96
info->[0x0c] = (info->[0x0c] & 0xffffffe5) | 0x65;// bit0/2/5/6 置位
return 0;
```
注意 `0x65` = 0110 0101b：bit0（memory-mapped？）、bit2、bit5、bit6 —— 与 iagpio 的 `|0x60` 同族但多了 bit0/bit2，
即**两组 2 位字段都被填成 3**，且 bit0/bit2 也置位。

## 五、ETW / WPP（契约的一部分）

- **ETW provider 名：`Intel-IALPSS-GPIO/Analytic`**（UTF-16 串表实测，渠道/任务：`GPIO_Enumeration`、`GPIO_Power`、`GpioIo`）
- 事件字段名（串表实测）：`WDFDEVICE, BankId, PinCount, ConnectMode, PullConfiguration, FailReason, Status,
  IOAddr, IOLen, BankID, PinValues, SetValue, ClearValue, DisconnectMode, PullConfig`
- 事件级别/关键字：`win:Info/Start/Stop/Error/Informational`
- mcgen 运行时：`McGenEventRegister`(0x2508) / `McGenEventUnregister`(0x2518) / `McGenControlCallbackV2`(0x23f0)
  + `Template_qxx/qhqq/qq/qqq/ppq/p`（事件模板描述符）+ `TemplateEventDescriptor`(0x2540)
- WPP：`WPP_SF_*` / `WppInitKm` / `WppCleanupKm` / `WppTraceCallback` / `WppClassicProviderCallback`

按项目惯例 WPP 整块剔除；ETW 只保留 provider 注册/注销的调用形态。

## 六、已知缺口

- `GpioLptLpReadGpioPins`/`WriteGpioPins`/`ConnectIoPins` 的寄存器级实现（由于无 MmMapIoSpace，应该经 ACPI 求值，具体请求格式未读）
- `GpioLptLpPrepareController`(0x1aa0) 的 IO 基址获取路径（`Incorrect IO Base address` 串的触发条件）
- `GpioLptLpControllerSpecificFunction`(0x16c8) 的专用功能语义
- `CheckSupportedOs` 的最低版本常量（.rdata 0x33b0/0x33d0 的 double 立即数未解）
- ETW 事件的精确 event id / 描述符表布局

## 七、重写状态

已落地 `src/ialpssi_gpio/ialpssi_gpio.c`：HWID 双模板匹配、12 个回调、信息块常量、ETW provider 注册/注销骨架；
编译检查通过，0 警告。

## 回调与门控地址表（PDB 实证，第 32 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| GpioLptLp 回调 | GpioLptLpConnectIoPins | 4000139c |
| GpioLptLp 回调 | GpioLptLpControllerSpecificFunction | 400016c8 |
| GpioLptLp 回调 | GpioLptLpDisconnectIoPins | 400018fc |
| GpioLptLp 回调 | GpioLptLpPrepareController | 40001aa0 |
| GpioLptLp 回调 | GpioLptLpQueryControllerBasicInformation | 40001dfc |
| GpioLptLp 回调 | GpioLptLpReadGpioPins | 40001ec8 |
| GpioLptLp 回调 | GpioLptLpReleaseController | 40002048 |
| GpioLptLp 回调 | GpioLptLpStartController | 400020f8 |
| GpioLptLp 回调 | GpioLptLpStopController | 400021b8 |
| GpioLptLp 回调 | GpioLptLpWriteGpioPins | 4000228c |
| GpioLptLp 回调 | GpioLptLpEvtDeviceAdd | 40008000 |
| GpioLptLp 回调 | GpioLptLpEvtDriverUnload | 40008338 |
| 硬件/OS 门 | CheckSupportedHardware | 40001000 |
| 硬件/OS 门 | CheckSupportedOs | 4000131c |
| ETW mcgen | McGenControlCallbackV2 | 400023f0 |
| ETW mcgen | McGenEventRegister | 40002508 |
| ETW mcgen | McGenEventUnregister | 40002518 |
| ETW mcgen | TemplateEventDescriptor | 40002540 |
| ETW mcgen | Template_p | 40002558 |
| ETW mcgen | Template_ppq | 400025b0 |
| ETW mcgen | Template_qhqq | 40002624 |
| ETW mcgen | Template_qq | 400026a0 |
| ETW mcgen | Template_qqq | 40002708 |
| ETW mcgen | Template_qxx | 4000277c |
| ETW mcgen | Template_zqp | 400027f0 |
| ETW 字段模板 | TemplateEventDescriptor | 40002540 |
| ETW 字段模板 | Template_p | 40002558 |
| ETW 字段模板 | Template_ppq | 400025b0 |
| ETW 字段模板 | Template_qhqq | 40002624 |
| ETW 字段模板 | Template_qq | 400026a0 |
| ETW 字段模板 | Template_qqq | 40002708 |
| ETW 字段模板 | Template_qxx | 4000277c |
| ETW 字段模板 | Template_zqp | 400027f0 |
| Driver/设备 | GpioLptLpEvtDeviceAdd | 40008000 |
| Driver/设备 | GpioLptLpEvtDriverUnload | 40008338 |
| Driver/设备 | DriverEntry | 40009000 |
