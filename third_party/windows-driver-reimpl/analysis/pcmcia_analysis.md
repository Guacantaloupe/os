# pcmcia.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\pcmcia.sys（175 KB，"PCMCIA Bus Driver"）
导入：ntoskrnl / **HAL**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **PCMCIA Bus Driver** |
| 导入 | 2 DLL：ntoskrnl + **HAL** |
| 串表 | **`Pcmcia Arbiter`**、**`Isa`↔`Pci` 路由三件套**、**`AttributeMemory` 三项**、**`ForcePolledMode`** |

## 2. PCMCIA 是什么：**笔记本的第一种扩展槽**

**PCMCIA（1990）** ——
**Personal Computer Memory Card International Association**，
**为笔记本电脑设计的**信用卡大小的扩展卡**（"PC 卡"）。

**三代演进**：
| 代数 | 名称 | 带宽 |
|---|---|---|
| **Type I/II** | PCMCIA | 8/16 位 |
| **Type III** | PCMCIA | 16 位（更厚，可装硬盘） |
| **CardBus** | **32 位 PCI 式** | 33 MHz |

**所以 `pcmcia.sys` 同时支持**：
- **16 位的 PCMCIA**（ISA 式）；
- **32 位的 CardBus**（PCI 式）。

**这是它必须同时处理 ISA 与 PCI 两种路由的原因**（见下）。

## 3. `Pcmcia Arbiter` —— "仲裁器"

**这个词直接说明了它的核心职责**：
**PCMCIA 插槽的**资源**必须仲裁** ——
**因为 PC 卡可以申请 IRQ、内存窗口、I/O 窗口，
而这些资源在 PC 上是稀缺的。**

**所以 PCMCIA 驱动里有一个**仲裁器**组件**，
**负责把有限的资源分配给插入的卡。**

**这与本项目 `RESOURCE_HUB`（`acpiex` 创建）的角色**高度相似** ——
**都是"内核里的资源分配者"。**

**但 `Pcmcia Arbiter` 更老**（1990s），
**而 `RESOURCE_HUB` 是 ACPI 时代的产物**。

**这是本项目"资源仲裁"主题的第四例**：
| 机制 | 时代 |
|---|---|
| **`Pcmcia Arbiter`** | **1990s** |
| `ataport` 主/从 | 2000s |
| **`RESOURCE_HUB`** | **ACPI 时代** |
| `i8042prt` 串行化 | 1984 起 |

**一个主题、四个时代、四种实现。**

## 4. 那套 ISA↔PCI 路由三件套是本轮最技术性的部分

```
DisableIsaToPciRouting
IrqRouteToPciController
IrqRouteToIsaController
IrqRouteToPciLocation
IsaIrqRescanComplete
```

**为什么 PCMCIA 需要"把 IRQ 路由到 ISA 或 PCI 控制器"**：

**PC 的中断架构有两套**：
| 架构 | 中断线 |
|---|---|
| **ISA** | **8259 PIC**（IRQ 0-15） |
| **PCI** | **APIC / MSI**（更多、更灵活） |

**而 PCMCIA 插槽的物理位置决定了它的中断能走哪条路** ——
**在某些笔记本上，插槽的中断线接的是 ISA PIC，
在另一些上接的是 PCI 中断路由器。**

**所以驱动必须**检测、并配置路由**。**

**`IrqRouteToPciLocation`** 更进一步：
**不仅要知道走 PCI，还要知道**走 PCI 的哪个"位置"**（中断引脚/路由表项）。**

**`DisableIsaToPciRouting`** 是逃生口：
**当路由配置错误导致中断风暴时，可以关闭它。**

**`IsaIrqRescanComplete`** 是一个状态标志：
**说明"ISA IRQ 已重新扫描完毕"** ——
**而"重扫描"本身说明 ISA IRQ 可以在运行期变化**（PCMCIA 热插拔的后果）。

**这是"两代中断架构共存"的典型工程问题** ——
**本项目在 `i8042prt`（289）见过"键盘/鼠标共享控制器"，
在这里见到"ISA 与 PCI 中断共存"。**

## 5. `AttributeMemory` 三项揭示了 PCMCIA 的特殊内存模型

```
AttributeMemoryLow   AttributeMemoryHigh   AttributeMemorySize
```

