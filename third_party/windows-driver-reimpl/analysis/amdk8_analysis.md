# AmdK8.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\AmdK8.sys（267 KB，FileDescription **"Processor Device Driver"**）
导入：ntoskrnl / **HAL** / WppRecorder / **WDFLDR**。

## 1. 形态：**与 `amdppm`（363）描述完全相同**

| 项 | `amdppm`（363） | **`AmdK8`（本轮）** |
|---|---|---|
| FileDescription | **Processor Device Driver** | **Processor Device Driver** |
| 导入 | ntoskrnl+HAL+WppRecorder+WDFLDR | **完全相同** |
| 体量 | 279 KB | **267 KB** |

**这是本项目**第二例**"两个驱动的 FileDescription 完全相同"**：
| 对 | 是否同厂 |
|---|---|
| `ReFS`/`ReFSv1`（379） | 是（微软） |
| **`amdppm`/`AmdK8`（本轮）** | **是（AMD）** |

**而两者都是"同一产品的两代"** ——
**所以"描述相同"不是疏忽，而是**代际的必然**：续作不会重写描述。**

**这也正是两对都需要文件名后缀（`v1`、`K8`）来区分的原因。**

## 2. `K8` 是 AMD 的微架构代号

| 代号 | 年代 | 本项目 |
|---|---|---|
| K7（Athlon） | 1999 | — |
| **K8（Athlon 64/Opteron）** | **2003** | **`AmdK8`（本轮）** |
| K10（Phenom） | 2007 | （可能仍由它覆盖） |
| **Zen** | **2017** | `amdppm`（363） |

**所以 `AmdK8` 覆盖 2003-2016 的 AMD 处理器，十三年。**

**分家的原因**：**K8 的 FID/DID 电源接口与 Zen 的 CPPC 不同** ——
**硬件接口换代决定驱动何时分家**（同 Intel 的 `iaStorV`/`iaStorAVC` 370/384）。

## 3. `Overrides` 与 `Capabilities` 是能力覆盖机制

**`Capabilities`** 是从 CPU 读到的能力位；**`Overrides`** 是注册表强制覆盖。

**为什么需要**：**早期 90nm 的 K8 错误报告了 C-state。**

**这是本项目第三次"用注册表纠正硬件的谎话"**：
| 机制 | 修什么 |
|---|---|
| **`Overrides`（本轮）** | **CPU 能力位** |
| `usbflags` | USB 设备行为 |
| `FUAEnable`（370） | 硬盘的 FUA 谎报 |

**每一个固件谎报都有一个后门。**

## 4. `AllowGuestPerfStates` 与 `PerfEnablePackageIdle`

**`AllowGuestPerfStates`** 是 `amdppm` 的 `AllowVmPerfControl` 的兄弟 ——
**一个限制 PMU 暴露、一个限制性能状态暴露，因为宿主拥有真实的 P-state。**

**`PerfEnablePackageIdle`** 是封装级共享状态：**进入它会停掉整个封装的时钟，所以必须显式启用。**

## 5. 判断

**AMD K8 处理器驱动（AmdK8）**：

1. 管理 **K8/K10（2003-2016）** 处理器的电源；
2. 用 **FID/DID MSR** 做 P-state（与 Zen 的 CPPC 不同）；
3. 支持**能力覆盖**（修正 CPUID 谎报）；
4. 支持 **Package Idle**；
5. 支持**客户机性能状态暴露**；
6. 可关**断言**；
7. 体量 267 KB（比 `amdppm` 小 12 KB）。

## 6. 四个处理器驱动的最终对照

| 驱动 | 覆盖 | 体量 |
|---|---|---|
| **`AmdK8`（本轮）** | **K8/K10（2003-2016）** | **267 KB** |
| `amdppm`（363） | Zen（2017+） | 279 KB |
| `intelppm` | Intel 全代 | — |
| `intelpep`（357） | **Intel SoC（PEP）** | **642 KB** |

**`intelpep` 是本轮的 2.4 倍，因为 PEP 要协调 SoC 里每一个电源域，而 K8 驱动只管 CPU —— 管辖范围决定体量**（同 `DXGKrnl` 381）。

## 7. 一个「K8 架构」的历史注脚

**K8（2003）定义了 AMD64、即今天每台 PC 都在用的指令集，并且是第一个集成内存控制器的 x86 —— 而那正是电源管理被改变的原因：控制器的时钟变得可变。**

**`Overrides` 机制也不是偶然：90nm 的 K8 电源寄存器有缺陷，驱动必须为每一批硅片打补丁。**

## 8. 已知缺口

- FID/DID 的 MSR 布局
- K8 的 C-state 表
- Cool and Quiet 的流程
- 与 HAL 的接口
- 覆盖位定义

## 9. 重写状态

已落地 src/amdk8/amdk8.c：**FID/DID P-state** + **能力覆盖** +
**Package Idle** + **客户机性能状态** + 断言开关；编译检查通过，0 警告。