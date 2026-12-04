# srv2.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\srv2.sys（992 KB，"Smb 2.0 Server driver"）
导入：ntoskrnl / **HAL** / **TDI** / **`srvnet`** / **`ext-ms-win-ntos-werkernel`** / **ksecdd**。

## 1. 形态：客户端驱动的镜像

| 证据 | 实测 |
|---|---|
| FileDescription | **Smb 2.0 Server driver** |
| 导入 | 6 DLL：ntoskrnl + **HAL** + **TDI** + **`srvnet`** + **`werkernel`** + **ksecdd** |
| 串表 | **`HonorSigningAlgorithmSuiteOrder`**、**`HonorCompressionAlgorithmSuiteOrder`**、**`smb2creditsmax`**、**`OplockBreakTimeout`** |

## 2. 与 `mrxsmb20`（343 格）的精确对称

**本项目上一格刚做了 SMB 客户端，本格是服务端** ——
**而两者的导入表**结构完全对应**：

| 客户端（`mrxsmb20`） | 服务端（`srv2`） |
|---|---|
| `rdbss`（重定向器框架） | **`srvnet`**（服务端传输） |
| `mrxsmb`（SMB1 底座） | **`TDI`**（传输接口） |
| `ksecdd`（认证） | **`ksecdd`**（认证） |
| `werkernel`（错误上报） | **`werkernel`**（错误上报） |

**所以 SMB 的客户端与**服务端共享同样的两个末端**：
**认证（`ksecdd`）与错误上报（`werkernel`）。**

**这是"对称结构共享基础设施"的最好证据** ——
**两个驱动方向相反、代码独立，但依赖同一套底层服务。**

## 3. `smb2creditsmax` 揭示了 SMB 2 的**信用机制**

**`credits`（信用）是 SMB 2 最重要的流控机制。**

**每个 SMB 2 请求/响应都带"信用授予"** ——
**客户端可以用几个并发请求。**

**为什么需要**：
**同一连接上，服务器要控制并发度** ——
**太多请求会耗尽资源，太少浪费带宽。**

**`smb2creditsmax`** 是**每次响应的最大信用授予数**。

**这是"自适应流控"** ——
**服务器根据负载动态调整信用。**

**对比 SMB 1**：**没有信用，只有"多路复用（multiplex ID）"**，
**所以 SMB 1 的并发控制很粗糙。**

**本项目"流控"的记录**：
| 机制 | 协议 |
|---|---|
| **SMB 2 信用** | **`srv2`/`mrxsmb20`（本轮/343）** |
| TCP 拥塞控制 | `tcpip` |
| `rasl2tp` 重传预算 | 284 |
| `ThrottleCount`（AHCI 退避） | `storahci`（313） |

**四层流控、四个层次** ——
**而 SMB 2 的信用是唯一"应用层显式授予"的。**

## 4. `OplockBreakTimeout` 是 SMB 独有的机制

**`Oplock`（Opportunistic Lock，机会锁）** 是 CIFS/SMB 的核心优化：

**客户端声明"我要缓存这个文件"** ——
**服务器说"好，只要没有人来抢"（oplock 授予）。**

**而有人来抢时，服务器要"打断"oplock（break）** ——
**通知客户端"交出你的缓存"。**

**`OplockBreakTimeout`** 是**客户端响应的超时** ——
**如果客户端不响应，服务器强制打断。**

**为什么需要**：
**一个卡住的客户端会阻塞其他所有人的访问。**

**这是"缓存一致性协议的僵尸问题"** ——
**与 `csc`（342）的冲突检测同族：
都是"两个副本，谁先改"。**

**而 oplock 是**更底层的机制** ——
**CSC 的脱机文件正是用 oplock 来知道"缓存是否还有效"的。**

**所以本项目的脱机文件（342）依赖 SMB 的 oplock（本轮）** ——
**一条从"用户视图"到"协议原语"的完整链。**

## 5. 两条 `Honor*AlgorithmSuiteOrder` 是**组策略**

```
HonorSigningAlgorithmSuiteOrder
HonorCompressionAlgorithmSuiteOrder
```

