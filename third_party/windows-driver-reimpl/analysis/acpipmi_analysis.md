# AcpiPmi.sys 逆向分析记录

目标文件：`C:\Windows\system32\DriverStore\FileRepository\acpipmi.inf_amd64_3ced06eb61dcc792\acpipmi.sys`
（52 KB，"ACPI Power Metering Driver" 10.0.26100.1150，KMDF）`.text` 4023 字节。

## 身份

**ACPI 电源计量驱动**：连接 ACPI 描述的电能表设备（`_PMD`/电源计量方法集），向电源管理栈上报功耗。
属本项目 ACPI 家族第 5 个样本（前四个：acpitime、gencounter、AcpiDev、iagpio 的 OpRegion）。

## 导入表（仅 6 项 + WDFLDR）

```
ExAllocatePool2, ExFreePoolWithTag,
RtlInitAnsiString, RtlAnsiStringToUnicodeString,   ← 关键
RtlCopyUnicodeString, DbgPrintEx
```

**`RtlInitAnsiString` + `RtlAnsiStringToUnicodeString`** 这对组合是特征：
驱动拿到的是**ASCII/ANSI 字节串**（典型的 ACPI 表内字符串、或 `_STR`/`_HID` 之类的固件字符串），
需要转成内核惯用的 UNICODE_STRING（用于设备名、接口名或注册表路径）。

**没有任何 Io/Zw/Ke 导入** —— 设备、队列、注册表全部经 KMDF；ACPI 方法求值经 WDF IO target。

## 结构判断

1. `EvtDeviceAdd`：创建设备（KMDF），可能建立设备接口供电源子系统发现；
2. 读取 ACPI 提供的 ANSI 字符串 → `RtlAnsiStringToUnicodeString` → 用作设备/单元名；
3. 通过 WDF IO target 向 ACPI 总线求值电源计量方法（**具体方法名未读**）；
4. 无 DbgPrint 之外的跟踪。

## 已知缺口

- ACPI 方法名与信封格式（本驱动未复用 acpitime/gencounter 的 `0x32c004` + `'AeiB'` 通道，
  可能用 WDF IO target 直接发 `IOCTL_ACPI_EVAL_METHOD`）
- ANSI 字符串的来源（ACPI 表 `SPMI`/`PMD` 还是设备属性）
- 电源上报路径（是 Po 接口还是 WMI/ETW）
- 设备接口 GUID

## 重写状态

已落地 `src/acpipmi/acpipmi.c`：FDO + ANSI→UNICODE 名字转换 + ACPI 方法求值骨架 + 资源释放；
编译检查通过，0 警告。
## 关键符号地址（PDB 实证，第 55 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| ACPI/求值 | AcpiPmiEvtQueueIoStop | 00000001`c0001020 |
| ACPI/求值 | PmiConfigurationToAcpi | 00000001`c0003000 |
| ACPI/求值 | PmiAcpiToConfiguration | 00000001`c0003018 |
| ACPI/求值 | PmiAcpiToCapabilities | 00000001`c0003030 |
| ACPI/求值 | GUID_DEVICE_POWER_METER | 00000001`c00031b0 |
| ACPI/求值 | GUID_ACPI_INTERFACE_STANDARD | 00000001`c00031c0 |
| ACPI/求值 | PmiConfigurationSetMethod | 00000001`c0003200 |
| ACPI/求值 | PmiConfigurationGetMethod | 00000001`c0003228 |
| ACPI/求值 | AcpiPmiEvtCleanup | 00000001`c0007010 |
| ACPI/求值 | AcpiPmiEvtDeviceAdd | 00000001`c0007060 |
| ACPI/求值 | AcpiPmiEvtIoDeviceControl | 00000001`c00072c0 |
| ACPI/求值 | AcpiPmipAnsiToUnicode | 00000001`c0007358 |
| 设备/PNP | AcpiPmiEvtQueueIoStop | 00000001`c0001020 |
| 设备/PNP | FxDriverEntry | 00000001`c0001170 |
| 设备/PNP | FxDriverEntryWorker | 00000001`c00011a4 |
| 设备/PNP | GUID_DEVICE_POWER_METER | 00000001`c00031b0 |
| 设备/PNP | AcpiPmiEvtCleanup | 00000001`c0007010 |
| 设备/PNP | AcpiPmiEvtDeviceAdd | 00000001`c0007060 |
| 设备/PNP | AcpiPmiEvtIoDeviceControl | 00000001`c00072c0 |
| 设备/PNP | DriverEntry | 00000001`c000903c |
| 字符串/配置 | _imp_RtlInitAnsiString | 00000001`c0006038 |
| 字符串/配置 | _imp_RtlCopyUnicodeString | 00000001`c0006050 |
| 字符串/配置 | _imp_RtlAnsiStringToUnicodeString | 00000001`c0006058 |
| 字符串/配置 | AcpiPmipAnsiToUnicode | 00000001`c0007358 |
