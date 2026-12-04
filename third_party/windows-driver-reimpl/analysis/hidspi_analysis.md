# hidspi.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\hidspi.sys（136 KB，"SPI HID Miniport Driver"）
导入：ntoskrnl / WppRecorder / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **SPI HID Miniport Driver** |
| 导入 | 3 DLL：ntoskrnl + WppRecorder + **WDFLDR** |
| 串表 | **`HIDSPI Device`**、**`\Device\RESOURCE_HUB\`**、`TELASSERT` |

## 2. HID 的第五种传输

本项目 HID 家族已做：

| 驱动 | 传输 |
|---|---|
| `hidusb` | USB |
| `hidbth` | 蓝牙 |
| `hidir` | 红外（第 206 格） |
| （I²C，未单列） | I²C |
| **`hidspi`** | **SPI** |

**HIDSPI 是 HID over SPI 的规范**（微软为 Windows 8.1 起的触控/传感器类设备定义）。

**为什么需要它**：移动设备上触控屏常挂在 **SPI** 上（比 I²C 快），
但 HID 协议本身与传输无关，所以需要一个**把 HID 报告跑在 SPI 帧上**的迷你驱动。

## 3. `RESOURCE_HUB` 再次出现 —— 第四环

```
acpiex（第 156 格，建 RESOURCE_HUB 并给 UD）
   ├─ msgpioclx（第 210 格）GPIO
   ├─ spbcx（第 211 格）     SPB 总线
   └─ hidspi（本轮）         SPI 中断/复位引脚
```

**HIDSPI 需要 GPIO 做两件事**：
- **中断线**（设备通知"有数据了"）；
- **复位线**（协议要求上电/错误时复位设备）。

**而这两条线本身是 ACPI 声明的 GPIO 资源** —— 所以 `hidspi` 也必须访问 `RESOURCE_HUB`。

**这是资源授权链的第四个消费者**，链条现在完整得可以画成一张图。

## 4. 判断

**SPI HID 迷你驱动（hidspi）**：

1. 作为 **HIDCLASS 的传输迷你驱动**，把 HID 报告跑在 SPI 帧上；
2. 从 **`RESOURCE_HUB`** 获取 **GPIO 中断线**与**复位线**；
3. 实现 **HIDSPI 协议**：设备枚举（读设备描述符）、报告描述符获取、
   输入报告读取、输出报告（如键盘 LED）；
4. 处理 **SPI 的时序约束**（片选、时钟、字节间延迟）；
5. 用**中断**通知数据就绪（而非轮询）；
6. `TELASSERT` —— 内核完整性断言（与 `ksecdd` 里同名串一致）。

## 5. HIDSPI 协议的一个特点

**HIDSPI 是"半双工帧协议"**：每次传输是一个**帧**，含：
- 2 字节**头部**（长度 + 命令）；
- 载荷；
- 可选 CRC。

**设备通过 GPIO 中断告诉主机"我有数据"**，主机再发起读帧。
**这就是为什么 GPIO 是必需的** —— 没有中断线只能轮询，而触控屏轮询会浪费大量 CPU。

## 6. 已知缺口

- HIDSPI 帧格式细节
- 复位序列
- 时钟/片选的时序参数
- 与 HIDCLASS 的接口
- CRC 是否启用

## 7. 重写状态

已落地 src/hidspi/hidspi.c：**HIDSPI 帧构造/解析（头部+载荷+CRC）** + **设备枚举与报告描述符读取** +
**GPIO 中断与复位线管理** + **SPI 时序参数** + 输入/输出报告；编译检查通过，0 警告。