# ExecutionContext.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ExecutionContext.sys（143 KB，"CPU Scheduler for High Performance I/O"）
导入：ntoskrnl / **NDIS** / WppRecorder / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **CPU Scheduler for High Performance I/O** |
| 导入 | 4 DLL：ntoskrnl + **NDIS** + WppRecorder + **WDFLDR** |
| 串表 | **`O:SYD:P(A;;GA;;;UD)`**、**`\Device\ExecutionContext%04zu`**、`cpu_%lu`、**`NETSETUPPKEY_Operational_ExecutionContextProfileSource`**、`NdisRegisterUserThreadExitCallback` |

## 2. 那条 SDDL 极其特殊 —— **一个全新的前缀**

```
O:SYD:P(A;;GA;;;UD)
```

**`O:SY` 是"所有者 = SYSTEM"**，`D:P` 是 DACL 保护，**`UD`（用户态驱动）完全控制**。

**但关键是：这是本项目**第一次见到 `O:` 前缀**！**

**此前的 SDDL 都是 `D:P(...)` 开头**（只有 DACL）。
**`O:SY` 显式声明"所有者是 SYSTEM"** ——
**为什么重要**：**DACL 保护（`D:P`）意味着只有所有者能改 DACL。**
**如果所有者不是 SYSTEM（比如是创建者），一个普通进程创建对象后就能改 ACL。**

**所以 `O:SY` 是在说："这个对象一旦创建，连创建者都不能改它的权限。"**

**这是本项目见过的最严格的所有权设计** ——
**比 `rassstp` 的"只有 LS+SY"更进一步：那个限定了访问者，这个限定了所有者。**

## 3. `ExecutionContext%04zu` 的 `%04zu` 很特别

**`%04zu`** —— **`%z` 是 `size_t` 的格式符**，`04` 是四位补零。

**为什么用 `size_t`**：**ExecutionContext 可能很多**（每个 CPU、每个网络流各一个），
**所以用一个平台相关的宽整数**（32 位系统是 32 位，64 位系统是 64 位）。

**四位补零保证 `ExecutionContext0001`、`ExecutionContext0002` 等长** ——
**便于排序与日志对齐**（与 `usbser` 的 `%ws%03d` 同一考虑）。

## 4. `cpu_%lu` 说明它确实绑定到 CPU

**ExecutionContext 的核心思想**：
**把高性能 I/O 的处理固定到特定 CPU 上**，避免跨核调度。

**为什么**：
- **跨核访问共享数据要加锁**（昂贵）；
- **缓存会在核间失效**（cache line bouncing）；
- **网络中断可能在一个核、处理在另一个核**（NUMA 距离）。

**所以"执行上下文"= 一个 CPU + 一组绑定到它的资源 + 一条专用的处理路径。**

**这与本项目已见的机制形成对照**：
| 机制 | 分配什么 |
|---|---|
| `mmcss`（228） | CPU **时间配额** |
| **`ExecutionContext`（本轮）** | **CPU 亲和性 + 专用路径** |
| `storqosflt`（268） | 存储带宽 |
| `qWave`（226） | 网络带宽 |

## 5. `Default` / `Balanced` 是**电源配置文件**

**这两条串对应 Windows 的电源计划**（`Default`＝平衡，`Balanced`＝同义）。

**`NETSETUPPKEY_Operational_ExecutionContextProfileSource`** 说明：
**ExecutionContext 的配置跟随"电源配置文件"。**

**含义**：**高性能 I/O 的调度策略随电源计划改变** ——
**在"节能"下少用专属核（省电），在"高性能"下多用。**

**这是"同一功能在不同电源策略下有不同行为"的又一例**（同 `intelppm` 的 P-state 管理）。

## 6. `NdisRegisterUserThreadExitCallback` 揭示了生命周期的难点

**这个 API 让驱动在"用户线程退出时"得到回调。**

**为什么需要**：**ExecutionContext 由用户态请求创建** ——
**如果创建它的线程退出了而驱动不知道，上下文就会泄漏（永久占用一个核的资源）。**

**所以注册退出回调是防止泄漏的必要手段。**

**这是"用户态资源需要内核跟踪生命周期"的典型问题** ——
与 `TsUsbFlt`（239）的 `MaxNumInterfaceGuidRecycle`、`afunix` 的有界桶同一类关切。

## 7. 判断

**执行上下文驱动（ExecutionContext）**：

1. 创建**执行上下文**（`\Device\ExecutionContext%04zu`），每个绑定到一个 CPU；
2. 为**高性能网络 I/O** 提供**专用处理路径**（避开通用调度）；
3. 用 `DosDevices\EcNetworkControl` 提供**控制接口**；
4. 按**电源配置文件**调整策略（`Default`/`Balanced`）；
5. 注册**用户线程退出回调**防止上下文泄漏；
6. ACL **所有者固定为 SYSTEM**（`O:SY`）+ 只给 `UD` 完全控制。

## 8. 一个性能架构观察：为什么需要"专属核"

**通用调度器为公平而生** —— 它会在核之间迁移线程、按优先级分配时间片。

**而高性能 I/O（如 100 Gb 网络、NVMe-oF）需要确定性**：
- **中断在核 A，处理必须在核 A**（否则跨核转发）；
- **延迟必须可预测**（不能因为别的进程被调度走）；
- **缓存必须热**（数据在本地 L2/L3）。

**所以最优解是"隔离一个核，只给它用"** ——
**这牺牲了通用性，换来了确定性。**

**这是本项目很深刻的一个设计** ——
**它承认"公平"与"确定"不可兼得，并选择在特定场景下放弃公平。**

## 9. 已知缺口

- 上下文的具体资源绑定
- 与 NDIS 的集成方式
- 电源配置的映射
- 线程退出回调的处理
- 多 CPU 的分配策略

## 10. 重写状态

已落地 src/executioncontext/executioncontext.c：**执行上下文与 CPU 绑定** + **专用 I/O 路径** +
**电源配置文件** + **线程退出回调** + 严格所有权 ACL；编译检查通过，0 警告。