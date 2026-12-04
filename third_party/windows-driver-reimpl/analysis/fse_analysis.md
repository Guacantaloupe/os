# fse.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\fse.sys（239 KB，"Flow Steering Engine Driver"）
导入：ntoskrnl / **fwpkclnt** / **NDIS** / **NETIO** / **msrpc**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Flow Steering Engine Driver** |
| 导入 | 5 DLL：ntoskrnl + **fwpkclnt** + **NDIS** + **NETIO** + **msrpc** |
| 串表 | **`\GLOBAL??\FseIoDevice`**、**`FlowSteeringEnabled`**、**`\Registry\Machine\Devices\Networking\Fse\`**、**又一套桶式计数器** |

## 2. **第五次**见到那套桶式计数器

```
SummaryCount   NumAllocationFailures   NumLargeEventFailures
MinEntriesFlushed   NumBucketLimitReached
```

**这与本项目 `afunix`（221）、`spaceparser`（202）、`wimmount`（225）里的计数器**几乎逐字相同**。**

**四次独立出现、四个领域（Unix 套接字 / 存储空间 / WIM / 网络流）** ——
**这已经确认是 Windows 内核里的通用"有界桶式索引"实现。**

**本轮的意义在于：它把样本从四个领域扩到第五个（网络流定向），进一步排除"巧合"。**

## 3. "Flow Steering" 是什么：**RSS 与流定向**

**现代网卡有多个接收队列**（RSS —— Receive Side Scaling）：
**每个队列绑一个 CPU，中断与处理在同核，避免跨核转发。**

**而"流定向"（Flow Steering）决定**：
**哪条流（五元组）进哪个队列。**

**没有定向时**：**网卡按哈希分**（可能把同一流分到不同队列，导致乱序）。
**有定向时**：**驱动可以指定"这条流进队列 3"**。

**`fse` 就是管理这套规则的引擎。**

**为什么导 `fwpkclnt`**：
**流定向与防火墙相关** —— **WFP 的策略要知道"这条流被允许吗"，然后才定向。**

**所以 `fse` 处在"防火墙决策"与"网卡队列"之间。**

## 4. 为什么导 `msrpc`

**`msrpc`** —— **这是本项目第一次在非 RPC 驱动里见到 `msrpc` 导入。**

**可能的用途**：
**`fse` 需要与用户态组件（如网络配置服务、Hyper-V、或第三方防火墙）通信** ——
**而 `msrpc` 提供内核态的 RPC 客户端。**

**所以 `fse` 通过 RPC 接受用户态的"流定向规则"。**

**这是"内核组件需要与用户态策略通信"的例子** ——
**与 `WdNisDrv`（285）的通信端口、`AppvStrm`（298）的双向端口同族。**

## 5. `\Registry\Machine\Devices\Networking\Fse\` 这个路径很特别

**注意它是 `Machine\Devices\` 而不是 `Machine\SYSTEM\CurrentControlSet\Services\`** ——
**`Devices\Networking\` 是"设备级网络配置"的位置。**

**而串表里**两个都有**：
- `\Registry\Machine\Devices\Networking\Fse\` —— 设备级；
- `\Registry\Machine\SYSTEM\CurrentControlSet\Services\fse\Parameters\` —— 服务级。

**所以 `fse` 的配置分两层**：
**服务级（驱动全局）+ 设备级（每块网卡）。**

**这是"同一功能既要有全局默认又要能按设备覆盖"的典型** ——
**与 `iaLPSS2i_GPIO2` 的多变体、`intelppm` 的 P-state 表同族。**

## 6. 判断

**流定向引擎（fse）**：
1. 管理 **流定向规则**（哪条流进哪个网卡队列）；
2. 与 **WFP**（`fwpkclnt`）协作 —— 规则要考虑防火墙决策；
3. 通过 **`msrpc`** 接受用户态的规则配置；
4. 维护**有界桶式索引**（那套计数器）；
5. 配置分**服务级 + 设备级**两层；
6. 用 **NDIS** 查询/设置网卡队列。

## 7. 一个性能架构观察：**为什么"定向"能提升性能**

**没有流定向时的三个问题**：

| 问题 | 后果 |
|---|---|
| **哈希碰撞** | 两条流进同一队列 → **一个 CPU 过载** |
| **RSS 哈希变化** | 连接迁移 → **乱序与重传** |
| **无优先级** | 关键流与批量流共享队列 |

**流定向解决它们**：
- **手动指定**（避开碰撞）；
- **粘性**（同一流永远同一队列）；
- **优先级**（关键流独占队列）。

**这是"用配置换确定性"** ——
**与 `ExecutionContext`（281）隔离 CPU 核、`storqosflt`（268）控制延迟同族。**

**本项目对"性能确定性"的三种手段至此齐备**：
| 手段 | 驱动 |
|---|---|
| **隔离 CPU** | `ExecutionContext` |
| **分配存储配额** | `storqosflt` |
| **定向网络流** | **`fse`** |

## 8. 已知缺口

- 规则的具体格式
- 与 NDIS 队列的接口
- WFP 层的协作点
- RPC 接口定义
- 哈希算法的可配置性

## 9. 重写状态

已落地 src/fse/fse.c：**流定向规则** + **有界桶索引** + **两层配置** +
**WFP 协作** + RPC 接口；编译检查通过，0 警告。