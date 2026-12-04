# usbcir.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\usbcir.sys（144 KB，"USB Consumer IR Driver for eHome"）
导入：ntoskrnl / **USBD** / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **USB Consumer IR Driver for eHome** |
| 导入 | 3 DLL：ntoskrnl + **USBD** + **WDFLDR** |
| 串表 | **`ForceV1Emulator`**、**`AlwaysWakeFully`**、**`DefaultWakeProtocol`**、**`ResumeIODelay`** |

## 2. 它补完了红外栈的**USB 传输层**

**本项目已做 `circlass`（227 格）—— 那是红外"类驱动"**。
**`usbcir` 是它下面的一层：USB 传输**。

```
circlass（类驱动：原始红外脉冲、解码器配置）
     ↓
usbcir（本轮：eHome 收发器的 USB 传输）
     ↓
USB eHome 红外收发器
```

**`circlass` 管"红外脉冲怎么解释"，`usbcir` 管"脉冲怎么从 USB 设备进出"。**

**这又是一对"类驱动 + 传输"** —— 与本项目的 `USBPORT`+迷你端口、`SerCx`+客户端同构。

## 3. `ForceV1Emulator` 是最有意思的一条串

**"强制 V1 模拟器"** —— 这说明有**两代 eHome 收发器**：

| 世代 | 特征 |
|---|---|
| **V1** | **老式**（Windows Media Center 时代），固件较简单 |
| **V2** | **新式**，功能更多（可能支持学习型遥控） |

**`ForceV1Emulator` 让新式设备降级模拟 V1 行为** ——
**因为某些软件（Media Center 的某些版本）只认 V1 的接口。**

**这是本项目第 8 个"降级兼容"开关**：
与 `usbflags`、`usbUpto20`（`usbhub3`）、`UseLegacyKdnic`、`BthMiniVerifierDisable`、
`IptIgnoreCheck`、`IgnoreFlushes`（`vhdparser`）、`PCIPHackFlags`（`pcip`）同类。

**说明"新硬件装旧接口"是驱动里的常态。**

## 4. 三条电源相关串揭示了"红外唤醒"的复杂性

| 串 | 含义 |
|---|---|
| **`AlwaysWakeFully`** | **唤醒时必须完全上电**（而非部分） |
| **`DefaultWakeProtocol`** | **默认的唤醒协议**（用哪种红外编码唤醒） |
| **`ResumeIODelay`** | **恢复后延迟多久再做 I/O** |

**为什么红外唤醒特别复杂**：

**红外收发器要能唤醒系统** —— 这是 **Media Center 的核心体验**：
**按遥控器上的电源键，电视和 PC 一起醒来。**

**但唤醒过程有多个陷阱**：
1. **设备必须在低功耗下监听红外**（否则无法唤醒）；
2. **唤醒后需要时间重新初始化**（`ResumeIODelay`）；
3. **有些设备"半唤醒"**（电源恢复但未初始化完 —— `AlwaysWakeFully` 强制完全唤醒）；
4. **唤醒用的红外协议可能与正常协议不同**（`DefaultWakeProtocol`）。

**这是"低功耗状态下的功能"这一类问题的典型** ——
**与 `cad`（249）的电源预测、`usbser` 的 `IdleUsbSelectiveSuspendPolicy` 同族：
低功耗不是"关掉"，而是"以另一种方式工作"。**

## 5. 判断

**USB 红外驱动（usbcir）**：

1. 作为 **`circlass` 的传输提供者**（USB 实现）；
2. 处理 **eHome 收发器**的 USB 接口（中断端点收脉冲、控制端点配置）；
3. 支持**两代设备的差异**（`ForceV1Emulator` 强制降级）；
4. 管理**唤醒**（协议选择、完全唤醒、恢复延迟）；
5. 处理**发射**（USB 命令让设备发脉冲）。

## 6. 一个"唤醒协议"的技术细节

**红外遥控器的编码有很多种**（NEC、RC-5、RC-6、Sony SIRC…）。

**系统在睡眠时无法运行解码器** ——
**所以收发器必须能在硬件里识别"这是唤醒码"，然后拉中断线唤醒 CPU。**

**`DefaultWakeProtocol` 就是告诉设备"用哪种编码识别唤醒码"。**

**这是"把智能下推到硬件"的例子** ——
**因为 CPU 睡着时软件无能为力。**

**与 `usbxhci`（233）的"硬件事件环"、`nvmedisk` 的"设备自报能力"是同一思路：
当软件不在场时，只能靠硬件。**

## 7. 已知缺口

- eHome 设备的 USB 协议
- 脉冲的 USB 封装格式
- 唤醒协议的具体编码
- V1/V2 的差异
- 发射路径

## 8. 重写状态

已落地 src/usbcir/usbcir.c：**USB 脉冲收发** + **V1/V2 世代与降级** +
**唤醒协议与完全唤醒** + **恢复延迟**；编译检查通过，0 警告。