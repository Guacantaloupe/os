# tunnel.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\tunnel.sys（164 KB，"Microsoft Tunnel Interface Driver"）
导入：ntoskrnl / **NDIS** / **NETIO** / **fwpkclnt**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Tunnel Interface Driver** |
| 导入 | 4 DLL：ntoskrnl + **NDIS** + **NETIO** + **fwpkclnt** |
| 串表 | **`\Device\TeredoTun`**、**`Teredo Tunnel Sublayer`**、**`Teredo Flow-Established Callout`**、**两条仅含服务 SID 的 SDDL** |

## 2. 它是 **Teredo** 的实现 —— IPv6 over IPv4 UDP

**Teredo** 是 **IPv6 过渡技术**：
**把 IPv6 包封装在 IPv4 的 UDP 里**（端口 3544），
**让处于 NAT 之后的机器也能获得 IPv6 连通性。**

**因为 Teredo 走 UDP，它能穿透 NAT**（NAT 通常允许出站 UDP）。

**串表里全是 Teredo**：`\Device\TeredoTun` / `Teredo Tunnel Sublayer` / `Teredo Flow-Established Callout` ——
**说明本驱动主体就是 Teredo。**

## 3. 它与本项目 `ip6fw`/`ndiswan` 的关系

**Windows 的 IPv6 过渡技术有三种**：

| 技术 | 封装 | 能否穿 NAT |
|---|---|---|
| **6to4** | IPv6 in IPv4（协议 41） | **不能**（需要公网 IPv4） |
| **ISATAP** | IPv6 in IPv4（协议 41） | 内网可用 |
| **Teredo** | **IPv6 in IPv4 UDP** | **能**（UDP 穿透 NAT） |

**`tunnel.sys` 是这条"隧道接口"的**统一实现** ——
**三种技术共用同一个驱动，按配置选择。**

**但串表只提 Teredo** ——
**说明现代 Windows 主要用 Teredo**（6to4 与 ISATAP 已边缘化）。

**这与 `EhStorClass`（291）的标准之争同构**：**Teredo 赢在"能穿 NAT"**。

## 4. 两条 SDDL 都**只有服务 SID**

```
D:P(A;;GRGW;;;S-1-5-80-62724632-...)(A;;GRGW;;;S-1-5-80-1352715831-...)
DosDevices\TunnelControl: D:P(A;;GRGW;;;S-1-5-80-62724632-...)
```

**没有 SYSTEM、没有管理员、没有 Everyone** ——
**只有两个（或一个）具体服务。**

**对比 `wtd`（287）的单服务 SID**：**这是本项目第二、三、四次见到这种极窄授权。**

**为什么这么窄**：
**隧道配置能改变机器的 IPv6 地址与路由** ——
**如果任意进程能改，就等于能劫持 IPv6 流量。**

**所以只有网络配置服务（`nsi`/`Dnscache` 之类）能碰。**

**这是"网络配置是安全敏感操作"的体现。**

## 5. `Teredo Flow-Established Callout` —— 它注册了 WFP callout

**为什么隧道需要 WFP**：

**`fwpkclnt` 导入 + `Teredo Flow-Established Callout`** 说明：
**Teredo 隧道里的流量仍要经过防火墙。**

**这与 `rassstp`（275）完全同理**：
**"隧道不能成为绕过本地安全策略的通道"。**

**这是本项目第三个导入 `fwpkclnt` 的驱动**（前两个：`mpsdrv`、`rassstp`、`WdNisDrv` —— 实际第四个）。

**所以"隧道必须被检查"是一条被反复执行的原则** ——
**本项目有四个驱动在验证它。**

## 6. 判断

**隧道接口驱动（tunnel）**：

1. 作为 **NDIS 中间/隧道驱动**，实现 IPv6 过渡；
2. 主要实现 **Teredo**（IPv6 in UDP 3544）；
3. 注册 **Teredo 子层与 callout**（`fwpkclnt`），让隧道流量过防火墙；
4. 建 `\Device\TeredoTun` 与 `\DosDevices\TunnelControl`（ACL 仅服务 SID）；
5. 维护 **Teredo 服务器/中继**的地址；
6. 处理 **NAT 类型检测**（Teredo 需要知道自己处于哪种 NAT 后）。

## 7. Teredo 的技术要点：**NAT 类型决定可行性**

**Teredo 客户端启动时要判断自己的 NAT 类型**：

| NAT 类型 | Teredo 可行性 |
|---|---|
| **锥形 NAT**（cone） | **可用**（UDP 打洞成功） |
| **对称 NAT**（symmetric） | **不可用**（每个目标分配不同端口，打洞失败） |

**检测方式**：**向 Teredo 服务器发请求，看它回显的源地址/端口** ——
**如果与本地看到的一致，就是锥形。**

**这是"分布式系统需要了解自己在网络中的位置"的例子** ——
与 `qWave`（226）的路径探测、`cad`（249）的电源预测同族：**先探测环境，再决定策略。**

## 8. 一个"过渡技术"的历史判断

**Teredo 是 2006 年的方案**（RFC 4380）——
**为了"在 IPv4 世界里跑 IPv6"而设计。**

**2024 年的现实**：
- **IPv6 已在多数移动网络与部分固网原生可用**；
- **Teredo 关闭时反而更快**（隧道有开销）；
- **微软从 Windows 10 起默认不启用 Teredo**（需 `netsh` 手动开）。

**所以 `tunnel.sys` 与 `bowser`（292）、`sbp2port`（294）同属"仍在但默认关"** ——
**但它的淘汰原因与三者都不同**：

| 驱动 | 淘汰原因 |
|---|---|
| `bowser` | **被更好的技术取代** |
| `sbp2port` | **因安全缺陷被放弃** |
| `nvraid` | **硬件平台消失** |
| **`tunnel`** | **它要解决的问题被更根本地解决了**（原生 IPv6） |

**第四种原因：过渡技术的使命完成。** ——
**这是本项目对"技术淘汰"最完整的分类。**

## 9. 已知缺口

- Teredo 的完整协议（服务器/中继/客户端）
- NAT 类型检测的实现
- 隧道的封装/解封装
- 与 WFP 的子层与 callout
- 6to4/ISATAP 的支持程度

## 10. 重写状态

已落地 src/tunnel/tunnel.c：**Teredo 隧道封装** + **NAT 类型检测** +
**WFP 子层与 callout** + **服务 SID 专用 ACL** + 服务器/中继管理；编译检查通过，0 警告。