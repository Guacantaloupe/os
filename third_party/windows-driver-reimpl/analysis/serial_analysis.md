# serial.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\serial.sys（120 KB，"Serial Device Driver"）
导入：ntoskrnl / **HAL** / **WMILIB**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Serial Device Driver** |
| 导入 | 3 DLL：ntoskrnl + **HAL** + **WMILIB** |
| 串表 | **`*PNP0501`/`*PNP0502`**、**`MultiportDevice`**、**`ForceFifoEnable`**、**`RxFIFO`/`TxFIFO`**、`SerialRelinquishPowerPolicy` |

## 2. 它与上一格 `SerCx` 是**同一问题的两代答案**

**这是本轮最重要的对照**：

| 驱动 | 世代 | 形态 |
|---|---|---|
| **`serial.sys`（本轮）** | **旧（NT 时代）** | **传统 WDM 全功能驱动** |
| `SerCx`（254） | **新（Win8+）** | **KMDF 类扩展 + 客户端** |

**`serial.sys` 自己实现全部串口语义**（超时、流控、队列），
**`SerCx` 把这些抽到类扩展**，让多个控制器驱动共享。

**两者共存**：`serial.sys` 用于**标准 16550 UART**，
`SerCx` 用于**现代 SoC 的定制 UART**（如 Intel LPSS、高通 QUP）。

**这是本项目第二次见到「旧驱动被新框架包裹而非取代」**（第一次：`UrsCx` 被 `UcmCx` 驱动）。

## 3. `*PNP0501` / `*PNP0502` —— 标准 UART 的 ACPI ID

| ID | 含义 |
|---|---|
| **`PNP0501`** | **16550 兼容 UART**（标准串口） |
| **`PNP0502`** | **16550 兼容 UART**（多端口变体） |

**`*` 前缀**表示**兼容 ID**（不只匹配这个精确 ID，还匹配声称兼容的设备）。

**`MultiportDevice`** 串说明它支持**多端口串口卡**（一块卡 4/8 个口）。

## 4. FIFO 相关串

| 串 | 含义 |
|---|---|
| **`ForceFifoEnable`** | **强制启用 FIFO**（即使检测说没有） |
| **`RxFIFO` / `TxFIFO`** | 收发 FIFO 的深度 |

**16550 的 FIFO 是 16 字节** —— 这是**串口性能的关键**：
**没有 FIFO 时，每个字节都要中断**；有了 FIFO，可以攒 14 字节再中断一次。

**`ForceFifoEnable` 是个逃生开关**：某些 UART 的 FIFO 检测不可靠，
**强制启用可以让它们工作得更快**（但若 FIFO 真有 bug 会丢字节）。

**这是本项目第 7 个「绕过错误检测」的开关**。

## 5. 判断

**串口设备驱动（serial.sys）**：

1. 绑定 **`*PNP0501`/`*PNP0502`**（标准 16550 UART）；
2. 用 **`HAL`** 访问端口 I/O（`READ_PORT_UCHAR` 级别，**不是 MMIO**）；
3. **自己实现**全部串口语义（超时/流控/FIFO/中断）；
4. 支持**多端口卡**（`MultiportDevice`）；
5. 处理**电源管理**（`SerialRelinquishPowerPolicy`、`EnablePowerManagement`）；
6. 经 **`WMILIB`** 提供 WMI 接口。

## 6. `SerialRelinquishPowerPolicy` 这条串的特殊性

**"让出电源策略"** —— 说明设备可以**把电源管理权交给另一个驱动/子系统**。

**为什么需要**：某些场景下（如 POS 机的串口接钱箱），
**电源策略应由应用层决定**（钱箱不能随便断电）。

**这是"策略可移交"的设计** —— 与 `battc`/`pdc` 的"策略集中"相反方向。

## 7. 一个历史观察

**`serial.sys` 是 Windows NT 3.1 就存在的驱动之一**（与 `kbdclass`、`mouclass` 同辈）。

**它能在 2024 年的 Windows 11 上继续工作**，原因是：
- **16550 UART 的寄存器接口 40 年没变**；
- **串口的语义（超时/流控）由应用定义，不由硬件定义**。

**这是"硬件接口长寿"的又一例** —— 与 `mpi3drvi` 的 Win7 DDK 横幅同族，
但更极端：**这个硬件标准比 Windows 本身还老。**

## 8. 已知缺口

- 16550 寄存器的完整操作
- 中断与 DPC 的处理
- FIFO 的深度协商
- 电源状态转换
- 多端口卡的寻址

## 9. 重写状态

已落地 src/serial/serial.c：**16550 寄存器模型** + **FIFO 与中断** + **多端口** +
**电源策略移交** + **逃生开关（ForceFifoEnable）**；编译检查通过，0 警告。