# wanarp.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\wanarp.sys（"MS Remote Access and Routing ARP Driver"）
导入：ntoskrnl / NETIO / NDIS / **fwpkclnt**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **MS Remote Access and Routing ARP Driver** |
| 导入 | 4 DLL：ntoskrnl + NETIO + NDIS + **fwpkclnt** |
| 串表 | 两个设备（v4/v6）+ **四个策略开关** + WFP callout 名 |

## 2. 它是 RAS/VPN 的 ARP 代理

**拨号/VPN 连接（RAS）** 的对端在**点对点链路**上，没有真实以太网，所以没有 ARP。
但上层协议栈仍然要"解析 IP 到 MAC"。于是 **`wanarp` 做一个假的 ARP 层**：
对点到点接口，ARP 请求由它就地应答（把对端地址映射到链路层）。

**`\Device\WANARP`（v4）与 `\Device\WANARPV6`（v6）** 是两个独立实例，各有 DOS 链接。

## 3. 串表：四个策略开关，每个都对应一类真实问题

| 串 | 含义 |
|---|---|
| **`DisableSpoofingProtection`** | **防欺骗**：点对点链路上对端可能伪造源 IP，默认会校验；此项**关闭**该校验（兼容旧 RAS 服务器） |
| `EnableLinkDownAtStop` | 停止时**显式标记链路 down**，让上层立刻感知，而不是等待超时 |
| **`DisableNATOnS2SExternalInterface`** | **站点到站点（S2S）外部接口**上禁用 NAT |
| **`EnableNATOnDialInInterface`** | **拨入接口**上启用 NAT |

后两项是一对：**S2S VPN 的两个端点通常各自有独立子网，不能 NAT（否则路由不可达）；而拨入客户端共享服务器出口，需要 NAT**。这两个开关正好把两种场景分开。

## 4. `WANARP Ipv4 Send Callout`

这个串说明它也注册了 **WFP callout**（发送方向）——用于在数据包发出前做**源地址校验**
（防欺骗）或 NAT 处理。

## 5. 判断

**RAS 的 ARP/NAT 代理（wanarp）**：

1. 为点对点接口提供**虚拟 ARP 层**（v4 与 v6 各一个设备）：
   ARP 请求就地应答，把对端映射到链路层；
2. **WFP callout**（发送方向）做源地址防欺骗校验；
3. **NAT 策略按接口类型分档**：S2S 外部接口**不做 NAT**（否则子网路由不可达），
   拨入接口**做 NAT**（共享出口）；
4. 链路停止时显式 down（`EnableLinkDownAtStop`）；
5. 策略来自 `\Parameters` 键。

## 6. 已知缺口

- 虚拟 ARP 表的结构与老化
- 源地址校验的判定
- NAT 的实现（是否在 WFP 层做地址改写）
- v4/v6 两实例的差异
- 与 `raspppoe`/`ndiswan` 的接口

## 7. 重写状态

已落地 src/wanarp/wanarp.c：**虚拟 ARP 表（v4/v6 双实例）** + **四个策略开关判定（含 S2S/拨入的 NAT 分档）** +
**源地址防欺骗校验** + **发送 callout 骨架** + 链路 down 通知；编译检查通过，0 警告。