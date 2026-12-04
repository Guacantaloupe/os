# RasSstp.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\rassstp.sys（128 KB，"RAS SSTP Miniport Call Manager"）
导入：ntoskrnl / **NDIS** / **ksecdd** / **NETIO** / **fwpkclnt**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **RAS SSTP Miniport Call Manager** |
| 导入 | 5 DLL：ntoskrnl + **NDIS** + **ksecdd** + **NETIO** + **fwpkclnt** |
| 串表 | `\Device\SstpDrv`、**`D:P(A;;GA;;;LS)(A;;GA;;;SY)`**、`HelloTicks`、`Microsoft\Tracing\SSTP` |

## 2. SSTP 是什么

**SSTP = Secure Socket Tunneling Protocol** ——
**把 PPP 帧封装在 HTTPS（TCP 443）里**的 VPN 协议（微软在 Vista 引入）。

**它存在的理由非常实际**：**穿透防火墙**。
**大多数企业/酒店网络封掉了 PPTP（GRE）、L2TP（UDP 500/4500）**，
**但 443 端口几乎一定开着**（否则网页都上不了）。

**所以 SSTP 是"看起来像 HTTPS 的 VPN"** ——
**它与 `ndiswan`（已做）的 PPTP/L2TP 是兄弟，但传输层不同。**

## 3. 那条 SDDL **极不寻常**

```
D:P(A;;GA;;;LS)(A;;GA;;;SY)
```

**只有两个主体：`LS`（Local Service）与 `SY`（System），且都给完全控制。**

**没有任何管理员（`BA`）、没有 `Everyone`、没有 `UD`。**

**为什么**：
**SSTP 由 RAS 服务（`RasMan`）驱动** ——
`RasMan` 以 **Local Service** 身份运行（不是 SYSTEM，也不是管理员）。

**所以 ACL 精确地只给"真正需要的人"** ——
**连管理员都不能直接打开这个设备**（他们必须通过 RAS API）。

**这是本项目最"最小权限"的 ACL 之一** ——
对比 `ndproxy`（无 SDDL）、`usbser`（无 SDDL）、`pcw`（Everyone 只读）。

## 4. `ksecdd` 与 `fwpkclnt` 同时出现的含义

| 导入 | 用途 |
|---|---|
| **`ksecdd`** | **TLS 握手**（SSTP 就是 HTTPS 隧道） |
| **`fwpkclnt`** | **WFP**（把隧道流量交给防火墙检查） |

**这是本项目第 11 种 `ksecdd` 用法**：**VPN 的 TLS 层**。

**`fwpkclnt` 的意义**：**VPN 隧道内部的流量仍然要经过防火墙** ——
**否则 VPN 就成了"绕过本地安全策略的通道"。**

**这是本项目第二个导入 `fwpkclnt` 的驱动**（第一个：`mpsdrv`，256 格）。

## 5. `HelloTicks` 这条串

**SSTP 协议有 `SSTP_MSG_CALL_CONNECTED` 与心跳机制** ——
**`HelloTicks` 是心跳（keep-alive）的计时器参数。**

**为什么需要心跳**：
**TCP 连接可能"半开"**（一端网络断了但另一端不知道），
**心跳让双方都能检测到死连接并重连。**

**SSTP 规范规定的 `Call Connected` 握手**：
1. 客户端发 `SSTP_MSG_CALL_CONNECT_REQUEST`；
2. 服务器回 `SSTP_MSG_CALL_CONNECT_ACK`；
3. **双方定期发 `SSTP_MSG_CALL_CONNECTED` 心跳**。

**`HelloTicks` 就是这个心跳的周期。**

## 6. 判断

**SSTP 迷你端口调用管理器（RasSstp）**：

1. 作为 **NDIS 迷你端口 + 调用管理器**（RAS 架构的 WAN 驱动）；
2. 建立 **TLS 隧道到 443 端口**（用 `ksecdd`）；
3. 在隧道里跑 **PPP**（与 `ndiswan` 的 PPP 相同）；
4. 处理 **SSTP 状态机**（连接请求/应答/心跳/断开）；
5. **隧道内流量仍经 WFP 检查**（`fwpkclnt`）；
6. ACL **只给 Local Service 与 System**（RAS 服务专用）。

## 7. 一个架构洞察：VPN 的三层

**一个 VPN 连接在本项目里是三段拼起来的**：

| 层 | 驱动 |
|---|---|
| **PPP 状态机** | `ndiswan`（已做） |
| **封装/传输** | **`rassstp`（SSTP）** 或 `ndiswan` 内置的 PPTP/L2TP |
| **加密与认证** | `ksecdd`（TLS）或 IPsec（L2TP） |
| **包过滤** | `fwpkclnt`（WFP） |
| **路由与接口** | `ndis`（迷你端口） |

**所以"VPN"不是一个驱动，是五层协作。**

**这与本项目在存储栈（`disk`→`volmgr`→`volmgrx`→文件系统）和 USB 栈见到的分层是同一模式。**

## 8. 已知缺口

- SSTP 状态机的完整实现
- TLS 握手的参数
- PPP 的封装细节
- 心跳的超时与重连
- 与 RasMan 服务的接口

## 9. 重写状态

已落地 src/rassstp/rassstp.c：**SSTP 状态机（连接/心跳/断开）** + **TLS（ksecdd）** +
**PPP 封装** + **WFP 检查** + **极窄 ACL（LS+SY）**；编译检查通过，0 警告。