# tcpip.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\tcpip.sys（3.33 MB，"TCP/IP Driver" 10.0.26100.9974）
.text VirtualSize **1944613 字节（1.85 MiB）** —— **本项目最大代码段**（超过 storport 的 1.32 MiB）。
INF：nettcpip.inf -> Class = **NetTrans**。

## 1. 形态

- FileDescription：TCP/IP Driver
- 导入：**818 个 / 9 个 DLL** —— 本项目导入最多

| DLL | 数量 | 说明 |
|---|---|---|
| ntoskrnl | 356 | 内核基础 |
| **NETIO.SYS** | **322** | WFP（Windows 过滤平台）全套 + NBL 处理 |
| **fwpkclnt.sys** | **54** | WFP 内核客户端：`FwpmEngineOpen0`/`FwpmBfeStateSubscribeChangesWithoutDevice0`/`FwpmSecureSocketAddAsync0` |
| NDIS.SYS | 50 | NBL 克隆/分片、直接 OID |
| **cng.sys** | 15 | BCrypt：哈希、**Encrypt/Decrypt**、GenerateSymmetricKey、GenRandom → IPsec/QUIC 加密 |
| **msrpc.sys** | 11 | NDR 编解码 + RPC 绑定（某些管理接口走 RPC） |
| ksecdd.sys | 7 | `AcceptSecurityContext`/`InitializeSecurityContextW`/`AcquireCredentialsHandleW` → **SSPI 服务端与客户端**（IPsec/IKE、SMB over TCP） |
| FLTMGR.SYS | 2 | 取文件名（用于按进程/路径的分流） |
| HAL.dll | 1 | 性能计数器 |

## 2. 串表揭示的现代特性

```
QUIC Connection Operations Queued        QUIC Worker Operations Queued/sec
Total stateless reset packets sent
Non-Preferred Destination IP Address
IPv4/IPv6 NBLs treated as non-prevalidated
CongestionAlgorithm     CongestionLimitedBytes
CompartmentGuid
ACK Invalid (subreason 0) (invalid ACK in SYN_SENT state)
compartment route set (IPNG)
ack path despite loopback fast path was requested
```

**QUIC 在 tcpip.sys 里**（worker 队列、无状态重置包计数）——
这说明 UDP 之上的 QUIC 传输由内核 TCP/IP 驱动直接承载，而不是用户态。
`CongestionAlgorithm`/`CongestionLimitedBytes` 是拥塞控制可插拔的证据。
`non-prevalidated` NBL 是**性能优化**：标记"这个缓冲已被上层预校验过"，省掉重复检查。

## 3. 判断

TCP/IP 驱动是**网络栈的核心**：

1. 注册 NETIO 提供方，处理 WFP 的 callout（322 + 54 个导入几乎都是 WFP）；
2. 收发走 NDIS NBL，做克隆/分片/预校验标记；
3. IPsec 用 ksecdd 的 SSPI + cng 的加解密；
4. **QUIC 在内核内实现**（worker 队列、无状态重置）；
5. 网络隔离舱（compartment）与 Guid 路由集；
6. 拥塞控制算法可插拔；
7. 部分管理接口走 RPC（msrpc 的 NDR）。

## 4. 已知缺口

- TCP 状态机与拥塞控制算法实现
- WFP callout 注册表
- QUIC 的 worker 模型与连接表
- IPsec 策略应用点
- NBL 预校验的判定位
- compartment 路由表结构

## 5. 重写状态

已落地 src/tcpip/tcpip.c：NETIO 提供方注册 + WFP 引擎打开 + NBL 预校验标记 + **compartment 路由表** +
**拥塞控制算法注册** + **QUIC worker/连接表与无状态重置计数** + IPsec(SSPI) 会话路径 + RPC 管理入口骨架；
编译检查通过，0 警告。**骨架级**（1.85 MiB 代码只取主干）。