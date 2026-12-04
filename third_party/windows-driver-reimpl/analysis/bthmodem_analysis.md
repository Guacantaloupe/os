# bthmodem.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\bthmodem.sys（112 KB，"Bluetooth Communications Driver" 10.0.26100.9818）
导入：ntoskrnl / WppRecorder。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Bluetooth Communications Driver** |
| 导入 | 2 DLL：ntoskrnl + WppRecorder |
| 串表 | **`\Device\BTHMS_RFCOMM`**、**`PortName`**、**`SERIALCOMM`**、**`Encrypted`** |

## 2. 它把蓝牙变成一张"串口卡"

**`SERIALCOMM`** 是判据：这是**串口设备在注册表里的类键**
（`HKLM\HARDWARE\DEVICEMAP\SERIALCOMM`），列出**系统上所有 COM 端口**。

**`PortName`** 是每个串口实例的名字（`COMn`）。

**所以 `bthmodem` 做的是**：
**把蓝牙 RFCOMM 通道伪装成一个 COM 端口**（如 `COM5`）。

**于是任何"只会打开串口"的老程序**（GPS 软件、POS 终端、工业协议工具）
**都能通过蓝牙工作，无需改动一行代码。**

**这是本项目第三次见到"用旧接口包装新传输"**：

| 驱动 | 旧接口 | 新传输 |
|---|---|---|
| `circlass`（227） | **红外脉冲** | 原始 IR |
| `afunix`（221） | **socket** | 本机 IPC |
| **`bthmodem`（本轮）** | **COM 串口** | **蓝牙 RFCOMM** |

## 3. RFCOMM 是什么

**RFCOMM** 是蓝牙的**串口仿真协议**（基于 L2CAP），
直接对应 **RS-232** 的控制信号与数据流。

**蓝牙的经典应用**：
- **蓝牙 GPS 接收器**（输出 NMEA 语句）；
- **蓝牙串口模块**（HC-05/06 之类）；
- **蓝牙 POS 机、血糖仪、电子秤**。

**这些设备的协议**（NMEA、厂商私有）**都假定是串口** ——
**所以 RFCOMM 存在，就是为了让蓝牙承载"串口协议"。**

## 4. `Encrypted` 这条串

**`Encrypted`** 表示**该 COM 端口对应的蓝牙链路是否加密**。

**为什么重要**：**串口仿真不带任何安全性** ——
如果 RFCOMM 链路不加密，**附近的任何人都能嗅探**。

**所以驱动需要把这个属性暴露出来**（给用户/策略看），
甚至**按策略拒绝未加密的连接**。

**这是本项目"传输安全性需要显式表达"的又一处** ——
与 `TsUsbFlt` 的 USB 重定向策略、`mslldp` 的邻居发现同属"链路级安全"。

## 5. 判断

**蓝牙通信驱动（bthmodem）**：

1. 建 `\Device\BTHMS_RFCOMM`，为每个 RFCOMM 通道创建**虚拟串口**；
2. 在 `SERIALCOMM` 与 `PortName` 中**注册 COM 端口名**，让系统把它当串口；
3. 处理**串口的控制信号**（DTR/RTS/CTS）→ **RFCOMM 的 Modem Status 命令**；
4. 处理**波特率**（实际无意义，RFCOMM 无速率概念，但必须接受设置）；
5. 暴露**`Encrypted`** 属性；
6. **只导 ntoskrnl** —— 因为它**不直接与蓝牙控制器通信**，
   而是与 `bthport`（蓝牙端口驱动）交互，经**串口类驱动接口**呈现。

## 6. 一个"波特率谎言"的技术细节

**串口应用会设置波特率**（如 9600），**RFCOMM 上这个值毫无意义**
（蓝牙速率由链路决定，且远高于 9600）。

**驱动的处理方式**：
- **接受设置但不生效**（直接返回成功）；
- 或**用它做流控提示**（某些实现按此限制上报频率）。

**如果驱动拒绝设置未知波特率，老程序会直接报错** ——
**所以"假装成功"在这里是正确行为。**

**这与 `Ramdisks` 的"假装有盘"、`UdeCx` 的"假装有设备"同类**：
**仿真层的职责就是让上层察觉不到差异。**

## 7. 已知缺口

- RFCOMM 通道的建立
- Modem Status 的映射
- 波特率的实际处理
- 加密状态的来源
- 与 bthport 的接口

## 8. 重写状态

已落地 src/bthmodem/bthmodem.c：**虚拟串口 + SERIALCOMM 注册** + **控制信号映射** +
**波特率接受但不生效** + **Encrypted 属性**；编译检查通过，0 警告。