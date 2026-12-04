# NdisImPlatform.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\NdisImPlatform.sys（164 KB，"Microsoft Network Adapter Multiplexor"）
导入：ntoskrnl / **NDIS** / **NETIO**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Network Adapter Multiplexor** |
| 导入 | 3 DLL：ntoskrnl + **NDIS** + **NETIO** |
| 串表 | **`CreateTeam`**、**`IfNetLuid`/`IfGuid`**、**`\Device\NdisImPlatformControl`**、**一条 `NS` 主体的 SDDL** |

## 2. 它就是 **NIC 组合（NIC Teaming / LBFO）** 的实现

**"Multiplexor"** 说明了一切：**把多块物理网卡多路复用成一块逻辑网卡**。

**Windows 的 `LBFO`（Load Balancing / Failover）** 就是它 ——
**在"服务器管理器"里配置的"NIC 组合"由这个驱动实现。**

**`CreateTeam` 这条串直接印证** —— **"创建组合"是它的核心操作。**

## 3. 与本项目 `l2bridge`（247 格）的区别

**两者都涉及多网卡，但目的完全不同**：

| 驱动 | 做什么 |
|---|---|
| `l2bridge` | **桥接**（把帧从一个网卡转到另一个，跨网段） |
| **`NdisImPlatform`** | **组合**（多网卡当一块用，同网段） |

**桥接是"连接两个网络"，组合是"增强一个网络"。**

**这是本项目第一次把这两个概念并置** ——
**它们经常被混淆，但机制相反。**

## 4. 那条 SDDL 出现了 `NS`

```
D:P(A;;GA;;;SY)(A;;GA;;;NS)(A;;GA;;;BA)(A;;GR;;;WD)
```

**`NS` = Network Service**（内置服务账户）。

**本项目第一次见到 `NS`**（此前有 `LS`＝Local Service、`RC`＝Restricted Code、`UD`、`AC`、`IU`）。

**为什么给 Network Service 完全控制**：
**NIC 组合的配置由网络服务（或 `nsi`/`wlansvc` 一类）执行** ——
**组合是网络管理操作。**

**而 `WD`（Everyone）只有读** —— **任何人都能看组合状态，但只有管理员/网络服务能改。**

**`\DosDevices\Global\` 前缀也值得注意**：
**`Global\` 表示跨会话可见**（不只是当前登录会话）——
**因为组合是机器级配置，不是用户级。**

## 5. 串表里的诊断消息

**`ProcessConfigurationChange reverting find`** ——
**"处理配置变更时回退了查找"** ——
**说明配置变更可能失败并回滚。**

**`IfNetLuid`/`IfGuid`** 是**网络接口的两个标识**：
- **LUID**（Locally Unique Identifier）—— 运行期标识，重启后变；
- **GUID** —— 持久标识，跨重启。

**组合必须同时跟踪两者** ——
**因为组合成员可能在重启后换了 LUID，但 GUID 不变。**

**这是"持久标识 vs 运行期标识"的典型问题** ——
与 `TsUsbFlt` 的接口 GUID、`bthpan` 的 `MiniportName` 同族。

## 6. 判断

**网络适配器多路复用器（NdisImPlatform）**：

1. 作为 **NDIS 中间驱动（IM driver）**，把 N 块物理网卡组合成 1 块虚拟网卡；
2. 实现 **LBFO 模式**：**动态（Dynamic）/ 独立（Independent）/ 静态组合 / 交换机独立（Switch Independent）**；
3. 处理**故障转移**（一块网卡断了，流量切到其它）；
4. 处理**负载均衡**（按哈希/流分发到多块网卡）；
5. 用 **LUID 与 GUID** 双标识跟踪成员；
6. 通过 **`\Device\NdisImPlatformControl`** 提供配置接口（`CreateTeam` 等）；
7. ACL 给 **`NS`（Network Service）** 完全控制。

## 7. 一个"负载均衡在多网卡上"的根本难题

**单条 TCP 连接的流量只能走一块网卡** ——
**因为它需要一个固定的源 IP/MAC。**

**所以 NIC 组合的"负载均衡"实际是**：
- **按流分发**（不同连接走不同网卡）；
- **同一连接的流量不会分散**。

**这意味着**：
- **单连接带宽不增加**（1 Gb 网卡组合不会让单连接变 2 Gb）；
- **多连接总带宽增加**；
- **故障转移对已有连接有影响**（连接会断，除非是 TCP 能重传的短暂中断）。

**这是"负载均衡"这个词在网络里的常见误解** ——
**组合不等于"带宽叠加"。**

**本项目对"多路径"的讨论至此有两处**：
| 驱动 | 多路径 |
|---|---|
| `storufs`/`lsi_sas` | **存储多路径**（同一磁盘两条路） |
| **`NdisImPlatform`** | **网络多路径**（同一流量多条路） |

**两者的本质区别**：**存储可以按块分发，网络只能按流分发** ——
**因为存储的"顺序"由文件系统保证，而网络的顺序由 TCP 保证（且 TCP 不知道下面有多个网卡）。**

## 8. 已知缺口

- 组合模式的完整实现
- 哈希算法（分发策略）
- 故障检测机制
- 与 NDIS 的 IM 接口
- 配置的持久化

## 9. 重写状态

已落地 src/ndisimplatform/ndisimplatform.c：**组合创建与成员管理（LUID/GUID 双标识）** +
**故障转移** + **按流负载均衡** + **配置接口** + NS ACL；编译检查通过，0 警告。