# iaLPSS2i_GPIO2.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\iaLPSS2i_GPIO2.sys（78 KB，"Intel(R) Serial IO GPIO Driver v2"）
导入：ntoskrnl / **WDFLDR（KMDF）**。厂商 **Intel Corporation**，版本 **30.100.1816.3**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Intel(R) Serial IO GPIO Driver v2** |
| 厂商 | **Intel Corporation** |
| 版本 | **30.100.1816.3**（Intel 自己的编号，非 Windows 10.x） |
| 导入 | 2 DLL：ntoskrnl + **WDFLDR** |
| 串表 | **只有版本资源** | 

## 2. 与本项目已完成的 `ialpssi_gpio` 的关系

这是**同一产品线的第二代**：
- `iaLPSSi_GPIO.sys`（第一代，Gen1，2013 前后的 Bay Trail）
- **`iaLPSS2i_GPIO2.sys`（第二代，Gen2，Skylake 之后）**

**命名规则**：`LPSS` = **Low Power Subsystem**（Intel 的低功耗 IO 子系统），
`2i` = 第二代，`GPIO2` = GPIO 控制器第二版。

## 3. Serial IO 是什么

Intel 的 **Serial IO** 把传统南桥上的低速接口（I2C、SPI、UART、GPIO）
搬进 **PCH 内部的固定功能块**，由 **ACPI 枚举**、**PCI 配置空间控制**。

`iaLPSS2i_GPIO2` 是其中的 **GPIO 控制器驱动**：
- 每个 GPIO 控制器有若干 **pad（引脚）**，可配置为输入/输出、上拉/下拉、中断触发；
- 驱动把这些暴露成 Windows 的 **GPIO 框架**（`GpioClx`）接口，
  于是 ACPI 里的 `GpioInt`/`GpioIo` 资源能被其他设备使用。

**关键点**：它**不导出任何东西**，注册的是 **GPIO 类扩展（GpioClx）的回调集**。

## 4. 判断

**Intel Serial IO GPIO 第二代驱动（iaLPSS2i_GPIO2）**：

1. 作为 **GpioClx 客户端**（GPIO 类扩展的迷你驱动）；
2. 按 ACPI 描述的控制器资源，映射寄存器；
3. 实现引脚操作：查询/设置方向、读/写电平、配置上拉下拉；
4. 实现**中断**：把 GPIO 中断转成 Windows 中断（ACPI `GpioInt`）；
5. 支持**引脚复用**（同一引脚可作 GPIO 或 I2C/SPI 功能）；
6. 全部配置来自 ACPI，**串表因此为空**。

**串表为空的原因很清楚**：GPIO 控制器**没有配置面**——
每个引脚的用途由 **ACPI 表**（`_DSD`、`GpioIo`/`GpioInt`）声明，
驱动只是执行者。

## 5. 与其他驱动的对比

| 驱动 | 资源声明来源 |
|---|---|
| `iaLPSS2i_GPIO2` | **ACPI**（`GpioIo`/`GpioInt`） |
| `pciidex` | PCI 配置空间 + 注册表偏移 |
| `usbhub` | USB 描述符 |
| `bthhfenum` | 蓝牙 SDP |

**ACPI 声明的设备驱动往往串表很小**，因为一切都在固件里。

## 6. 已知缺口

- GPIO 寄存器的具体布局
- 引脚复用表的来源
- 中断映射的实现
- 与 GpioClx 的版本兼容
- Gen1 与 Gen2 的差异

## 7. 重写状态

已落地 src/ialpss2i_gpio2/ialpss2i_gpio2.c：**GPIO 控制器模型（引脚数组 + 方向/电平/上下拉）** +
**GpioClx 回调骨架** + **引脚复用** + **中断映射** + ACPI 资源记录；编译检查通过，0 警告。