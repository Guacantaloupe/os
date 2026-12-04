# urschipidea.sys 逆向分析记录

目标文件：`C:\Windows\system32\DriverStore\FileRepository\urschipidea.inf_amd64_37fb14618bce547b\urschipidea.sys`
（65.4 KB，**"USB Role-Switch Driver for Chipidea Core"**）`.text` 13239 字节。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"USB Role-Switch Driver for Chipidea Core"** |
| 框架 | **KMDF**（`WDFLDR.SYS` 全套 Bind/Unbind）+ **WPP 软件追踪**（`WppRecorder.sys`） |

## 2. 导入表 → 机制

| DLL | 导入 | 使能了什么 |
|---|---|---|
| WDFLDR.SYS | `WdfVersionBind`/`BindClass`/`Unbind`/`UnbindClass`/`WdfLdrQueryInterface` | KMDF 设备与类扩展绑定 |
| **WppRecorder.sys** | `WppAutoLogStart`/`WppAutoLogStop`/`WppAutoLogTrace`/`WppRecorderReplay` | **WPP 内存内飞行记录器**：可回放最近日志（崩溃后取证用） |
| ntoskrnl | `IoWMIRegistrationControl` | WMI 暴露角色状态 |
| ntoskrnl | `MmGetSystemRoutineAddress` | 动态解析（跨版本入口） |
| ntoskrnl | `RtlInitUnicodeString`/`RtlCopyUnicodeString`/`DbgPrintEx` | 名字与诊断 |

## 3. 与同族 `urssynopsys` 的差异（本轮核心发现）

| 维度 | urssynopsys | **urschipidea** |
|---|---|---|
| MMIO | **`MmMapIoSpaceEx` 直接映射寄存器** | **无** `MmMapIoSpace` 导入 |
| 中断 | `IoConnectInterruptEx`/`IoDisconnectInterruptEx` | **无**中断导入 |
| 框架 | WDM 直写寄存器 + ISR | **KMDF** + WPP |
| 结论 | 自己管硬件 | **寄存器访问交给 KMDF 类扩展/父总线**，本驱动只管角色语义与追踪 |

也就是说：**同一个 URS 框架下，Synopsys 版是"硬件直控"，ChipIdea 版是"委托 + 追踪"**。
两者的导入表几乎不相交，这个差异是形态层面的，不能靠改名互推。

## 4. 已知缺口

- ChipIdea 侧寄存器访问的实际承担者（KMDF 类扩展？父总线？）
- 角色切换的触发源（ACPI `_DSM` / GPIO / WMI 请求）
- WPP 控制的 GUID 与日志级别
- `MmGetSystemRoutineAddress` 解析的目标
- 与 URS 框架的连接接口

## 5. 重写状态

已落地 `src/urschipidea/urschipidea.c`：KMDF 形态骨架（本地不透明句柄）+ 角色状态机 + WPP 生命周期桩 +
WMI 注册；编译检查通过，0 警告。