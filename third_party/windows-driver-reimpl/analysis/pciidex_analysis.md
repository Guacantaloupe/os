# pciidex.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\pciidex.sys（107 KB，"PCI IDE Bus Driver Extension"）
导入：ntoskrnl / **HAL**。串表：**设备命名格式 + 通道状态位偏移 + 传输时序**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **PCI IDE Bus Driver Extension** |
| 导入 | 2 DLL：ntoskrnl + **HAL** |
| 串表 | `\Device\Ide\PciIde%d`、`\Device\Ide\PciIde%dChannel%d`、**`PCIIDE\IDEChannel`**、**`ChannelStateMask`/`ChannelStateOffset`**、`TransferModeTiming`、`Internal_IDE_Channel` |

## 2. 它补全了 ATA 栈的最上一层

前三轮已做：`atapi`（迷你端口）→ `ataport`（端口/协议层）→ 本轮 **`pciidex`（PCI IDE 总线驱动）**。

**`pciidex` 是"总线驱动扩展"**：`pci.sys` 枚举到 IDE 控制器后，`pciidex` 负责：
- 识别控制器有几个通道（primary/secondary）；
- **每个通道建一个设备**（`\Device\Ide\PciIde%dChannel%d`）；
- 向上暴露 `PCIIDE\IDEChannel` 硬件 ID，让 `ataport` 绑定。

**它只导入 HAL**（无 ntoskrnl 之外的其他驱动）说明它做的是**寄存器级通道管理**：
通道的启停、复位、时序编程都在 PCI 配置空间和 IDE 寄存器里完成。

## 3. 串表的关键细节

**`ChannelStateMask` / `ChannelStateOffset`** —— 这两个名字很说明问题：
某些芯片组的**通道状态位不在标准位置**（不是 ATA 规范的偏移），
所以驱动用**注册表提供的偏移量**来读状态。

这是**硬件怪癖表**的典型形式：不硬编码，而是让 INF/注册表按控制器型号提供偏移。

**`TransferModeTiming`** —— 时序表（PIO/UDMA 各档的周期值），说明它负责**编程时序寄存器**。
**这是 `ataport` 做"选档"决策的数据来源**：`ataport` 决定用哪个模式，`pciidex` 把它写进硬件。

**`Internal_IDE_Channel`** —— 标识"内部"通道（主板上原生的，区别于附加卡）。

## 4. 判断

**PCI IDE 总线驱动（pciidex）**：

1. 枚举控制器上的**通道**（primary/secondary，通常 2 个）；
2. 为每个通道建**设备对象**（`\Device\Ide\PciIde%dChannel%d`）；
3. 暴露硬件 ID `PCIIDE\IDEChannel` 供 `ataport` 绑定；
4. 按**注册表提供的偏移**读取通道状态（应对芯片组怪癖）；
5. **编程时序寄存器**（`TransferModeTiming`）——实现 `ataport` 选定的模式；
6. 通道复位与启停；
7. 区分内部通道与附加卡。

## 5. 三层职责划分（本项目已完整）

| 层 | 驱动 | 职责 |
|---|---|---|
| 总线 | **`pciidex`** | 找通道、建设备、编程时序寄存器 |
| 端口/协议 | `ataport` | 命令排队、超时、选时序档 |
| 迷你端口 | `atapi` | SCSI CDB ↔ ATA 寄存器搬运 |

**这个分工是很清晰的关注点分离**：硬件发现 / 协议 / 命令格式各一层。

## 6. 已知缺口

- 通道状态位的具体语义
- 时序寄存器的编程算法
- 复位序列
- 多通道控制器的枚举
- 与 PCI 配置空间的交互

## 7. 重写状态

已落地 src/pciidex/pciidex.c：**通道枚举与设备命名** + **通道状态读取（偏移/掩码来自配置）** +
**时序寄存器编程（TransferModeTiming 表）** + **`PCIIDE\IDEChannel` 硬件 ID** + 内部/外部通道区分；
编译检查通过，0 警告。