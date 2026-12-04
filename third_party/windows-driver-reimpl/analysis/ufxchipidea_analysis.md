# UfxChipidea.sys 逆向分析记录

**来源**：DriverStore —— `...\ufxchipidea.inf_amd64_6e8bb2ed82835828\UfxChipidea.sys`（137.3 KB）
导入：ntoskrnl / **HAL** / WppRecorder / **WDFLDR**。

## 1. 形态：**USB 的"设备侧"驱动 —— 与 `Ucx01000` 配对**

**`UFX` = USB Function eXtension** ——
**即"USB 功能（设备）类扩展"。**

**它与本项目已做的 `Ucx01000`（389）正好对照**：
| 类扩展 | 方向 |
|---|---|
| **`Ucx01000`（389）** | **Host（主机侧，Controller）** |
| **`UfxChipidea`（本轮）** | **Function（设备侧，Function）** |

**所以这是"同一个 USB 栈的两端"** ——
**而 `UfxChipidea` 让一台 Windows 设备**充当 USB 外设**。**

**为什么 Windows 需要这个**：
**因为 SoC 里常有两个 USB 控制器 ——
**一个 host（接外设），一个 device（被别的主机接）。**

**典型场景**：**手机/平板的 USB-C 口既能接 U 盘（host）也能被电脑识别（device）。**

**这是本项目"同一栈两端"的第三对** ——
**而 USB 这一对是最典型的（因为 USB 天然有主从）。**

## 2. `Chipidea` 是 **Synopsys 的 USB IP 核**

**Chipidea 是 2000 年代的 USB 控制器 IP** ——
**2009 年被 Synopsys 收购。**

**所以 `UfxChipidea` 是"Synopsys Chipidea IP 的 UFX 客户端驱动"** ——
**与 `ufxsynopsys`（312，本项目已做）是**同一 IP 的两代**。**

| 驱动 | IP | 侧 |
|---|---|---|
| `ufxsynopsys`（312） | Synopsys DesignWare | ? |
| **`UfxChipidea`（本轮）** | **Chipidea（更早）** | **device** |

**而 `PORTSC1` 与 `OTGSC` 两个寄存器名揭示了它的实质**：
| 寄存器 | 含义 |
|---|---|
| **`PORTSC1`** | **EHCI 的端口状态/控制** |
| **`OTGSC`** | **OTG（On-The-Go）状态/控制** |

**所以 Chipidea IP 是**EHCI 兼容 + OTG**的** ——
**而 EHCI 是**主机**标准，OTG 让它能**切换角色**。**

**这是"一个控制器两种角色"** ——
**而 `OTGSC` 就是那个开关。**

## 3. `PROPRIETARY_CHARGER_CONTEXT` 是**充电器识别**

**USB 设备侧有一个宿主侧没有的问题**：
**"我插上的是充电器还是主机？"**

**而厂商的充电器用**非标准信号**（D+/D- 上的电压）标识自己** ——
**所以需要"专有充电器检测"。**

**这是本项目"厂商私有协议"的又一例** ——
**而它只存在于设备侧（因为主机不需要知道充电器）。**

**本项目"私有协议"的记录**：
| 驱动 | 私有协议 |
|---|---|
| **`UfxChipidea`（本轮）** | **充电器识别** |
| `xboxgip`（354） | 游戏手柄无线 |
| `ADP80XX`（376） | PMC 寄存器 |

## 4. `PoFxPowerControl` 与功能驱动的电源

**设备侧控制器要**根据 USB 总线的挂起/恢复**管理自己的电源** ——
**而它用的是 **PoFx**（电源框架）的 `PowerControl`。**

**为什么不用 D-state**：
**因为 USB 功能控制器的状态由**主机**驱动（主机让它挂起）——
**所以设备侧要**响应**而非**决定**。**

**这是"从属方的电源管理"** ——
**与 `intelpep`（357）的 SoC 域协调相反（那是主导的）。**

## 5. 判断

**USB 功能类扩展的 Chipidea 客户端（UfxChipidea）**：

1. 是 **UFX（USB Function 类扩展）** 的 Chipidea 客户端驱动；
2. 让 Windows 设备**充当 USB 外设**；
3. 用 **EHCI 兼容寄存器**（`PORTSC1`）与 **OTG**（`OTGSC`）切换角色；
4. 做**专有充电器识别**（`PROPRIETARY_CHARGER_CONTEXT`）；
5. 用 **PoFx `PowerControl`** 响应主机驱动的挂起；
6. 有**传输/取消/超时**的完整状态（`TransferCancelled`/`Renewing timer`）；
7. 用 **KMDF + HAL**。

## 6. 一个"OTG 双角色"的完整含义

**USB OTG 让**同一个口**既能接设备也能当设备。**

**而它需要**角色切换协议**（SRP/HNP）：
| 协议 | 作用 |
|---|---|
| **SRP**（Session Request） | **设备请求主机供电** |
| **HNP**（Host Negotiation） | **两端交换主从角色** |

**而 `OTGSC` 寄存器就是这些的硬件接口。**

**所以 `UfxChipidea` 与 `Ucx01000` 在**同一个物理口**上可能**交替工作** ——
**而**谁在跑取决于当前角色**。**

**这是本项目"同一硬件两种驱动"的最动态的例子** ——
**因为角色可以**在运行时切换**。**

## 7. 已知缺口

- UFX 类扩展的接口
- Chipidea 的寄存器集
- OTG 的角色切换
- 充电器检测的电压表
- 端点队列（`EPQUEUEDATA`）

## 8. 重写状态

已落地 src/ufxchipidea/ufxchipidea.c：**功能控制器** + **EHCI/OTG 寄存器** +
**角色切换** + **充电器识别** + **传输状态机** + PoFx；编译检查通过，0 警告。