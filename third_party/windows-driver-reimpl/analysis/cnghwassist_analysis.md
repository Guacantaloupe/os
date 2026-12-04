# cnghwassist.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\cnghwassist.sys（73 KB，"CNG Hardware Assist algorithm provider"）
导入：ntoskrnl / **CEA.sys** / **cng.sys**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **CNG Hardware Assist algorithm provider** |
| 导入 | 3 DLL：ntoskrnl + **CEA.sys** + **cng.sys** |
| 串表 | `\Device\CngHwAssist`、**`ChainingModeECB`**、**`Microsoft Primitive Provider`**、**`ObjectLength`**、**`HardwareThreads`** |

## 2. 它是 `cng.sys` 的**算法提供方插件**

第 155 格做了 `cng.sys`（Kernel Cryptography Next Generation），当时发现：
算法原语来自 **SymCrypt**，而 `cng` 负责**提供方框架**。

**`cnghwassist` 就是这个框架里的一个提供方（provider）**：
它把某些算法**卸载到硬件**（CPU 的 AES-NI / SHA 扩展，或专用加密卡）。

**`Microsoft Primitive Provider` 这个名字很关键** —— 它是 CNG 里的一组**算法提供方**
（"primitive provider" 是 CNG 的术语：提供**密码原语**而非密钥管理）。
`cnghwassist` 是其中**利用硬件加速的那个**。

## 3. 串表解读

| 串 | 含义 |
|---|---|
| `\Device\CngHwAssist` | 自身的控制设备 |
| **`ChainingModeECB`** | 支持的链模式之一（ECB 是唯一无 IV 的模式，最适合硬件批量） |
| `ObjectLength` | 提供方对象大小（CNG 的 `ObjectLength` 查询） |
| **`HardwareThreads`** | **硬件并行度**——加解密可以在多个引擎/线程上并行 |

**`HardwareThreads` 是理解这个驱动的关键**：硬件加密的优势不只在单次更快，
更在于**并行**（多个 AES 引擎同时工作）。驱动要报告并行度，让 CNG 决定如何切分数据。

## 4. `CEA.sys` 这个导入值得注意

`CEA` = **Connected Energy Advisor**？还是别的？本项目在 `pdc` 里见过 `CEA.sys`
（当时是 `EA:AusterityExperiment` 的 A/B 实验框架）。

**如果 `cnghwassist` 也导入 CEA**，说明**加密硬件辅助的启用也受 A/B 实验控制** ——
微软可以在部分机器上开启硬件加速路径并测量效果（性能、功耗）。

**这是一个跨驱动的证据连接**：`CEA` 是**实验框架**，被 `pdc` 和 `cnghwassist` 共用。

## 5. 判断

**CNG 硬件辅助提供方（cnghwassist）**：

1. 向 `cng.sys` 注册为**算法提供方**（primitive provider）；
2. 把支持硬件加速的算法（AES、SHA）**卸载到 CPU 扩展或专用引擎**；
3. 报告 `ObjectLength`（提供方对象大小）与 `HardwareThreads`（并行度）；
4. 支持 `ChainingModeECB` 等适合硬件的模式；
5. 若硬件不支持某算法或某模式，**回落到 SymCrypt 软件实现**（那在 `cng` 里）；
6. 可能经 `CEA` 参与 **A/B 实验**（灰度开启硬件加速）。

## 6. 一个设计约束

**硬件加密的失败模式与软件不同**：
- 软件算法**确定性地正确**；
- 硬件实现可能有**勘误**（某些 CPU 的 AES-NI 有过 bug）。

所以提供方需要**按 CPU 型号/步进屏蔽已知有问题的实现** —— 这是 `cng` 层做还是这层做，是 GAP。

## 7. 已知缺口

- 提供方接口的结构
- 硬件检测（CPUID / ACPI 表）
- 并行度的实际报告
- 勘误表
- CEA 实验的具体开关

## 8. 重写状态

已落地 src/cnghwassist/cnghwassist.c：**提供方注册** + **硬件能力检测（CPUID 记录）** +
**并行度报告** + **链模式表** + **失败回落** + CEA 实验标记；编译检查通过，0 警告。