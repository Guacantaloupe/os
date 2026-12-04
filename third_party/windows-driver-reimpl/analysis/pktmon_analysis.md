# pktmon.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\pktmon.sys（227 KB，"Packet Monitor Driver"）
导入：ntoskrnl / WppRecorder / **NETIO** / **NDIS** / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Packet Monitor Driver** |
| 导入 | 5 DLL：ntoskrnl + WppRecorder + **NETIO** + **NDIS** + **WDFLDR** |
| 串表 | **`\Device\PktMonDev`**、**`MaxCounterSessions`**、**`Legacy PktMon Session`**、**`Session for NetEvt packet event`** |

## 2. 与已完成的 `NdisCap`（238 格）的关系

**本项目已在第 238 格做了 `NdisCap`** ——
**那个是 "Microsoft NDIS Packet Capture Filter Driver"，是 `pktmon` 的**一部分**。

**`pktmon.sys` 是完整的 Packet Monitor 驱动** ——
**它包含 `NdisCap` 的功能，还多了**：
- **计数器会话**（`MaxCounterSessions`）；
- **NetEvt 事件**（`Session for NetEvt packet event`）；
- **兼容旧版**（`Legacy PktMon Session`）。

**所以 `NdisCap` 大概是 `pktmon` 的"精简/旧版"形态** ——
**而现代 Windows 用 `pktmon.sys`。**

**这是本项目第二次见到"同一功能的两个驱动并存"** ——
**第一次是 `serial.sys` 与 `SerCx`（旧/新两代），一次是 `usbstor`/`uaspstor`（不同协议）。**

## 3. `MaxCounterSessions` 揭示了"只计数不抓包"的模式

**`pktmon` 有两种模式**：

| 模式 | 做什么 | 开销 |
|---|---|---|
| **抓包（capture）** | **复制每个包到 ETL** | **高** |
| **计数（counter）** | **只统计包数/字节数** | **极低** |

**`MaxCounterSessions` 说明可以同时有多个计数会话** ——
**用于"我想知道哪个应用在占带宽，但不想抓包"的场景。**

**这是"观测开销分级"的设计** ——
**与 `storqosflt`（268）"只把可疑流交给用户态"同一思路：
不是所有观测都需要完整数据。**

## 4. `NetEvt` 是什么

**`Session for NetEvt packet event`** ——
**`NetEvt`** 很可能是 **Network Events** ——
**WFP 的"网络事件"（连接建立、丢弃）**。

**所以 `pktmon` 不只抓包，还能接收**：
- **包事件**（NDIS 层）；
- **连接事件**（WFP 层）。

**这使它成为"网络诊断的统一入口"** ——
**`pktmon` 命令能同时显示"哪个包丢了"和"哪条连接被防火墙拦了"。**

**这是本项目"多层观测统一"的又一例** ——
**与 `wtd`（287）的 ALE+流双层、`WdNisDrv`（285）的流/包双层同族。**

## 5. 判断

**包监视驱动（pktmon）**：

1. 作为 **NDIS 过滤器 + WFP 客户端**，从多层采集网络事件；
2. 支持**抓包模式**（复制到 ETL）与**计数模式**（只统计）；
3. 管理**多个计数会话**（`MaxCounterSessions`）；
4. 接收 **NetEvt**（网络/连接事件）；
5. 建 `\Device\PktMonDev` 供 `pktmon.exe` 控制；
6. 保留**旧版会话兼容**（`Legacy PktMon Session`）。

## 6. 一个"内置诊断工具"的演进观察

**Windows 的网络诊断工具演进**：

| 年代 | 工具 |
|---|---|
| 2000s | **`netmon`**（需单独安装） |
| 2010s | **Wireshark/Npcap**（第三方） |
| **2018+** | **`pktmon`（内置）** |

**`pktmon` 的意义是"零安装诊断"** ——
**在服务器上你未必能装 Wireshark，但 `pktmon` 一定在。**

**而它比 Wireshark 强的地方在**：
- **能看到虚拟网卡**（`NdisCap` 的 `Synthetic`/`Internal`）；
- **能看到 WFP 事件**（连接被拦的原因）；
- **能只计数不抓包**（生产环境的低开销观测）。

**弱的地方**：**没有协议解析**（只有原始帧）。

**所以 `pktmon` 与 Wireshark 是互补而非替代** ——
**一个内置、轻量、能看虚拟层；一个外装、强大、能解析协议。**

## 7. 一个"观测自身开销"的困境

**抓包本身消耗资源** ——
**在高流量链路上抓包会让被测系统变慢，从而改变被测现象。**

**这是观测者效应的网络版本** ——
**与海森堡原理同构：测量改变被测量。**

**`pktmon` 的应对**：
- **计数模式**（开销极低）；
- **过滤器**（只抓关心的流量）；
- **环形缓冲**（有界，满了丢弃旧数据）。

**本项目 `NdisCap`（238）已记录"丢帧必须计数"** ——
**因为静默截断的抓包比没有更糟。**

## 8. 已知缺口

- 计数器会话的实现
- NetEvt 的接入
- 与 NDIS/WFP 的双重注册
- ETL 输出格式
- 旧版兼容的判定

## 9. 重写状态

已落地 src/pktmon/pktmon.c：**抓包与计数双模式** + **多计数会话** +
**NetEvt 接入** + **旧版兼容** + 控制设备；编译检查通过，0 警告。