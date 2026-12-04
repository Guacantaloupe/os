# ibbus.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ibbus.sys（547 KB，"InfiniBand Fabric Bus Driver"）
导入：ntoskrnl / **HAL** / **NETIO**。

## 1. 形态：**InfiniBand 的总线驱动**

| 证据 | 实测 |
|---|---|
| FileDescription | **InfiniBand Fabric Bus Driver** |
| 导入 | 3 DLL：ntoskrnl + **HAL** + **NETIO** |
| 串表 | **一长串 `IBA\ConnectX*` 硬件 ID**、**`PartitionKey`**、**`Unknown Mellanox IPoIB Adapter`** |

## 2. `IBA\` 前缀是 InfiniBand 的硬件 ID 命名空间

**串表里的硬件 ID 是**按设备代际递进**的**：
```
IBA\Unknown_ConnectX_IPoIB          (未知)
IBA\ConnectX_IPoIB                  (第一代)
IBA\ConnectX-2_IPoIB                (第二代)
IBA\ConnectX-3_...                  (继续)
```

**注意 `_IPoIB` 后缀**：
**`IPoIB` = IP over InfiniBand** ——
**即"在 InfiniBand 上跑 IP"。**

**所以 `ibbus` 不只是"InfiniBand 总线"，
它还提供**IPoIB 网络适配器** ——
**这就是为什么它导 `NETIO`。**

**所以 `ibbus` 有三个角色**：
| 角色 | 说明 |
|---|---|
| **InfiniBand 总线驱动** | 枚举 IB 设备 |
| **IPoIB 提供者** | **把 IB 当作 IP 网络** |
| **NDK 提供者** | **为 `smbdirect`（358）提供 RDMA** |

**这是"一个驱动三种角色"** ——
**而这三个角色服务于不同的上层。**

## 3. `PartitionKey` 揭示了 InfiniBand 的分区机制

**InfiniBand 的"分区"（Partition）** 类似**以太网的 VLAN**：
**一个物理 fabric 可以划分多个逻辑分区，
只有同一分区的节点能通信。**

**而 `PartitionKey`（P_Key）** 是**分区的标识**
**—— 15 位，其中最高位表示"是否允许访问默认分区"。**

**为什么需要**：
**因为 InfiniBand fabric 常是**共享的**（数据中心里几十台机器连同一个交换机）——
**而分区提供了隔离与安全。**

**这与 `storqosflt`/`l2bridge` 的隔离同族，但更底层（链路层）。**

**本项目"网络隔离"的记录**：
| 机制 | 层次 |
|---|---|
| **InfiniBand 分区** | **链路层（本轮）** |
| VLAN（`ms_packet_ieee8021q`） | L2 |
| Hyper-V 虚拟交换机 | L2（虚拟） |
| Silo（`bfs` 318） | 文件系统 |

**四种隔离、四个层次** ——
**而 InfiniBand 的分区是唯一由**硬件**强制的（交换机执行）。**

## 4. `RetryCountOverride` 揭示了 InfiniBand 的可靠性模型

**InfiniBand 在**硬件里**实现了可靠传输**：
**每个 QP 可以是 RC（可靠连接）、UC（不可靠连接）、UD（不可靠数据报）。**

**而 `RetryCountOverride`** 是**重试次数的覆盖** ——
**因为硬件默认的重试策略不总适合应用。**

**为什么需要**：
**RC 连接的重试由网卡自动做（不需要 CPU），
但默认的重试次数与超时是**保守的**（为了兼容最差链路）。**

**而低延迟应用可能想**减少重试**（快速失败），
高可靠应用想**增加重试**。**

**这是"硬件可靠性参数可调"** ——
**与 `rasl2tp` 的重传预算、`storahci` 的 `ThrottleCount` 同族。**

**而 InfiniBand 的独特之处**：
**重试发生在网卡里，不是驱动里** ——
**所以驱动的参数只是"告诉网卡怎么做"。**

## 5. `StaticChild` 与 `\DosDevices\Global\ibat`

