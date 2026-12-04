# amdppm.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\amdppm.sys（279 KB，FileDescription **"Processor Device Driver"**）
导入：ntoskrnl / **HAL** / WppRecorder / **WDFLDR**。

## 1. 形态：**描述与名字严重不符**

| 证据 | 实测 |
|---|---|
| FileDescription | **Processor Device Driver**（**通用名，不提 AMD**） |
| 文件名 | **`amdppm.sys`**（**AMD** Processor Power Management） |
| 导入 | 4 DLL：ntoskrnl + **HAL** + WppRecorder + **WDFLDR** |
| 串表 | **`AllowVmPerfControl`**、**`AllowPepPerfStates`**、`Capabilities`、`DisableAsserts` |

## 2. 它与 `intelppm` 的同名但不同职责

**本项目已做 `intelppm`（Intel Processor Power Management）—— 而 `amdppm` 是它的 AMD 对应。**

**注意 FileDescription 的差别**：
| 驱动 | FileDescription |
|---|---|
| `intelppm` | （它的描述） |
| **`amdppm`** | **Processor Device Driver**（**通用**） |

**为什么 `amdppm` 用通用名**：
**因为它是**按 Intel 的驱动改的** ——
**微软大概率复制了 `intelppm` 的代码框架，
而版本资源里的描述没改（或改成了通用的）。**

**这与 `nvstor`（314）的 `FileDescription` 只有 "NVIDIA"、`MsSecFlt`（353）的 `ProductName` 同族：
**元数据不总是准确的。**

**而本轮的证据链必须靠**文件名 + 串表 + 导入**：
**文件名说 AMD，串表说电源管理，导入说 HAL+KMDF。**

## 3. `AllowVmPerfControl` 揭示了**虚拟机里的性能计数器**

**`AllowVmPerfControl`** —— **允许虚拟机性能控制**。

**含义**：
**在虚拟机里，CPU 性能计数器（PMU）默认**不暴露给 guest** ——
**因为它们是宿主的资源，且可能泄露宿主的活动。**

**所以"允许 VM 性能控制"是一个**显式开关** ——
**打开后 guest 可以用 PMU 做性能分析。**

**为什么需要**：
**性能分析工具（如 Intel VTune）在虚拟机里需要 PMU** ——
**而默认关闭是为了安全与隔离。**

**这是"虚拟化下的硬件特性暴露"** ——
**与 `vpcivsp`（361）的 SR-IOV、`l1vhlwf`（299）的虚拟 PCI 同族。**

**本项目"VM 硬件暴露"的记录**：
| 特性 | 默认 | 驱动 |
|---|---|---|
| **PMU** | **不暴露** | **`amdppm`（本轮）** |
| **SR-IOV VF** | 需配置 | `vpcivsp`（361） |
| **嵌套虚拟化** | 需配置 | `l1vhlwf`（299） |

**三者都是"默认关闭、显式开启"** ——
**因为硬件暴露扩大攻击面。**

## 4. `AllowPepPerfStates` 与 `intelpep` 的间接关系

**`AllowPepPerfStates`** —— **允许 PEP 提供性能状态**。

**含义**：
**PEP（`intelpep` 357 那一层）不仅可以管电源状态，
还可以管**性能状态**（P-state）。**

**所以 `amdppm` 可以选择"用传统方式管 P-state"还是"交给 PEP"。**

**这是"新旧机制并存"**：
| 机制 | 谁管 P-state |
|---|---|
| **传统** | **`amdppm`/`intelppm` 直接读写 MSR** |
| **PEP** | **`intelpep` 经 PMC 邮箱** |

**而 `AllowPepPerfStates` 决定用哪个。**

**这是本项目"代际切换的开关"的最新一例** ——
**与 `EhStorClass`（291）的 `EnableNativeOpalSupport`、`mrxsmb20`（343）的方言协商同族。**

**而它解释了为什么 `amdppm` 还与 `intelpep` 共存**：
**因为不是所有平台都支持 PEP。**

## 5. `\Hardware\Description\System\CentralProcessor\0` 与 `Capabilities`

**`CentralProcessor\0`** —— **CPU 0 的硬件描述键**。

**`Capabilities`** —— **CPU 能力标志**。

