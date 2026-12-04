# Null.sys 逆向分析记录

目标文件：`C:\Windows\System32\drivers\Null.sys`（52 KB，PE32+ x86-64）
分析工具：MinGW objdump；**实机验证**：P/Invoke `GetSecurityInfo(\\.\NUL)` 读取真实 SDDL。
镜像基址 `0x140000000`。节：`.text`(0x14b7) `fothk`(0x1000) `PAGE`(0x51e) `INIT`(0x7a5)。

## 与 Beep 的关键差异

- **不设** `DO_BUFFERED_IO/DO_DIRECT_IO`（Flags=0）——读返回 EOF、写直接丢弃，永不触碰缓冲区
- 设备扩展 = 一个 `FAST_IO_DISPATCH`（0xE0 字节），注册 FastIoRead/FastIoWrite
- 带显式安全描述符（Owner/Group/DACL 6 条 ACE + SACL 强制完整性标签）
- 约一半体积是 **Wil 特性分级/遥测**（RtlRegisterFeatureUsageProvider、RtlQueryFeatureConfiguration、fothk 热补丁节）——构建插桩，重写时剔除
- `DriverEntry` 调 `MmPageEntireDriver` 使整个驱动可分页

## 函数映射

| RVA | 功能 |
|---|---|
| 0x1030 | 统一 IRP 分发（CREATE/CLOSE/READ/WRITE/QUERY_INFORMATION/LOCK_CONTROL） |
| 0x1010 | FastIoRead：IoStatus={END_OF_FILE,0}，返回 TRUE |
| 0x1110 | FastIoWrite：IoStatus={SUCCESS,Length}，返回 TRUE |
| 0x11a0 | DriverUnload：遍历删除所有设备 + 注销 Wil（插桩） |
| 0x1150 | Wil 特性开关检查（决定是否应用安全 SD，当前系统=启用） |
| 0x9078 | 构建并应用安全描述符（PAGE 节） |
| 0x9660 | DriverEntry |
| 0x1fc0 | memset（SSE） |

## DriverEntry（0x9660）

1. Wil 初始化（插桩，跳过）
2. `MmPageEntireDriver(&DriverEntry)`
3. `RtlInitUnicodeString(L"\Device\Null")`（字符串在 .rdata 0x4160）
4. `IoCreateDevice(extSize=0xE0, DeviceType=0x15=FILE_DEVICE_NULL, FILE_DEVICE_SECURE_OPEN=0x100, 非独占)`
5. 特性开关（0x1150）启用时：`NullSetSecurity(dev)`，失败则 `IoDeleteDevice` 并返回错误
6. 分发表：Unload=0x11a0；MJ_CREATE/CLOSE/READ/WRITE/QUERY_INFORMATION/LOCK_CONTROL 全部 = 0x1030
7. `memset(ext,0,0xE0)`；`ext->SizeOfFastIoDispatch=0xE0`；`FastIoRead@0x10=0x1010`；`FastIoWrite@0x18=0x1110`；`DriverObject->FastIoDispatch=ext`

## 统一分发例程（0x1030）行为表

| MajorFunction | 行为 |
|---|---|
| CREATE(0)/CLOSE(2) | 若 `FileObject->Flags & FO_SYNCHRONOUS_IO(2)` → `FileObject->PrivateCacheMap = 1`（怪癖，原样复刻）；SUCCESS，Information=0 |
| READ(3) | `STATUS_END_OF_FILE (0xC0000011)`，Information=0 |
| WRITE(4) | SUCCESS，Information=`Parameters.Write.Length`（全部"写入"即丢弃） |
| QUERY_INFORMATION(5) | 仅 `FileStandardInformation`(类 5)：写 0x18 字节 `{AllocSize=0, EOF=0, NumberOfLinks=1, DeletePending=0, Directory=0}`，Information=0x18；其他类 → `STATUS_INVALID_INFO_CLASS (0xC0000003)`，Information=请求长度 |
| LOCK_CONTROL(0x11) | SUCCESS，Information=0 |
| 其他 | 用 IRP 中已有状态完成（不设置） |

## 安全描述符（0x9078）与实机验证

实机 SDDL（`GetSecurityInfo` 读取，与本函数逐条对应）：

```
O:BA G:SY D:(A;;0x1201BF;;;WD)(A;;FA;;;SY)(A;;FA;;;BA)
        (A;;0x1200A9;;;RC)(A;;0x1201BF;;;AC)(A;;0x1201BF;;;S-1-15-2-2)
```

| 代码顺序 | SeExports 偏移 | SID（实机验证） | 掩码 |
|---|---|---|---|
| owner | +0x110 | BA（Administrators） | — |
| group | +0x108 | SY（LocalSystem） | — |
| ACE 1 | +0x0C0 | WD（Everyone） | 0x1201BF |
| ACE 2 | +0x108 | SY | 0x1F01FF (FA) |
| ACE 3 | +0x110 | BA | 0x1F01FF (FA) |
| ACE 4 | +0x158 | RC（RESTRICTED） | 0x1200A9 |
| ACE 5 | +0x208 | AC（所有应用包） | 0x1201BF |
| ACE 6 | +0x258 | S-1-15-2-2（受限应用包） | 0x1201BF |
| SACL | +0x1E0 | 强制完整性标签 SID（推断为 System IL；SACL 查询需 SeSecurityPrivilege，未能实机读取） | policy=0x11, mask=1 |

- DACL 池分配：Paged，大小 = 6×RtlLengthSid + 0x38，tag `NlsD`；SACL：Sid长度+0x10，tag `NlsS`
- 应用方式：`ObSetSecurityObjectByPointer(dev, 0xF, &sd)`
- 掩码解码：0x1201BF = GENERIC_READ|WRITE|EXECUTE（不含 FILE_DELETE_CHILD）；0x1200A9 = GENERIC_READ|EXECUTE

## 剔除的部分（构建插桩，非驱动行为）

- Wil 特性分级：`RtlRegisterFeatureUsageProvider`、`RtlQueryFeatureConfiguration(ChangeStamp)`、`RtlRecordFeatureUsage`、`RtlNotifyFeatureUsage`、`RtlArmFeatureUsageProviderFlushNotification` 及配套函数（约 0x1150-0x24b7 的一半 + INIT 大部分 + 整个 fothk 节）
- CRT/GS：`GsDriverEntry`、`__security_init_cookie`、`__security_check_cookie`、热补丁 thunks

## 符号地址表（PDB 实证，第 58 轮补录）

| 符号 | RVA |
|---|---|
| NlsRead | 00000001`40001010 |
| NlsDispatch | 00000001`40001030 |
| NlsWrite | 00000001`40001110 |
| _report_gsfailure | 00000001`40001140 |
| Feature_AgenticAppContainerBfsSupport__private_IsEnabledDeviceUsageNoInline | 00000001`40001150 |
| Feature_AgenticAppContainerBfsSupport__private_IsEnabledFallback | 00000001`40001188 |
| NlsUnload | 00000001`400011a0 |
| wil_details_AreDependenciesEnabled | 00000001`4000121c |
| wil_details_FeatureDescriptors_SkipPadding | 00000001`400012bc |
| wil_details_FeatureReporting_IncrementOpportunityInCache | 00000001`400012e4 |
| wil_details_FeatureReporting_IncrementUsageInCache | 00000001`400013bc |
| wil_details_FeatureReporting_RecordUsageInCache | 00000001`400014a0 |
| wil_details_FeatureReporting_ReportUsageToService | 00000001`40001620 |
| wil_details_FeatureReporting_ReportUsageToServiceDirect | 00000001`4000169c |
