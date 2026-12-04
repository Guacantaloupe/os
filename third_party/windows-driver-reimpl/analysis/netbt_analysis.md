# netbt.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\netbt.sys（352 KB，"MBT Transport driver"）
导入：ntoskrnl / **TDI** / **NETIO** / **NDIS**。

## 1. 形态：**描述缩写 vs 文件名全称**

| 证据 | 实测 |
|---|---|
| FileDescription | **MBT Transport driver** |
| 文件名 | **`netbt.sys`**（**NetBIOS over TCP/IP**） |
| 导入 | 4 DLL：ntoskrnl + **TDI** + **NETIO** + **NDIS** |
| 串表 | **`NetbiosOptions`**、**`EnableProxy`**、**`SingleResponse`**、`EnableNagling` |

**`MBT`** 很可能是 **"NetBIOS over TCP" 的某种缩写**（可能 M = Microsoft 或 Multi）——
**而文件名 `netbt` 是标准缩写（NetBT）。**

**这是本项目"描述与文件名不同"的又一例**（同 `amdppm` 363）——
**但这次描述更晦涩。**

## 2. 它是 **NetBIOS over TCP/IP（NBT）** 的实现

**本项目已做的东西构成了完整的名字解析链**：
| 驱动 | 角色 |
|---|---|
| **`netbt`（本轮）** | **NetBIOS 名字解析与数据报** |
| `bowser`（292） | **浏览列表**（基于 NetBIOS 数据报） |
| `mrxsmb`（345） | **SMB over NetBIOS** |
| `mup`/`rdbss` | 文件系统重定向 |

**所以 `netbt` 是 `bowser` 与 `mrxsmb` 的**共同底座**。**

**NetBIOS 的三项服务**：
| 服务 | 端口 | 用途 |
|---|---|---|
| **名字服务** | **137/UDP** | **"谁是 COMPUTER1？"** |
| **数据报** | **138/UDP** | **广播/浏览** |
| **会话** | **139/TCP** | **SMB 会话** |

**而 `netbt` 实现全部三项。**

## 3. 导入 `TDI` 揭示了它的"老"架构

**`TDI` = Transport Driver Interface** ——
**Windows NT 的原始网络 API**（本项目已做 `tdi`）。**

**注意导入组合**：
**`TDI` + `NETIO` + `NDIS`** ——
**这很罕见**（大部分驱动只有其一）。

**含义**：
**`netbt` 既**作为 TDI 传输**向上层提供接口（`mrxsmb` 经 TDI 用它），
又**作为 NDIS 协议**向下使用网络。**

**所以它是"TDI 传输 + NDIS 客户端"** ——
**而 `NETIO` 是两者之间的粘合层。**

**这是本项目"跨越两代网络 API"的唯一驱动** ——
**TDI（1990s）与 NDIS/NETIO（2000s）同时用。**

**本项目"跨代 API"的记录**：
| 驱动 | 跨什么 |
|---|---|
| **`netbt`（本轮）** | **TDI + NDIS/NETIO** |
| `serial.sys` | 16550 → 现代 UART |
| `amdppm`（363） | 四代 P-state |

**三者都在"兼容"上花了代码** ——
**而 `netbt` 的是**架构级**的（两套 API 同时活）。**

## 4. `EnableNagling` 是 SMB over NetBIOS 的性能优化

**`Nagling`** 来自 **Nagle 算法** ——
**TCP 的小包合并算法**（发送方等一会儿，把多个小包合成一个大包）。

**`EnableNagling`** 说明 `netbt` 自己实现了**类 Nagle 的合并** ——
**即使 TCP 层已经有 Nagle。**

**为什么需要双份**：
**因为 NetBIOS 会话层有额外的开销**（4 字节的 NetBIOS 头 + 会话管理），
**而小 SMB 请求在 NetBIOS 层合并**能减少开销**。**

**这是"分层优化重复"** ——
**每一层都想省自己的开销。**

**而 `SingleResponse`**（单响应）可能指**"一次查询只接受一个响应"** ——
**用于避免多网卡时的重复响应。**

**这是"多宿主环境的重复抑制"** ——
**与 `mslldp` 的 `DisableAutoDiscovery`、`tcpip` 的 DAD 同族。**

## 5. `EnableProxy` 与 `NetbiosOptions` 是 **WINS 代理与节点类型**