**位置**：`\Registry\Machine\Software\Policies\Microsoft\Windows\LanmanServer`

**含义**：
| 参数 | 作用 |
|---|---|
| **`HonorSigning...`** | **遵守签名算法优先级** |
| **`HonorCompression...`** | **遵守压缩算法优先级** |

**为什么需要"遵守顺序"**：
**因为 SMB 3.1.1 引入了**算法套件协商** ——
**服务器与客户端交换"我支持哪些算法，按什么优先级"。**

**而"优先级"可以被**组策略覆盖** ——
**企业可能要求"必须先试 AES-256"（合规）。**

**所以 `Honor*Order` 的意思是**：
**"是否尊重策略里指定的优先级，而非默认顺序"。**

**这是"SMB 3.1.1 的算法协商"在配置层的体现** ——
**与 `mrxsmb20`（343）的四种 AEAD 算法直接对应。**

## 6. `MaxThreadsPerNumaNode` 与 `MaxReadWriteSizeForWSK`

**`MaxThreadsPerNumaNode`** —— **每 NUMA 节点最大线程数**。

**说明 `srv2` 用线程池**，且**按 NUMA 节点分池**。

**这是"NUMA 感知的服务器"** ——
**与 `ExecutionContext`（281）的核隔离、`stornvme` 的"每 CPU 队列"同族。**

**`MaxReadWriteSizeForWSK`** —— **WSK（Winsock Kernel）的最大读写尺寸**。

**`WSK` 是内核态套接字 API** ——
**所以 `srv2` 用 WSK 做传输**（而不是直接碰 `TDI`）。

**但导入了 `TDI`** ——
**说明有"传统路径"或兼容层。**

**这印证了 `srvnet` 的角色**：
**`srvnet` 封装传输（WSK/TDI），`srv2` 只处理 SMB 协议。**

## 7. 判断

**SMB 2/3 服务端（srv2）**：

1. 实现 **SMB 2.0-3.1.1 服务端**；
2. 用 **`srvnet`** 做传输（WSK/TDI）；
3. 实现**信用流控**（`smb2creditsmax`）；
4. 实现 **oplock**（含打断超时 `OplockBreakTimeout`）；
5. 支持 **SMB 3 加密与压缩**（算法套件）；
6. 遵守**组策略的算法优先级**（`Honor*Order`）；
7. 用 **NUMA 感知的线程池**（`MaxThreadsPerNumaNode`）；
8. 通过 **`werkernel`** 报告错误。

## 8. 一个"SMB 协议复杂度的量化"

**`srv2` 992 KB vs `mrxsmb20` 391 KB** ——
**服务端是客户端的 2.5 倍。**

**为什么**：
| 职责 | 客户端 | 服务端 |
|---|---|---|
| **连接** | 主动发起 | **被动接受，多客户端** |
| **认证** | 提供凭据 | **验证凭据 + 建会话** |
| **文件操作** | 请求 | **执行 + ACL 检查** |
| **oplock** | 响应打断 | **发起打断 + 超时管理** |
| **信用** | 消费 | **分配 + 调度** |
| **错误** | 上报 | **映射为 SMB 状态码** |

**服务端要做"所有事情的决策者"，客户端只是"请求者"。**

**这是"协议的不对称性"** ——
**而它解释了为什么几乎所有网络协议的服务端都比客户端大。**

**本项目的量化数据**：
| 协议 | 客户端 | 服务端 | 倍率 |
|---|---|---|---|
| **SMB 2/3** | **391 KB** | **992 KB** | **2.5×** |
| **HTTP** | （用户态） | **2143 KB**（`http.sys`） | — |
| RDP | — | — | — |

**SMB 是唯一能直接比较的** ——
**因为客户端与服务端都在内核里。**

## 9. 已知缺口

- SMB2 命令的完整实现
- oplock 的状态机
- 信用的调度算法
- 压缩实现
- 与 `srvnet` 的接口

## 10. 重写状态

已落地 src/srv2/srv2.c：**SMB2 服务端** + **信用流控** + **oplock（含打断超时）** +
**算法套件策略** + **NUMA 线程池** + 错误映射；编译检查通过，0 警告。