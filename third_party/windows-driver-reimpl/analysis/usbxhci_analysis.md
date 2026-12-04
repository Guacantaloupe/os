# usbxhci.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\usbxhci.sys（791 KB，"USB XHCI Driver"）
导入：ntoskrnl / **HAL** / WppRecorder / **WDFLDR**。

## 1. 形态：本项目最大的 USB 驱动

| 证据 | 实测 |
|---|---|
| FileDescription | **USB XHCI Driver** |
| 大小 | **791 KB** |
| 导入 | 4 DLL：ntoskrnl + **HAL** + WppRecorder + **WDFLDR** |
| 串表 | **`usbflags`**、`HardwareVerifier`、`XHCI Interrupter`/`XHCI CommonBuffer`、一串 hack 开关 |

## 2. 它是什么：xHCI 主机控制器驱动

**xHCI（eXtensible Host Controller Interface）** 是 **USB 3.x** 的控制器标准。
`usbxhci` 驱动**所有 USB 3.0/3.1/3.2 主控器**（Intel、AMD、ASMedia…），
是**所有 USB 设备最终落到的那一层**。

**它替代了旧的三套**：`usbuhci`（USB 1.1 全速）、`usbohci`（USB 1.1 低速）、`usbehci`（USB 2.0）。

**为什么它不必是迷你端口**：xHCI 标准足够严格，**一个驱动能覆盖所有厂商主控器**，
不需要厂商写迷你端口 —— 这与 StorPort/NDIS 的模式相反。

## 3. 串表里的 hack 清单（本项目最密集之一）

| 串 | 含义 |
|---|---|
| **`SetMultiTTBitDuringConfigureEndpoint`** | **TT＝Transaction Translator**：USB 2.0 设备挂在 USB 3.0 端口下需要 TT 做速率转换；某些主控器**只在特定时机接受 Multi-TT 位** |
| **`DisableHCS0Idle`** | 关闭 **HCS0（Host Controller Structural 0 寄存器）的 idle 检测** |
| **`TestRunEsmInWorkItem`** | **ESM（Event Service Manager？）在工作项里跑**（测试用） |
| `ControllerPnpReenumerationAttempted` | 记录"已尝试重新枚举"（防止无限重试） |
| `HardwareVerifier` / `usbflags` | 硬件验证与**按设备打补丁**（与 `usbhub` 同一注册表位置） |

**`usbflags` 这个注册表路径在本项目第二次出现**（第一次是 `usbhub`）：
它是 **USB 栈的"设备怪癖数据库"**，按 VID/PID 存放兼容性补丁。

## 4. `XHCI Interrupter` / `XHCI CommonBuffer`

**xHCI 的关键结构**：

| 结构 | 作用 |
|---|---|
| **CommonBuffer** | 命令环（Command Ring）与事件环（Event Ring）的共享内存 —— **DMA 可访问** |
| **Interrupter** | 最多 **1024 个中断器**，每个有自己的事件环 —— 支持**多 CPU 并行处理** |

**`XHCI Interrupter` 出现在串表里**说明驱动给每个中断器建了**命名的共享缓冲/调试对象**
（用于 ETW 或调试器查看 DMA 内容）。

**xHCI 的设计亮点就是多中断器**：每个 CPU 核绑一个，中断不跨核，避免缓存抖动。

## 5. 判断

**xHCI 主机控制器驱动（usbxhci）**：

1. 驱动 **USB 3.x 主控器**（MMIO 寄存器 + DMA）；
2. 管理**命令环**（Command Ring）与**事件环**（Event Ring，每中断器一个）；
3. 实现 **TRB（Transfer Request Block）** 机制：所有传输由**TRB 链**描述，
   驱动写 TRB → 敲 doorbell → 硬件执行 → 事件环回报；
4. 枚举**根端口**上的设备（设备地址分配、端口状态机）；
5. 支持 **USB 2.0 设备的 TT 转换**（`SetMultiTTBitDuringConfigureEndpoint`）；
6. **按主控器/设备打补丁**（`usbflags`、`HardwareVerifier`、`DisableHCS0Idle`）；
7. 把设备交给 `usbhub` 继续枚举。

## 6. xHCI 与传统 USB 的架构差异

| | UHCI/OHCI | **xHCI** |
|---|---|---|
| 传输描述 | **帧列表 + TD** | **TRB 环** |
| 中断 | 1 个 | **多中断器（每核）** |
| 速率 | 1.1 | **1.1 / 2.0 / 3.x 统一** |
| 寄存器访问 | 端口 I/O | **MMIO** |

**`usbuhci`/`usbohci` 是端口 I/O + 帧，`usbxhci` 是 MMIO + 环** ——
与 ATA → AHCI 的演进（`atapi` vs `amdsata`）**完全同构**。

## 7. 已知缺口

- TRB 类型的完整集合
- 命令环与事件环的同步
- 端口状态机的转换
- 多中断器绑定策略
- 各 hack 的具体触发条件

## 8. 重写状态

已落地 src/usbxhci/usbxhci.c：**MMIO 寄存器模型** + **命令环/事件环/TRB** + **多中断器** +
**门铃机制** + **根端口枚举** + **TT 与 hack 开关**；编译检查通过，0 警告。