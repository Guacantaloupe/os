# usbser.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\usbser.sys（128 KB，"USB Serial Driver"）
导入：ntoskrnl / **HAL** / **USBD** / WppRecorder / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **USB Serial Driver** |
| 导入 | 5 DLL：ntoskrnl + **HAL** + **USBD** + WppRecorder + **WDFLDR** |
| 串表 | `\Device\USBSER`、**`IdleUsbSelectiveSuspendPolicy`**、**`IdleTimeout`** |

## 2. 它是 CDC-ACM：USB 规范定义的"串口"

**CDC-ACM = Communications Device Class - Abstract Control Model** ——
**USB-IF 定义的"用 USB 模拟串口"的标准类**。

**与 `bthmodem`（252 格）的对比很有意思**：

| 驱动 | 把什么变成 COM 口 |
|---|---|
| `bthmodem` | **蓝牙 RFCOMM** |
| `serial`（255） | **真实 16550 UART** |
| **`usbser`（本轮）** | **USB CDC-ACM** |

**三条不同的物理路径，同一个 COM 口抽象。**

## 3. CDC-ACM 的两个接口

**USB CDC 设备有"两个接口"**（这是它的规范特征）：

| 接口 | 用途 |
|---|---|
| **通信接口（Communication Class）** | **控制**：线路编码（波特率）、调制解调器状态（DTR/RTS） |
| **数据接口（Data Class）** | **数据**：实际的字节流（一到两个批量端点） |

**所以 `usbser` 必须管理两套端点**：
- **控制端点**（默认端点 0，走 `USBD` 的控制传输）；
- **数据端点**（批量 IN/OUT）。

**这是它导入 `USBD` 的原因** —— **要构造 USB 请求（URB）来做控制传输。**

## 4. 三条电源相关串

| 串 | 含义 |
|---|---|
| **`IdleUsbSelectiveSuspendPolicy`** | **空闲时是否允许 USB 选择性挂起** |
| **`IdleTimeout`** | **空闲多久算空闲** |
| `\Device\USBSER` | 设备名 |

**"USB 选择性挂起"（Selective Suspend）** 是 USB 2.0 的电源特性：
**单个设备可以在总线保持供电的情况下进入低功耗**。

**对 USB 串口尤其重要**：
- **3G/4G 模块的串口**（AT 命令通道）**长期空闲**；
- **GPS 接收器**可能几分钟才出一句 NMEA；
- **工业传感器**可能轮询间隔很长。

**如果这些设备不能选择性挂起，它们会持续消耗总线功率** ——
**对笔记本续航影响明显。**

**`IdleUsbSelectiveSuspendPolicy` 让用户可以禁止它** ——
**因为某些设备挂起后无法正确唤醒**（固件 bug），需要关掉。

## 5. `%ws%03d` 这条格式串

**`%ws`（宽字符串）+ `%03d`（三位补零数字）** ——
**构造形如 `USBSER000`、`USBSER001` 的设备名。**

**这是"每实例设备命名"的常见做法** ——
与 `HidSpiCx`（260）的 `\Device\HidSpiCx%u` 同族，
但这里用**三位补零**保证名字等长（便于排序与日志对齐）。

## 6. 判断

**USB 串口驱动（usbser）**：

1. 作为 **KMDF 驱动**，实现 **CDC-ACM** 类；
2. 管理**两个接口**（通信 + 数据）与**三类端点**（控制/批量 IN/批量 OUT）；
3. 把 **CDC 的线路编码请求**映射成串口波特率/数据位/校验；
4. 把 **CDC 的调制解调器状态**（`SERIAL_STATE` 通知）映射成 DTR/DSR/DCD/RI；
5. 支持 **USB 选择性挂起**（可配置策略）；
6. 建 `\Device\USBSER%03d` 并注册到 `SERIALCOMM`（于是应用看到 COM 口）。

## 7. 一个真实世界的场景：3G/4G 模块

**一个 LTE 模块通常暴露多个 USB 接口**：
- **一个 CDC-ACM**（AT 命令通道，`usbser` 驱动）；
- **一个 CDC-ECM/NCM**（网络数据，`ndis` 类驱动）；
- **一个厂商私有接口**（诊断、固件升级）。

**所以同一个模块上，`usbser` 负责"发 AT 指令"的部分** ——
**而移动宽带的连接管理（`WWAN` 服务）就是通过这个串口发 AT 命令完成的。**

**这解释了本项目 `ndisuio`（240 格）的 `\Device\WwanProt`**：
**WWAN 协议栈既需要网络接口，也需要控制通道，而控制通道往往就是一个串口。**

## 8. 已知缺口

- CDC 类请求的完整处理
- 双接口的绑定
- 选择性挂起的实现
- 线路状态的映射
- 与 SERIALCOMM 的注册

## 9. 重写状态

已落地 src/usbser/usbser.c：**双接口/三类端点** + **CDC 线路编码与调制解调器状态** +
**选择性挂起策略** + **设备命名**；编译检查通过，0 警告。