**`StaticChild`** —— **静态子设备** ——
**说明 `ibbus` 可以**在枚举之外**创建子设备。**

**为什么需要**：
**因为 IPoIB 适配器不是"被发现的硬件"** ——
**它是**软件创建的虚拟网卡**（在 IB 端口上）。**

**所以 `ibbus` 用"静态子设备"机制创建它们。**

**而 `\DosDevices\Global\ibat`** ——
**`ibat`** 很可能是 **"InfiniBand Address Translation"** ——
**IB 地址（GID/LID）与 IP 地址的映射表。**

**`Global\` 前缀说明它跨会话**（机器级配置）。

**这是"InfiniBand 的地址体系"** ——
**IB 有两套地址**：
| 地址 | 性质 |
|---|---|
| **GID** | **128 位，全局唯一（类似 IPv6）** |
| **LID** | **16 位，本地（由子网管理器分配）** |

**所以 IPoIB 要维护"IP ↔ GID/LID"的映射** ——
**而 `ibat` 就是那张表。**

## 6. 判断

**InfiniBand Fabric 总线驱动（ibbus）**：

1. 作为 **InfiniBand 总线驱动**，枚举 IB 设备与端口；
2. 提供 **IPoIB**（IP over InfiniBand）网络适配器；
3. 作为 **NDK 提供者**，为 `smbdirect`（358）提供 RDMA；
4. 管理 **Partition Key**（分区隔离）；
5. 支持**重试次数覆盖**（`RetryCountOverride`）；
6. 用**静态子设备**创建 IPoIB 适配器；
7. 维护 **IP ↔ IB 地址映射**（`ibat`）。

## 7. 一个"三层网络栈"的完整图景

**InfiniBand 在本项目揭示了"网络栈可以有多层"**：

| 层 | InfiniBand | 以太网 |
|---|---|---|
| **物理/链路** | **IB 链路** | Ethernet |
| **寻址** | **GID/LID** | MAC |
| **网络** | **IPoIB（可选）** | IP |
| **传输** | **RDMA（原生）** | TCP |
| **应用** | SMB Direct / NFS-RDMA | SMB / HTTP |

**关键区别**：
**InfiniBand **原生**是 RDMA（传输层在硬件里），
而 IPoIB 是"在 RDMA 上再跑 IP"** ——
**所以 IPoIB 的性能**低于**原生 RDMA。**

**这就是为什么 SMB Direct 直接用 RDMA 而不用 IPoIB** ——
**少一层封装。**

**这是"协议栈层次决定性能"的最清晰例子** ——
**与 `srvnet`（346）的"RDMA vs TCP vs QUIC"选择同族，
但这里多了一个维度：同一物理介质上的两种用法。**

## 8. 本项目的 RDMA 完整链条

**现在可以完整描述**：

```
应用（SMB 客户端）
     ↓
srvnet（346：传输抽象）
     ↓
smbdirect（358：SMB I/O → RDMA）
     ↓
NDK（内核态 RDMA API）
     ↓
ibbus（本轮：IB 硬件驱动）
     ↓
Mellanox ConnectX 网卡
```

**五层、四个驱动** ——
**而 `ibbus` 是最底层（碰硬件的那个）。**

**而 RoCE（RDMA over Converged Ethernet）是**平行的路** ——
**它让以太网网卡也能做 RDMA，
而对应的驱动不在本项目的待做列表里**（可能是 `rtcx` 或类似）。

**所以本项目覆盖了 InfiniBand 这条路，
而 RoCE 那條没有驱动在列表里。**

**这是"同一技术多条实现路径"的记录** ——
**与 `storport` 的六家 RAID、`usb` 的四种控制器同族。**

## 9. 已知缺口

- IB 的包格式
- 子网管理（SM）
- QP 的建立
- IPoIB 的封装
- NDK 提供者接口

## 10. 重写状态

已落地 src/ibbus/ibbus.c：**IB 总线枚举** + **IPoIB 适配器** + **分区键** +
**NDK 提供者** + **地址映射** + 重试覆盖；编译检查通过，0 警告。