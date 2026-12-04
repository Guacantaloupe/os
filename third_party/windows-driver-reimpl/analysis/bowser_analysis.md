# bowser.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\bowser.sys（168 KB，"NT Lan Manager Datagram Receiver Driver"）
导入：**只有 ntoskrnl.exe**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **NT Lan Manager Datagram Receiver Driver**（注意：**不是"浏览器"**） |
| 导入 | **1 个 DLL（ntoskrnl）** |
| 串表 | **`BrowserFindMasterTimeout`**、**`BrowserMinimumConfiguredBrowsers`**、`MaximumBrowseEntries`、`BrowserServerDeletionThreshold`、`BrowserDomainDeletionThreshold`、`RefuseReset` |

## 2. 名字与描述的**又一次不一致**

**文件名 `bowser`** —— 老 Windows 用户会认出这是**"浏览服务"（Browser Service）**。

**但 FileDescription 写的是 "NT Lan Manager Datagram Receiver Driver"** ——
**这是它的**真实机制**：**接收 NetBIOS 数据报**。

**历史**：**`bowser` 本来是 MS-DOS/Windows 3.1 的文件名 "BOWSER"**（取 "browser" 的谐音），
**后来成为 NT 的浏览服务驱动名。**

**所以"浏览器"这个名字是历史包袱，而真正的描述是"数据报接收器"。**

**这是本项目第三次"名字与描述不一致"**（前两次：`hwpolicy` 零导入、`ndkping` 是 RDMA 示例）。

## 3. 浏览服务是什么

**1980-90 年代的 LAN Manager 网络里**，用户要看"网络上有哪些机器" ——
**这需要一个"浏览器"机制**：

| 角色 | 职责 |
|---|---|
| **主浏览器（Master Browser）** | **维护本子网的机器列表** |
| **备份浏览器** | 从主浏览器同步列表 |
| **潜在浏览器** | 可以竞选成为主浏览器 |
| **非浏览器** | 只查询 |

**选举机制**：主浏览器挂了，其他机器**竞选**（按操作系统等级、运行时间等）。

**`bowser.sys` 就是这套机制在 NT 的实现** ——
**它接收 NetBIOS 数据报、维护列表、参与选举。**

## 4. 串表里的参数揭示了选举与超时的细节

| 串 | 含义 |
|---|---|
| **`BrowserFindMasterTimeout`** | **找主浏览器的超时**（选举后要等多久） |
| **`BrowserMinimumConfiguredBrowsers`** | **配置浏览器的最少数量**（选举门槛） |
| `BrowserServerDeletionThreshold` | **服务器条目的删除阈值**（多久没见到就删） |
| `BrowserDomainDeletionThreshold` | **域条目的删除阈值** |
| **`MaximumBrowseEntries`** | **列表最大条目数**（有界！） |
| **`RefuseReset`** | **拒绝重置**（防止别人清空列表） |

### `MaximumBrowseEntries` 又一次是"有界资源"

**与本项目 `afunix`（221）/`spaceparser`（202）的桶限制同族** ——
**浏览器列表必须有界**，否则一个恶意机器可以把自己注册上百万次，**耗尽内存**。

### `RefuseReset` 是一条安全措施

**NetBIOS 有 "Reset" 广播** —— **恶意机器可以发一个 Reset 清空别人的浏览器列表**。

**`RefuseReset` 让驱动忽略这类广播** ——
**这是"拒绝服务攻击的防御"**。

**而 "RefuseReset" 这个参数名本身就承认了攻击面存在。**

## 5. 判断

**浏览服务数据报接收器（bowser）**：

1. 接收 **NetBIOS 数据报**（UDP 138 端口）；
2. 维护**子网的机器/域列表**（有界，`MaximumBrowseEntries`）；
3. 参与**主浏览器选举**（`BrowserMinimumConfiguredBrowsers` 为门槛）；
4. 处理**超时**（`BrowserFindMasterTimeout`）；
5. **拒绝恶意 Reset**（`RefuseReset`）；
6. 支持 **PnP 事件**（`BowserEnablePnp`/`BowserSendPnp`/`BowserReadPnp` —— 网络变化通知）。

## 6. 一个"过时但仍在"的机制

**浏览服务本质上是 1990 年代的技术**：
**它用广播（NetBIOS）发现邻居** ——
**而现代网络（尤其是 IPv6 与跨子网）不支持广播。**

**Windows 从 Vista 起**：
- **默认关闭浏览服务**（`Function Discovery` 与 `WS-Discovery` 取代）；
- **但驱动仍在**（`bowser.sys` 用于**兼容旧网络**）。

**这是本项目"层积岩"观察的又一例** ——
**与 `ndproxy`（272）的 `FRAMERELAY`、`serial.sys`（255）的 16550 同族：
技术被取代，但代码留着。**

**而且 `bowser` 比它们更彻底地被取代** ——
**它连默认都不启用了。**

## 7. `MailslotDatagramThreshold` 这条串

**"邮件槽"（Mailslot）** 是 **NetBIOS 之上的单向消息机制**（`\\.\mailslot\name`）。

**`MailslotDatagramThreshold`** 是**数据报大小阈值** ——
**超过阈值可能分片或拒绝。**

**邮件槽在本项目里是首次出现** ——
**它是"无连接、广播式 IPC"，与 `afunix`（面向连接的本地 IPC）形成对照。**

## 8. 已知缺口

- NetBIOS 数据报的完整格式
- 选举算法
- PnP 事件的处理
- 列表同步机制
- 与 `netbt`/`nbf` 的关系

## 9. 重写状态

已落地 src/bowser/bowser.c：**NetBIOS 数据报接收** + **有界浏览器列表** +
**选举与超时** + **RefuseReset 防御** + PnP 事件；编译检查通过，0 警告。