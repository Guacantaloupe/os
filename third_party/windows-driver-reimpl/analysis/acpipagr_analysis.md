# acpipagr.sys 逆向分析记录

目标文件：`C:\Windows\system32\DriverStore\FileRepository\acpipagr.inf_amd64_d1093347a27ff89c\acpipagr.sys`
（48 KB，**ACPI Processor Aggregator Device Driver** 10.0.26100.1150，KMDF）
`.text` 3319 字节。此前状态 `[~]`（仅确认 KMDF + ETW），本轮补完。

## 导入表（12 项）

| 类别 | 导入 |
|---|---|
| **推锁** | `ExAcquirePushLockSharedEx` / `ExReleasePushLockSharedEx` / `ExAcquirePushLockExclusiveEx` / `ExReleasePushLockExclusiveEx` |
| **处理器** | **`KeQueryActiveProcessorCountEx`** |
| **电源** | **`ZwPowerInformation`**（查询/设置电源信息） |
| ETW | `EtwRegister`、`EtwWrite`、`EtwEventEnabled`、`EtwUnregister` |
| 其他 | `ExAllocatePool2`、`ExFreePoolWithTag`、`RtlCopyUnicodeString`、`DbgPrintEx` |

## 结构判断

**处理聚合器（Processor Aggregator Device, PAGR）**：ACPI 规范里的处理器聚合设备把多个逻辑处理器
聚合成一个"伪核"，用于**电源管理策略**（空闲核心聚合以省电）。

- 读写保护用**共享/独占推锁**成对出现 → 有一份被高频读取、偶尔更新的**处理器状态表**；
- `KeQueryActiveProcessorCountEx` → 按活动处理器数决定聚合粒度；
- `ZwPowerInformation` → 向电源管理器查询/设置电源信息（本驱动与 Po 的接口非常规，走 Zw 层）；
- ETW 四件套 → 诊断聚合决策。

## 已知缺口

- 状态表结构（每个处理器的记录形态与聚合规则）
- 聚合触发的 ACPI 方法（`_PXM`/`_PUR` 等）
- `ZwPowerInformation` 的 `POWER_INFORMATION_LEVEL` 具体值
- ETW 事件 ID 与载荷
- 设备接口 GUID / INF 匹配项

## 重写状态

已落地 `src/acpipagr/acpipagr.c`：推锁保护的处理器状态表 + 活动处理器计数 + `ZwPowerInformation` 查询 +
ETW 生命周期；编译检查通过，0 警告。