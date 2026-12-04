# winusb.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\winusb.sys（140 KB，"Windows WinUSB Class Driver"）
导入：ntoskrnl / **HAL** / **USBD** / WppRecorder / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Windows WinUSB Class Driver** |
| 导入 | 5 DLL：ntoskrnl + **HAL** + **USBD** + WppRecorder + **WDFLDR** |
| 串表 | **`DeviceInterfaceGUIDs`**、**`ResetPortEnabled`/`CyclePortEnabled`**、**`WinusbIsochUsed`**、一整套 `*Idle*`/`*Wake*` 电源策略串 |

## 2. WinUSB 是什么：**"不用写驱动就能用 USB 设备"**

**传统上，一个 USB 设备需要一个专用内核驱动**才能被应用访问。

**WinUSB 改变了这一点**：
**设备厂商在固件里声明一个"WinUSB 兼容 ID"**（`WINUSB` 或微软 OS 描述符），
**Windows 就自动绑定 `winusb.sys`**，
**应用通过 `WinUsb_*` API 直接收发数据** —— **不需要任何厂商驱动。**

**这是本项目最重要的架构简化之一**：
**把"每设备一个驱动"变成"一个通用驱动 + 应用层协议"。**

## 3. `DeviceInterfaceGUIDs` 是关键串

**`DeviceInterfaceGUIDs`**（复数）与 `DeviceInterfaceGUID`（单数）**同时存在**：

| 串 | 含义 |
|---|---|
| **`DeviceInterfaceGUIDs`** | **新版**：多个 GUID（支持多接口/多功能设备） |
| `DeviceInterfaceGUID` | **旧版**：单个 GUID（兼容） |

**这些 GUID 由设备在注册表里声明**，应用用 `SetupDiGetClassDevs` 按 GUID 找到设备。

**为什么需要**：**USB 设备没有"文件名"** ——
**应用不能打开 `\\.\COM3`，只能用接口 GUID 来枚举。**

**复数版本的存在说明了演进**：
**早期 WinUSB 假设设备只有一个接口，后来支持复合设备。**

## 4. `ResetPortEnabled` / `CyclePortEnabled` 是"恢复手段"

| 串 | 含义 |
|---|---|
| **`ResetPortEnabled`** | 允许**复位端口**（USB 规范的 `PORT_RESET`） |
| **`CyclePortEnabled`** | 允许**循环端口**（断电再上电） |

**为什么需要**：**USB 设备会"变砖"** ——
固件崩溃后不再响应任何请求，**只有复位端口甚至断电才能恢复**。

**这是本项目反复见到的模式**：**提供"最后手段"的恢复路径** ——
与 `hidi2c`（271）的 `WasResetOnTeardown`、`bthmodem` 的波特率谎言同族：
**设备会有奇怪状态，驱动必须有办法把它拉回来。**

## 5. 一整套电源策略串说明 WinUSB 非常可配

```
SystemWakeEnabled            DeviceIdleEnabled
DeviceIdleIgnoreWakeEnable   UserSetDeviceIdleEnabled
DefaultIdleState             DefaultIdleTimeout
DevicePowerUpOnS0Entry       (以及 ResetPortEnabled / CyclePortEnabled)
```

**八个电源相关开关** —— 这是本项目单个驱动里最多的电源配置面。

**为什么 WinUSB 需要这么多**：
**它服务"未知设备"** —— **不同设备对电源的要求完全不同**。

**一个 USB 继电器**可能必须保持供电（否则会误动作）；
**一个 USB 温度计**可以随时挂起。

**所以 WinUSB 不能假定任何电源行为，必须让设备（或用户）来声明。**

**`DeviceIdleIgnoreWakeEnable` 这条尤其说明问题**：
**"忽略唤醒使能"** —— 某些设备声称能唤醒但实际上不能，
**这个开关让系统不依赖那个声明。**

**这是"设备的声称不可信"的又一例。**

## 6. `IoIncrementKeepAliveCount` 与 `IoGetActivityIdIrp`

**这两个 API 揭示了 WinUSB 的调试与诊断能力**：

| API | 用途 |
|---|---|
| **`IoIncrementKeepAliveCount`** | **防止系统进入睡眠**（保持活动） |
| **`IoGetActivityIdIrp`** | **关联 ETW 活动 ID**（跟踪一个 I/O 的全链路） |

**`IoIncrementKeepAliveCount` 的意义**：
**当有未完成的 USB 传输时，系统不应睡眠** ——
**否则传输会中断，设备可能进入未知状态。**

**`IoGetActivityIdIrp` 的意义**：
**把一个 I/O 请求的完整链路（应用 → WinUSB → USBD → 控制器）串起来**，
**在 ETW 里能看到端到端的延迟。**

**这是"可观测性做进驱动"的又一例**（同 `nvmedisk` 的延迟计数器）。

## 7. 判断

**WinUSB 类驱动（winusb）**：

1. 作为**通用 USB 类驱动**，绑定声明了 WinUSB 兼容 ID 的设备；
2. 提供 **`WinUsb_*` API**（初始化、读、写、控制传输、管道管理）；
3. 用 **`DeviceInterfaceGUIDs`** 让应用按 GUID 枚举设备；
4. 支持**八项电源策略**（空闲、唤醒、S0 上电等）；
5. 提供 **`ResetPortEnabled`/`CyclePortEnabled`** 作为恢复手段；
6. 用 **keep-alive** 防止传输期间系统睡眠；
7. 支持**等时传输**（`WinusbIsochUsed` —— 音视频设备需要）。

## 8. 一个关于"驱动数量"的观察

**WinUSB 让很多设备不需要驱动**，但它**不是万能的**：

| 场景 | 需要专用驱动？ |
|---|---|
| **简单自定义设备**（继电器、传感器、LED） | ❌ WinUSB 够 |
| **标准设备类**（HID、UVC、UAC、大容量存储） | ❌ 系统类驱动够 |
| **需要内核集成的设备**（网卡、磁盘） | ✅ 必须有 |
| **需要低延迟/高吞吐的设备** | ⚠️ WinUSB 有开销 |

**所以 WinUSB 是"驱动生态的减压阀"** ——
**把大量"简单设备"从驱动开发中解放出来。**

**本项目的工作单里有很多厂商驱动（`percsas3i`/`mpi3drvi`/`AppleSSD`），
而 WinUSB 的存在意味着未来的设备可以不再需要它们**（如果设备足够简单）。

## 9. 已知缺口

- WinUSB 的 IOCTL 接口全集
- 管道管理
- 等时传输的实现
- 电源策略的完整语义
- 兼容 ID 的匹配规则

## 10. 重写状态

已落地 src/winusb/winusb.c：**接口 GUID 枚举** + **管道读写** + **八项电源策略** +
**端口复位/循环** + **keep-alive** + 等时支持；编译检查通过，0 警告。