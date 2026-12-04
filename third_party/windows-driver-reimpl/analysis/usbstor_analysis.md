# usbstor.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\usbstor.sys`（116 KB，**"USB Mass Storage Class Driver"**）
导入 DLL：ntoskrnl / HAL / **WMILIB** / **USBD**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"USB Mass Storage Class Driver"** |
| 导入 DLL | ntoskrnl、HAL、**WMILIB.SYS**、**USBD.SYS** |
| 串表 | `usbstor\%04x%04x`（兼容性键）、`EnableSelectiveSuspend`、`WriteProtect`、`NonRemovable`、`DriverFlags`、`MaximumTransferLength`、`RootHubConnectedEnStorDevices` |

## 2. 串表 → 机制

| 串 | 含义 |
|---|---|
| **`\Registry\Machine\Software\Policies\Microsoft\Windows\EnhancedStorageDevices`** | **增强存储（Enhanced Storage）策略**：带证书/可信计算的存储设备 |
| **`\Registry\Machine\System\CurrentControlSet\Control\StorageDevicePolicies`** | `WriteProtect` **写保护策略**（企业常用） |
| `EnableSelectiveSuspend` | 选择性挂起开关 |
| `NonRemovable` / `DriverFlags` | 设备属性覆盖（把 U 盘当固定盘） |
| **`usbstor\%04x%04x`** | 按 **VID/PID** 的兼容性键（与 usbhub 的 usbflags 同思路） |
| `MaximumTransferLength` | 单次传输上限 |
| `RootHubConnectedEnStorDevices` | 根 hub 上的增强存储设备枚举 |

## 3. 判断

**USB 大容量存储类驱动（BOT/SCSI 传输层）**：

1. 作为存储类驱动，向上暴露 SCSI 语义（SRB 分派），向下把 SCSI 命令封装成 USB **Bulk-Only Transport**（CBW/CSW）；
2. **写保护**与**非可移除**标志从 `StorageDevicePolicies` 读，属**策略驱动的设备行为覆盖**；
3. **Enhanced Storage** 策略决定带可信证书的存储设备是否放行；
4. `EnableSelectiveSuspend` 参与电源管理；
5. `MaximumTransferLength` 限制单次 bulk 传输；
6. **WMILIB** 暴露设备信息；HAL 的 `KeStallExecutionProcessor` 用于复位恢复序列的短延时。

## 4. 已知缺口

- CBW/CSW 结构与 BOT 状态机
- SCSI 命令到 bulk 传输的映射（READ(10)/WRITE(10)/INQUIRY 等）
- 复位恢复（reset recovery）的状态序列
- usbstor\%04x%04x 兼容性键的具体值
- Enhanced Storage 的证书校验流程

## 5. 重写状态

已落地 `src/usbstor/usbstor.c`：SRB 分派骨架 + BOT 命令块封装 + 写保护/非可移除策略读取 +
选择性挂起 + 传输上限；编译检查通过，0 警告。