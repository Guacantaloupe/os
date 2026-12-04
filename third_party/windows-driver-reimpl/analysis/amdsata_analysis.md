# amdsata.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\amdsata.sys（82 KB，"AHCI 1.3 Device Driver"）
导入：**storport.sys** / ntoskrnl。厂商 **Advanced Micro Devices**，版本 **1.1.3.277**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **AHCI 1.3 Device Driver** |
| 厂商 | **Advanced Micro Devices**（AMD） |
| 版本 | **1.1.3.277 (NT.150223-1854)** —— 厂商版本，且带 **NT 构建标记**（2015-02-23） |
| 导入 | 2 DLL：**storport** + ntoskrnl |
| 串表 | **只有版本资源** |

## 2. AHCI 是什么

**AHCI（Advanced Host Controller Interface）** 是 Intel 制定的标准接口，
让操作系统通过**内存映射寄存器**控制 SATA 控制器（不再用 ATA 的端口 I/O）。

**关键结构**：
- **HBA（Host Bus Adapter）**：控制器本身，一组 MMIO 寄存器；
- **端口（Port）**：最多 32 个，每个接一个设备；
- **命令列表（Command List）**：内存里的命令头数组，每头指向一个 **CFIS**（Command FIS）；
- **Command Table**：每个命令的实际数据（PRDT 描述数据缓冲）；
- **FIS（Frame Information Structure）**：与设备交换的帧（命令/数据/状态）。

**AHCI 的本质是"用 DMA + 共享内存取代 PIO + 端口 I/O"** ——
命令在内存里构造好，写一个寄存器通知硬件去取。

## 3. 与 atapi/ataport 的对比

本项目已做旧的 **ATA 路径**（`pciidex` → `ataport` → `atapi`，端口 I/O + PIO/DMA）。
`amdsata` 是**新一代**：StorPort 迷你端口 + AHCI（纯 MMIO + DMA）。

| | 旧 ATA 栈 | **AHCI** |
|---|---|---|
| 寄存器 | **端口 I/O**（HAL `READ_PORT_*`） | **内存映射**（MMIO） |
| 命令传递 | 写命令寄存器 + PIO 搬 CDB | **内存中的命令列表** |
| 端口驱动 | `ataport` | **`storport`** |

**这是十年架构演进的缩影**：同一个物理接口（SATA），从端口 I/O 迁移到 MMIO+DMA。

## 4. 判断

**AMD AHCI 迷你端口（amdsata）**：

1. 作为 **StorPort 迷你端口**，实现 `HwInitialize`/`HwStartIo`/`HwInterrupt`；
2. 映射 HBA 的 MMIO 寄存器；
3. 为每个端口维护**命令列表 + Command Table**；
4. 把 SRB 转成 **CFIS**，写进 Command Table，然后**通知硬件**（写 `PxCI` 寄存器）；
5. 处理**完成中断**（读 `PxIS` 状态位，区分 DMA Setup FIS / PIO Setup FIS / D2H Register FIS）；
6. 支持 **NCQ（Native Command Queuing）**：多个命令同时在途，由硬件重排序；
7. AMD 特有的寄存器差异（GAP）。

## 5. 为什么串表是空的

**AHCI 是标准**：端口数、能力位都从 **HBA 的 CAP 寄存器**读，
设备类型从 **IDENTIFY** 数据读。**驱动没有可配置项** —— 一切由硬件自描述。

这与 `percsas3i`/`megasas2i`（同样空串表）一致：**纯迷你端口的共同特征**。

## 6. 已知缺口

- AMD 特有的寄存器/工作区差异
- NCQ 的队列深度与 FIS 构造
- 热插拔处理
- 电源管理（AHCI 的 partial/slumber 状态）
- 与 `storport` 的具体接口版本

## 7. 重写状态

已落地 src/amdsata/amdsata.c：**HBA 寄存器模型（CAP/GHC/IS）** + **端口模型（命令列表 + Command Table）** +
**CFIS 构造与提交（PxCI）** + **完成中断处理（FIS 类型分派）** + **NCQ 队列**；编译检查通过，0 警告。