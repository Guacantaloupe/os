# prm.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\prm.sys（69 KB，"Windows PRM Driver"）
导入：ntoskrnl / **WDFLDR（KMDF）**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Windows PRM Driver** |
| 导入 | 2 DLL：ntoskrnl + **WDFLDR**（KMDF） |
| 串表 | **`MmLoadSystemImage`/`MmUnloadSystemImage`** + **`\SystemRoot\System32\PRMModules`** + `HandlerMaxDuration` |

## 2. PRM 是什么：ACPI 的"平台运行时机制"

**PRM = Platform Runtime Mechanism**，是 **ACPI 6.4** 引入的规范。

它解决的问题：**固件（BIOS/UEFI）里有大量平台特定代码**（读温度、改电源策略、处理 SMI），
传统上只能通过 **SMI（系统管理中断）** 执行——而 SMI 是"黑盒"：**不可抢占、不可调试、可能卡住系统数毫秒**。

**PRM 的替代方案**：把平台代码编译成**普通可执行模块**（PRM Module），
由操作系统**在普通上下文里调用**，而**不是**通过 SMI。

**所以 `prm.sys` 的核心动作就是**：
- 从 ACPI 表里读到 PRM 模块的路径；
- **用 `MmLoadSystemImage` 把模块加载进内核**（这就是为什么串表里有这两个 API！）；
- 调用模块里的 handler；
- 卸载。

## 3. 串表解读

| 串 | 含义 |
|---|---|
| **`MmLoadSystemImage`/`MmUnloadSystemImage`** | **加载/卸载 PRM 模块**——PRM 模块是**独立的 PE 镜像**，不是驱动的导出函数 |
| **`\SystemRoot\System32\PRMModules`** | PRM 模块的**存放目录** |
| `...\PRMModules\Scratch` | **临时/验证区**：模块可能先放这里校验再加载 |
| **`HandlerMaxDuration`** | **handler 的最长执行时间**——超过就说明有问题（PRM 的价值就在于"有界时间"，不能像 SMI 那样卡住） |
| `TelemetryFlags` | 遥测开关 |
| `%s\%08x\%s` | 模块路径/标识格式化 |
| SDDL | 只有 SYSTEM 与 Administrators |

## 4. 判断

**平台运行时机制驱动（prm）**：

1. 从 ACPI 表读取 PRM 模块信息（GUID、路径、handler 列表）；
2. **`MmLoadSystemImage` 加载模块 PE**（从 `PRMModules` 目录）；
3. 按调用方请求**在普通内核上下文调用 handler**；
4. **测量执行时间**，超过 `HandlerMaxDuration` 视为违规；
5. 卸载模块（`MmUnloadSystemImage`）；
6. 只允许 SYSTEM/Administrators 触发（SDDL）。

## 5. 为什么这是重要的架构变化

| | SMI | PRM |
|---|---|---|
| 执行环境 | **不可见的固件上下文** | **普通内核上下文** |
| 可抢占 | 否 | 是 |
| 可调试 | 基本不可能 | 可以 |
| 时延 | **无界（可能几十毫秒）** | **有界** |
| 崩溃可见 | 系统直接挂，无转储 | 可捕获 |

**`HandlerMaxDuration` 这个参数就是整个 PRM 设计的价值观体现**：**宁可判定 handler 违规，也不允许它无限占用 CPU**。

## 6. 已知缺口

- ACPI PRM 表的结构与解析
- handler 的调用约定
- `HandlerMaxDuration` 的默认值与处置
- 模块签名的校验
- Scratch 区的用途

## 7. 重写状态

已落地 src/prm/prm.c：**PRM 模块表（GUID + 路径 + handler 列表）** + **模块加载/卸载（MmLoadSystemImage 记录）** +
**handler 调用与执行时间度量** + **超时违规判定** + 目录/ACL；编译检查通过，0 警告。