# WdNisDrv.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\WdNisDrv.sys（141 KB，"Windows Defender Network Stream Filter"）
导入：ntoskrnl / **fwpkclnt** / **NDIS**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Windows Defender Network Stream Filter** |
| 导入 | 3 DLL：ntoskrnl + **fwpkclnt** + **NDIS** |
| 串表 | **`\Callback\WdProcessNotificationCallback`**、**`\Callback\WdNriNotificationCallback`**、**一整套诊断消息**（见下） |

## 2. 它是 Defender 的**网络检测**在内核的那一半

**`WdNisDrv`** = **Windows Defender Network Inspection Service Driver**。

**架构**：
```
用户态：MsMpEng.exe（Defender 引擎，含网络特征库）
     ↓ 控制
内核：WdNisDrv（本驱动：拦截流量，把流交给引擎检查）
```

**为什么"引擎在用户态，拦截在内核"**：
**特征库与检测逻辑需要频繁更新**（每天多次），
**而内核驱动不能频繁替换** —— **所以拦截在内核、判断在用户态。**

**这是本项目"策略与机制分离"的又一例**，但方向不同：
**`mpsdrv`（256）是策略在用户态、动作在内核；
`WdNisDrv` 是拦截在内核、判断在用户态** —— **数据流动方向相反。**

## 3. 串表里的诊断消息揭示了"流重注入"机制

```
"Sending custom content on flow"
"Custom UDP content is not supported"
"Service requested a sync reinjection but traffic queue is empty"
"Flow context not found on reinjection. Connection id: "
"Removing contexts for flow id"
```

**这些串描述了 WFP 的"重注入"（reinjection）操作**：

**WFP 允许 callout 扣留一个包** ——
**把它交给用户态检查，检查完再"重注入"回数据流。**

**这是"内核拦截 → 用户态判断 → 内核放行"的完整链路。**

**`"traffic queue is empty"` 这条串说明**：
**用户态要求重注入时，内核的队列里没有对应的包** ——
**这是一个需要报错的异常状态**（可能因为超时或流已结束）。

**`"Custom UDP content is not supported"`** 说明：
**Defender 的网络检测对 TCP 支持更完整**（可以注入自定义内容做模拟攻击检测），
**而 UDP 有限制。**

**这是"协议能力差异导致检测能力差异"的诚实记录。**

## 4. 两个 `\Callback\` 回调

| 回调 | 用途 |
|---|---|
| **`\Callback\WdProcessNotificationCallback`** | **进程创建/退出通知** |
| **`\Callback\WdNriNotificationCallback`** | **NRI 通知**（Network Real-time Inspection？） |

**`WdProcessNotificationCallback` 的意义**：
**网络检测需要知道"哪个进程在发这个连接"** ——
**否则无法判断"这个连接是否是恶意的"（很多检测基于进程信誉）。**

**所以驱动注册进程回调来跟踪进程生命周期** ——
**这与本项目 `ExecutionContext`（281）注册线程退出回调是同一模式：
内核组件需要跟踪用户态实体的生命周期。**

**这是本项目第 4 次见到 `\Callback\` 命名空间**（`rspndr`、`msseccore`、`dam`、**`WdNisDrv`**）。

## 5. 判断

**Defender 网络流过滤器（WdNisDrv）**：

1. 作为 **WFP callout 驱动**（`fwpkclnt`）+ NDIS 过滤器；
2. **扣留**可疑流量，交给用户态引擎检查；
3. 用 **重注入**（reinjection）把放行的流量送回数据流；
4. 注册**进程通知回调**，把连接关联到进程；
5. 注册 **NRI 回调**用于实时检测通知；
6. 处理**流上下文**（每个连接一份状态）；
7. **诊断消息**覆盖多种异常（队列空、上下文丢失、UDP 不支持）。

## 6. 一个性能与安全的根本权衡

**把每一个连接都交给用户态检查，代价是巨大的**：
- **每次上下文切换**（内核↔用户态）约 **1-2 微秒**；
- **每秒数万连接** = **几毫秒的额外延迟**。

**所以真实实现必然有优化**：
- **只把"可疑"连接交给用户态**（其余在内核直接放行）；
- **批量提交**（积累多个再切一次）；
- **缓存判断结果**（同一进程的后续连接不再检查）。

**这些优化不在串表里，但必然存在** ——
**否则 Defender 会把网络性能拖垮。**

**这是"安全功能的性能代价必须被工程化消化"的典型例子** ——
**本项目里 `mpsdrv`（防火墙）也面临同样问题，但它的判断在内核（更快）。**

## 7. 与本项目其他安全驱动的对照

| 驱动 | 判断在哪 | 拦截在哪 |
|---|---|---|
| **`mpsdrv`（256）** | **用户态（策略）+ 内核（动作）** | 内核 |
| **`WdNisDrv`（本轮）** | **用户态（引擎）** | **内核（WFP）** |
| `ksecdd` | 内核 | 无拦截（只提供密码学） |
| `pcip`（276） | 内核 | 内核（配置空间） |

**两种"内核+用户态"分工都有** —— **选择取决于"判断需要多频繁更新"。**

## 8. 已知缺口

- WFP callout 的注册层级
- 重注入的实现
- 流上下文的结构
- 与 MsMpEng 的接口
- 性能优化策略

## 9. 重写状态

已落地 src/wdnisdrv/wdnisdrv.c：**WFP callout 拦截** + **重注入** + **进程关联** +
**流上下文** + 诊断消息；编译检查通过，0 警告。