**PCMCIA 的 PC 卡有**三种地址空间**：
| 空间 | 内容 |
|---|---|
| **Common Memory** | **普通数据**（像内存或磁盘） |
| **Attribute Memory** | **卡的信息（CIS）** |
| **I/O Space** | **寄存器** |

**`Attribute Memory` 是最特殊的**：
**它存放 CIS（Card Information Structure）** ——
**即"这张卡是什么、需要什么资源"。**

**而 `AttributeMemoryLow`/`High`/`Size` 说明驱动要**为它分配一个窗口**。

**为什么需要窗口**：
**PC 卡的地址空间必须映射到系统内存的某处** ——
**而映射窗口是有限资源**（同 IRQ 一样需要仲裁）。

**所以 `Pcmcia Arbiter` 要仲裁的不只是 IRQ，还有内存窗口。**

**这是"卡的自描述"的早期形式** ——
**与 PCI 的配置空间、USB 的描述符同族，
但 PCMCIA 的 CIS 比它们都早（1990）。**

**而本项目现在有了"设备自描述"的完整谱系**：
| 机制 | 年代 |
|---|---|
| **PCMCIA CIS** | **1990** |
| PCI 配置空间 | 1992 |
| USB 描述符 | 1996 |
| ACPI `_CRS` | 1996+ |

## 6. `ForcePolledMode` 与 `ForceControllerDeviceWake`

**`ForcePolledMode`** —— **强制轮询模式**（不用中断）。

**为什么需要**：
**当 IRQ 路由出问题（那套 ISA↔PCI 的复杂性）时，
中断可能不工作或风暴。**

**而轮询虽然慢，但**一定能工作**。**

**所以 `ForcePolledMode` 是"中断不可靠时的最后手段"。**

**这与 `i8042prt`（289）的轮询参数、`parport`（295）的模式回落**同一思路：
**"总是有一个最慢但一定能用的退路"。**

**`ForceControllerDeviceWake`** —— **强制控制器设备可唤醒**。

**PCMCIA 控制器本身是 PCI 设备**，
**它可以唤醒系统（插卡即唤醒）。**

**而"强制"说明这个能力**默认可能关闭**（为了省电）。

## 7. 判断

**PCMCIA 总线驱动（pcmcia）**：

1. 作为 **总线枚举器**，管理 PCMCIA 与 CardBus 插槽；
2. 实现 **`Pcmcia Arbiter`**（IRQ、内存窗口、I/O 窗口的仲裁）；
3. 处理 **ISA 与 PCI 两套中断路由**；
4. 为卡的 **Attribute Memory** 分配窗口（读 CIS）；
5. 支持**热插拔**（插卡/拔卡）；
6. 提供 **`ForcePolledMode`** 退路；
7. 管理控制器与卡的**电源**。

## 8. 一个"被淘汰两次"的技术

**PCMCIA 的命运很有意思**：

**第一次被淘汰（2000s）**：
**被 **USB** 与 **CardBus→ExpressCard** 取代** ——
**因为 PC 卡太厚、太慢。**

**第二次（2010s）**：
**连 ExpressCard 都被淘汰** ——
**被 **USB-C/Thunderbolt** 取代。**

**所以 `pcmcia.sys` 是"两代笔记本扩展槽"的唯一遗存** ——
**而它在现代 Windows 里仍然存在，只为老设备。**

**这是本项目"技术淘汰"分类的第五种情况**：
| 原因 | 例子 |
|---|---|
| 被更好的取代 | `bowser` |
| 因安全被放弃 | `sbp2port` |
| 硬件平台消失 | `nvraid` |
| 问题被更根本解决 | `tunnel` |
| **被替代了两次** | **`pcmcia`** |

**第五种不是新的机制，而是"同一技术被连续淘汰两轮"** ——
**这比单次淘汰更能说明"接口标准的生命周期"。**

## 9. 已知缺口

- PCMCIA 控制器的寄存器
- CIS 的解析
- 资源仲裁算法
- 中断路由的检测
- 热插拔时序

## 10. 重写状态

已落地 src/pcmcia/pcmcia.c：**资源仲裁器** + **ISA/PCI 双路由** +
**Attribute Memory 窗口** + **轮询退路** + 热插拔；编译检查通过，0 警告。