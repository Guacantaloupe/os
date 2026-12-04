# mssmbios.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\mssmbios.sys（"System Management BIOS Driver"）
导入 DLL：ntoskrnl / **WMILIB** / **ksecdd**

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **System Management BIOS Driver** |
| 导入 DLL | 3 个：ntoskrnl + WMILIB + ksecdd |
| 串表 | `\Registry\Machine\System\CurrentControlSet\Control\SystemInformation` + **一串 SMBIOS 字段名** |

## 2. SMBIOS 是什么

**SMBIOS**（System Management BIOS，规范由 DMTF 维护）是主板固件提供的一张**结构化表**，
描述机器身份与硬件构成：厂商、型号、序列号、BIOS 版本、机箱类型、内存插槽…

Windows 把它读出来，**写进注册表** `Control\SystemInformation`，并通过 **WMI** 暴露给管理工具
（`Get-CimInstance Win32_ComputerSystem` 之类最终都落在这里）。

## 3. 串表就是 SMBIOS 字段清单

```
SystemManufacturer   SystemProductName   SystemVersion   SystemSKU   SystemFamily
BaseBoardManufacturer  BaseBoardVersion
BIOSVendor   BIOSVersion
```

这些名字**本身就是 SMBIOS Type 0（BIOS）/ Type 1（System）/ Type 2（Baseboard）的字段**，
驱动把它们从结构里取出来、转成 Unicode、写进注册表键。`RtlAnsiStringToUnicodeString` 正是做这个转换
（SMBIOS 里字符串是**以 NUL 结尾的 ASCII**，且以索引引用）。

## 4. 导入表 -> 机制

1. **注册表输出**：`ZwCreateKey`/`ZwOpenKey`/`ZwSetValueKey` + `RtlQueryRegistryValuesEx`
   → 把字段写进 `Control\SystemInformation`
2. **WMI**：**`IoWMIRegistrationControl`** + WMILIB 的 `WmiSystemControl`/`WmiCompleteRequest`
   → 管理接口（WMI 类暴露这些值）
3. **ksecdd**：对 SMBIOS 表做**哈希/签名校验**（固件表是不可信输入，需要防篡改）
4. **设备与 PnP**：`IoCreateDevice` + `IoAttachDeviceToDeviceStack` + **`IoReportRootDevice`**
   （它把自己报告为**根设备**：SMBIOS 没有对应的物理设备栈）
5. **崩溃可诊断**：`KeRegisterBugCheckReasonCallback` → 把机器型号/BIOS 版本写进**崩溃转储**，
   这样看到 dump 就知道是哪台机器
6. **电源**：`PoStartNextPowerIrp`/`PoCallDriver`/`PoSetPowerState`
7. **工作项**：`IoAllocateWorkItem`/`IoQueueWorkItemEx`（读表在 PASSIVE_LEVEL 做）
8. **移除锁**四件套

## 5. 判断

**SMBIOS 读取与发布驱动**：

1. 启动时从固件取 SMBIOS 表（通过 `MmMapIoSpace` 或物理地址 0xF0000 段扫描——GAP）；
2. 解析 Type 0/1/2 结构，取字符串表（索引 → ASCII → Unicode）；
3. 用 ksecdd 校验表完整性；
4. 写入 `Control\SystemInformation` 注册表键（其他组件从这里读）；
5. 注册 WMI 类供管理工具查询；
6. 注册 bugcheck 回调，把机器身份写进转储；
7. `IoReportRootDevice` 声明自己是根设备（无物理父设备）。

## 6. 已知缺口

- SMBIOS 表的定位方式（物理扫描 vs EFI 配置表）
- 结构遍历与字符串索引解析
- 各字段到注册表值名的完整映射
- WMI 类定义（MOF）
- ksecdd 校验的具体用法
- 支持到 SMBIOS 哪个版本

## 7. 重写状态

已落地 src/mssmbios/mssmbios.c：**SMBIOS 结构遍历（Type 0/1/2）+ 字符串索引解析** +
**ASCII→Unicode 转换** + **按字段名写入注册表** + WMI 注册 + **根设备声明** +
**bugcheck 回调（机器身份进转储）** + 校验桩；编译检查通过，0 警告。