# amdwps.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\amdwps.sys`（65.6 KB，**"AMD Workload Profiling Scheduling Driver"** 10.0.26100.1150）
`.text` 6263 字节。INF `Class = System`。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"AMD Workload Profiling Scheduling Driver"** |
| INF `Class` | **System** |
| 框架 | **KMDF**（`WDFLDR` Bind/Unbind）+ **WPP 飞行记录器**（`WppRecorder.sys`） |

## 2. 导入表 → 机制

| DLL | 导入 | 使能了什么 |
|---|---|---|
| WDFLDR | `WdfVersionBind`/`BindClass`/`UnbindClass`/`WdfLdrQueryInterface` | KMDF 设备与类扩展绑定 |
| **WppRecorder.sys** | `WppAutoLogStart`/`Stop`/`Trace`/`WppRecorderReplay` | **WPP 内存飞行记录器**：可回放最近日志（调度问题事后取证） |
| ntoskrnl | **`IoGetDeviceObjectPointer`** | 按名字打开目标的设备对象（处理器/性能计数器设备） |
| ntoskrnl | **`ZwPowerInformation`** | **从 Zw 层取电源信息**（本项目第 3 例：acpipagr → intelpmax → **amdwps**） |
| ntoskrnl | `IoWMIRegistrationControl` | 把调度策略暴露给管理面 |
| ntoskrnl | `MmGetSystemRoutineAddress` | 动态解析跨版本入口 |
| ntoskrnl | `ExAllocatePool2`/`FreePoolWithTag`、`RtlInitUnicodeString`/`RtlCopyUnicodeString`、`DbgPrintEx` | 上下文、名字、诊断 |

## 3. 判断

**AMD 工作负载剖析调度驱动**：根据平台电源状态调整调度策略（把负载"剖析"并影响调度优先级/核分配）。

1. KMDF 设备承载，WPP 记录每一次调度决策（可回放）；
2. `IoGetDeviceObjectPointer` 拿到处理器/性能设备，读取负载信息；
3. `ZwPowerInformation` 取当前电源状态（与 acpipagr、intelpmax 同一路径——**电源信息走 Zw 层是近期 Windows 组件的共同选择**）；
4. 用 WMI 暴露策略与统计；
5. `MmGetSystemRoutineAddress` 处理跨版本差异。

## 4. 已知缺口

- 调度策略本体（优先级映射、核亲和性规则）
- 负载取样来源（性能计数器 vs 处理器设备）
- WMI 类与属性
- `MmGetSystemRoutineAddress` 解析目标
- WPP 控制 GUID

## 5. 重写状态

已落地 `src/amdwps/amdwps.c`：KMDF 形态骨架（不透明句柄）+ `IoGetDeviceObjectPointer` 取目标 +
`ZwPowerInformation` 查询 + WPP 生命周期 + WMI 注册；编译检查通过，0 警告。