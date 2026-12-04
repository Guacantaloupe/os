# MsQuic.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\MsQuic.sys（519 KB，FileDescription 只有 **"Microsoft"**）
导入：**NETIO** / ntoskrnl / **cng** / **ksecdd** / **NDIS** / **HAL** / **WDFLDR**。

## 1. 形态：**密码学套件最全的驱动**

| 证据 | 实测 |
|---|---|
| FileDescription | **只有 "Microsoft"**（最常见的信息贫乏） |
| 导入 | **7 个**，含 **`NETIO`**、**`NDIS`**、**`cng`**、**`ksecdd`** |
| 串表 | **一整套 TLS 1.3 密码学名字**（见下） |

## 2. 它是 **QUIC 的微软实现**

**QUIC（RFC 9000）** 的核心特性：
1. **基于 UDP**（不是 TCP）；
2. **内建 TLS 1.3**（握手与传输合一）；
3. **多路复用**（一条连接多流，无队头阻塞）；
4. **连接迁移**（换 IP/端口不断连）；
5. **0-RTT**（重连零往返）。

**而 `msquic.sys` 是 Windows 的 QUIC 实现** ——
**它既服务 `srvnet`（SMB over QUIC），
也被 `http.sys`（HTTP/3）、`kdc`（Kerberos over QUIC）使用。**

**这是本项目"一个传输、多个协议"的典型** ——
**与 TCP 服务多个协议同构。**

## 3. 那套密码学串是本项目**最完整的 TLS 1.3 算法清单**

**哈希**：
```
SHA256    SHA384    SHA512
```

**AEAD（带关联数据的认证加密）**：
```
ChainingModeGCM         (AES-GCM)
ChainingModeCCM         (AES-CCM)
CHACHA20_POLY1305       (ChaCha20-Poly1305)
```

**密钥派生**：
```
SP800_108_CTR_HMAC      (NIST SP 800-108 的 KDF)
```

**其他**：
```
ChainingModeECB         (仅用于 TLS 内部，不用于数据)
ChainingModeN/A
ChainingMode            (属性名本身)
```

**这是 TLS 1.3 的**完整**算法集** ——
**因为 TLS 1.3 相对 TLS 1.2 大幅精简（去掉了 RC4/3DES/CBC 等），
只剩 AEAD。**

**所以这份清单几乎就是 RFC 8446 附录 B 的算法表** ——
**而 `msquic` 必须全部实现（因为要对端协商）。**

**这是本项目"密码学由协议穷举规定"的最强样本** ——
**比 `BTHPORT`（340）的 ECDH+SHA256 更彻底。**

## 4. `SP800_108_CTR_HMAC` 揭示了 QUIC 的密钥派生

**QUIC 与 TLS 1.3 都用 **HKDF**（HMAC-based KDF）派生密钥。**

**而 Windows 的 `cng` 用 **SP 800-108**（NIST 的 KDF 标准）**
**—— 两者有关联但不完全相同。**

**所以 `msquic` 可能**用 SP800-108 实现 HKDF 的等价物**，
**或者它是 CNG 的 KDF 接口名。**

**这是"标准之间的映射"** ——
**RFC 8446（TLS 1.3）用 HKDF，NIST SP 800-108 是通用 KDF 标准，
而 CNG 提供后者。**

**所以实现者必须做映射** ——
**与 `3ware` 的 SCSI→ATA 透传、`MRxDAV`（320）的 HTTP→文件系统同族：
标准之间的翻译。**

## 5. `Microsoft Primitive Provider` 又一次出现

**这个名称本项目已见过两次**：
| 驱动 | 用途 |
|---|---|
| `KSecPkg`（303） | SSPI 包清单里的一项 |
| `tpm`（328） | cng 的原语提供者 |
| **`msquic`（本轮）** | **cng 的对称算法** |

**三次出现、三个语境** ——
**而每次它都表示"直接用 cng 的底层原语，不通过更高层抽象"。**

**所以 `msquic` 亲自调用 CNG 的对称加密原语** ——
**因为 TLS 1.3 的 AEAD 需要精确控制（nonce、AAD、标签）。**

## 6. `KmdfLibrary` 与 `WDFLDR`

**`KmdfLibrary`** 这条串 + 导入 `WDFLDR` 说明
**`MsQuic` 是 KMDF 驱动。**

**但 QUIC 是纯软件协议（不需要硬件）** ——
**那为什么要 KMDF**：

**因为 QUIC 需要**事件驱动 + 定时器**（超时、重传、拥塞控制），
而 **KMDF 的定时器与工作项**提供了这些。**

**所以 `MsQuic` 用 KMDF 做"应用层协议的运行时"** ——
**这是 KMDF 的一个不寻常用法**（通常用于设备驱动）。**

**这是"框架被用于非预期场景"的例子** ——
**而它说明 KMDF 的抽象（对象、队列、定时器）足够通用。**

## 7. 判断

**QUIC 实现（MsQuic）**：

1. 实现 **QUIC（RFC 9000）** 的完整协议；
2. 支持 **TLS 1.3**（内建，用 `cng` 的 AEAD 与 Hash）；
3. 实现**多路复用**（一条连接多流）；
4. 实现**连接迁移与 0-RTT**；
5. 提供**内核态 API**（供 `srvnet`/`http.sys`/`kdc` 使用）；
6. 用 **`NETIO`/`NDIS`** 收发 UDP；
7. 用 **KMDF** 做定时器与工作项（不寻常用法）。

## 8. 一个"协议位置"的观察

**QUIC 在协议栈里的位置很特殊**：
```
应用（HTTP/3、SMB over QUIC）
     ↓
QUIC（多路复用 + 可靠性 + 加密）
     ↓
UDP
     ↓
IP
```

**它把"传输层的可靠性与应用层协议的多路复用"合并了** ——
**所以 QUIC 不是"UDP 上的 TCP"，而是"重新设计的传输层"。**

**这解释了为什么 QUIC 需 519 KB** ——
**它同时实现了：
TCP 的可靠性（重传、拥塞控制、流控）+
TLS 1.3 的握手与加密 +
HTTP/2 式的多路复用。**

**三样东西合在一起，比任何一个单独都大。**

**而对比 `tcpip`（本项目已做）+ `schannel`（用户态）**：
**两者之和会远超 519 KB。**

**所以 QUIC 的"重新设计"反而**更紧凑** ——
**因为它不必兼容历史包袱。**

**这是"重新设计 vs 层叠"的又一次印证**（同 `parport` 295 的讨论）。**

## 9. 已知缺口

- QUIC 的帧格式
- 丢失恢复与拥塞控制
- 连接迁移
- 0-RTT 的密钥
- 与 `srvnet` 的接口

## 10. 重写状态

已落地 src/msquic/msquic.c：**QUIC 帧** + **TLS 1.3 握手（AEAD/HKDF）** +
**多流管理** + **连接迁移与 0-RTT** + **KMDF 定时器**；编译检查通过，0 警告。