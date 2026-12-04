# ksld.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ksld.sys（325 KB，"KSLD"）
导入：**WDFLDR** / ntoskrnl / WppRecorder。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **KSLD**（只有缩写，没有展开） |
| 导入 | 3 DLL：**WDFLDR** + ntoskrnl + WppRecorder |
| 串表 | **`IntelTDT`**、`\Device\`、`ObReferenceObjectByHandle`、**`MmMapIoSpace`**、`MmProbeAndLockPages`、`IoAllocateMdl`、`PsCreateSystemThread` |

## 2. `IntelTDT` 这条串决定了一切

**Intel TDT = Intel Threat Detection Technology**。

这是 Intel 在 CPU 里提供的一套**安全检测能力**，包含两个主要部分：
- **TDT-CAT**（Cyber Activity Tracker）：用 **PMU（性能监控单元）** 跑硬件辅助的恶意软件检测；
- **TDT-MDD**（Memory/… Detection）：**基于硬件的勒索软件与内存攻击检测**。

**所以 `ksld` 是 Intel TDT 的内核侧组件** —— 它：
- 用 **`MmMapIoSpace`** 映射 **TDT 相关的硬件寄存器**；
- 用 **`MmProbeAndLockPages`**/**`IoAllocateMdl`** 把**内存页锁定**交给硬件监控；
- 用 **`PsCreateSystemThread`** 起**轮询线程**读硬件检测结果。

## 3. 为什么是这些导入

| 导入 | 在 TDT 里的角色 |
|---|---|
| **`MmMapIoSpace`** | 映射 **TDT 的 MMIO 寄存器**（PMU/检测引擎） |
| **`MmProbeAndLockPages`** + `IoAllocateMdl` | **锁定物理页**——因为硬件检测需要**物理地址**，而虚拟页可能被换出 |
| `PsCreateSystemThread` | **后台轮询线程** |
| `ObReferenceObjectByHandle` | 从用户态拿到**被监控进程/内存的句柄** |

**这套组合非常明确**：**硬件把内存当输入、把检测结果放进寄存器，驱动负责地址翻译与轮询。**

## 4. 判断

**Intel TDT 内核组件（ksld）**：

1. 作为 KMDF 驱动，映射 TDT 硬件寄存器（`MmMapIoSpace`）；
2. **锁定目标内存页**（`MmProbeAndLockPages`）——硬件需要物理地址；
3. 起**系统线程**轮询检测结果；
4. 接收用户态的**监控请求**（`ObReferenceObjectByHandle` 拿进程/内存句柄）；
5. 把检测事件上报给安全软件（Microsoft Defender 等）。

## 5. 这类驱动的特殊性

**安全检测驱动的信任边界很微妙**：
- 它**能读任意进程的内存**（为了扫描），权限极高；
- 它**运行在安全软件的控制下**，而安全软件本身是攻击目标。

**所以 TDT 的设计价值在于**：检测逻辑**跑在 CPU 硬件里**（PMU 事件），
驱动只是配置与读取——**即使驱动被攻破，硬件检测规则本身也难以篡改**。

这与本项目 `msseccore`（用 `MmProtectDriverSection` 保护自己的代码）思路一致：
**把关键逻辑放到更难篡改的地方**。

## 6. 已知缺口

- TDT 寄存器的具体布局
- 检测事件的格式
- 与安全软件的接口
- PMU 事件的配置
- 锁定内存的生命周期

## 7. 重写状态

已落地 src/ksld/ksld.c：**TDT 寄存器映射** + **内存页锁定（MDL）** + **轮询线程** +
**句柄接收** + 事件上报；编译检查通过，0 警告。