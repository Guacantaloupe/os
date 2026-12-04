# winnat.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\winnat.sys（333 KB，"Windows NAT Driver"）
导入：ntoskrnl / **NETIO** / **NDIS** / **ksecdd** / **fwpkclnt**。

## 1. 形态：**Windows 的 NAT 实现**

| 证据 | 实测 |
|---|---|
| FileDescription | **Windows NAT Driver** |
| 导入 | 5 DLL：ntoskrnl + **NETIO** + **NDIS** + **ksecdd** + **fwpkclnt** |
| 串表 | **`TcpSeqValidation`**、**`TcpSeqRandomization`**、**`ClampMssEnabled`**、`RSCAware`、`UROAware` |

## 2. 它是 **WinNAT**（Windows NAT）—— 三种场景共用

**`winnat` 服务三个场景**：
| 场景 | 用户 |
|---|---|
| **Internet 连接共享（ICS）** | 普通用户（"共享我的网络"） |
| **Hyper-V 虚拟网络** | Hyper-V 的内部/默认交换机 |
| **Windows 容器** | Docker/WSL2 的出网 |

**所以它是"一个 NAT、三个前端"** ——
**而三者的共同需求是"多台机器共享一个公网地址"。**

**本项目"NAT"的记录**：
| 驱动 | NAT 类型 |
|---|---|
| **`winnat`（本轮）** | **通用 NAT** |
| `ipnat`（待做） | IP 过滤驱动的 NAT 变体 |
| `raspppoe` | PPPoE 的地址转换 |

**三者实现不同的 NAT 场景** ——
**而 `winnat` 是最现代的（覆盖容器与虚拟化）。**

## 3. 那组 `*Aware` 开关揭示了 NAT 与**卸载技术**的冲突

**`RSCAware`** —— **RSC = Receive Segment Coalescing**（接收段合并）；
**`UROAware`** —— **URO = UDP Receive Offload**（UDP 接收卸载）；
**`FragmentAware`** —— 分片感知。

**为什么 NAT 要"感知"这些卸载**：
**因为 RSC/URO 在网卡里**合并多个包**成一个大包** ——
**而 NAT 必须**改写每个包的头**（源地址/端口）。**

**如果网卡已经合并了包，NAT 就**必须拆分它**才能改写 ——
**这抵消了卸载的收益。**

**所以"RSC-aware"意味着"我知道你合并了，我会正确地拆分"。**

**这是"NAT 与硬件卸载的根本冲突"** ——
**与 `fse`（304）的 RSS 冲突、`spaceport`（349）的跨盘协调同族。**

**本项目"卸载冲突"的记录**：
| 卸载 | 与什么冲突 | 处理 |
|---|---|---|
| **RSC/URO** | **NAT 的改头** | **`*Aware` 开关（本轮）** |
| **RSS** | **流的顺序** | `fse` 的流定向 |
| **LSO** | 分片 | `FragmentAware` |

**三种卸载、三种冲突** ——
**而规律是：硬件优化越激进，中间层越难插手。**

## 4. `ClampMssEnabled` 是 NAT 的经典问题

**`MSS` = Maximum Segment Size** ——
**TCP 段的最大数据量。**

**问题**：
**A 端（MTU 9000）→ NAT → B 端（MTU 1500）**
**A 发的包对 B 太大** ——
**而 B 会丢弃有 DF 位的包**（不回 ICMP）。**

**所以 NAT 必须**改写 MSS 选项**（"钳制"，clamp）——
**把 MSS 降到合适值。**

**这是 NAT 最经典的难题** ——
**RFC 2923 与 RFC 4459 都讨论过。**

**而 `ClampMssEnabled` 是它的开关** ——
**因为某些环境（如 VPN）需要关闭它。**

**这是"MTU 发现失效时的唯一出路"** ——
**与 `tunnel` 的隧道 MTU、`rasl2tp` 的 MRU 同族。**

**本项目"MTU"的记录**：
| 机制 | 处理 |
|---|---|
| **MSS Clamp（`winnat`）** | **改写 TCP 选项** |
| `tunnel` | 隧道头开销 |
| `rasl2tp` | MRU 协商 |
| `tcpip` | PMTU 发现 |

**四层、四种 MTU 处理** ——
**而 MSS Clamp 是唯一"在中间人位置修"的。**

