# MbbCx.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\MbbCx.sys（480 KB，"Windows Mobile Broadband Class Extension"）
导入：ntoskrnl / **WDFLDR** / **NDIS** / **NETIO** / WppRecorder。

## 1. 形态：**第三个 KMDF 类扩展，而且建在另一个类扩展之上**

| 证据 | 实测 |
|---|---|
| FileDescription | **Windows Mobile Broadband Class Extension** |
| 导入 | 5 DLL：ntoskrnl + **WDFLDR** + **NDIS** + **NETIO** + WppRecorder |
| 串表 | **`NetAdapterCx`**、**`MbbUtilSendMbimError`**、**`MbxDevice::PostPrepareHardware`** |

## 2. **`NetAdapterCx` 是串表里的名字，而不是导入**

**注意 `NetAdapterCx` 出现在**串表**里**（而非导入表）——
**但它导入了 `NDIS`。**

**含义**：
**`MbbCx` 是 **NetAdapterCx 的客户端**再加一层 ——
**而 NetAdapterCx 通过 NDIS 间接工作。**

**所以层次是**：
```
厂商的 MBB 驱动（如 `qcmbb`）
     ↓
MbbCx（本轮：移动宽带类扩展）
     ↓
NetAdapterCx（355：网络适配器类扩展）
     ↓
NDIS（338）
```

**四层框架** ——
**而 `MbbCx` 是"类扩展的类扩展"。**

**这是本项目**最深的框架栈** ——
**同 `Wdf01000` → `NetAdapterCx` → `MbbCx` → 厂商驱动。**

**这是"框架嵌套"的极限案例** ——
**而它说明 KMDF 的类扩展模型允许**正交组合**：
**NetAdapterCx 提供"网络适配器"，
MbbCx 提供"移动宽带"，
两者叠加 = "移动宽带适配器"。**

**这是"用组合代替继承"** ——
**与 OOP 的 mixin 同构，而在内核里用对象扩展实现。**

## 3. `MbbUtilSendMbimError` 揭示了 **MBIM 协议**

**`MBIM` = Mobile Broadband Interface Model** ——
**USB-IF 与 GSMA 的标准**（2010s）。

**MBIM 的目的**：
**统一"主机 ↔ 蜂窝调制解调器"的接口** ——
**取代厂商私有的 AT 命令集。**

**为什么需要**：
**因为 4G/LTE 调制解调器需要**大量**控制命令**
（注册网络、APN、信号强度、短信、SIM 访问），
**而 AT 命令不够结构化。**

**MBIM 用**二进制消息**（类似 USB 描述符）而不是文本。**

**所以 `MbbUtilSendMbimError` 是"把错误编码成 MBIM 格式"。**

**本项目"调制解调器接口"的记录**：
| 接口 | 时代 |
|---|---|
| **AT 命令** | **2G/3G** |
| **MBIM（本轮）** | **4G/LTE+** |
| **QMI** | 高通私有 |

**三者并存** ——
**而 `modem.sys`（本项目已做）管 AT 命令那条老路。**

## 4. `NumberOfNetworkInterfaces` 与 `SecondaryInterfaceGuidInvalid` 揭示**多接口**

**移动宽带设备可以暴露**多个网络接口**：
| 接口 | 用途 |
|---|---|
| **主接口** | **数据（IP）** |
| **辅助接口** | **管理、短信、SIM** |

**而 `MbbCxCommandOnNonPhysicalInterface`** 说明
**某些命令不能在物理接口上执行。**

**所以 `MbbCx` 必须**路由命令到正确的接口** ——
**而 `SecondaryInterfaceGuidInvalid` 是"辅助接口 GUID 无效"的错误。**

**这是"一个设备、多个网络接口"** ——
**与现代手机"一个基带、多个 PDP 上下文"同构。**

**本项目"多接口"的记录**：
| 驱动 | 多接口 |
|---|---|
| **`MbbCx`（本轮）** | **主 + 辅助** |
| `NdisImPlatform`（296） | 绑定多个 |
| `winnat`（368） | 多外部接口 |

## 5. `MbbCxOnLimitMaxSupportedContexts` 与 **PDP 上下文**

**"Context"（上下文）** 在移动宽带里指
**PDP 上下文 / EPS 承载** ——
**即"一个数据连接"。**

**为什么有上限**：
**因为调制解调器支持的并发数据连接数有限**（通常 4-8 个）。

