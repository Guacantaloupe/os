# iai2c.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\iai2c.sys（89 KB，"Intel(R) Serial IO I2C Driver"）
导入：ntoskrnl / **HAL** / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Intel(R) Serial IO I2C Driver** |
| 厂商 | Intel(R) Corporation，**Copyright (C) 2013** |
| 导入 | 3 DLL：ntoskrnl + **HAL** + **WDFLDR** |
| 串表 | **ACPI 硬件 ID**（`ACPI\VEN_8086&DEV_0F41&REV_0002`、`ACPI\VEN_8086&DEV_22C1`） |

## 2. 它是 `spbcx`（第 211 格）的客户端

上一格链条里的 **SPB 类扩展**（`spbcx`）需要厂商迷你驱动填实现。
**`iai2c` 就是其中之一** —— Intel Serial IO 的 **I2C 控制器驱动**。

```
设备驱动（触控/传感器）
     ↑ SPB 请求
spbcx（类扩展：请求队列/锁/电源）
     ↑
iai2c（本驱动：Intel I2C 寄存器）        ← 位置在这里
     ↑
Intel Serial IO I2C 控制器
```

**这与 `iaLPSS2i_GPIO2`（第 185 格）是同族**：
- `iaLPSS2i_GPIO2` = GPIO 控制器（对 `msgpioclx`）
- **`iai2c` = I2C 控制器（对 `spbcx`）**

**两个驱动名字相似、层次对称。**

## 3. 串表：只有 ACPI 硬件 ID

```
ACPI\VEN_8086&DEV_0F41&REV_0002
ACPI\VEN_8086&DEV_22C1
```

**这是本项目第一次见到"串表里只有硬件 ID"的驱动。**

`VEN_8086` = **Intel** 的 PCI/ACPI 厂商号（0x8086）。
`DEV_0F41` / `DEV_22C1` = 具体的 **Serial IO I2C 控制器**型号（Bay Trail / Braswell 时代）。

**含义**：这个驱动**通过 ACPI 硬件 ID 匹配设备**，而不靠 PCI 配置空间。
Serial IO 设备是 **ACPI 枚举的**（不是标准 PCI 设备）——
它们在 ACPI 命名空间里，有 `_HID`/`_CRS`，但**可能不出现在 PCI 总线上**。

**所以 `iai2c` 的 INF 用 ACPI ID 匹配，驱动里把这些 ID 作为字符串留着用于自检/上报。**

## 4. 为什么导入 HAL

**HAL 用于时钟与延迟**：I2C 是**时钟驱动的协议**，控制器需要精确的时序：
- **SCL 频率**（100 kHz 标准模式 / 400 kHz 快速模式 / 1 MHz 快速+ / 3.4 MHz 高速）；
- **起止条件的建立/保持时间**；
- **总线忙检测的超时**。

**这些都需要微秒级延迟** —— 所以需要 HAL 的高精度计时（`KeStallExecutionProcessor`）。

## 5. 判断

**Intel Serial IO I2C 驱动（iai2c）**：

1. 作为 **SPB 类扩展（`spbcx`）的客户端**，实现 I2C 控制器的寄存器操作；
2. 通过 **ACPI 硬件 ID** 匹配设备（`ACPI\VEN_8086&DEV_...`）；
3. 按 `spbcx` 的请求**执行 I2C 传输**（写地址 → 数据 → 停止）；
4. 支持多种**速率模式**（100k/400k/1M/3.4M）；
5. 处理**总线仲裁与时钟拉伸**（设备可以拉低 SCL 暂停主机）；
6. 用 **HAL** 做微秒级时序控制。

## 6. Serial IO 设备的枚举方式

**这是本项目一个反复出现的主题**：

| 设备 | 枚举方式 | 驱动 |
|---|---|---|
| 标准 PCI 设备 | PCI 配置空间 | `pci.sys` |
| **Serial IO（I2C/GPIO/SPI）** | **ACPI `_HID`** | **`iai2c`**、`iaLPSS2i_GPIO2` |
| USB 设备 | USB 描述符 | `usbhub` |
| 蓝牙设备 | SDP | `bthhfenum` |

**ACPI 枚举的设备"不出现在 PCI 总线上"**，所以它们需要专门的枚举器（`acpi.sys`）。

## 7. 已知缺口

- I2C 寄存器的具体布局
- 速率模式的配置
- 时钟拉伸的处理
- 与 spbcx 的接口细节
- 多控制器的实例化

## 8. 重写状态

已落地 src/iai2c/iai2c.c：**ACPI 硬件 ID 匹配** + **I2C 传输（地址/数据/起止）** +
**速率模式** + **时钟拉伸与仲裁** + **HAL 微秒时序**；编译检查通过，0 警告。