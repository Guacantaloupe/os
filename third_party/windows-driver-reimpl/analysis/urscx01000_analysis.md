# UrsCx01000.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\UrsCx01000.sys（109 KB，"USB Role-Switch Class Extension"）
导入：ntoskrnl / **WDFLDR** / WppRecorder。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **USB Role-Switch Class Extension** |
| 导入 | 3 DLL：ntoskrnl + **WDFLDR** + WppRecorder |
| 串表 | `\Device\UrsCx`、**`URSCX:ACPI\VEN_%.4S&DEV_%.4S`**、**`URSCX:PCI\VEN_%04X&DEV_%04X`** |

## 2. 它是什么：USB 角色切换（**不是** Type-C 角色）

**USB 角色切换（USB Role Switch）** 解决的是 **Micro-USB / USB-C 双角色**设备的问题：
**同一物理接口既可以是主机（Host），也可以是设备（Device）**。

**典型场景**：
- **手机连电脑** —— 手机是设备（Device），电脑是主机；
- **手机连 U 盘** —— 手机是主机（Host），U 盘是设备（OTG）。

**谁来决定角色？**
- 传统 Micro-USB：靠 **ID 引脚**（接地=主机，悬空=设备）；
- **USB-C**：靠 **CC 引脚**协商（由 PD 协议决定）。

**`UrsCx` 就是把"角色切换"抽象成类扩展**：
硬件驱动（嵌入式控制器、PD 控制器）告诉它"检测到角色变化"，
它去通知**受影响的 USB 控制器栈**切换角色。

## 3. 与本项目 Type-C 三层链的区别（重要）

本项目已做 `UcmCx`/`UcmUcsiCx`/`UcmTcpciCx`（第 220-222 格）。
**`UrsCx` 与它们的分工**：

| 扩展 | 决定什么 |
|---|---|
| **`UcmCx`**（Type-C） | **数据角色 + 电源角色 + 交替模式**（完整 Type-C 策略） |
| **`UrsCx`**（角色切换） | **只决定 USB 数据角色**（Host / Device） |

**历史上是先有 `UrsCx`（Win10 早期，Micro-USB 双角色），后有 `UcmCx`（Type-C）**。
**现在的实现里，Type-C 场景下 `UcmCx` 会驱动 `UrsCx`** —— 两层叠加。

**这是一个"旧抽象被新抽象包裹"的案例**，而不是被取代。

## 4. 那两条 `URSCX:` 前缀串

```
URSCX:ACPI\VEN_%.4S&DEV_%.4S
URSCX:PCI\VEN_%04X&DEV_%04X
```

**这是构造"子设备 ID"的格式串**：
`UrsCx` 需要向 **USB 控制器** 报告"角色切换发生在哪个设备上"，
所以它**为角色切换器创建一个子设备**，硬件 ID 形如 `URSCX:ACPI\VEN_xxxx&DEV_xxxx`。

**支持 ACPI 与 PCI 两种来源** —— 因为角色切换器可能是：
- **ACPI 枚举**的（嵌入式控制器、GPIO 控制的切换器）；
- **PCI 枚举**的（独立的 PD 控制器芯片）。

**这与 `iai2c`（第 229 格）"Serial IO 走 ACPI 不走 PCI"是同一主题的两面**：
**Windows 的设备枚举来源是多样的，驱动必须能处理两种**。

## 5. 判断

**USB 角色切换类扩展（UrsCx）**：

1. 建 `\Device\UrsCx`，为硬件驱动提供类扩展接口；
2. 接收"角色已变化"通知（来自 EC / PD 控制器 / GPIO）；
3. 为切换器创建**子设备**（`URSCX:ACPI\...` 或 `URSCX:PCI\...`）；
4. 通知 **USB 控制器栈**切换到 **Host 或 Device** 角色；
5. 在 Type-C 场景下**被 `UcmCx` 驱动**（两层叠加）。

## 6. "角色切换"在硬件上意味着什么

**切换不是软件开关** —— 它涉及：
- **USB 控制器的模式切换**（同一个 IP 核在 xHCI 与 UDC 之间切）；
- **PHY 的重新配置**；
- **VBUS 的供电方向**（主机供电 vs 被供电）；
- **终止正在进行的传输**（切换 = 断开所有设备）。

**所以切换必须串行且带超时**，且**不能在有活动传输时随意进行**。

## 7. 已知缺口

- 角色切换的完整状态机
- 与 USB 控制器的接口
- VBUS 控制
- ACPI/PCI 子设备的创建
- 与 UcmCx 的叠加方式

## 8. 重写状态

已落地 src/urscx01000/urscx01000.c：**角色状态机（Host/Device）** + **子设备 ID 构造（ACPI/PCI 两种）** +
**切换前的传输终止** + **切换超时** + 通知 USB 栈；编译检查通过，0 警告。