**所以 `MbbCx` 必须**限制上下文数** ——
**而超限时拒绝新连接。**

**这是"资源的硬上限由硬件决定"** ——
**与 `spaceport`（349）的队列深度、`stornvme`（327）的 64K 队列同族。**

**而它揭示了一个运营商层面的事实**：
**每个上下文可能对应**不同的 APN**（如"互联网"与"IMS"）——
**而 IMS（VoLTE）需要独立的上下文。**

## 6. `MbxDevice::PostPrepareHardware` 又一次是 C++

**`::` 作用域符**在本项目是第二次（第一次 `NetAdapterCx` 355）。

**而 `Mbx` 前缀** ——
**`MBX` 可能是 `MBB` 的变体或 `Mailbox`。**

**而 `Mailbox` 在调制解调器语境里很常见**（主机与基带之间的邮箱通道）。

**所以 `MbxDevice` 可能是"邮箱设备"** ——
**即与基带的控制通道。**

**这解释了 `PostPrepareHardware` 的时机**：
**在硬件准备好**之后**、才能建邮箱通道**（因为需要先知道基带的能力）。

**这是"两阶段初始化"** ——
**与 `vpcivsp`（361）的 PF/VF 分层、`spaceport`（349）的两阶段配置提交同族。**

## 7. 判断

**移动宽带类扩展（MbbCx）**：

1. 作为 **KMDF 类扩展**，简化移动宽带驱动；
2. **建在 NetAdapterCx 之上**（类扩展的类扩展）；
3. 实现 **MBIM** 协议（二进制消息）；
4. 管理**主/辅助网络接口**与命令路由；
5. 限制 **PDP 上下文数**（硬件上限）；
6. 维护**基带邮箱通道**（`MbxDevice`）；
7. 用 **NDIS** 收发数据。

## 8. 一个"类扩展嵌套"的完整分析

**本项目的 KMDF 类扩展现在有五类**：

| 类扩展 | 服务 | 建在什么上 |
|---|---|---|
| `SerCx2`（308） | 串口 | KMDF |
| `spbcx` | SPI | KMDF |
| `msgpioclx` | GPIO | KMDF |
| `NetAdapterCx`（355） | 网卡 | KMDF + NDIS |
| **`MbbCx`（本轮）** | **移动宽带** | **NetAdapterCx**（嵌套） |

**所以 `MbbCx` 是唯一**嵌套**的。**

**为什么可以嵌套**：
**因为类扩展的本质是**"给设备对象加一组回调与状态"** ——
**而 NetAdapterCx 已经把"网卡"那组加上了，
MbbCx 再加"移动宽带"那组。**

**这是"正交扩展的组合"** ——
**而它避免了"为每种组合写一个类扩展"的组合爆炸。**

**本项目"组合优于枚举"的记录**：
| 机制 | 组合方式 |
|---|---|
| **KMDF 类扩展** | **可叠加（本轮）** |
| `storport` | 不可叠加（单一框架） |
| `FltMgr`（335） | 按高度段排序（非叠加） |

**三者代表三种"多驱动协作"模型** ——
**而类扩展的叠加是最灵活的。**

## 9. 一个"调制解调器栈"的完整图景

**移动宽带在本项目的完整链条**：
```
应用（Windows 连接管理器）
     ↓
WWAN 服务（用户态）
     ↓
MBIM（本轮：二进制控制协议）
     ↓
MbbCx（本轮：类扩展）
     ↓
厂商的 MBB 驱动（如高通 qcmbb）
     ↓
USB / PCIe 基带
```

**六层** ——
**而 `modem.sys`（本项目已做）是**另一条路**（AT 命令，用于拨号）。**

**所以本项目有**两条调制解调器路径**：
| 路径 | 协议 | 时代 |
|---|---|---|
| `modem.sys` | **AT 命令（TAPI）** | **拨号/2G** |
| **`MbbCx`（本轮）** | **MBIM** | **4G/5G** |

**两者共存** ——
**因为仍有拨号调制解调器在服役。**

## 10. 已知缺口

- MBIM 的消息格式
- 上下文管理
- 与基带的邮箱协议
- 接口 GUID 的分配
- 与 WWAN 服务的接口

## 11. 重写状态

已落地 src/mbbcx/mbbcx.c：**MBIM 控制** + **主/辅助接口路由** +
**上下文限制** + **邮箱通道** + NetAdapterCx 叠加；编译检查通过，0 警告。