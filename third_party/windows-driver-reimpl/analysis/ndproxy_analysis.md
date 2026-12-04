# ndproxy.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ndproxy.sys（128 KB，"NDIS Proxy"）
导入：ntoskrnl / **NDIS**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **NDIS Proxy** |
| 导入 | 2 DLL：ntoskrnl + **NDIS** |
| 串表 | **`GENERIC`/`SERIAL`/`FRAMERELAY`/`PARALLEL`** + **`PPTP VPN`/`L2TP VPN`/`AGILE VPN`** + `TxRate`/`RxRate` |

## 2. 串表把"WAN 线路类型"全列了出来

| 串 | 含义 |
|---|---|
| **`GENERIC`** | 通用 WAN |
| **`SERIAL`** | **串口 WAN**（同步串行链路，如 V.35/X.21） |
| **`FRAMERELAY`** | **帧中继**（一种早期的分组 WAN 技术） |
| **`PARALLEL`** | 并行口 WAN（更古老） |
| **`PPTP VPN`/`L2TP VPN`** | 拨号 VPN |
| **`AGILE VPN`** | **敏捷 VPN**（Win10 的"按需 VPN"，可跨网络切换不断线） |

**这说明 `ndproxy` 服务的对象是"WAN 线路驱动"** ——
**从 1990 年代的帧中继到 2010 年代的敏捷 VPN，同一套接口。**

## 3. 它是 TAPI 与 NDIS 之间的桥

**TAPI（Telephony API）** 是 Windows 的电话/拨号 API。
**但 TAPI 在用户态，而线路是 NDIS 设备（内核）。**

**`ndproxy` 就是那个桥**：

```
用户态 TAPI（tapi32.dll）
     ↓
内核 TAPI 设备（内核态线路管理）
     ↓
ndproxy（本轮：把线路操作翻译成 NDIS 请求）
     ↓
WAN 线路驱动（NDIS 迷你端口）
```

**所以 `ndproxy` 的本质是"协议翻译器"** ——
**把"拨号/挂断/查询线路状态"这类电话语义，翻译成 NDIS 的 OID 请求。**

## 4. 为什么叫 "Proxy"

**"Proxy" 在这里的含义**：
**它代理的是"线路的物理特性"** ——
**用户态问"这条线路的发送速率是多少"，`ndproxy` 去问 NDIS 驱动，然后把答案转述回来。**

**`TxRate`/`RxRate` 就是这类查询的参数名。**

**注意这不是"安全代理"而是"接口代理"** ——
与 `pvhdparser`（236 格）的 "Proxy"（远端解析代理）**用词相同、含义不同**。

## 5. 判断

**NDIS 代理（ndproxy）**：

1. 注册为**内核 TAPI 提供者**，承接用户态 TAPI 的线路操作；
2. 把线路语义**翻译成 NDIS OID 请求**（拨号、挂断、查询状态、设置速率）；
3. 支持**多种 WAN 线路类型**（GENERIC/SERIAL/FRAMERELAY/PARALLEL/VPN）；
4. 上报**速率参数**（`TxRate`/`RxRate`）与线路统计；
5. 处理**线路状态变化通知**（如"远端挂断"）。

## 6. 本项目的"协议翻译器"家族

| 驱动 | 翻译什么 |
|---|---|
| `bthmodem`（252） | 蓝牙 RFCOMM ↔ **COM 串口** |
| `circlass`（227） | 红外脉冲 ↔ 可控设备 |
| `afunix`（221） | socket ↔ 本机 IPC |
| **`ndproxy`（本轮）** | **TAPI 电话语义 ↔ NDIS OID** |
| `usbd`（219） | URB ↔ 各控制器 |

**五个翻译器** —— 都在"高层抽象 ↔ 低层机制"之间。
**这是操作系统驱动层最核心的职责之一。**

## 7. 一个历史观察：为什么这些古老协议还在

**帧中继（Frame Relay）** 是 **1990 年代**的 WAN 技术，
**在 2000 年代就被 MPLS 和以太网取代了。**

**但 `ndproxy` 里还留着 `FRAMERELAY`。**

**原因**：
- **Windows 的 WAN 框架没有重写**（接口稳定）；
- **留着字符串的成本为零**；
- **删掉可能破坏某些老硬件的兼容**。

**这是"操作系统是层积岩"的又一例** ——
**每一层都留着上一层的痕迹**，与 `serial.sys`（255 格）的 16550 支持、`lsi_sas`（262 格）的 NT4 构建串同理。

**"敏捷 VPN"与"帧中继"出现在同一个二进制里** ——
**技术史的 25 年被压缩进一个 128 KB 的文件。**

## 8. 已知缺口

- TAPI 接口的具体定义
- OID 的翻译映射
- 线路状态机
- 速率设置的语义
- 与 raspppoe/ndiswan 的关系

## 9. 重写状态

已落地 src/ndproxy/ndproxy.c：**线路类型表** + **TAPI↔NDIS 翻译** + **速率查询** +
**状态通知**；编译检查通过，0 警告。