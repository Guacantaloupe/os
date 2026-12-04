# spbcx.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\spbcx.sys（131 KB，"SPB Class Extension"）
导入：ntoskrnl / **WDFLDR** / WppRecorder。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **SPB Class Extension** |
| 导入 | 3 DLL：ntoskrnl + **WDFLDR** + WppRecorder |
| 串表 | `\Device\SpbCx`、**`\Device\RESOURCE_HUB`**（+ 带尾斜杠变体）、**SDDL 含 `UD`**、**`SPBCLIENT`** |

## 2. SPB 是什么

**SPB = Simple Peripheral Bus**（简单外设总线）：**I²C、SPI、UART** 的统称。

**`spbcx` 是它们的统一类扩展** —— 与 `GpioClx` 并列，
本项目第 210 格刚做完 GPIO 类扩展，现在是它的**总线兄弟**。

```
设备驱动（传感器、触控、EEPROM…）
     ↑  SPB 请求（读/写/传输序列）
SpbCx（本驱动）        ← 类扩展：请求队列、锁、电源、目标设备管理
     ↑
厂商 SPB 控制器迷你驱动（I²C/SPI 控制器）
     ↑
硬件
```

## 3. `SPBCLIENT` 这个串

**`SPBCLIENT`** —— 这是 **SPB 客户端**的标识。
"客户端"指**挂在 SPB 总线上的设备驱动**（如触控屏驱动、传感器驱动）。

**为什么这个串会出现在类扩展里**：类扩展要给**客户端驱动**提供接口，
`SPBCLIENT` 是它用来标记/匹配这些客户端的名字。

## 4. SDDL 里又有 `UD` —— 与 GPIO 一致

```
D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;UD)
```

**`UD`（User Mode Drivers）拿完全控制。**

**这与第 156 格 `acpiex` 的 RESOURCE_HUB 授权、第 210 格 GPIO 的 `UD` 是同一套设计**：
**SPB 与 GPIO 都是"ACPI 声明的资源"，而用户态驱动（UMDF）也必须能访问它们**。

**三者构成一条完整的链**：

```
acpiex（RESOURCE_HUB，给 UD 开权限）
   ├─ msgpioclx（GPIO 类扩展，申请引脚）
   └─ spbcx（SPB 类扩展，申请总线）
```

**这是本项目最完整的一条"资源授权链"。**

## 5. 判断

**SPB 类扩展（spbcx）**：

1. 为 I²C/SPI/UART 控制器迷你驱动提供框架；
2. 从 **`\Device\RESOURCE_HUB`** 申请 ACPI 资源（与 GPIO 同路）；
3. 管理**目标设备（target device）**：SPB 上的每个设备有地址、速度、极性等参数；
4. **请求序列化**：同一总线上的多个设备不能并发——I²C 是共享总线（与 `ucmtcpcicx` 的 `HardwareRequestQueue` 同一约束）；
5. 处理**电源管理**（总线控制器可能休眠）；
6. 向 **`SPBCLIENT`** 驱动提供统一接口（读/写/传输序列/锁）。

## 6. 一个跨驱动的模式

**"共享串行总线必须串行化"在本项目出现三次**：

| 驱动 | 总线 | 机制 |
|---|---|---|
| `ucmtcpcicx` | I²C | `HardwareRequestQueue` |
| **`spbcx`** | **I²C/SPI/UART** | **请求队列** |
| `ataport` | IDE | 命令队列 + master/slave 选择 |

**这不是巧合** —— 都是"一条线，多个目标"的物理约束。

## 7. 已知缺口

- 客户端接口的定义
- 目标设备的参数结构
- 请求队列的公平性
- 电源状态转换
- 与迷你驱动的回调集

## 8. 重写状态

已落地 src/spbcx/spbcx.c：**目标设备表（地址/速度/极性）** + **请求队列串行化** +
**RESOURCE_HUB 资源申请** + **SPBCLIENT 接口** + **含 UD 的 ACL** + 电源状态；编译检查通过，0 警告。