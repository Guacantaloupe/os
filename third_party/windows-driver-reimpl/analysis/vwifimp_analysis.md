# vwifimp.sys 逆向分析记录

**来源**：DriverStore —— `...\netvwifimp.inf_amd64_5b4e660dcf69b651\vwifimp.sys`（88 KB）
导入：ntoskrnl / **NDIS** / WppRecorder / **vwififlt** / **NETIO**。

## 1. 形态：**虚拟 Wi-Fi 微型端口（软 AP）**

**`vwifimp` = Virtual WiFi Intermediate/Miniport** ——
**而它导入 `vwififlt`（Virtual WiFi Filter）。**

**两者一对**：
| 驱动 | 角色 |
|---|---|
| **`vwifimp`（本轮）** | **虚拟微型端口（对上层像一块网卡）** |
| `vwififlt` | **过滤器（在真实网卡上截取）** |

**所以架构是**：
```
真实 Wi-Fi 网卡（厂商迷你端口）
     ↓
vwififlt（过滤器：把一部分流量分给虚拟口）
     ↓
vwifimp（本轮：呈现为一块独立网卡）
     ↓
上层（ICS/软 AP）
```

**这是"一块物理网卡变成两块逻辑网卡"** ——
**与 `NdisImPlatform`（296）的绑定、`fse`（304）的流定向同族，
但这里是**在 Wi-Fi 上做虚拟化**。**

## 2. 那组 `Last*` 串说明它**缓存网络配置**

```
NetCfgInstanceId
DhcpDefaultGateway
LastIPv4 / LastIPv6
LastGWv4 / LastGWv6
LastDNSv4 / LastDNSv6
```

**为什么需要缓存**：
**因为虚拟网卡的**生命周期短**（软 AP 打开时才有）——
**而它需要**继承**物理网卡的配置（网关、DNS）才能工作。**

**所以 `Last*` 是"上一次已知良好配置"** ——
**而它在虚拟网卡重建时**回放**。**

**这是"虚拟设备的配置继承"** ——
**与 `WUDFRd`（352）的 `LifetimeID`、`volmgrx`（350）的 pack id 同族，
但这里继承的是**网络配置**。**

**而 `DhcpDefaultGateway`** 说明它也读 DHCP 状态 ——
**因为软 AP 的客户端需要 NAT 到物理网卡的网关。**

## 3. 判断

**虚拟 Wi-Fi 微型端口（vwifimp）**：

1. 作为 **NDIS 微型端口**，呈现一块**虚拟无线网卡**；
2. 与 **`vwififlt`** 配对（过滤器分流 + 微型端口呈现）；
3. 缓存**上次网络配置**（`LastIPv4/6`、`LastGWv4/6`、`LastDNSv4/6`）；
4. 读 **DHCP** 状态（`DhcpDefaultGateway`）；
5. 用户场景是**移动热点（Mobile Hotspot）/ Wi-Fi Direct**；
6. 用 **NETIO** 做包处理；
7. 体量 88 KB。

## 4. 一个"软 AP"的完整路径

**Windows 移动热点的路径**：
```
用户打开"移动热点"
     ↓
WLAN 服务 → vwififlt 创建虚拟口
     ↓
vwifimp（本轮）注册为 NDIS 微型端口
     ↓
ICS（或 winnat 368）提供 NAT
     ↓
客户端连上，拿到 192.168.137.x
```

**五层** ——
**而 `vwifimp` 是"让虚拟口看起来像真网卡"的那一层。**

**注意 NAT 有两套实现**（`IPNAT` 392 / `winnat` 368）——
**而移动热点用的是 ICS**（可能是老的 `IPNAT`）。

**所以一个"移动热点"串起了四个驱动** ——
**本项目第一次把这条链完整记录。**

## 5. 一个"虚拟网卡"的 NDIS 代价

**为什么需要 88 KB 才能做一块虚拟网卡**：
**因为 NDIS 微型端口要注册**几十个回调**：
```
MiniportInitializeEx / HaltEx / ResetEx
MiniportSendNetBufferLists / ReturnNetBufferLists
OID 查询与设置
电源管理（D0-D3）
统计
```

**而虚拟网卡**全都需要**（尽管它没有硬件）。**

**这是"NDIS 接口的固定成本"** ——
**与 `WintrustedRTProxy`（58 KB）的"KMDF 固定成本"同族。**

**两者的共同点是：框架的接口比实现大。**

## 6. 已知缺口

- 与 `vwififlt` 的协议
- 虚拟口的创建/销毁
- 配置继承的时机
- Wi-Fi Direct 的角色协商

## 7. 重写状态

已落地 src/vwifimp/vwifimp.c：**虚拟微型端口** + **配置缓存与继承** +
**NDIS 回调** + 与 `vwififlt` 协作；编译检查通过，0 警告。