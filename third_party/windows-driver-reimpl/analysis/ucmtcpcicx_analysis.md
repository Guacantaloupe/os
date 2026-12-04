# UcmTcpciCx.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ucmtcpcicx.sys（216 KB，"UCM-TCPCI KMDF Class Extension"）
导入：ntoskrnl / **WDFLDR（KMDF）** / WppRecorder。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **UCM-TCPCI KMDF Class Extension** |
| 导入 | 3 DLL：ntoskrnl + **WDFLDR** + WppRecorder |
| 串表 | `\Device\UcmTcpciCx%u`、**`Config->Capabilities`**、**`Config->Identification`**、**`HardwareRequestQueue`** |

## 2. 它是 UCM 家族的**第三条分支**

本项目已做：
```
UcmCx           ← 连接器抽象（第 194 格）
   ├─ UcmUcsiCx        ← UCSI 协议（第 193 格，经 ACPI/EC）
   └─ UcmTcpciCx       ← 本驱动：TCPCI 协议（经 I2C 直连控制器）
```

**UCSI 与 TCPCI 是两条互补的路径**：

| | UCSI | **TCPCI** |
|---|---|---|
| 通道 | **ACPI/EC**（嵌入式控制器） | **I2C**（直连 Type-C 端口控制器） |
| 典型平台 | **笔记本/平板**（EC 存在） | **服务器/无 EC 设备**、SoC 直连 |
| 命令语义 | UCSI 命令集 | **TCPCI 寄存器** |

## 3. TCPCI 是什么

**TCPCI = Type-C Port Controller Interface**（USB Type-C 规范的一部分）。

**Type-C 端口控制器（TCPC）** 是一个**小芯片**，负责 CC 引脚上的物理层：
检测插入、判断朝向、协商供电（USB PD 消息收发）。
**TCPCI 定义了软件如何通过 I2C 读写这个芯片的寄存器**。

**所以 `ucmtcpcicx` 是"寄存器到连接器状态机"的翻译层**：
- 读 TCPC 的状态寄存器 → 得到"插入了什么、朝向如何"；
- 写 TCPC 的命令寄存器 → 要求它发 PD 消息、改变角色。

## 4. 串表解读

| 串 | 含义 |
|---|---|
| `\Device\UcmTcpciCx%u` | 每控制器一个设备 |
| **`Config->Capabilities`** | **能力配置**：TCPC 支持哪些特性（PD 版本、角色、VCONN 等） |
| **`Config->Identification`** | **身份配置**：厂商 ID/设备 ID/版本（读 `VID`/`PID`/`DID` 寄存器） |
| **`HardwareRequestQueue`** | **硬件请求队列**：寄存器操作要排队（I2C 是串行总线） |

**`HardwareRequestQueue` 这个名字点出了一个关键约束**：I2C 是**共享串行总线**，
多个 TCPC 可能挂在同一条 I2C 上，所以**寄存器访问必须排队**，不能并发。

## 5. 判断

**TCPCI 类扩展（UcmTcpciCx）**：

1. 为每个 TCPC 建一个设备（`\Device\UcmTcpciCx%u`）；
2. 通过 **I2C** 读写 TCPC 寄存器；
3. 维护**硬件请求队列**（I2C 串行化）；
4. 把 TCPC 的**状态寄存器**翻译成 UCM 的连接器状态（插入/朝向/供电/数据角色）；
5. 把 UCM 的角色切换请求翻译成 **TCPC 命令寄存器写**；
6. 处理 **USB PD 消息收发**（TCPC 负责物理层，驱动负责帧内容）；
7. 通过 `Config->Identification` 识别 TCPC 型号，`Config->Capabilities` 适配其能力。

## 6. UCM 家族的完整图景

```
UcmCx（连接器抽象、角色策略）
   ├─ UcmUcsiCx → ucmucsiacpiclient → ACPI/EC → 固件
   └─ UcmTcpciCx → I2C → TCPC 芯片 → CC 引脚物理层
```

**两条路径殊途同归**：都最终控制 CC 引脚上的 Type-C 行为，
区别只在**中间用什么通道**（EC 还是直连芯片）。

**这解释了为什么 UcmCx 是独立一层**：它上面的接口与下面走 UCSI 还是 TCPCI 无关。

## 7. 已知缺口

- TCPCI 寄存器的具体布局
- PD 消息的封装
- 队列的串行化实现
- VCONN 供电控制
- 与 I2C 总线驱动的接口

## 8. 重写状态

已落地 src/ucmtcpcicx/ucmtcpcicx.c：**TCPC 设备模型（能力/身份）** + **I2C 寄存器访问队列** +
**状态翻译（寄存器 → 连接器状态）** + **命令翻译（角色切换 → 寄存器写）** + PD 消息框架；
编译检查通过，0 警告。