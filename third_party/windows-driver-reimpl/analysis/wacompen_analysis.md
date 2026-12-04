# wacompen.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\wacompen.sys`（64 KB，Wacom 手写笔数字化仪驱动）
`.text` 9335 字节。

## 串表

```
Wacom / ISD V4          ← 设备族与私有协议名（ISD V4 = Wacom 串口/PS2 笔协议）
DeviceInfo              ← 注册表值：设备信息
PressureThresholds      ← 注册表值：压感阈值
PsGetVersion / WmiTraceMessage / WmiQueryTraceInformation / EtwRegisterClassicProvider
```

## 导入表

| 类别 | 导入 |
|---|---|
| **移除锁** | `IoInitializeRemoveLockEx`、`IoAcquireRemoveLockEx`、`IoReleaseRemoveLockEx` |
| 同步 | `KeInitializeSpinLock` |
| **系统状态** | **`PoSetSystemState`**（笔活动即"用户在场"，喂给电源/空闲检测） |
| 注册表 | `ZwQueryValueKey`、`ZwClose`（读 `DeviceInfo` / `PressureThresholds`） |
| IO | `IofCallDriver`、`IofCompleteRequest`（下层转发） |
| WMI/ETW | `IoWMIRegistrationControl`、`EtwRegisterClassicProvider` |
| 其他 | `RtlInitUnicodeString`、`MmGetSystemRoutineAddress`、`ExFreePool`、`PsGetVersion` |

## 结构判断

**Wacom ISD V4 手写笔驱动**（串口/PS2 形态，非 HID）：

1. 设备对象 + **移除锁**（经典 PnP 保护：移除与 IO 并发）；
2. `KeInitializeSpinLock` 保护笔状态（位置/压力/按键）；
3. 按 **ISD V4** 私有协议解析报文，压力值低于 `PressureThresholds` 视为无效；
4. `PoSetSystemState` 在笔活动时报告用户在场——这是**输入驱动参与电源管理**的标准做法；
5. `DeviceInfo`/`PressureThresholds` 从注册表读（每设备标定）；
6. 诊断走 WMI + 经典 ETW。

## 已知缺口

- ISD V4 报文的确切长度与位域（坐标/压力/倾角/按键）
- `PressureThresholds` 的二元组语义（起笔/抬笔阈值）
- `DeviceInfo` 的结构
- 设备 ID 匹配表（VID/PID 与串口枚举）
- 分包与超时重同步策略

## 重写状态

已落地 `src/wacompen/wacompen.c`：移除锁 + 自旋锁保护的笔状态 + ISD V4 报文解析骨架 +
`PoSetSystemState` 用户在场上报 + 注册表标定读取；编译检查通过，0 警告。