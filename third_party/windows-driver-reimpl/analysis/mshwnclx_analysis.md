# mshwnclx.sys 逆向分析记录

目标文件：`C:\Windows\system32\Drivers\mshwnclx.sys`（60 KB，workorder 名 **HwNClx0101**，KMDF）
`.text` 7223 字节。

## 串表

```
\REGISTRY\MACHINE\SYSTEM\ControlSet001\Services\HwNClx0101
HwNClxSecurity          ← 服务键下的值：安全描述符 SDDL 从注册表读
\Device\HWN%d           ← 每个硬件通知实例一个设备
WmiTraceMessage / WmiQueryTraceInformation / EtwRegisterClassicProvider / EtwUnregister
KmdfLibrary
```

## 导入表

| 类别 | 导入 |
|---|---|
| **安全** | **`ObOpenObjectByPointer`** + **`ZwSetSecurityObject`**（对已建对象施加注册表里读到的 SD） |
| **状态锁** | `ExAcquireFastMutex` / `ExReleaseFastMutex` |
| **匹配** | `RtlCompareMemory`（按 ID 匹配通知源） |
| 名字 | `_vsnwprintf`（拼 `\Device\HWN%d`）、`RtlInitUnicodeString`、`RtlCopyUnicodeString` |
| WMI/ETW | `IoWMIRegistrationControl`、`EtwRegisterClassicProvider`、`EtwUnregister` |
| 其他 | `KeInitializeEvent`、`MmGetSystemRoutineAddress`、`ExAllocatePool2`/`FreePoolWithTag`、`DbgPrintEx`、`ZwClose` |

## 结构判断

**硬件通知类扩展（HwNClx）**：为硬件通知源（HWN = Hardware Notification）提供类扩展实例。

1. 每个实例创建一个设备 `\Device\HWN0`、`\Device\HWN1`…（`\Device\HWN%d`）；
2. 设备建好后**从注册表读 `HwNClxSecurity`**（SDDL），再用
   `ObOpenObjectByPointer` 拿到对象句柄 + `ZwSetSecurityObject` 施加——这是"先建对象再补 SD"的经典写法
   （与 hvsocketcontrol 的"先构 SD 再 IoCreateDeviceSecure"相反）；
3. 实例表用 **fast mutex** 保护（比推锁更轻，说明临界段很短）；
4. `RtlCompareMemory` 用于按二进制 ID 匹配通知源；
5. 诊断走 WMI（`IoWMIRegistrationControl`）+ 经典 ETW 提供方。

## 已知缺口

- `HwNClxSecurity` 的默认 SDDL 内容（注册表未在本机导出）
- 硬件通知源的匹配 ID 结构
- 通知投递路径（回调注册 vs 事件）
- WMI MOF 类与 ETW 事件 ID
- 实例数量上限与热插拔行为

## 重写状态

已落地 `src/mshwnclx/mshwnclx.c`：注册表读取 SDDL + 按 `\Device\HWN%d` 建实例设备 + `ObOpenObjectByPointer`/`ZwSetSecurityObject`
补 SD + fast mutex 保护实例表 + WMI/ETW 注册骨架；编译检查通过，0 警告。