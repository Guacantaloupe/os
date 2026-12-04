# kdnic.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\kdnic.sys（77 KB，"Microsoft Kernel Debugger Network Miniport"）
导入：ntoskrnl / **NDIS** / **WDFLDR（KMDF）**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Kernel Debugger Network Miniport** |
| 导入 | 3 DLL：ntoskrnl + **NDIS** + **WDFLDR**（KMDF） |
| 串表 | `KDNET\KDNIC`、`KDNIC\Legacy`、**`UseLegacyKdnic`/`KdNicLegacyEnumerator`/`KdNic legacy device`**、`TimerResolution` |

## 2. 它是什么：内核调试器的"虚拟网卡"

**KDNET** 是 Win8+ 的内核调试传输方式：调试器通过**网卡**与被调试机通信。
但**调试时普通网络栈不可用**（驱动可能已崩、协议栈可能没起来），
所以需要一条**不依赖 NDIS 协议栈**的裸路径。

`kdnic` 的作用：它**把自己注册成一个 NDIS 迷你端口**，
但这个迷你端口的"上层"不是 TCP/IP，而是**调试传输层**（`kdnet.dll`/`kdstub`）。
于是调试流量走**迷你端口 → 网卡**的直通路径。

## 3. 串表解读

| 串 | 含义 |
|---|---|
| `KDNET\KDNIC` | 调试网卡的服务/注册表路径 |
| **`KDNIC\Legacy`** / **`UseLegacyKdnic`** / **`KdNicLegacyEnumerator`** / **`KdNic legacy device`** | **兼容旧机制**：早期（Win7）调试网卡是以"传统设备"方式枚举的，新版用 NDIS 迷你端口，但保留旧路径 |
| `TimerResolution` | 调试传输的轮询/重传定时精度 |
| `Characteristics` | 设备特性位 |

**`UseLegacyKdnic` 是个逃生开关**：如果新版迷你端口在某些网卡上不工作，
可以退回传统枚举方式。**这已是本项目第四次见到"关闭修复/退回旧路"的开关**
（前三个：`pacer` 的 `DisableRecursionFix`、`tdx` 的 `TdxPrematureConnectIndDisabled`、
`battc` 的 `BatteryAcDcUpdateStormPingWindowMilliSec`）。

## 4. 判断

**调试器网络迷你端口（kdnic）**：

1. 注册为 NDIS 迷你端口，但**上层不是协议栈**，而是调试传输；
2. 为 KDNET 提供**裸网卡访问**（不经过 TCP/IP）；
3. `TimerResolution` 控制调试包的重传周期；
4. 支持**传统枚举**回退（`UseLegacyKdnic`）；
5. 按 `KDNET\KDNIC` 下的配置工作。

**关键设计约束**：调试路径**必须在任何时刻可用**——包括驱动崩溃、内存不足、
中断关闭的状态。所以它不能依赖 NDIS 的完整机制，只能做最小的发送/接收。

## 5. 已知缺口

- KDNET 帧格式
- 传统枚举与现代枚举的具体差异
- 定时器精度的实际取值
- 与 `kdnet.dll` 的接口
- 多网卡选择

## 6. 重写状态

已落地 src/kdnic/kdnic.c：**迷你端口注册骨架** + **裸发送/接收路径** +
**TimerResolution 定时** + **传统枚举回退** + 配置读取；编译检查通过，0 警告。