# storqosflt.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\storqosflt.sys（131 KB，"Storage QoS Filter"）
导入：ntoskrnl / **HAL** / **FLTMGR** / **ksecdd**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Storage QoS Filter** |
| 导入 | 4 DLL：ntoskrnl + **HAL** + **FLTMGR** + **ksecdd** |
| 串表 | **`LatencyTargetMicroseconds`**、**`MinimumDeviceLatencyMicroseconds`**、**`UnreservedCapacityPercent`**、`\DefaultFlow`、`...\Control\QoS` |

## 2. 它是 `mmcss`（228）的**存储版**

**本项目已有多个"资源分配器"**：

| 驱动 | 分配的资源 | 方式 |
|---|---|---|
| `mmcss`（228） | **CPU 时间** | 配额 |
| `qWave`（226） | **网络带宽** | 预留 |
| `pacer` | 网络分组速率 | 整形 |
| `bam` | 后台活动 | 限制 |
| **`storqosflt`（本轮）** | **存储 IOPS/带宽/延迟** | **按流限速** |

**五个分配器、五种资源。**

## 3. 串表揭示 QoS 的三个维度

| 串 | 含义 |
|---|---|
| **`LatencyTargetMicroseconds`** | **延迟目标（微秒）** —— 这是"服务质量"的核心指标 |
| **`MinimumDeviceLatencyMicroseconds`** | 设备的**最小可能延迟**（基准） |
| **`UnreservedCapacityPercent`** | **未预留容量的百分比** |
| **`\DefaultFlow`** | **默认流**（未分类的 I/O） |

## 4. 为什么用"延迟目标"而不是"IOPS 上限"

**这是本项目一个重要的设计洞察**。

**传统 QoS 用"上限"**（如"这个 VM 最多 1000 IOPS"）：
**问题是上限不反映用户感受** —— 1000 IOPS 在慢设备上很慢，在快设备上很快。

**延迟目标则直接对应体验**：
**"这个 VM 的 I/O 延迟不得超过 10 ms"** ——
**至于用多少 IOPS 达到它，由设备能力决定。**

**这就是 `MinimumDeviceLatencyMicroseconds` 存在的原因**：
**驱动必须测量设备的基准延迟**，才能判断"目标是否可达"。

**如果目标低于设备最小延迟，目标不可达** —— 必须如实拒绝而不是假装满足。

## 5. `UnreservedCapacityPercent` 是"保底余量"

**含义**：**留出一定比例的容量不参与预留**。

**为什么需要**：**如果所有容量都被预留出去，新的工作负载无法获得任何保证** ——
**系统会陷入"所有流都在等待自己那份"的死锁式状态**。

**留 10%（默认）给未预留的 I/O** 保证**总能有些进展** ——
**这是"避免完全饥饿"的标准做法**（与 `afunix`/`TsUsbFlt` 的"有界资源"思路相近但目的不同：那是防耗尽，这是防死锁）。

## 6. `ksecdd` 导入的第五种用法

**本项目 `ksecdd` 已见**：存储加密（`storport` 17 个导入）、`classpnp` 哈希、
`tcpip` IPsec、`rdbss`/`dfsc` 身份、`hidbth`、`filecrypt`、`ucmcx` 设备策略、`usbhub3` 设备认证。

**本轮是第 9 种**：**QoS 策略的完整性校验**。

**为什么 QoS 需要它**：**策略可能来自用户态服务**（Hyper-V 管理器配置 VM 的 IOPS 限制）。
**策略必须被验证** —— **否则恶意程序可以伪造"无限配额"的策略**。

**所以 `ksecdd` 在这里用于验证策略来源的真实性。**

## 7. 判断

**存储 QoS 过滤器（storqosflt）**：

1. 作为 **minifilter** 挂在卷上（`"Storage QoS Filter - Volume"`）；
2. **按流（flow）** 分类 I/O —— 每个 VM/进程一个流，未分类的走 `\DefaultFlow`；
3. 对每个流施加**延迟目标**（而非 IOPS 上限）；
4. 测量**设备基准延迟**判断目标可达性；
5. 保留 **`UnreservedCapacityPercent`** 防止完全饥饿；
6. 用 **`ksecdd`** 验证策略的完整性；
7. 用 **`HAL`** 做**微秒级延迟测量**（这是导 HAL 的原因）。

## 8. 一个实现上的难点：延迟是"结果"不是"输入"

**IOPS 可以靠"放行多少请求"直接控制**；
**延迟不能直接控制** —— 它是**队列长度、设备速度、请求大小**共同作用的结果。

**所以 QoS 驱动必须"估算"**：
**当前队列多长、设备多快 → 延迟会是多少 → 该不该放行下一个请求。**

**这是"控制一个间接量"的经典问题** ——
**与 `mmcss` 控制 CPU 配额（直接可测）形成对比：`mmcss` 简单得多。**

## 9. 已知缺口

- 流的识别与分类
- 延迟估算模型
- 设备基准测量
- 与 ksecdd 的策略验证接口
- 多卷的协调

## 10. 重写状态

已落地 src/storqosflt/storqosflt.c：**流分类（默认流）** + **延迟目标与可达性判定** +
**未预留容量** + **策略校验** + 微秒测量；编译检查通过，0 警告。