# urssynopsys.sys 逆向分析记录

目标文件：`C:\Windows\system32\DriverStore\FileRepository\urssynopsys.inf_amd64_ef0be23d0f063014\urssynopsys.sys`
（65.4 KB）`.text` 11703 字节。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"USB Role-Switch Driver for Synopsys Core"** |
| INF `Class` | **USB** |
| 串表 | 仅版本与 WMI/ETW —— 配置不来自串 |

## 2. 导入表 → 机制

| 导入 | 使能了什么 |
|---|---|
| **`MmUnmapIoSpace`** | 有映射就有解除映射 → 说明**映射了一块 MMIO**（Synopsys DWC IP 的寄存器） |
| **`IoDisconnectInterruptEx`** | 注册过中断（`IoConnectInterruptEx` 应在导入表后续项）→ **有 ISR**，角色切换由硬件事件驱动 |
| **`KeDelayExecutionThread`** | **硬件时序需要等待**：切换角色后要等 IP 稳定/PHY 复位完成，不能忙等也不能睡眠（在 PASSIVE 下用短延时） |
| `KeInitializeSpinLock` | 角色状态在 ISR 与工作项之间共享 |
| 字符串 | `RtlInitUnicodeString`/`RtlCopyUnicodeString`（设备名） |

## 3. 判断

**Synopsys DWC USB 角色切换驱动**：按 URS（USB Role Switch）框架被调用，实现"主机 ↔ 设备"角色切换。

1. 映射 IP 寄存器块（`MmMapIoSpace`/`MmUnmapIoSpace`）；
2. 注册 ISR（`IoConnectInterruptEx`/`IoDisconnectInterruptEx`），处理角色变更事件；
3. 编程 ID/ VBUS / 角色控制寄存器；
4. 每次切换后用 **`KeDelayExecutionThread` 做稳定延时**（微秒级不够、毫秒级过多，典型是 1–10 ms 的 PHY 稳定等待）；
5. 自旋锁保护角色状态供 ISR 与切换例程共享。

## 4. 已知缺口

- 寄存器偏移与角色控制位
- ISR 处理的事件位
- 延时值（`KeDelayExecutionThread` 的间隔参数）
- 与 URS 框架的连接方式（`UrsIoConnect`？）
- ACPI `_DSM`/GPIO 侧的角色指示来源

## 5. 重写状态

已落地 `src/urssynopsys/urssynopsys.c`：MMIO 映射/解映射 + ISR 注册/注销 + 角色切换 + 稳定延时 + 自旋锁保护；
编译检查通过，0 警告。