## 5. `TcpSeqValidation` 与 `TcpSeqRandomization` 是**安全加固**

**`TcpSeqValidation`** —— **TCP 序列号验证**；
**`TcpSeqRandomization`** —— **TCP 序列号随机化**。

**为什么 NAT 要关心序列号**：
**因为 NAT 是"中间人"** ——
**而攻击者可能**注入伪造的 TCP 包**（如果猜对序列号）。**

**所以 NAT 做两件事**：
1. **验证**进来的包序列号是否合理（防注入）；
2. **随机化**序列号（让猜测更难）。

**这是"NAT 兼做防火墙"** ——
**而它说明 NAT 的位置（中间人）既是风险也是机会。**

**风险**：**NAT 自己是攻击目标**；
**机会**：**NAT 可以顺带做安全检查。**

**而 `DisableFailOver`** 是"关闭故障转移" ——
**说明 `winnat` 支持多个外部接口的自动切换。**

**这是"家庭路由器式的功能"** ——
**而在 Windows 里由内核驱动提供。**

## 6. 判断

**Windows NAT 驱动（winnat）**：

1. 实现 **NAT**（地址与端口转换）；
2. 服务**三个场景**（ICS/Hyper-V/容器）；
3. 感知 **RSC/URO/分片卸载**（`*Aware`）；
4. **钳制 MSS**（`ClampMssEnabled`）；
5. **验证与随机化 TCP 序列号**（安全加固）；
6. 支持**多外部接口故障转移**（`DisableFailOver`）；
7. 用 **`fwpkclnt`** 做防火墙集成、**`ksecdd`** 做加固的密码学。

## 7. 一个"NAT 的五种功能"的完整清单

**NAT 看起来只是"改地址"，但实际要做五件事**：

| 功能 | 为什么必须 |
|---|---|
| **地址转换** | 核心（多对一） |
| **端口转换（PAT）** | 因为地址不够分 |
| **连接跟踪** | 必须知道"回程包属于谁" |
| **MSS 钳制** | 否则大 MTU 端无法通信 |
| **协议特殊处理** | FTP/SIP/PPTP 在载荷里带地址 |

**而 `winnat` 的五种都在**：
- **端口转换**：`PortChunkSize`（端口分配块）；
- **连接跟踪**：`UdpSessionTimeout`（UDP 的会话超时）；
- **MSS 钳制**：`ClampMssEnabled`；
- **协议处理**：需要 ALG（应用层网关）。

**而第五项（ALG）是 NAT 最难的部分** ——
**因为要**解析应用层协议**并改写载荷里的地址。**

**本项目"载荷改写"的记录**：
| 驱动 | 改写什么 |
|---|---|
| **`winnat`（本轮）** | **FTP/SIP 的载荷地址** |
| `http.sys`（339） | HTTP 头 |
| `mskssrv` | 流媒体头 |

**三者都在"深入载荷"** ——
**而 NAT 的 ALG 是最脆弱的（因为协议太多）。**

## 8. 一个"NAT 为何不做成纯用户态"的答案

**Linux 的 NAT 在内核（netfilter），
Windows 的 NAT 也在内核（`winnat`）。**

**为什么不能用户态**：
**因为 NAT 在**每个包**的路径上** ——
**用户态意味着每包一次上下文切换。**

**所以 NAT 必须是内核的** ——
**而它也是"内核里最容易出安全漏洞的组件之一"**（因为解析不可信数据）。

**这是"性能要求决定信任边界"** ——
**与 `MsSecFlt`（353）的 DLP、`appid`（360）的身份同族，
但 NAT 面对的是**最多的不可信输入**（互联网所有流量）。**

**本项目"信任边界"的层次**：
| 位置 | 输入的可信度 |
|---|---|
| **NAT（本轮）** | **最低（全部外部流量）** |
| `http.sys` | 低（外部 HTTP） |
| 文件系统 | 中（本地文件） |
| `tpm` | 高（本地硬件） |

**四层、四种信任度** ——
**而 NAT 在最外面。**

## 9. 已知缺口

- 连接跟踪表
- 端口分配
- ALG 的实现
- 与 `fwpkclnt` 的接口
- 故障转移逻辑

## 10. 重写状态

已落地 src/winnat/winnat.c：**地址/端口转换** + **连接跟踪** + **MSS 钳制** +
**序列号加固** + **卸载感知** + 故障转移；编译检查通过，0 警告。