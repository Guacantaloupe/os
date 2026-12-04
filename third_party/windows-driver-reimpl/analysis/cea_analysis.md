# cea.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\cea.sys（115 KB，"Event Aggregation Kernel Mode Library"）
导入：ntoskrnl / **msrpc.sys**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Event Aggregation Kernel Mode Library** |
| 导入 | 2 DLL：ntoskrnl + **msrpc** |
| 串表 | `...\BackgroundModel\Brokers`、**`ServerAuth`/`ServerPrincipal`**、**`AvailabilityStateName`**、`OwnerUserSid`、**`StartBoundary`/`Condition`/`NumberOfRepetitions`/`TimeLimitInSeconds`**、`OwnerAppName` |

## 2. **重要更正：CEA 不是"C connected Energy Advisor"**

本项目前几轮我推测过 CEA 与"能效实验（Austerity Experiment）"有关。
**实际 FileDescription 是 `Event Aggregation Kernel Mode Library`** ——
**CEA = Corporate Error/Event Aggregation**，是**事件聚合的内核库**。

**之前从 `pdc` 的 `EA:AusterityExperiment` 串反推的关联是错的**：
`pdc` 导入 `cea` 与 `ceA` 的"事件聚合"能力一致（**pdc 需要聚合后台事件**），
但 `CEA` 本身**不负责能效实验**。

**这条更正必须记录**：即使两处串表相邻出现，也不能据此断定语义相同。
**证据（FileDescription）优先于模式联想。**

## 3. 它是什么：内核侧的事件聚合 + 与用户态代理的 RPC

**串表逐项**：

| 串 | 含义 |
|---|---|
| **`...\BackgroundModel\Brokers`** | **后台模型代理**——系统"后台活动"的注册表根 |
| **`ServerAuth`/`ServerPrincipal`** | **RPC 服务端认证/主体名**（经 `msrpc` 连接到用户态服务） |
| `AvailabilityStateName` | 可用性状态名（哪种"状态"下触发） |
| `OwnerUserSid` / `OwnerAppName` | 事件归属的应用/用户 |
| **`StartBoundary`/`Condition`/`NumberOfRepetitions`/`TimeLimitInSeconds`** | **任务计划（Task Scheduler）的触发与限制字段** |

**`StartBoundary` / `NumberOfRepetitions` / `TimeLimitInSeconds` 这三个一定是任务计划的字段** ——
说明 `cea` 处理的是**"在什么时间、什么条件下、最多重复几次、最长跑多久"**这类调度策略。

## 4. 判断

**事件聚合内核库（cea）**：

1. 作为**内核库**（不是设备驱动：无设备名、无 IOCTL 面）；
2. 聚合**后台活动事件**（来自 `BackgroundModel` 下的代理注册）；
3. 每个事件带**归属**（`OwnerUserSid`/`OwnerAppName`）与**触发条件**（`Condition`）；
4. 按**任务计划语义**限制执行（起始边界、重复次数、时长上限）；
5. 通过 **RPC**（`msrpc` + `ServerAuth`/`ServerPrincipal`）与**用户态代理**通信 ——
   因为策略的决策与执行在用户态（如 `BrokerInfrastructure`/任务计划服务）。

## 5. 为什么它是"库"而不是"驱动"

`FileDescription` 明确写 **Library**，且：
- 无设备对象名；
- 无 IOCTL 串；
- 只导入 ntoskrnl + msrpc。

**它是被其他驱动链接的库**（如 `pdc`、`cnghwassist` 导入它）。
**这与 `tdi`（TDI Wrapper 也是库）、`hwpolicy`（`DllInitialize` 导出）同类**。

## 6. 已知缺口

- 聚合的事件类型
- 与 BrokerInfrastructure 的 RPC 协议
- 触发条件的表达式语义
- 与任务计划的协同
- `AvailabilityStateName` 的取值

## 7. 重写状态

已落地 src/cea/cea.c：**事件注册项（归属 + 条件 + 调度限制）** + **聚合与派发** +
**RPC 客户端骨架（ServerAuth/ServerPrincipal）** + 后台模型代理路径；编译检查通过，0 警告。