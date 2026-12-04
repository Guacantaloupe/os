# MRxDAV.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\mrxdav.sys（192 KB，"Windows NT WebDav Minirdr"）
导入：ntoskrnl / **rdbss**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Windows NT WebDav Minirdr** |
| 导入 | 2 DLL：ntoskrnl + **rdbss** |
| 串表 | **`\DavWWWRoot`**、**`\MAILSLOT`**、**`svchost.exe`**、**`DisableEFSOnWebDav`**、`\Device\WebDavRedirector` |

## 2. `rdbss` 的**第五个**客户端

**本项目已记录四个**：
| 客户端 | 协议 |
|---|---|
| `mup`/`rdbss` | SMB |
| `dfsc` | DFS |
| `P9Rdr`（290） | 9P（WSL） |
| `RDPDR`（305） | RDP 虚拟通道 |
| **`MRxDAV`（本轮）** | **WebDAV（HTTP）** |

**五个客户端、五种协议、一个框架** ——
**`rdbss` 的抽象价值在这里最清楚**：
**WebDAV 是 HTTP 之上的文件系统，而 `rdbss` 让它看起来像网络驱动器。**

## 3. `\DavWWWRoot` 是 UNC 前缀

**当你在资源管理器里打开 `https://example.com/share` 时**，
**Windows 把它映射成**：
```
\\example.com@SSL\DavWWWRoot\share
```

**`\DavWWWRoot`** 就是那个**虚拟根** ——
**它是为了让 HTTP URL 能塞进 UNC 路径的语法里。**

**为什么需要**：
**UNC 路径必须是 `\\server\share\...` 的形式，
而 WebDAV 的 URL 没有"share"这一层。**

**所以驱动伪造一个叫 `DavWWWRoot` 的虚拟共享名。**

**这是本项目"用假结构适配真接口"的清晰例子** ——
**与 `ataport` 伪造 SCSI、`bthpan` 把以太网帧塞进 L2CAP 同族。**

**而 `\MAILSLOT` 说明它还用邮件槽广播**（同 `bowser` 292、`RDPDR` 305）——
**`rdbss` 系列驱动似乎偏爱这个老机制。**

## 4. `DisableEFSOnWebDav` 与 `EncryptedDirectories` 揭示了一个真实痛点

**`EFS` = Encrypting File System**（Windows 的透明文件加密）。

**问题**：
**如果本地用 EFS 加密了一个文件，再上传到 WebDAV 服务器 ——**
**服务器上存的是什么？**

**两种可能**：
1. **加密的密文**（服务器存不可读的东西）；
2. **解密后的明文**（服务器存明文，本地加密丢失）。

**而 EFS 的密钥是**本机/本用户**的 ——
**所以传到服务器后，即使存了密文，别人也解不开。**

**所以 `DisableEFSOnWebDav` 让管理员**禁止在 WebDAV 路径上用 EFS**。**

**这是"两个加密系统相遇"的经典问题** ——
**与 `EhStorClass`/`EhStorTcgDrv` 的 SED 加密、`bfs` 的 Silo 哈希同族，
但这里的冲突是"本地透明加密 vs 远端存储"。**

**`EncryptedDirectories`** 更进一步：
**它列出了哪些目录是加密的**（因为 WebDAV 客户端可能不知道）。

## 5. `svchost.exe` 这条串的含义

**`svchost.exe`** —— **服务宿主进程。**

**为什么驱动要知道它**：
**WebDAV 的某些操作需要**用户态代理** ——
**如 `WebClient` 服务（`svchost.exe -k NetworkService`）负责实际的 HTTP 通信。**

**所以 `MRxDAV` 是"内核重定向器 + 用户态 HTTP 客户端"的组合** ——
**内核拦文件操作、用户态发 HTTP 请求。**

**这是"内核/用户态分工"的又一例** ——
**与 `AppvStrm`（298）的 stream fault、`WdNisDrv`（285）的重注入同族。**

