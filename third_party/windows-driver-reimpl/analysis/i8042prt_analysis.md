# i8042prt.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\i8042prt.sys（152 KB，"i8042 Port Driver"）
导入：ntoskrnl / **HAL** / **WMILIB** / WppRecorder。

## 1. 形态：**PC 架构里最古老的驱动之一**

| 证据 | 实测 |
|---|---|
| FileDescription | **i8042 Port Driver** |
| 导入 | 4 DLL：ntoskrnl + **HAL** + WMILIB + WppRecorder |
| 串表 | **`ResendIterations`/`PollingIterations`/`PollingTerationsMaximum`**、**`BreakOnSysRq`**、**`Headless`**、`ReportResetErrors` |

## 2. i8042 是什么：**1981 年的键盘控制器**

**Intel 8042** 是 **IBM PC/AT（1984）** 上的**键盘控制器**（一个 8 位单片机）。

**它管两件事**：
- **PS/2 键盘**（端口 0x60/0x64）；
- **PS/2 鼠标**（通过键盘控制器的"辅助端口"）。

**为什么 2024 年还在**：
**即使笔记本内置键盘走 USB，固件仍然模拟一个 i8042** ——
**因为 BIOS/Setup 需要它**（Setup 界面里没有 USB 驱动，只能用 PS/2）。

**所以 `i8042prt` 是"为固件兼容而永存"的驱动** ——
**这是本项目见到的最极端的硬件长寿案例**（比 `serial.sys` 的 16550 更老）。

## 3. 串表里的参数揭示了 i8042 的**不可靠性**

| 串 | 含义 |
|---|---|
| **`ResendIterations`** | **重发次数**（设备说"重发"时试几次） |
| **`PollingIterations`** | **轮询次数** |
| **`PollingTerationsMaximum`** | **轮询次数上限**（注意微软把 `Iterations` 拼成了 **`Terations`**） |
| **`ReportResetErrors`** | **报告复位错误** |
| **`Headless`** | **无头模式**（没有键盘/显示器） |

### 三个"重试"参数说明了什么

**i8042 协议极不可靠**：
1. **设备可能回 `0xFE`（Resend）** —— 要求主机重发命令；
2. **命令可能被丢弃**（控制器忙）；
3. **响应可能超时**。

**所以驱动必须**：
- **重发**（`ResendIterations`）；
- **轮询**（等设备就绪，`PollingIterations`）；
- **超时后放弃**（`PollingTerationsMaximum`）。

**这是本项目见过的最"防御性"的驱动之一** ——
**因为它在与一个 40 年前的协议打交道，而那个协议没有任何可靠性保证。**

### `PollingTerationsMaximum` 里的拼写错误是证据

**微软把 `Iterations` 拼成了 `Terations`** ——
**这个拼写错误在注册表键名里，所以永远不能修**（修了就破坏兼容）。

**这是"错误一旦成为接口就无法修正"的教科书案例** ——
与 `cad` 的 `Arbiration`（249 格）同类。

**本项目现在有两处微软自己的拼写错误，且都保留着。**

## 4. `BreakOnSysRq` 这条串指向一个经典功能

**SysRq（System Request）** 是 PC 键盘上的一个键 ——
**它与 `Alt` 组合会触发"安全注意序列"（SAS：`Ctrl+Alt+Del`）的祖先。**

**`BreakOnSysRq`** 让 SysRq **产生一个断点** ——
**这是给内核调试器用的**（远程调试时按 SysRq 可以让目标机停下来）。

**这是 1980 年代调试技术的遗留** ——
**今天用 WinDbg 的人很少知道 SysRq 还在工作。**

## 5. `Headless` 模式

**"无头"** = **没有键盘/鼠标/显示器**（服务器）。

**为什么要驱动知道**：
**如果无头，驱动不必等待键盘响应**（否则启动会因超时而变慢）。

**这是"部署形态影响驱动行为"的例子** ——
**与 `nvmedisk` 的 `RootPartitionMountable`、`uaspstor` 的 `PortableOperatingSystem` 同族：
驱动要知道自己处在什么场景。**

## 6. 判断

**i8042 端口驱动（i8042prt）**：

1. 驱动 **8042 键盘控制器**（端口 0x60 数据 / 0x64 命令/状态）；
2. 管理 **PS/2 键盘与鼠标**（两个逻辑设备，一个控制器）；
3. 处理 **`0xFE` 重发**与轮询超时；
4. 支持 **SysRq 断点**（`BreakOnSysRq`）；
5. 支持**无头模式**（`Headless`）；
6. 处理**控制器复位**（并报告错误，`ReportResetErrors`）；
7. 经 **`WMILIB`** 提供 WMI 接口。

## 7. 一个"共享控制器"的架构问题

**一个 i8042 控制器管两个设备**（键盘 + 鼠标）——
**而它们的数据都从同一个端口 0x60 读。**

**所以驱动必须**：
- **区分数据来自哪个设备**（状态寄存器的 bit 5 表示"来自辅助端口"）；
- **串行化访问**（同一时刻只能有一个命令在途）；
- **处理"数据属于谁"的路由**。

**这与本项目 `ataport` 的"主/从"串行化是同一类问题** ——
**共享的总线/控制器必须有序访问。**

## 8. 已知缺口

- 8042 命令集的完整实现
- PS/2 协议（扫描码集）
- 与 `kbdclass`/`mouclass` 的接口
- 复位时序
- 无头模式的判定

## 9. 重写状态

已落地 src/i8042prt/i8042prt.c：**8042 命令/数据端口** + **键盘与鼠标路由** +
**重发与轮询上限** + **SysRq 断点** + **无头模式** + 复位错误报告；编译检查通过，0 警告。