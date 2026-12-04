# ndfltr.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ndfltr.sys（144 KB，"NetworkDirect Support Filter Driver"）
导入：ntoskrnl / **HAL** / **WDFLDR**。

## 1. 形态：**本项目第二次见到 `mlx4_bus` 与 `Winof`**

| 证据 | 实测 |
|---|---|
| FileDescription | **NetworkDirect Support Filter Driver** |
| 导入 | 3 DLL：ntoskrnl + **HAL** + **WDFLDR** |
| 串表 | **`SERVICES\mlx4_bus\Parameters\`**、**`SOFTWARE\Winof\`**、`GU_INIT`、`busy_wait_behavior`、`RandomQpnAllocation` |

**`mlx4_bus` 与 `Winof`（Windows OpenFabrics）在第 ? 格 `winverbs` 里已经见过** ——
**本轮补上了它的兄弟：NetworkDirect 支持过滤器。**

## 2. 两条 RDMA 用户态路径

**Windows 上有两条访问 RDMA 的路径**：

| 路径 | 驱动 | 用户态 |
|---|---|---|
| **WinVerbs**（OpenFabrics） | `winverbs` / `mlx4_bus` | **verbs API**（`ibv_post_send` 等） |
| **NetworkDirect（NDK）** | **`ndfltr`（本轮）** | **`ND_*` API**（`NDConnect`、`NDSend` 等） |

**`ndfltr` 是 NDK 的"支持过滤器"** ——
**它把 NDIS 的接口与 RDMA 硬件（`mlx4_bus`）桥接起来。**

**所以本项目现在两条路径都有了。**

## 3. `mlx4_bus` 是 Mellanox 的驱动

**`mlx4`** = **Mellanox ConnectX-3**（第四代 IPoIB/RDMA 芯片）。

**`mlx4_bus` 是"总线驱动"** ——
**它不仅驱动网卡，还创建一个子设备**（`BusDevice`），
**让不同协议（IB、RoCE、以太网）各挂一个功能驱动。**

**这是"多功能 PCI 设备的驱动拆分"模式** ——
与 `compositebus`（本项目已做）的思路相同。

## 4. 串表里的 `mlx4_bus` 参数揭示了 RDMA 的性能调优

| 串 | 含义 |
|---|---|
| **`busy_wait_behavior`** | **忙等待行为**（RDMA 常用忙等而非中断降延迟） |
| **`GU_INIT`** | 可能是 "Guid Unit Init"（设备标识初始化） |
| **`RandomQpnAllocation`** | **随机 QPN 分配**（Queue Pair Number） |
| **`ModeFlags`** | 模式标志 |

### `busy_wait_behavior` 是最有 RDMA 特色的参数

**RDMA 的核心卖点是微秒级延迟** ——
**而「中断」本身就是延迟来源**（几十微秒）。

**所以高性能 RDMA 代码常"忙等"（polling）而不是等中断**：
**牺牲一个 CPU 核 100% 占用，换取几微秒的延迟降低。**

**`busy_wait_behavior` 让用户选择这个权衡** ——
**这就是为什么 `ExecutionContext`（281 格）存在**：
**忙等需要一个专属核！**

**两者在本项目里形成了完整的因果链**：
**`busy_wait_behavior`（要忙等）→ 需要专属 CPU → `ExecutionContext`（提供专属 CPU）。**

### `RandomQpnAllocation` 的安全含义

**QPN（Queue Pair Number）是 RDMA 连接的标识。**

**为什么"随机"**：
**如果 QPN 可预测，攻击者可以猜测并注入数据包到别人的连接**。

**随机化 QPN 是一种**安全加固**（类似 TCP 的随机初始序列号）。

**这是本项目第一次见到"随机化标识符用于安全"** ——
与 TCP SYN cookie、ASLR 同族思路。

## 5. 那条 SDDL 出现了 `RC`

```
D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGW;;;WD)(A;;GR;;;RC)
```

**`RC`（Restricted Code）在本项目第二次出现**（第一次：`iaLPSSi_I2C`，264 格）。

**这次给的是 `GR`（只读）** —— **受限代码只能查询，不能改**。

**对比 `iaLPSSi_I2C` 给的 `GRGW`（读写）** —— **因为那个要给传感器写配置，
而这里受限代码只需读 RDMA 设备信息。**

**授权的宽窄继续跟着需求走。**

## 6. 判断

**NetworkDirect 支持过滤器（ndfltr）**：

1. 作为 **NDIS 过滤器**，为 RDMA 网卡提供 **NetworkDirect 接口**；
2. 与 **`mlx4_bus`**（Mellanox 总线驱动）协作访问硬件；
3. 管理 **QPN 分配**（可随机化）；
4. 暴露 **`busy_wait_behavior`** 等性能调优参数；
5. 提供 **`SoftWare\Winof`** 兼容的配置路径（与 OpenFabrics 共享）；
6. ACL 给 `RC` 只读、`WD` 读写（与 `iaLPSSi_I2C` 的 `RC` 读写形成对照）。

## 7. 一个"继承自 Linux"的痕迹

**`Winof` = Windows OpenFabrics** ——
**OpenFabrics 是 Linux 的 RDMA 栈（OFED）的跨平台版本。**

**`ndfltr` 读 `SOFTWARE\Winof\` 说明**：
**它兼容 OFED 时代的配置约定** ——
**即使微软后来用 NDK 取代了 WinVerbs 作为首选接口。**

**这是本项目第三次见到"Linux 血统"**：
| 驱动 | Linux 渊源 |
|---|---|
| `winverbs` | OpenFabrics verbs API |
| **`ndfltr`（本轮）** | **Winof 配置路径** |
| `usbip` | Linux USB/IP 项目 |

**说明 Windows 在高性能计算领域大量借鉴了 Linux 生态** ——
**因为 HPC 的软件栈本来就是 Linux 主导的。**

## 8. 已知缺口

- NDK 接口的完整实现
- 与 mlx4_bus 的接口
- QPN 随机化的实现
- busy_wait 的具体机制
- Winof 配置的完整语义

## 9. 重写状态

已落地 src/ndfltr/ndfltr.c：**ND 接口提供** + **QPN 分配（可随机化）** +
**忙等策略** + **Winof 兼容配置** + ACL（`RC` 只读）；编译检查通过，0 警告。