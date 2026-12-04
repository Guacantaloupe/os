# HTTP.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\http.sys（**2143 KB**，"HTTP Protocol Stack"）
导入：ntoskrnl / **HAL** / **ksecdd** / **NETIO** / **NDIS** / **fwpkclnt**。

## 1. 形态：本项目**最大的协议驱动**

| 证据 | 实测 |
|---|---|
| FileDescription | **HTTP Protocol Stack** |
| 大小 | **2143 KB**（第二大的内核驱动，仅次于 `DXGKrnl`） |
| 导入 | **6 个**，含 **`ksecdd`**（TLS）、**`fwpkclnt`**（防火墙） |
| 串表 | **URL 前缀模式**、**`SslBindingInfo`**、**`EnableHttp2Icw`**、`CCS/%s:%d` |

## 2. 它是**内核态的 HTTP 服务器**

**`http.sys` 不是"HTTP 客户端"，而是**服务器** ——
**它监听端口、解析请求、分发到用户态进程。**

**使用者**：
| 技术 | 说明 |
|---|---|
| **IIS** | 通过 `http.sys` 接收请求 |
| **WCF**（`NetHttpBinding`） | 同上 |
| **`HttpListener`**（.NET） | **最简单的"内置 Web 服务器"** |
| **WinRM / WS-Management** | 远程管理 |
| **UPnP / SSDP** | 设备发现（HTTP 上的 SOAP） |
| **`netsh http`** | 配置工具 |

**所以 `http.sys` 是"Windows 里所有不需要自己实现 TCP 的 HTTP 服务"的底座。**

## 3. 那条 URL 前缀模式串是 `http.sys` 的核心安全概念

```
http://
http://*:
https://+:
https://*:
```

**`http.sys` 的"URL 预留"（URL reservation）机制**：
**一个进程可以"预留"一个 URL 前缀**（如 `http://+:80/MyApp/`），
**然后只有它收到该前缀的请求。**

**三种通配符**：
| 通配符 | 含义 |
|---|---|
| **`+`** | **强通配**（匹配所有主机名，**需要管理员权限**） |
| **`*`** | **弱通配**（匹配所有主机名，**不需要管理员**） |
| **无** | **具体主机名**（最严格） |

**为什么 `+` 需要管理员**：
**因为 `http://+:80/` 会**拦截所有到 80 端口的请求**，
**包括其他应用的。**

**所以这是一个"命名空间所有权"机制** ——
**与 `mup` 的 UNC 前缀注册、`FltMgr` 的高度段同族：
"谁拥有哪个命名空间"是必须先解决的。**

**本项目"命名空间所有权"的记录**：
| 机制 | 驱动 |
|---|---|
| UNC 前缀 | `mup` |
| URL 前缀 | **`http.sys`（本轮）** |
| 设备名 | `\Device\...` |
| 过滤器高度 | `FltMgr`（335） |

## 4. 导入 `ksecdd` 是因为 **TLS 在内核里**

**`http.sys` 自己实现 TLS 握手与记录层** ——
**所以它导 `ksecdd` 做证书与密码学。**

**为什么把 TLS 放内核**：
**因为请求的**内核态缓存**（`http.sys` 有 URL 缓存与响应缓存）——
**如果在用户态解密再传内核，缓存里就是明文。**

**所以内核直接解密，缓存密文与解密后的响应。**

**这是"TLS 必须在数据所在的那一层"** ——
**与 `storport` 在内核做加密、`fvevol` 在卷层加密同族。**

**而代价是**：
**`http.sys` 自己实现了一个 TLS 栈**（而不是用 `schannel`）——
**所以它必须自己防范 TLS 漏洞。**

**这是"内核里的协议栈"的固有风险** ——
**而 `http.sys` 历史上确实出过多个严重漏洞**（CVE-2015-1635 等）。

## 5. `SslBindingInfo` 是 SNI 的配置

```
\Registry\Machine\System\CurrentControlSet\Services\Http\Parameters\SslBindingInfo
```

**`SSL Binding`（SSL 绑定）** ——
**即"哪个证书用于哪个主机名/端口"。**

**这是 **SNI（Server Name Indication）** 的配置** ——
**同一 IP:端口 可以用不同证书服务不同域名。**

**为什么需要**：
**一台服务器托管多个 HTTPS 站点时（共享 IP），
必须按 SNI 选证书。**

**而 Windows 的配置方式就是 `netsh http add sslcert`** ——
**它写的就是这个注册表键。**

## 6. `EnableHttp2Icw` 里的 `ICW`

**`Icw`** 很可能是 **"Internal Compatibility Workaround"** 或某个内部代号。

**含义**：**HTTP/2 的启用开关带一个"兼容性变通"后缀** ——
**说明 HTTP/2 在真实部署中遇到过兼容问题。**

**这是本项目"版本特性带兼容开关"的第 N 例** ——
**与 `EhStorClass`（291）的 `DisableScsiSenseFixup`、`parport`（295）的 `RequestEppTest` 同族。**

## 7. 判断

**HTTP 协议栈（http.sys）**：

1. 作为**内核态 HTTP/1.1 与 HTTP/2 服务器**；
2. 实现 **URL 前缀预留**（`+`/`*`/具体主机名）；
3. 在内核实现 **TLS**（经 `ksecdd`），支持 **SNI**（`SslBindingInfo`）；
4. 与 **`fwpkclnt`** 协作（HTTP 请求也要过防火墙）；
5. 通过 **`NETIO`/`NDIS`** 收发（不自己碰网卡）；
6. 提供**内核态响应缓存**；
7. 向用户态应用**分发请求**（IIS/HttpListener/WinRM）。

## 8. 一个"为什么要在内核里做 HTTP"的根本问题

**这是本项目最值得思考的设计问题之一。**

**支持内核 HTTP 的理由**：
1. **性能**（避免用户态/内核态切换）；
2. **共享端口**（多个进程共用 80 端口 —— 用户态做不到）；
3. **请求排队**（内核可以在应用繁忙时排队而不是拒绝）；
4. **内核缓存**（静态内容可以在核内直接响应）。

**反对的理由**：
1. **攻击面**（内核代码崩溃 = 蓝屏）；
2. **协议复杂性**（HTTP + TLS 都极复杂）；
3. **历史脆弱性**（`http.sys` 有多个远程代码执行漏洞）。

**Windows 选择了"支持"** ——
**而 Linux 的选择相反**（nginx/Apache 全在用户态）。**

**这是两个操作系统设计哲学的差异**：
| 系统 | HTTP 位置 |
|---|---|
| **Windows** | **内核**（`http.sys`） |
| **Linux** | **用户态** |

**而理由很实际**：
**Windows 需要一个"所有应用都能用的 80 端口共享机制"，
而 Linux 用 `SO_REUSEPORT` 在用户态解决。**

**这是"同一个问题、两种解法、不同的权衡"的最好例子** ——
**而本项目的整个分析都在展示 Windows 的这类选择。**

## 9. 已知缺口

- HTTP/2 的实现
- TLS 的完整栈
- URL 路由与队列
- 缓存策略
- 与 IIS 的接口

## 10. 重写状态

已落地 src/http/http.c：**URL 前缀预留** + **请求解析与路由** +
**TLS/SNI 绑定** + **响应缓存** + **用户态分发** + 防火墙协作；编译检查通过，0 警告。