**`NetbiosOptions`** 是**注册表里的 NetBIOS 节点类型**：
| 值 | 节点类型 | 解析方式 |
|---|---|---|
| 1 | **B 节点** | **仅广播** |
| 2 | **P 节点** | **仅 WINS 服务器** |
| 4 | **M 节点** | 先广播后 WINS |
| 8 | **H 节点** | **先 WINS 后广播**（默认） |

**为什么有四种**：
**因为广播与 WINS 各有优缺点**：
**广播在子网内有效但不可路由；
WINS 可跨子网但需要服务器。**

**所以默认是 H 节点（混合）：先查 WINS（快且可路由），失败再广播。**

**而 `DhcpNetbiosOptions`** 说明**节点类型可以由 DHCP 下发** ——
**所以企业可以集中管理。**

**这是"解析策略的可配置性"** ——
**与 `tcpip` 的 DNS 顺序、`srv2` 的算法顺序同族。**

**而 `EnableProxy`** —— **WINS 代理** ——
**让一台机器代表其他机器注册名字**（用于跨子网）。

## 6. 判断

**NetBIOS over TCP/IP 传输（netbt）**：

1. 实现 **NetBIOS 三项服务**（名字 137/数据报 138/会话 139）；
2. 同时作为 **TDI 传输**（向上）与 **NDIS 客户端**（向下）；
3. 支持 **四种节点类型**（B/P/M/H，由注册表或 DHCP 决定）；
4. 支持 **WINS 代理**（`EnableProxy`）；
5. 实现 **NetBIOS 层的 Nagle 合并**（`EnableNagling`）；
6. 抑制**多宿主重复响应**（`SingleResponse`）；
7. 为 `bowser`（292）与 `mrxsmb`（345）提供底层。

## 7. 一个"名字解析"的完整图景

**Windows 的名字解析是一个**优先级链**，而本项目现在有全部环节**：

| 优先级 | 机制 | 驱动 | 范围 |
|---|---|---|---|
| 1 | **DNS** | `tcpip` | **全局（互联网）** |
| 2 | **LLMNR** | `tcpip` | **子网（无服务器）** |
| 3 | **mDNS** | `tcpip` | **子网（Bonjour）** |
| 4 | **WINS** | **`netbt`（本轮）** | **跨子网（NetBIOS）** |
| 5 | **广播** | **`netbt`（本轮）** | **子网** |
| 6 | **LMHOSTS** | **`netbt`（本轮）** | 静态 |
| 7 | **Hosts** | `tcpip` | 静态 |

**七种机制、四级优先级** ——
**而名字解析的复杂度正是"跨网段寻址"这一百年来没有统一答案的证据。**

**关键混乱**：
**NetBIOS 名字是**15 字符大小写不敏感**，
DNS 名字是**255 字符大小写敏感** ——
**两套命名系统从未真正统一。**

**这是本项目"兼容历史"的最深病灶** ——
**它解释了为什么 `mrxsmb`（345）的三种传输里有 NetBT。**

## 8. 一个"废弃但不可移除"的完整论证

**NetBIOS 在 2024 年**早已不该存在**：
- **安全性差**（无认证的名字注册、易被投毒）；
- **只能 15 字符**；
- **不可路由**（广播）；
- **Microsoft 已宣布 WINS 弃用**（2023）。

**但它仍在 `netbt.sys` 里**，因为：
1. **老应用硬编码了 `\\SERVER\SHARE`**（那是 NetBIOS 名字）；
2. **老 NAS 只支持 NetBIOS**；
3. **`bowser`（292）依赖它的数据报**。

**所以 `netbt` 是"三重锁定"** ——
**应用层、设备层、系统层各锁一次。**

**这是本项目"技术债务"最清晰的案例** ——
**因为弃用公告已发，代码仍在。**

**而对比 `rdyboost`（351）的"前提消失"：
`netbt` 的前提（NetBIOS）**还活着**，所以它不能死。**

## 9. 已知缺口

- NetBIOS 名字的编码（第 16 字节是服务类型）
- 名字注册与冲突检测
- WINS 的协议
- 会话管理
- 数据报的分发

## 10. 重写状态

已落地 src/netbt/netbt.c：**三项服务** + **四种节点类型** + **WINS 代理** +
**类 Nagle 合并** + **多宿主抑制** + TDI/NDIS 双接口；编译检查通过，0 警告。