# hvsocketcontrol.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\hvsocketcontrol.sys`（65.4 KB，Hyper-V Socket 控制设备）
`.text` 3447 字节。串表直接给出全部设备名与权限：

```
\Device\HvSocketSystem     + \DosDevices\HvSocketSystem
\Device\HvSocket           + \DosDevices\HvSocket
D:P(A;;GA;;;BA)(A;;GA;;;SY)(A;;GA;;;S-1-5-83-0)
```

`S-1-5-83-0` = **NT VIRTUAL MACHINE\Virtual Machines** 组 —— 即"只允许管理员、SYSTEM 与虚拟机
访问 HvSocket 控制设备"，这与 Hyper-V 套接字的安全模型完全吻合。

## 导入表（38 项，按用途分组）

| 类别 | 导入 |
|---|---|
| 设备/链接 | IoCreateDevice, IoDeleteDevice, IoCreateSymbolicLink, IoDeleteSymbolicLink |
| **安全描述符** | RtlCreateSecurityDescriptor, RtlSetDaclSecurityDescriptor, RtlAddAccessAllowedAce, RtlLengthSid, RtlAbsoluteToSelfRelativeSD, RtlLengthSecurityDescriptor, RtlGet*SecurityDescriptor(Dacl/Owner/Group/Sacl), SeCaptureSecurityDescriptor, SeExports, **ZwSetSecurityObject**, ObOpenObjectByPointer, IoDeviceObjectType, ZwClose |
| **注册表持久化** | **ZwCreateKey, ZwSetValueKey** |
| 名字/参数 | RtlInitUnicodeString, RtlCompareUnicodeString, RtlGUIDFromString, RtlFreeUnicodeString, wcschr, _wcsnicmp, _snwprintf |
| 其他 | IoWMIRegistrationControl, MmGetSystemRoutineAddress, IoIsWdmVersionAvailable, IofCompleteRequest, ExAllocatePoolWithTag/FreePoolWithTag |

## 结构判断

1. **建两个设备 + 两个符号链接**，两者都用 SDDL 字符串声明的权限（BA/SY/VM 组全权）。
2. **权限不是靠 IoCreateDeviceSecure**（无该导入），而是**手工构 SD**：
   `RtlCreateSecurityDescriptor` → `RtlAddAccessAllowedAce`（三个 SID：BA、SY、VM 组，SID 来自 `SeExports`）
   → `RtlAbsoluteToSelfRelativeSD` → `ZwSetSecurityObject` 应用到设备与注册表键。
3. **注册表持久化**：`ZwCreateKey` + `ZwSetValueKey` 保存每个 VM/服务实例的设置。
4. `RtlGUIDFromString` + `RtlCompareUnicodeString`：按 GUID/名字匹配目标（VM ID 或服务 ID）。
5. 无 IOCTL 处理路径的迹象（只有 `IofCompleteRequest`）——**控制面是"设备存在性 + 安全描述符 + 注册表"**，数据面在别处（vmbus/hvsocket）。

## 已知缺口

- 注册表键路径与值名（`_snwprintf` 拼的键名格式）
- 三个 ACE 的掩码是否都是 GA（来自 SDDL 是 GA，但代码可能分设备/键两类）
- `IoIsWdmVersionAvailable` 的分支用途
- GUID 匹配的具体对象（VM ID / 服务表项）

## 重写状态

