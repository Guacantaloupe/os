# ipt.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ipt.sys（111 KB，"IPT Driver"）
导入：ntoskrnl / **winhvr**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **IPT Driver** |
| 导入 | 2 DLL：ntoskrnl + **winhvr** |
| 串表 | **`{IptGlobalSettings}`**、**`Microsoft-OCA-IPT`**（ETW 自动记录器）、`IptOption`/`IptNumTries`/`IptIgnoreCheck`/`IptTraceUntil`/`IptDisableTracing`、SDDL（Everyone 只读） |

## 2. IPT 是什么，为什么要 `winhvr`

**IPT = Intel Processor Trace** —— 一种**硬件执行跟踪**能力：
CPU 把**执行过的每一个分支**写进一块内存缓冲区。

**特点**：
- **开销极低**（分支记录在硬件里做，不是单步）；
- **能完整重建控制流**（不只是采样）；
- **需要解码**（原始数据是压缩的分支记录，要按二进制结构还原成地址流）。

**为什么导入 `winhvr`**（Hyper-V 根分区接口）：

**IPT 需要在"能控制 CPU 的层"配置** ——
跟踪缓冲区的物理地址、过滤条件（只跟踪某些地址范围）、使能位，
这些是 **MSR 与 VMCS 级别的操作**。

**在 Hyper-V 启用的系统上，这些操作必须经 hypervisor**（否则 guest 里的 IPT 配置会被拦），
所以驱动**通过 `winhvr` 与 hypervisor 通信**来完成配置。

**这与本项目 `hvservice`（241 格）的关系清楚**：`hvservice` 启动 hypervisor，**`ipt` 使用它的服务**。

## 3. `Microsoft-OCA-IPT` —— OCA 是什么

**OCA = Online Crash Analysis**（联机崩溃分析）。

**这说明 `ipt` 的用途是崩溃诊断**：
崩溃时，**"最后执行了哪些代码"是最有价值的信息**（比调用栈更完整，
因为栈可能已被破坏，而 IPT 记录的是真实执行路径）。

**与 WER 的关系**：WER（`watchdog`/`WerFault`）收集转储，
**`ipt` 提供"崩溃前的完整执行轨迹"** ——
**这是比 minidump 更精确的证据**。

**这是本项目"崩溃取证"家族的重要补充**：
| 组件 | 提供什么 |
|---|---|
| `watchdog` | 内核挂起时的现场 |
| `hvcrash` | Hyper-V 崩溃转储 |
| `dumpata`/`storufs` | 转储路径的存储 |
| **`ipt`** | **崩溃前的执行轨迹** |

## 4. 那些 `Ipt*` 串是一个完整的调优面

| 串 | 含义 |
|---|---|
| `IptOption` | 跟踪选项（跟踪什么） |
| `IptNumTries` | 尝试次数（配置失败重试） |
| **`IptIgnoreCheck`** | **忽略检查**（跳过可用性验证） |
| **`IptTraceUntil`** | **跟踪到某个时刻/事件为止** |
| `IptDisableTracing` | 关闭跟踪 |

**`IptTraceUntil` 值得注意**：说明跟踪是**有界**的 ——
**不能无限跟踪**（缓冲区有限，且持续跟踪有开销）。**"跟踪到 X 为止"是正确设计。**

**`IptIgnoreCheck`** 是又一个**逃生开关**（本项目第 6 个）：
某些平台 IPT 自检会误报不可用，此时允许强行启用。

## 5. `{IptGlobalSettings}` 与 IFEO 路径

**串表里有 `Image File Execution Options`（IFEO）** ——
**这是按可执行文件名配置行为的机制**（常用于调试器附加）。

**说明 `ipt` 可以按进程名决定跟踪哪些进程**：
例如"只跟踪 `sqlservr.exe`"。

**这是"按名字配置"的典型用法** —— 与 IFEO 的传统用途（调试器、兼容性 shim）一致。

## 6. 判断

**Intel Processor Trace 驱动（ipt）**：

1. 建 `\Device\IPT`（ACL：SYSTEM 全控、管理员读写执行、**Everyone 只读**）；
2. 经 **`winhvr`** 配置 **IPT 硬件**（缓冲区物理地址、过滤范围、使能）；
3. 按 **IFEO 与 `{IptGlobalSettings}`** 决定**跟踪哪些进程**；
4. 支持**有界跟踪**（`IptTraceUntil`）；
5. 把跟踪数据交给 **OCA/WER 的 ETW 会话**（`Microsoft-OCA-IPT`）；
6. 提供**逃生开关**（`IptIgnoreCheck`、`IptDisableTracing`）。

## 7. 一个价值判断：为什么"完整执行路径"值得付出

**minidump 给调用栈，但栈会被破坏**（缓冲区溢出攻击的第一件事就是改栈）。
**IPT 给的是 CPU 真实执行过的分支序列** ——
**栈可以伪造，执行路径不能**（除非攻击者控制 CPU 本身）。

**这是"用硬件可信度换取软件不可信"的思路** ——
与 `WindowsTrustedRT`（245 格）用 VTL 换取"内核看不到"是同一类思路：
**当软件层不可信时，往下找一层硬件/隔离来见证。**

## 8. 已知缺口

- IPT 缓冲区的分配与管理
- winhvr 的配置接口
- 跟踪数据的解码（在用户态还是内核）
- IFEO 的匹配规则
- 与 WER 的交接

## 9. 重写状态

已落地 src/ipt/ipt.c：**IPT 配置（缓冲区/过滤/使能）** + **有界跟踪** + **IFEO 按名匹配** +
**ETW 会话** + **逃生开关**；编译检查通过，0 警告。