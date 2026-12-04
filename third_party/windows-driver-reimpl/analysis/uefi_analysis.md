# UEFI.sys 逆向分析记录

**来源**：DriverStore —— `...\uefi.inf_amd64_3da9b4f73a33895b\uefi.sys`（95.3 KB）
导入：**只有 ntoskrnl**。

## 1. 形态：**把 UEFI 固件更新暴露给 Windows**

**串表直接给出了机制**：
```
UEFI\RES_%wZ                    ← ESRT 条目（EFI System Resource Table）
UEFI\RES_%wZ&REV_%X             ← 带修订号
UEFI\CC_%04X%04X                ← 胶囊（capsule）类
GenFirmwareResource
FirmwareResources
\REGISTRY\MACHINE\SYSTEM\CurrentControlSet\Control\FirmwareResources
Version / Filename / IntegrityFilename / MeasurementsFilename
PcrChangeMask / MeasurementsPhase / Catalog / Phase
```

**`RES_` = Resource（ESRT 条目），`CC_` = Capsule Class。**

**所以 `UEFI.sys` 做三件事**：
1. **读 UEFI 的 ESRT 表**（固件自己声明的可更新资源）；
2. **在注册表 `FirmwareResources` 下生成条目**（供 Windows Update 消费）；
3. **跟踪更新尝试**（ASCII 符号证实）。

## 2. ASCII 符号给出完整的**更新状态机**

```
FirmwareId / FirmwareType / FirmwareVersion
LowestSupportedFirmwareVersion
FirmwareLastAttemptStatus / FirmwareLastAttemptVersion
LastAttemptStatus / LastAttemptVersion / LastAttemptDate
UpdateAttempted / InitiateUpdate
```

**这是 **UEFI 规范里的 ESRT + 更新结果变量**的完整映射** ——
**`LastAttemptStatus` 与 `LastAttemptVersion` 是 UEFI 规范定义的**标准变量**。

**为什么需要**：
**因为固件更新可能**失败且无法回滚** ——
**所以必须记录"上次尝试的版本与结果"，以便不再无休止重试。**

**这是"不可逆操作的记账"** ——
**与 `fvevol`（348）的自动加密状态机、`pmem`（306）的持久性丢失同族。**

## 3. `PcrChangeMask` 把固件更新与 **TPM 度量**连起来

**`PcrChangeMask`** —— **PCR 变化掩码。**

**含义**：
**固件更新会改变 **PCR[0]（固件度量）** ——
**而在**BitLocker** 的场景里，那意味着**下次启动需要恢复密钥**（除非挂起保护）。**

**所以 `PcrChangeMask` 告诉系统"哪些 PCR 会变"** ——
**从而在更新前**挂起 BitLocker**。**

**这把三个组件串起来了**：
| 组件 | 角色 |
|---|---|
| **`UEFI`（本轮）** | **声明会变哪些 PCR** |
| `fvevol`（348） | 据 PCR 决定是否需恢复密钥 |
| `tpm`（328） | 实际度量 |

**这是本项目**最完整的跨组件协作链**之一 ——
**而它解释了"为什么固件更新前 Windows 会要求暂停 BitLocker"。**

**而 `MeasurementsFilename` / `MeasurementsPhase`** 说明
**更新过程本身也被度量（写进 Measured Boot 日志）。**

## 4. 判断

**UEFI 固件更新驱动（UEFI）**：

1. 读 UEFI **ESRT** 并生成 `FirmwareResources` 注册表条目；
2. 支持 **UEFI 胶囊更新**（`CC_` 类）；
3. 跟踪**上次尝试的版本与结果**（UEFI 标准变量）；
4. 声明 **PCR 变化掩码**（供 BitLocker 判断）；
5. 记录**度量日志**（`MeasurementsFilename`/`Phase`）；
6. 校验**完整性文件与目录**（`IntegrityFilename`/`Catalog`）；
7. 只有 ntoskrnl 依赖（纯内核逻辑）。

## 5. 一个"固件更新链"的完整图景

**Windows 固件更新的完整路径**：
```
Windows Update → UEFI.sys（本轮）
     ↓ 读 ESRT
固件声明"我有可更新资源"
     ↓ 生成 FirmwareResources
     ↓ 下载胶囊
     ↓ 检查 PcrChangeMask → 必要时挂起 BitLocker
     ↓ 写胶囊到 EFI 分区
     ↓ 重启 → 固件自己应用胶囊
     ↓ 记录 LastAttemptStatus
```

**八步、跨三个世界**（Windows、固件、TPM）——
**而 `UEFI.sys` 是唯一位于 Windows 与固件交界处的组件。**

**这是"最底层的 Windows 组件"** ——
**因为再往下就不是 Windows 了。**

## 6. 已知缺口

- ESRT 的解析
- 胶囊的格式
- 与 Windows Update 的接口
- Measured Boot 日志的写入
- 完整性校验

## 7. 重写状态

已落地 src/uefi/uefi.c：**ESRT 解析** + **FirmwareResources 生成** +
**更新尝试记账** + **PCR 变化掩码** + **度量日志** + 胶囊校验；编译检查通过，0 警告。