已落地 `src/hvsocketcontrol/hvsocketcontrol.c`：双设备 + 双符号链接 + 手工 SD（BA/SY/VM 组）+ SD 同步到注册表键 +
注册表持久化骨架；编译检查通过，0 警告。
## 安全/注册表/设备地址（PDB 实证，第 53 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| 安全描述符 | _security_check_cookie | 00000001`c0001460 |
| 安全描述符 | SDDL_DEVOBJ_SYS_ALL_ADM_ALL | 00000001`c0003020 |
| 安全描述符 | WPP_7fd9eb7b957e3f911a6d56621693bf80_Traceguids | 00000001`c00033a8 |
| 安全描述符 | WPP_ThisDir_CTLGUID_HvSocketControlTraceGuid | 00000001`c00033b8 |
| 安全描述符 | SDDL_DEVOBJ_SYS_ALL_ADM_ALL_buffer | 00000001`c0003440 |
| 安全描述符 | HvSocketVmGroupSddlString | 00000001`c0004000 |
| 安全描述符 | _security_cookie | 00000001`c0004100 |
| 安全描述符 | _security_cookie_complement | 00000001`c0004108 |
| 安全描述符 | PiRegStateSysAllInherittedSecurityDescriptor | 00000001`c0004260 |
| 安全描述符 | pfnWppTraceMessage | 00000001`c0004308 |
| 安全描述符 | WPPTraceSuite | 00000001`c0004330 |
| 安全描述符 | pfnWppQueryTraceInformation | 00000001`c0004338 |
| 注册表 | _imp_ZwSetValueKey | 00000001`c0006080 |
| 注册表 | _imp_ZwSetSecurityObject | 00000001`c00060e8 |
| 注册表 | _imp_ZwClose | 00000001`c00060f0 |
| 注册表 | _imp_ZwCreateKey | 00000001`c0006190 |
| 注册表 | _imp_ZwQueryValueKey | 00000001`c0006198 |
| 注册表 | _imp_ZwOpenKey | 00000001`c00061a0 |
| 注册表 | PiRegStateOpenClassKey | 00000001`c00091ac |
| 注册表 | PiRegStateReadStackCreationSettingsFromKey | 00000001`c0009348 |
| 注册表 | CmRegUtilCreateWstrKey | 00000001`c00098d4 |
| 注册表 | CmRegUtilOpenExistingWstrKey | 00000001`c00099a4 |
| 注册表 | CmRegUtilUcValueGetFullBuffer | 00000001`c0009a38 |
| 注册表 | CmRegUtilUcValueSetUcString | 00000001`c0009bb4 |
| 设备/链接 | HvSocketSystemDevicepPath | 00000001`c0004010 |
| 设备/链接 | HvSocketVmGroupDevicepPath | 00000001`c0004038 |
| 设备/链接 | HvSocketSystemDevice | 00000001`c0004318 |
| 设备/链接 | HvSocketVmGroupDevice | 00000001`c0004340 |
| 设备/链接 | HvSocketSystemSymLinkCreated | 00000001`c0004350 |
| 设备/链接 | HvSocketVmGroupSymLinkCreated | 00000001`c0004351 |
| 设备/链接 | PfnIoCreateDeviceSecure | 00000001`c0004358 |
| 设备/链接 | _imp_HvSocketCreateAddressInfo | 00000001`c0006030 |
| 设备/链接 | _imp_HvSocketDeleteAddressInfo | 00000001`c0006038 |
| 设备/链接 | _imp_HvSocketDeleteProviderHandle | 00000001`c0006050 |
| 设备/链接 | _imp_HvSocketCreateProviderHandle | 00000001`c0006068 |
| 设备/链接 | _imp_IoCreateSymbolicLink | 00000001`c0006088 |
| GUID/名字 | WdmlibRtlInitUnicodeStringEx | 00000001`c0001284 |
| GUID/名字 | _cpu_features_init | 00000001`c0001390 |
| GUID/名字 | WPP_7fd9eb7b957e3f911a6d56621693bf80_Traceguids | 00000001`c00033a8 |
| GUID/名字 | WPP_ThisDir_CTLGUID_HvSocketControlTraceGuid | 00000001`c00033b8 |
| GUID/名字 | HvSocketVmGroupSddlString | 00000001`c0004000 |
| GUID/名字 | WdmlibInitialized | 00000001`c0004360 |
| GUID/名字 | _imp_RtlInitUnicodeString | 00000001`c00060b8 |
| GUID/名字 | _imp_RtlGUIDFromString | 00000001`c00060c0 |
| GUID/名字 | _imp_RtlCompareUnicodeString | 00000001`c00060c8 |
| GUID/名字 | _imp_RtlFreeUnicodeString | 00000001`c0006188 |
| GUID/名字 | RootUnicodeStringToInt64 | 00000001`c0007ecc |
| GUID/名字 | WppInitKm | 00000001`c0007fbc |
| Driver | GsDriverEntry | 00000001`c000a010 |
| Driver | DriverEntry | 00000001`c000a078 |
