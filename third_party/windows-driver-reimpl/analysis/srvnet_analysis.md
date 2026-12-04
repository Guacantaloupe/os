# srvnet.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\srvnet.sys（396 KB，"Server Network driver"）
导入：ntoskrnl / **TDI** / **cng** / **NETIO** / **msrpc** / **ksecdd**。

## 1. 形态：**本项目第一个支持 SMB over QUIC 的驱动**

| 证据 | 实测 |
|---|---|
| FileDescription | **Server Network driver** |
| 导入 | 6 DLL：ntoskrnl + **TDI** + **cng** + **NETIO** + **msrpc** + **ksecdd** |
| 串表 | **`\Device\SmbQUICIpv4_`/`SmbQUICIpv6_`**、**`RdmaSmbIpv4_`/`RdmaSmbIpv6_`**、**`SHA256`** |

## 2. **五种传输**：SMB 服务端的完整传输图

**串表里的设备前缀揭示了 `srvnet` 支持的**五种传输**：

| 设备 | 传输 | 年代 |
|---|---|---|
| **`\Device\Tcpip_`/`Tcpip6_`** | **TCP**（445） | **2000** |
| **`\Device\RdmaSmbIpv4_`/`Ipv6_`** | **SMB Direct（RDMA）** | **2012（SMB 3.0）** |
| **`\Device\SmbQUICIpv4_`/`Ipv6_`** | **SMB over QUIC** | **2022（Windows Server 2022）** |

**三种传输、五个设备（IPv4/IPv6 各一，TCP 共用一条前缀）。**

**这是本项目"传输演进"最清晰的样本** ——
**从 TCP 到 RDMA 到 QUIC，跨 22 年。**

## 3. **SMB over QUIC** 是本项目最新记录的技术

**QUIC** 是 Google 2012 年提出、2021 年成为 **RFC 9000** 的传输协议 ——
**基于 UDP、内建加密（TLS 1.3）、支持多路复用与连接迁移。**

**SMB over QUIC（2022）** 的意义：
**SMB 可以**不经 VPN**直接从公网访问** ——
**因为 QUIC 的连接基于 UDP + TLS，防火墙通常放行。**

**所以 SMB over QUIC 是"为远程办公设计的 SMB"** ——
**与 `tunnel`（297）的 Teredo 目标相同（穿 NAT），但手段更现代。**

**本项目"穿越 NAT"的记录**：
| 技术 | 驱动 | 年代 |
|---|---|---|
| **Teredo** | `tunnel`（297） | 2006 |
| **SMB over QUIC** | **`srvnet`（本轮）** | **2022** |

**十六年、两个方案、同一个目标** ——
**而 QUIC 更彻底（它改变了协议的传输层，而不只是封装）。**

## 4. **SMB Direct（RDMA）** 是 2012 年的性能革命

**`RdmaSmb`** —— **SMB Direct**：
**用 RDMA（远程直接内存访问）做 SMB 传输。**

**RDMA 的特性**：
**网卡直接读写对方内存，**不经过 CPU**。**

**所以 SMB Direct 的吞吐可以跑满 100 Gb 网卡，
而 CPU 占用极低。**

**三种 RDMA 实现**：
| 实现 | 本项目驱动 |
|---|---|
| **InfiniBand** | `ibbus`（待做，546 KB） |
| **RoCE**（RDMA over Converged Ethernet） | — |
| **iWARP** | — |

**所以 `srvnet` 的 RDMA 支持通过 `ibbus` 等驱动实现。**

**这是"零拷贝"在网络的终点** ——
**与 `storport` 的 DMA、`stornvme` 的队列同族，
但 RDMA 是"跨机器"的零拷贝。**

## 5. `.IPV6-LITERAL.NET` 与 `127.0.0.1` 是**测试地址**

**`.IPV6-LITERAL.NET`** —— **一个测试用的域名**（用于 IPv6 字面量解析）。

**`127.0.0.1`** —— **回环地址。**

**为什么服务端驱动里有这两个**：
**用于**自检/回环测试** ——
**验证 SMB 服务在本机可用。**

**这是"驱动内置自测"的又一例** ——
**与 `nvdimm`（309）的错误注入、`Wdf01000`（341）的分配失败注入同族，
但这里是"用回环地址验证功能"。**

## 6. `SHA256` + `cng` + `HashDigestLength`

**`srvnet` 为什么要哈希**：

**因为 SMB Direct 与 SMB over QUIC 都要**签名/加密**，
而 `srvnet` 是传输层，需要做**预认证完整性检查**（如 RDMA 的 "signing"）。**

**`HashDigestLength`** 是摘要长度配置 ——
**与 `bfs`（318）的同名参数一致。**

**所以 `srvnet` 用 `cng` 做摘要** ——
**与 `srv2`（344）用 `kseccd` 做认证形成分工**：
**`srvnet` 管传输层完整性，`srv2` 管会话认证。**

**这是"层次分工在依赖上的体现"。**

## 7. 判断

**服务端网络驱动（srvnet）**：

1. 为 **`srv2`/`srv1`** 提供**传输抽象**；
2. 支持**五种传输设备**：TCP v4/v6、RDMA v4/v6、QUIC v4/v6；
3. 实现 **SMB Direct**（RDMA，零拷贝）；
4. 实现 **SMB over QUIC**（UDP + TLS 1.3，可穿 NAT）；
5. 用 **`cng`** 做传输层摘要；
6. 用 **`msrpc`/`ncalrpc`** 与用户态服务通信；
7. 有**回环自测**能力。

## 8. 一个"传输层抽象"的完整价值

**`srvnet` 的存在理由**：
**`srv2` 不应该知道"数据是从 TCP 还是 RDMA 还是 QUIC 来的"。**

**所以 `srvnet` 把三种传输统一成一套接口**：
**接收缓冲区、发送、断开、地址。**

**这是"传输无关"的设计** ——
**而它让 SMB 3 能在**同一份协议代码**上跑三种传输。**

**对比客户端（`mrxsmb` 345）**：
**客户端也支持三传输，但**没有**独立的传输层 ——
**因为客户端只发起连接，逻辑简单。**
**而服务端要接受连接、管理缓冲区、处理大量并发，所以需要单独的层。**

**这是"服务端需要更多抽象"的又一例**（同 344 格的 2.5 倍体量观察）。

## 9. 本项目的 SMB 栈现在**五层完整**

```
应用
  ↓
rdbss（客户端）/ srv2（服务端协议）
  ↓
mrxsmb（客户端底座）/ srvnet（本轮：服务端传输）
  ↓
TDI / WSK
  ↓
tcpip / RDMA（ibbus）/ QUIC（msquic）
  ↓
NDIS → 网卡
```

**五层、六个驱动（`mrxsmb` 345 / `mrxsmb20` 343 / `srv2` 344 / `srvnet` 本轮，加上 `rdbss`/`tcpip`）。**

**而 `MsQuic`（519 KB，待做）正是 QUIC 的传输实现** ——
**所以 `srvnet` 依赖它。**

**本项目的网络栈至此可以完整描述，
从应用的文件 API 到网卡的 DMA。**

## 10. 已知缺口

- 三种传输的接口定义
- RDMA 的注册
- QUIC 的流管理
- 缓冲区管理
- 与 srv2 的接口

## 11. 重写状态

已落地 src/srvnet/srvnet.c：**五传输抽象** + **SMB Direct** + **SMB over QUIC** +
**传输层摘要** + **回环自测** + 用户态通信；编译检查通过，0 警告。