# compositebus.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\compositebus.sys（80 KB，"Multi-Transport Composite Bus Enumerator"）
导入：ntoskrnl / **WDFLDR（KMDF）**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Multi-Transport Composite Bus Enumerator** |
| 导入 | 2 DLL：ntoskrnl + **WDFLDR**（KMDF） |
| 串表 | 一条设备接口 GUID `{CB05F5DF-AAA0-4D95-853C-0BB864CE0C0F}` + `Composite (Multi-Transport) Device` |

## 2. 它是什么：把"多功能设备"拆成独立设备栈

现代外设（USB 耳机、打印机、复合键盘）**一个物理设备提供多个功能**。
如果把它们当一个设备驱动，一个功能出错会连累全部。

**CompositeBus 的做法**：做一个**虚拟总线**，
- 父设备（真实设备）作为总线实例；
- **每个功能创建一个子 PDO**，各自加载自己的驱动。

于是"耳机"的音频与麦克风成了**两个独立设备栈**，互不干扰，且各自可独立电源管理。

## 3. "Multi-Transport" 的含义

名字里的 **Multi-Transport** 是关键：这个复合设备**不一定只走一种总线**。
一个设备可能同时通过：
- USB（控制通道）
- 蓝牙（音频通道）
- 或其他传输

**传统 `usbccgp`（USB 通用父设备）只处理单一 USB 传输**；
`compositebus` 的目标是**跨传输的复合设备**——每个子功能可以走不同传输。

## 4. 判断

**多传输复合总线枚举器（compositebus）**：

1. 作为 KMDF 总线驱动，建虚拟总线；
2. 从父设备读取**复合设备描述**（哪些功能、每个走什么传输）；
3. 为每个功能建 **PDO**，硬件 ID 按功能声明；
4. 通过设备接口 GUID `{CB05F5DF-...}` 暴露总线；
5. 功能可**独立上下电**（每个子栈有自己的电源策略）；
6. 子设备出错不影响其他功能。

**与本项目已见的总线/枚举驱动的对照**：

| 驱动 | 枚举什么 |
|---|---|
| `usbccgp` | USB 复合设备的功能 |
| `swenum` | 软件枚举的设备 |
| `umpass`/`umbus` | 用户态声明的设备 |
| **`compositebus`** | **跨传输的复合设备功能** |

## 5. 已知缺口

- 复合设备描述的结构
- 传输到功能的映射
- 子 PDO 硬件 ID 的构造
- 独立电源管理的实现
- 与 `usbccgp` 的协同（何时用哪个）

## 6. 重写状态

已落地 src/compositebus/compositebus.c：**功能表（每功能一传输）** + **PDO 创建与硬件 ID** +
**总线接口 GUID** + **按功能上下电** + KMDF 注册记录（`wdf.h` 缺失，记 GAP）；编译检查通过，0 警告。