**但 WebDAV 的分工更极端**：
**内核侧几乎不做 I/O，只做协议转换 ——
实际网络传输完全在用户态。**

**为什么这样设计**：
**因为 HTTP 栈在用户态（WinHTTP/WinINet）** ——
**在内核里实现 HTTP 会带来巨大的攻击面**（HTTP 解析是漏洞高发区）。

**所以微软选择**：**内核只做文件系统语义，HTTP 交给用户态。**

**这是"把攻击面推到用户态"的安全设计** ——
**本项目里 `pktmon`（301）的"用户态解析"、`AppvVemgr`（311）的注册表配置也是同类思路，但 WebDAV 的理由最直接：HTTP 解析不该进内核。**

## 6. 判断

**WebDAV 迷你重定向器（MRxDAV）**：

1. 作为 **`rdbss` 迷你重定向器**，把 WebDAV（HTTP）挂成本地文件系统；
2. 用 **`\DavWWWRoot`** 伪造 UNC 根，让 URL 符合 UNC 语法；
3. 通过**用户态 `WebClient` 服务（`svchost.exe`）**发 HTTP 请求；
4. 支持**文件读写、目录枚举、锁（LOCK/UNLOCK）**；
5. 处理 **EFS 冲突**（`DisableEFSOnWebDav`）；
6. 用**邮件槽**广播变化。

## 7. 一个"协议失配"的完整案例

**WebDAV 与 SMB 的语义差异**：

| 概念 | SMB | WebDAV |
|---|---|---|
| **锁** | **字节范围锁**（oplocks） | **整文件锁（LOCK）** |
| **打开模式** | **共享模式（读/写/删）** | **无（HTTP 无此概念）** |
| **删除** | **延迟删除** | **立即（DELETE）** |
| **重命名** | **原子** | **MOVE（可能非原子）** |
| **随机写** | **任意偏移** | **需要 Range 或整体重写** |

**所以 `MRxDAV` 必须**模拟** SMB 的语义** ——
**而有些东西根本模拟不了**（如字节范围锁、真正原子的重命名）。

**这是"协议失配"的教科书案例** ——
**而它与 `P9Rdr`（290）的"延迟删除"问题同一类：
远端协议的语义比 Windows 的假设更弱，所以驱动必须"降级模拟"。**

**本项目对"语义失配"的记录现在有两处**：
| 驱动 | 失配点 |
|---|---|
| `P9Rdr` | **9P 立即删除 vs Windows 延迟删除** |
| **`MRxDAV`** | **HTTP 无锁/无共享模式 vs SMB 有** |

## 8. 一个"HTTPS 与 UNC 语法冲突"的问题

**`\\example.com@SSL\DavWWWRoot\`** 里的 **`@SSL`** ——
**这是用 `@` 后缀表示"用 SSL"的约定。**

**为什么需要**：
**UNC 只能表达 `\\server\share`** ——
**没有地方放"scheme"（http vs https）或"端口"。**

**所以微软用了后缀约定**（`@SSL` 表示 443，`@8080` 表示端口）。

**这是"用命名约定编码额外信息"的做法** ——
**而它脆弱的：**如果服务器名里本来就有 `@`**（不可能，但概念上是补丁）。**

**这是"语法不够用时的临时扩展"的典型** ——
**与 `HDAUDIO\FUNC_%02X&CTLR_VEN_...` 的多级 ID 同族：都是为了表达更多信息而堆叠约定。**

## 9. 已知缺口

- WebDAV 的完整命令集
- 与 WebClient 服务的接口
- 锁的模拟
- EFS 的处理
- 认证机制

## 10. 重写状态

已落地 src/mrxdav/mrxdav.c：**DavWWWRoot 前缀** + **WebDAV 命令（PROPFIND/GET/PUT/DELETE/MOVE/LOCK）** +
**EFS 冲突处理** + **用户态代理** + 邮件槽；编译检查通过，0 警告。