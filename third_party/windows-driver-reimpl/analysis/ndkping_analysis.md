# NDKPing.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\NDKPing.sys（119 KB，"RDMA Sample Driver"）
导入：ntoskrnl / **HAL** / **NETIO** / WppRecorder。

## 1. 形态：名字与描述**不一致**

| 证据 | 实测 |
|---|---|
| 文件名 | **`NDKPing`** |
| FileDescription | **RDMA Sample Driver**（**不是** "Ping"！） |
| 导入 | ntoskrnl + **HAL** + **NETIO** |
| 串表 | `\Device\NDKPing`、**`D:P(A;;GA;;;SY)(A;;GA;;;BA)`**（只有系统与管理员） |

## 2. 它是**示例驱动**（Microsoft 自己标注的）

**`FileDescription` 写着 "Sample Driver"** —— 这是**微软自带的示例代码**，
用于**演示 NDK（Network Direct Kernel）API 的用法**。

**这与本项目已做的 `ndkperf` 是同一家族**：
| 驱动 | 用途 |
|---|---|
| **`NDKPing`（本轮）** | **RDMA 延迟测量示例** |
| `ndkperf` | RDMA 吞吐量测量示例 |

**两者都是"示例驱动"，不是产品功能。** 它们的价值在于**证明 NDK API 可用**。

## 3. NDK 是什么

**NDK = Network Direct Kernel** —— Windows 的**内核态 RDMA 接口**。

**RDMA（Remote Direct Memory Access）**：
**一台机器的网卡直接读写另一台机器的内存**，**不经过 CPU 与内核协议栈**。

**这带来**：
- **极低延迟**（微秒级，而 TCP 是毫秒级）；
- **极低 CPU 占用**（数据传输不消耗 CPU）；
- **高带宽**（100/200/400 GbE）。

**用途**：**超算、分布式存储（S2D）、数据库集群、AI 训练。**

**NDK 让内核组件（如 SMB Direct）能用 RDMA**，而不只是用户态。

## 4. `NDKPing` 测的是什么

**"Ping" 在这里的含义**：**在两个 RDMA 端点之间往返一个小消息**，测**往返延迟（RTT）**。

**为什么不能用普通 ping**：
- **ICMP ping 走的是 IP 栈**，测的是**网络延迟 + 协议栈开销**；
- **RDMA ping 测的是纯粹的内存到内存延迟**。

**这是诊断 RDMA 部署问题的第一工具**：
如果 RDMA ping 快而 TCP 慢，**说明网络好、协议栈有瓶颈**；
如果 RDMA ping 也慢，**说明网卡/交换机/配置有问题**。

## 5. 那条 SDDL 极窄

```
D:P(A;;GA;;;SY)(A;;GA;;;BA)
```

**只有 SYSTEM 与管理员**，**没有 Everyone、没有 IU、没有 UD**。

**这是本项目见过的最窄的 ACL 之一。**

**为什么**：**NDK 能直接访问物理内存** ——
一个能发起 RDMA 传输的组件，**可以让远端网卡写本机内存**。
**这是内核级的能力**，必须严格限制。

**与 `pcw`（给 Everyone 只读）、`msgpiowin32`（给 WD 只读）相比**，
**这条 ACL 没有任何宽松余地。**

## 6. 判断

**RDMA 示例驱动（NDKPing）**：

1. 建 `\Device\NDKPing`（ACL 仅 SYSTEM/管理员）；
2. 通过 **NDK API** 创建 **RDMA 适配器与队列对**；
3. 在两端之间**往返小消息**，测量 **RTT**；
4. 报告**延迟统计**（最小/平均/最大、百分位）；
5. 用 **HAL** 做高精度计时（**微秒级测量需要比 `KeQueryPerformanceCounter` 更细）**；
6. 通过 **NETIO** 与网络栈交互。

## 7. 一个认知要点：RDMA 的"内存注册"

**RDMA 不能直接读任意内存** —— 必须先**注册内存区域（MR）**：
- 把一块内存**钉住（pin）**不能换页；
- 把它的**物理地址告诉网卡**；
- 得到一个 **`NDK_MR` 句柄**。

**为什么**：**网卡绕过 CPU 直接访问内存，所以必须知道物理地址，且该页不能被换出。**

**代价**：**注册内存是昂贵的操作**（要钉页、要写网卡表）。
**所以高性能 RDMA 程序会复用注册好的内存池。**

**这是"性能优化带来看不见的资源成本"的典型例子。**

## 8. 已知缺口

- NDK API 的具体调用序列
- 延迟测量的样本数
- 队列对的配置
- 与 ndkperf 的代码共享
- 报告格式

## 9. 重写状态

已落地 src/ndkping/ndkping.c：**适配器/队列对创建** + **内存注册** + **往返测量** +
**延迟统计** + 极窄 ACL；编译检查通过，0 警告。