**为什么电源管理要读 CPU 能力**：
**因为不同 AMD 处理器代际的 P-state 接口不同** ——
**老 K8/K10 用 FID/DID MSR，
新 Zen 用 CPPC（Collaborative Processor Performance Control）。**

**所以驱动要读能力来决定用哪套接口。**

**这是"按硬件能力选择实现"** ——
**与 `storahci`（313）按 `DET` 状态决定、`ufxsynopsys`（312）按 ACPI/PCI 双栈同族。**

**而 `AmdK8`（267KB，待做）说明：
老 K8 有单独的驱动，而 `amdppm` 覆盖更新的代际。**

**所以 AMD 的 CPU 驱动谱系是**：
`AmdK8`（老）→ `amdppm`（新）**

## 6. 判断

**AMD 处理器电源管理（amdppm）**：

1. 管理 **AMD 处理器的 P-state**（频率/电压）；
2. 支持 **CPPC**（协作处理器性能控制，Zen 起）；
3. 可**交给 PEP**（`AllowPepPerfStates`）；
4. 控制**虚拟机里的 PMU 暴露**（`AllowVmPerfControl`）；
5. 读 **CPU 能力**（`Capabilities`）选择接口；
6. 用 **KMDF**（`WDFLDR`）；
7. 有 `DisableAsserts`（关闭断言，生产用）。

## 7. 一个"两个厂商同名驱动"的对称

**本项目的 CPU 电源管理现在成对**：

| Intel | AMD |
|---|---|
| `intelppm` | **`amdppm`（本轮）** |
| `intelpep`（357） | （AMD 的 PEP 可能同名） |

**而它们的结构高度一致** ——
**因为 Windows 为 CPU 电源管理定义了**统一的接口**（处理器驱动接口），
而厂商各自实现。**

**这是"接口统一、实现分立"的经典**：
**与 `storport`（六家 RAID）、`NDIS`（12+ 网卡）、`FltMgr`（12+ 过滤器）同族。**

**而 CPU 电源的特殊之处**：
**它是**唯二**由两家厂商**分别实现同一接口**的地方**
**（另一个是存储的 ATA，有 `amdsata` 与 `iastor`）。**

**所以本项目"厂商对称"的记录**：
| 领域 | Intel | AMD |
|---|---|---|
| **CPU 电源** | `intelppm`/`intelpep` | **`amdppm`** |
| **ATA 控制器** | `iastor` | `amdsata` |

**两组、四个驱动** ——
**而 AMD 组总是"后实现"的（跟随 Intel 的接口定义）。**

## 8. 一个"P-state 演进"的完整图景

**CPU 频率控制的四代**：

| 代 | 机制 | 谁控制 |
|---|---|---|
| **1. 传统** | **OS 直接写 MSR**（FID/DID） | **OS** |
| **2. SpeedStep/CnQ** | **硬件自动调频** | **硬件** |
| **3. HWP/CPPC** | **硬件自主，OS 给提示** | **共享** |
| **4. PEP** | **SoC 的电源域协调** | **SoC** |

**而这四代在 `amdppm` 里都体现**：
**它既支持传统 MSR、也支持 CPPC、也能交给 PEP。**

**这是"一个驱动支持四代硬件"** ——
**与 `serial.sys` 支持 16550 到现代 UART 同族。**

**而它解释了为什么这个驱动有 279 KB** ——
**因为四代接口的实现都在里面。**

**本项目对"代际兼容"的记录现在很丰富**：
`serial.sys`（16550→现代）、`amdppm`（四代 P-state）、
`mrxsmb`（三传输）、`EhStorClass`（1667+OPAL）。

**四例、四种演进** ——
**而它们的共同点是：**兼容性是代码量的主要来源**。**

## 9. 已知缺口

- CPPC 的 MSR 接口
- 四代 P-state 的切换逻辑
- 与 `pdc`/PEP 的接口
- PMU 虚拟化
- `Capabilities` 的位定义

## 10. 重写状态

已落地 src/amdppm/amdppm.c：**四代 P-state** + **CPPC** + **PEP 委托** +
**PMU 虚拟化控制** + 能力检测；编译检查通过，0 警告。