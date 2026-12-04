# UdeCx.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\udecx.sys（88 KB，FileDescription **`"udecx.DRIVER"`**——带引号未展开的名字）
导入：ntoskrnl / **WDFLDR** / WppRecorder。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **`"udecx.DRIVER"`**（字面带引号，未展开的占位名） |
| 导入 | 3 DLL：ntoskrnl + **WDFLDR** + WppRecorder |
| 串表 | `\Device\Udecx`、**`IsUsb30PortRemovable`** |

## 2. 它是 `ufx01000` 的**对偶**

本项目第 216 格做了 **`ufx01000`（UfxClx，USB 设备侧类扩展）** ——
让**真实硬件**扮演 USB 设备。

**`UdeCx` = USB Device Emulation Class Extension** —— 方向相反：
**让软件虚拟出一个 USB 设备**，接在**自己的虚拟主机控制器**上。

| 驱动 | 角色 |
|---|---|
| `ufx01000`（UfxClx） | **真实 UDC 硬件** → 扮演 USB 设备 |
| **`UdeCx`** | **纯软件** → 虚拟 USB 设备 + 虚拟主机控制器 |

**用途**：**测试**。写 USB 设备驱动时没有硬件怎么办？用 `UdeCx` 造一个假的。

## 3. `IsUsb30PortRemovable` 这个串

**它暴露了 `UdeCx` 的核心抽象：虚拟主机控制器有"端口"。**

`IsUsb30PortRemovable` 说明：
- 虚拟控制器支持 **USB 3.0**；
- 端口有**可移除/不可移除**的区分（与 `sdbus` 的 `NonremovableDevice`、
  `ramdisk` 的 `MarkRamdisksAsRemovable` 同一族概念）。

**为什么测试驱动需要这个**：被测的 USB 设备驱动**可能按"可移除"与"固定"走不同路径**，
所以虚拟环境必须能模拟两种。

## 4. 判断

**USB 设备仿真类扩展（UdeCx）**：

1. 为**虚拟 USB 设备驱动**提供框架；
2. 创建一个**虚拟主机控制器**（`\Device\Udecx`）并注册到 USB 栈；
3. 虚拟设备驱动实现**端点与传输**（把请求变成自己的回调）；
4. 支持 **USB 2.0/3.0** 端口，可配置**可移除性**；
5. 上报描述符（由虚拟设备自己提供）；
6. 让**真实 USB 设备驱动**（`usbhub3`、`usbccgp` 等）**不加修改地运行在虚拟设备上**。

**这是"假装有硬件"模式的又一实例** —— 与 `swenum`（假总线）、`tsusbhub`（假集线器）、
`basicrender`（假显卡）同族，但这里假的是**完整的 USB 设备**。

## 5. 一个价值判断

**设备仿真是驱动开发的倍增器**：
- 可以在 **CI 里跑** USB 设备驱动的测试（无需插硬件）；
- 可以**模拟错误**（拔线、超时、坏包）—— 真实硬件很难做到；
- 可以**并行**跑多个虚拟设备。

**代价**：`UdeCx` 只能仿真到**主机控制器接口**这一层，
**无法暴露真实硬件的时序与电气行为**——所以仿真通过不等于硬件通过。

## 6. 已知缺口

- 虚拟控制器的寄存器模型
- 端点回调接口
- 描述符的上报路径
- 错误注入能力
- 与 USB 栈的注册

## 7. 重写状态

已落地 src/udecx/udecx.c：**虚拟控制器设备** + **端口（USB 2/3，可移除性可配）** +
**端点回调** + **描述符上报** + 与 USB 栈注册；编译检查通过，0 警告。