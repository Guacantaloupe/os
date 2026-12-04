# UevAgentDriver.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\UevAgentDriver.sys`（73.4 KB，"Microsoft User Experience Virtualization Agent Driver"）
`.text` 4274 字节。

## 串表把整个控制面给全了

**通信端口（minifilter 端口）**
```
\UevConnectCreateNotifyPort
\UevProcessEventPort
```
**配置键与值**
```
\REGISTRY\MACHINE\SOFTWARE\Microsoft\UEV\Agent\Configuration
   FilterSendMsgTimeout / MaxProcessEventConnections / FilterDebugLevel
\REGISTRY\MACHINE\SOFTWARE\Microsoft\UEV\Agent\Processes\
\REGISTRY\MACHINE\SOFTWARE\Microsoft\UEV\Agent\ShellProcesses\
```
**特殊镜像名**：`mavinject.exe`（App-V 注入器）

## 导入表（25 项）

| 类别 | 导入 |
|---|---|
| **进程通知** | **`PsSetCreateProcessNotifyRoutineEx`**、`PsGetCurrentProcessId` |
| ETW | `EtwRegister`、`EtwWriteTransfer`、`EtwUnregister` |
| 同步 | `KeInitializeGuardedMutex`/`Acquire`/`Release`、`ExInitializeResourceLite`/`ExReleaseResourceLite`、`KeEnter/LeaveCriticalRegion` |
| 安全描述符 | `RtlCreateAcl`、`RtlAddAccessAllowedAce`、`RtlSetDaclSecurityDescriptor`、`RtlLengthSid` |
| 注册表 | `ZwQueryValueKey`（配置与进程列表） |
| 版本门 | `RtlVerifyVersionInfo` + `VerSetConditionMask` |
| 字符串 | `RtlCopyUnicodeString`、`RtlAppendUnicodeStringToString`、`RtlEqualUnicodeString`、`_vsnprintf` |
| 其他 | `ZwOpenProcess`、`ExAllocatePool2`/`FreePoolWithTag`、`DbgPrintEx` |

## 结构判断

**UE-V 代理的内核侧**：
1. 注册**进程创建通知**（`PsSetCreateProcessNotifyRoutineEx`），拿进程名与镜像路径；
2. 用 `\UevProcessEventPort` / `\UevConnectCreateNotifyPort` 把事件发给用户态代理，
   端口安全描述符**手工构造**（RtlCreateAcl + ACE）；
3. 配置从 `...\Agent\Configuration` 读（超时、最大连接数、调试级别），
   进程白/黑名单从 `...\Agent\Processes\` 与 `...\ShellProcesses\` 读；
4. `mavinject.exe` 是特例（App-V 注入，需要与 UE-V 协同）；
5. ETW 用于诊断事件。

## 已知缺口

- minifilter 注册（`FltRegisterFilter` 等）是否在本文件内完成（导入列表被截断前未见，需核对 fltmgr 导入）
- 端口消息格式与用户态协议
- `RtlVerifyVersionInfo` 的版本门阈值
- 进程列表键值的组织方式（子键 vs 值）

## 重写状态

已落地 `src/uevagentdriver/uevagentdriver.c`：进程创建通知 + 注册表配置读取 + 手工 ACL + ETW 注册骨架；
编译检查通过，0 警告。
## 进程通知与端口地址（PDB 实证，第 52 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| 进程通知 | IsProcessListedUnderRegistryKey | 00000001`c00016a0 |
| 进程通知 | IsProcessListedUnderRegistryKey$fin$0 | 00000001`c000203d |
| 进程通知 | ProcessStart2 | 00000001`c00049c0 |
| 进程通知 | pServerPort | 00000001`c0007108 |
| 进程通知 | pSendMsgTimeout | 00000001`c0007118 |
| 进程通知 | processNotifyHooked | 00000001`c0007149 |
| 进程通知 | processEventPortCreated | 00000001`c000714c |
| 进程通知 | _imp_PsSetCreateProcessNotifyRoutineEx | 00000001`c0009068 |
| 进程通知 | _imp_PsGetCurrentProcessId | 00000001`c0009098 |
| 进程通知 | _imp_ZwOpenProcess | 00000001`c00090c8 |
| 进程通知 | _imp_ZwOpenProcessTokenEx | 00000001`c0009160 |
| 进程通知 | HookProcessNotify | 00000001`c000ac68 |
| 通信端口 | _report_gsfailure | 00000001`c0001010 |
| 通信端口 | FilterRegistration | 00000001`c0004000 |
| 通信端口 | clientPortRefCount | 00000001`c0007100 |
| 通信端口 | pServerPort | 00000001`c0007108 |
| 通信端口 | clientPortConnected | 00000001`c0007110 |
| 通信端口 | pClientPort | 00000001`c0007120 |
| 通信端口 | g_pFilter | 00000001`c0007140 |
| 通信端口 | comPortInitialized | 00000001`c0007148 |
| 通信端口 | filterRegistered | 00000001`c000714a |
| 通信端口 | portCreated | 00000001`c000714b |
| 通信端口 | processEventPortCreated | 00000001`c000714c |
| 通信端口 | comPortResource | 00000001`c00071a0 |
| 注册表/配置 | IsProcessListedUnderRegistryKey | 00000001`c00016a0 |
| 注册表/配置 | IsProcessListedUnderRegistryKey$fin$0 | 00000001`c000203d |
| 注册表/配置 | load_config_used | 00000001`c0004090 |
| 注册表/配置 | Microsoft_User_Experience_Virtualization_Agent_DriverKeywords | 00000001`c00049e0 |
| 注册表/配置 | _imp_ZwOpenProcess | 00000001`c00090c8 |
| 注册表/配置 | _imp_ZwQueryValueKey | 00000001`c0009110 |
| 注册表/配置 | _imp_ZwOpenKey | 00000001`c0009120 |
| 注册表/配置 | _imp_ZwQueryInformationToken | 00000001`c0009128 |
| 注册表/配置 | _imp_ZwClose | 00000001`c0009138 |
| 注册表/配置 | _imp_ZwOpenProcessTokenEx | 00000001`c0009160 |
| 注册表/配置 | FindKeyInFilterHashTable | 00000001`c000a98c |
| 注册表/配置 | ReadRegistryDword | 00000001`c000b85c |
| ETW/Wil | McGenEventWrite_EtwWriteTransfer | 00000001`c0001030 |
| ETW/Wil | McTemplateK0hzr0q_EtwWriteTransfer | 00000001`c0001094 |
| ETW/Wil | DbgTrace | 00000001`c000111c |
| ETW/Wil | DbgTraceErr | 00000001`c000116c |
| ETW/Wil | DbgTraceFrmt | 00000001`c00011b4 |
| ETW/Wil | DbgTraceFrmtErr | 00000001`c0001294 |
| ETW/Wil | McGenEventRegister_EtwRegister | 00000001`c0001480 |
| ETW/Wil | McGenEventUnregister_EtwUnregister | 00000001`c00014c0 |
| ETW/Wil | McTemplateK0_EtwWriteTransfer | 00000001`c00014f4 |
| ETW/Wil | McTemplateK0s_EtwWriteTransfer | 00000001`c0001538 |
| ETW/Wil | _cpu_features_init | 00000001`c0001970 |
| ETW/Wil | Trace_Verbose | 00000001`c0004988 |
| Driver/设备 | GsDriverEntry | 00000001`c000c010 |
| Driver/设备 | DriverEntry | 00000001`c000c618 |
| Driver/设备 | DriverEntry$fin$0 | 00000001`c000c775 |
