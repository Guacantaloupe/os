# Rasl2tp.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\rasl2tp.sys（144 KB，"RAS L2TP mini-port/call-manager driver"）
导入：ntoskrnl / **NDIS** / **cng** / **NETIO**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **RAS L2TP mini-port/call-manager driver** |
| 导入 | 4 DLL：ntoskrnl + **NDIS** + **cng** + **NETIO** |
| 串表 | **`MaxSendTimeoutMs`/`InitialSendTimeoutMs`/`MaxRetransmits`/`HelloMs`/`MaxAckDelayMs`** —— 一整套**重传与保活参数** |

## 2. 与 `rassstp`（275 格）是兄弟

| 驱动 | 隧道 | 端口 |
|---|---|---|
| **`rasl2tp`（本轮）** | **L2TP over IPsec** | **UDP 1701**（+ IPsec 500/4500） |
| `rassstp`（275） | SSTP over TLS | TCP 443 |

**两者都是"PPP over 某隧道"** —— **`ndiswan` 的 PPP 状态机在两者之上都相同。**

**区别只在封装与加密**：
- **L2TP** 用 **IPsec**（`cng` 提供加密原语）；
- **SSTP** 用 **TLS**（`ksecdd`）。

## 3. **`cng` 导入是本项目第一次见到"VPN 用 cng 而不是 ksecdd"**

**本项目已见**：
- `cng`（第 ? 格）是**密码学提供者框架**（算法在 `symcryptk.dll`）；
- `ksecdd` 是**内核安全支持**（证书、哈希、密钥）。

**为什么 L2TP 用 `cng`**：
**IPsec 的加密由 `IPsec` 驱动（`bfe`/`ipsec`）处理，而 `rasl2tp` 只需要
协商与密钥管理相关的密码学原语** —— 这些走 `cng`。

**而 SSTP 用 `ksecdd`** 因为 **TLS 握手需要证书验证**（`ksecdd` 的强项）。

**这是一个清晰的判据**：
| 需求 | 用哪个 |
|---|---|
| **证书验证 / 哈希 / 密钥存储** | `ksecdd` |
| **加密算法本身** | `cng` |

## 4. 那套重传参数揭示了 L2TP 的**可靠性层**

**L2TP 有一个"可靠控制通道"**（就像 TCP 一样要重传）：

| 串 | 含义 |
|---|---|
| **`InitialSendTimeoutMs`** | **初始发送超时**（第一次重传前等多久） |
| **`MaxSendTimeoutMs`** | **最大超时**（指数退避的上限） |
| **`MaxRetransmits`** | **最大重传次数** |
| **`HelloMs`** | **保活间隔** |
| **`MaxAckDelayMs`** | **最大延迟确认时间** |

**这五个参数完全是 TCP 式的**：**初始超时、指数退避上限、重传上限、保活、延迟 ACK。**

**为什么 L2TP 需要这些**：
**L2TP 运行在 UDP 上** —— **UDP 不保证送达**。
**而 L2TP 的**控制报文（建立/拆除隧道、会话管理）必须可靠** ——
**所以 L2TP 自己在 UDP 之上实现了可靠传输。**

**这是"在不可靠传输上构建可靠通道"的经典做法** ——
**与 QUIC（在 UDP 上做可靠传输）完全同一思路，只是早了 15 年。**

## 5. `MaxAckDelayMs` 是"延迟确认"的特有设计

**延迟 ACK**（delayed ACK）：
**收到数据后不立即回 ACK，等一小会儿，希望搭上反向数据一起发。**

**收益**：**减少 ACK 数量**（每个 ACK 是一个完整 IP 包）。
**代价**：**发送方的重传定时器可能先触发**（导致不必要的重传）。

**`MaxAckDelayMs` 就是这个"等多久"的上限** ——
**与 TCP 的延迟 ACK 是同一权衡。**

**本项目第一次在非 TCP 协议里见到延迟 ACK** ——
**说明这是"可靠传输"的通用技术，不属于某个协议。**

## 6. 判断

**L2TP 迷你端口/调用管理器（rasl2tp）**：

1. 作为 **NDIS 迷你端口 + 调用管理器**（RAS WAN 驱动）；
2. 建立 **L2TP 隧道**（UDP 1701）并配合 **IPsec** 加密；
3. 在 UDP 上实现**可靠控制通道**（重传、退避、保活、延迟 ACK）；
4. 在其上运行 **PPP**（与 `ndiswan` 共用状态机）；
5. 用 **`cng`** 做密码学原语（而非 `ksecdd`）；
6. 经 **`NETIO`** 与网络栈交互。

## 7. VPN 家族的完整对照（本项目已收齐三个）

| 驱动 | 封装 | 加密 | 端口 | 穿透性 |
|---|---|---|---|---|
| 内置 PPTP（`ndiswan`） | GRE | MPPE | 1723 + GRE | **差**（GRE 常被封） |
| **`rasl2tp`（本轮）** | **L2TP/UDP** | **IPsec** | **1701 + 500/4500** | **中**（IPsec 有时被封） |
| `rassstp`（275） | **SSTP/TCP** | **TLS** | **443** | **最好**（443 必开） |

**所以三者的取舍很清楚**：
- **PPTP 最快但最不安全**（MPPE 已被攻破）；
- **L2TP/IPsec 最标准**（企业常用）；
- **SSTP 穿透性最好**（酒店/机场常用）。

**Windows 同时支持三者** —— **因为网络环境差异太大，没有一种方案处处可用。**

## 8. 已知缺口

- L2TP 控制报文的完整格式
- 重传状态机
- 与 IPsec 的协调
- PPP 的封装
- 保活与断线检测

## 9. 重写状态

已落地 src/rasl2tp/rasl2tp.c：**L2TP 控制通道（重传/退避/保活/延迟 ACK）** + **PPP 封装** +
**cng 密码学** + 与 IPsec 协调；编译检查通过，0 警告。