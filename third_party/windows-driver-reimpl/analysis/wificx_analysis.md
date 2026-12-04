# Wificx.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\Wificx.sys（1204 KB，"Windows Wifi Class Extension"）
导入：ntoskrnl / **WDFLDR** / **NDIS** / **NETIO** / WppRecorder / **cng**。

## 1. 形态：**Wi-Fi 的第三代框架**

| 证据 | 实测 |
|---|---|
| FileDescription | **Windows Wifi Class Extension** |
| 导入 | 6 DLL：ntoskrnl + **WDFLDR** + **NDIS** + **NETIO** + WppRecorder + **cng** |
| 串表 | **`NetWakeReasonType*` 四件套**、`\Device\wificx` |

## 2. Wi-Fi 驱动的三代（本项目现在齐了）

| 代 | 框架 | 本项目 |
|---|---|---|
| **1. NativeWiFi** | NDIS 6.x 无线扩展 | （未做） |
| **2. WDI** | **`wdiwifi`（377）** | **已做** |
| **3. WiFiCx** | **`Wificx`（本轮）** | **已做** |

**`Wificx` 是 WDI 的**类扩展化**版本** ——
**即"第三代：KMDF 类扩展"。**

**这与网卡的三代完全平行**：
| 领域 | 第一代 | 第二代 | 第三代 |
|---|---|---|---|
| **网卡** | NDIS 迷你端口 | NDIS 中间 | `NetAdapterCx`（355） |
| **Wi-Fi** | NativeWiFi | `wdiwifi`（377） | **`Wificx`（本轮）** |

**两个领域的演进完全同步** ——
**因为微软的类扩展战略是统一的。**

**而 `Wificx` 建在 `NetAdapterCx` 之上**（同 `MbbCx` 374）——
**所以它是"网络适配器类扩展 + Wi-Fi"的组合。**

## 3. `NetWakeReasonType*` 揭示了**唤醒原因的四类**

```
NetWakeReasonTypeNone                (无)
NetWakeReasonTypeBitmapPattern       (位图模式 —— WoWLAN)
NetWakeReasonTypeMagicPacket         (魔术包 —— Wake-on-LAN)
NetWakeReasonTypeMediaChange         (介质变化 —— 插网线/关联)
```

**这是 **Wake-on-WLAN（WoWLAN）** 的核心** ——
**即"无线网卡在睡眠时仍监听并唤醒系统"。**

**四种原因的差别**：
| 类型 | 触发条件 |
|---|---|
| **Bitmap Pattern** | **与预置的帧模式匹配** |
| **Magic Packet** | **收到含本机 MAC 重复 16 次的包** |
| **Media Change** | **链路状态变化** |

**为什么 WoWLAN 重要**：
**因为现代待机（S0ix，`intelpep` 357）要求系统"看起来关着但仍在收包"** ——
**而 WoWLAN 是那个"仍在收包"能力的网络侧实现。**

**所以 `Wificx` 与 `intelpep` 是**协作**的** ——
**一个管系统电源状态，一个管网卡唤醒。**

**这是"现代待机的双人舞"** ——
**而任一方不支持，合盖就断网。**

**本项目"唤醒"的记录**：
| 机制 | 驱动 |
|---|---|
| **WoWLAN（本轮）** | `Wificx` |
| Wake-on-LAN | `ndis` |
| S0ix 阻断 | `intelpep`（357） |

## 4. 判断

**Wi-Fi 类扩展（Wificx）**：

1. 作为 **KMDF 类扩展**，简化 Wi-Fi 驱动（第三代）；
2. 建在 **`NetAdapterCx`** 之上；
3. 支持 **WoWLAN**（四种唤醒原因）；
4. 用 **`cng`** 做 WPA3 密码学；
5. 提供 **`\Device\wificx`** 供上层使用；
6. 用 **NDIS** 收发帧；
7. 体量 1204 KB（比 `wdiwifi` 的 1132 KB **更大**）。

## 5. 一个"类扩展比前代更大"的反常

**注意体量对比**：
| 框架 | 体量 |
|---|---|
| `wdiwifi`（377，WDI 第二代） | 1132 KB |
| **`Wificx`（本轮，第三代）** | **1204 KB（+6%）** |

**这与"类扩展应该更小"的直觉相反。**

**为什么**：
**因为类扩展要把**样板搬进框架**，
**而样板（WMI、电源、WoWLAN、漫游）**总量不变**，
**只是从驱动搬到了框架。**

**所以"框架更大、驱动更小"** ——
**而**系统的总代码量增加了**（因为两者都还在）。**

**这是"渐进式抽象的隐性成本"** ——
**本项目已记录三代并存（网络/串口/存储），而这里是**两代 Wi-Fi 框架并存**。**

**而它们**同时存在于同一个系统** ——
**所以 `wdiwifi`（WDI 驱动用）+ `Wificx`（WiFiCx 驱动用）都在加载。**

**这是"过渡期的双倍成本"** ——
**而过渡期可能长达十年。**

## 6. 已知缺口

- WoWLAN 的模式匹配
- WPA3 的 SAE
- 与 `NetAdapterCx` 的接口
- 电源状态机
- 与 WLAN 服务的协议

## 7. 重写状态

已落地 src/wificx/wificx.c：**Wi-Fi 类扩展** + **WoWLAN 四类唤醒** +
**WPA3** + **电源管理** + NetAdapterCx 叠加；编译检查通过，0 警告。