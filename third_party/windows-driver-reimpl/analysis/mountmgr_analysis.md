# mountmgr.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\mountmgr.sys`（128 KB，**"Mount Point Manager"**）
`.text` 13943 字节。**无 companion INF**（随 OS 映像安装，不是 INF 驱动包）。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Mount Point Manager"** |
| 导入 | **仅 ntoskrnl，149 个函数**（本项目导入最多的驱动之一） |
| 串表 | `\Registry\Machine\System\MountedDevices`（+`\Offline`）、`\Device\MountPointManager`、`\DosDevices\MountPointManager`、`\GLOBAL??\`、`\??\Volume`、`\Device\VolumesSafeForWriteAccess`、`\Device\CdRom`、`\Device\Floppy`、`\System Volume Information\MountPointManagerRemoteDatabase`、`NoAutoMount`、ETW `Microsoft-Windows-MountMgr` |

## 2. 导入表 → 机制（149 个，按族分组）

| 族 | 代表导入 | 使能了什么 |
|---|---|---|
| **挂载点持久化** | `ZwOpenKey`/`ZwQueryValueKey`/`ZwSetValueKey`、`RtlCreateRegistryKey`/`RtlWriteRegistryValue`/`RtlDeleteRegistryValue`、`ZwSetInformationFile`/`ZwQueryVolumeInformationFile` | 盘符/卷 GUID 存在 **`MountedDevices`** 键；`NoAutoMount` 控制自动挂载 |
| **GUID 标识** | **`ExUuidCreate`**、`RtlStringFromGUID`、`RtlGUIDFromString`、`RtlCompareMemory` | 卷 GUID 生成与匹配 |
| **手工安全描述符** | `RtlCreateSecurityDescriptor`/`RtlCreateAcl`/`RtlAddAccessAllowedAce`/`RtlLengthSid`/`RtlSetDacl/Owner/GroupSecurityDescriptor`/`ObSetSecurityObjectByPointer`/`SeExports` | 给卷挂载点设 ACL（防未授权写） |
| **Silo / 容器** | **`PsGetJobSilo`/`PsIsHostSilo`/`PsGetHostSilo`/`PsAttachSiloToCurrentThread`/`PsDetachSiloFromCurrentThread`/`PsCreateSiloContext`/`PsInsertPermanentSiloContext`/`PsDereferenceSiloContext`/`PsAllocSiloContextSlot`/`PsFreeSiloContextSlot`/`PsJobType`** | **容器/沙箱的挂载视图隔离**（每个 silo 一个命名空间） |
| **PnP 通知** | `IoRegisterPlugPlayNotification`/`IoUnregisterPlugPlayNotification`、`IoReportTargetDeviceChangeAsynchronous` | 卷到达/移除 |
| **设备发现** | `IoGetDeviceObjectPointer`、`IoGetDeviceAttachmentBaseRef`、`ObQueryNameString`、`ZwOpenSymbolicLinkObject`/`ZwQuerySymbolicLinkObject`、`ObIsDosDeviceLocallyMapped`、`IoCreateSymbolicLink2`/`IoDeleteSymbolicLink` | 建盘符符号链接、解析 `\??\Volume{...}` |
| **虚拟磁盘** | **`FsRtlGetVirtualDiskNestingLevel`** | VHD/VHDX 嵌套深度（防止挂载嵌套过深） |
| **特权操作** | `RtlCreateSystemVolumeInformationFolder`、`IoSetThreadHardErrorMode`/`PsSetThreadHardErrorsAreDisabled`/`PsGetThreadHardErrorsAreDisabled` | `System Volume Information` 目录、硬错误抑制 |
| **其它** | `IoAllocateWorkItem`/`IoQueueWorkItem`/`ExQueueWorkItem`、`KeInitializeMutex`/`KeInitializeSemaphore`、`IoRegisterShutdownNotification`、AVL 无关、Wil 七件套 + ETW | 异步工作、序列化、关机通知 |

## 3. 判断

**挂载点管理器**（卷挂载的中枢）：

1. 监听卷到达（PnP 通知 + `IoReportTargetDeviceChangeAsynchronous`）；
2. 为卷生成/读取 **GUID**，在 `MountedDevices` 里维护 `盘符 ↔ 卷 GUID` 映射；
3. 在 `\GLOBAL??\` 建盘符符号链接；`NoAutoMount` 为真时只登记不挂载；
4. **每个 silo（容器）拥有独立挂载视图**——这是 Win10 容器支持的关键；
5. 挂载前检查 **VHD 嵌套深度**（`FsRtlGetVirtualDiskNestingLevel`）与"可写安全"设备名单（`\Device\VolumesSafeForWriteAccess`）；
6. 给 `System Volume Information` 建目录并设 ACL；关机时 `IoRegisterShutdownNotification` 刷写状态。

## 4. 已知缺口

- `MountedDevices` 值的二进制格式（盘符前缀 + 卷数据）
- silo 上下文的槽位布局
- 嵌套深度上限
- 硬错误抑制的时机
- ETW 事件与 WMI 类

## 5. 重写状态

已落地 `src/mountmgr/mountmgr.c`：控制设备 + `MountedDevices` 读写 + GUID 生成/字符串化 + 盘符符号链接 +
silo 上下文槽 + PnP 通知 + 关机通知骨架；编译检查通过，0 警告。**骨架级**（149 导入只覆盖主干）。