# vmbusproxy.sys 逆向分析记录

目标文件：`C:\Windows\system32\Drivers\vmbusproxy.sys`（96 KB，**"Microsoft Hyper-V VMBus Proxy Driver"** 10.0.26100.4066）
`.text` 39735 字节。**无 companion INF**（Class 不可得）。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Microsoft Hyper-V VMBus Proxy Driver"** |
| 导入 | 仅 ntoskrnl **92 个**，无第三方依赖 |
| 串表 | `\Device\vmbusproxy`、SDDL **`D:P(A;;GA;;;SY)(A;;GA;;;BA)`**、`\...\Control\Class`、**`NoDisplayClass`/`NoUseClass`**、`DeviceCharacteristics`、`Exclusive`、`offer` |

## 2. 导入表 → 机制

| 类别 | 导入 | 使能了什么 |
|---|---|---|
| **手工安全描述符** | `RtlCreateSecurityDescriptor`、`RtlAddAccessAllowedAce`、`RtlLengthSid`、`RtlAbsoluteToSelfRelativeSD`、`RtlSetDaclSecurityDescriptor`、`RtlGetDacl/Owner/Group/SaclSecurityDescriptor`、`RtlLengthSecurityDescriptor`、`SeCaptureSecurityDescriptor`、`SeExports`、**`ObOpenObjectByPointer` + `ZwSetSecurityObject`** | **先建对象、后补 SD**（与 mshwnclx 同型）；`IoCreateDeviceSecure`/`SeConvertStringSecurityDescriptorToSecurityDescriptor` 仅作字符串、经 `MmGetSystemRoutineAddress` 动态解析 |
| **DPC 事件** | **`ExCreateDpcEvent` / `ExQueueDpcEventWait` / `ExCancelDpcEventWait` / `ExDeleteDpcEvent`** | 在 DPC 层"等待事件"——比 DPC + 事件组合更结构化（本项目首次见到） |
| 推锁 | `ExAcquire/ReleasePushLockExclusiveEx`、`ExAcquire/ReleasePushLockSharedEx` | 代理表：写者独占、读者共享 |
| 运行/锁 | `ExInitialize/ReInitialize/Acquire/ReleaseRundownProtection`、`ExWaitForRundownProtectionRelease`、自旋锁、临界区 | 卸载安全 |
| MDL | `IoAllocateMdl`、`IoBuildPartialMdl`、`MmProbeAndLockSelectedPages`、`MmMapLockedPagesSpecifyCache`、`MmUnmapLockedPages` | 部分 MDL + **选择性锁页**（按页范围而非整块） |
| 对象/句柄 | `ObReferenceObjectByHandle`、`IoDeviceObjectType`、`ExEventObjectType`、`PsGetCurrentProcess`、`KeStackAttachProcess` | 句柄校验与进程上下文切换 |
| 注册表 | `ZwCreateKey`/`ZwOpenKey`/`ZwQueryValueKey`/`ZwSetValueKey` | 类键上的策略 |
| 其它 | `Etw*`、`KeSetTimer`、`KeInitializeDpc`、`_vsnprintf`/`_snwprintf`、`wcsnlen`/`wcschr`/`_wcsnicmp`、`IoIsWdmVersionAvailable` | 诊断、定时、字符串 |

## 3. 判断

**VMBus 代理驱动**：在 VMBus 的 `offer` 消息与设备安装之间做一层代理/拦截。

1. 建 `\Device\vmbusproxy`（仅 SYSTEM + Administrators，手工构 SD）；
2. 接收 VMBus 的 **`offer`**（设备提供消息），按 `\Control\Class` 下的策略决定是否允许该设备被安装；
3. **`NoDisplayClass` / `NoUseClass`** 两值对应 `DeviceCharacteristics`/`Exclusive` 语义：禁止显示类设备、禁止使用类设备——**设备安装限制策略**；
4. 代理表用推锁（读写对称）+ rundown 保护；
5. 用 **DPC 事件**在 DPC 层等待完成，避免占用工作项。

## 4. 已知缺口

- `offer` 消息格式与代理决策表
- `NoDisplayClass`/`NoUseClass` 的确切取值语义
- DPC 事件的具体等待对象与超时
- 选择性锁页的页范围来源
- `IoIsWdmVersionAvailable` 分支

## 5. 重写状态

已落地 `src/vmbusproxy/vmbusproxy.c`：控制设备（观测 SDDL）+ 手工 SD 路径说明 + 推锁代理表 +
rundown + DPC 事件 + 类键策略读取骨架；编译检查通过，0 警告。