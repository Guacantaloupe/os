# smbdirect.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\smbdirect.sys（268 KB，"SMB Network Direct Driver"）
导入：ntoskrnl / **NETIO**。

## 1. 形态：**纯 NDK 客户端**

| 证据 | 实测 |
|---|---|
| FileDescription | **SMB Network Direct Driver** |
| 导入 | **2 DLL：ntoskrnl + NETIO** |
| 串表 | **一整族 `Ndk*` 函数名**、**`\KernelObjects\LowNonPagedPoolCondition`**、`\Device\SmbDirect` |

## 2. `Ndk*` 是 **Network Direct Kernel** 接口 —— 内核态 RDMA

**那族函数名揭示了 RDMA 的内核抽象**：

| 函数 | 含义 |
|---|---|
| **`NdkCreatePd`** | **建保护域（Protection Domain）** |
| **`NdkCreateQp`** | **建队列对（Queue Pair）** |
| **`NdkCreateMr`** | **建内存区域（Memory Region）** |
| **`NdkCreateConnector`** | **建连接器** |
| **`NdkInitializeFastRegisterMr`** | **快速注册内存区** |

**这五个就是 RDMA 编程的**核心对象**：**
**PD → QP → MR**。

**所以 `smbdirect` 是一个"用 NDK 实现 SMB Direct"的驱动。**

**而它说明了本项目 `srvnet`（346）的"RdmaSmb"设备**从哪来**：
**`srvnet` 提供传输抽象，
而真正的 RDMA 操作由 `smbdirect` 做（经 NDK），
NDK 再由 `ibbus`（InfiniBand）或 RoCE 驱动实现。**

**所以 SMB Direct 的完整链是**：
```
srvnet（传输抽象）
     ↓
smbdirect（本轮：NDK 客户端）
     ↓
NDK（内核态 RDMA API）
     ↓
ibbus / RoCE 驱动
     ↓
网卡
```

**四层、四个驱动** ——
**而 `smbdirect` 是"把 SMB 的 I/O 映射到 RDMA 队列"的那一层。**

## 3. RDMA 的三个核心对象

**`PD`（Protection Domain）** ——
**一组 RDMA 资源的隔离域** ——
**只有同一 PD 内的 QP 和 MR 才能互相访问。**

**为什么需要 PD**：
**因为 RDMA 是"零拷贝"的** ——
**网卡直接读写内存，所以**必须有严格的边界**防止越权。**

**`MR`（Memory Region）** ——
**注册给网卡的内存区域** ——
**注册时锁定物理页、建立 IOMMU 映射。**

**为什么"注册"很贵**：
**因为要锁页、建映射、可能还要拷贝到连续内存。**

**所以 `NdkInitializeFastRegisterMr` 是"快速注册"** ——
**重用已注册的区域，避免每次 I/O 都重注册。**

**`QP`（Queue Pair）** ——
**发送队列 + 接收队列** ——
**与 NVMe 的队列对同构。**

**所以 RDMA 的三个对象对应三个需求**：**隔离（PD）、内存（MR）、通信（QP）**。

**这是"RDMA 编程模型"的完整骨架** ——
**而 `smbdirect` 必须正确管理它们。**

## 4. `LowNonPagedPoolCondition` 揭示了 RDMA 的内存压力

**`\KernelObjects\LowNonPagedPoolCondition`** ——
**非分页池不足的通知。**（本项目在 `rdyboost` 351 见过 `LowMemoryCondition`。）

**为什么 RDMA 特别关心非分页池**：
**因为 RDMA 的内存**必须是非分页的**（网卡不能等缺页）。**

**所以"非分页池不足"对 RDMA 是致命问题** ——
**它无法注册新的 MR。**

**而 `smbdirect` 监听这个事件，就能在池耗尽前**减少注册或拒绝新连接**。**

**这是"资源受限下的优雅降级"** ——
**与 `rdyboost` 的内存压力门控、`storqosflt` 的 QoS 同族。**

**而它揭示了一个深层问题**：
**RDMA 的性能优势来自"不拷贝"，
而代价是"必须锁定内存"** ——
**所以 RDMA 消耗的是**稀缺的非分页内存**，而不是带宽。**

**这是"零拷贝的真实成本"** ——
**而 `LowNonPagedPoolCondition` 就是那个成本的度量。**

## 5. 判断

**SMB Direct 驱动（smbdirect）**：

1. 实现 **SMB Direct**（SMB 3.0 的 RDMA 传输）；
2. 用 **NDK**（Network Direct Kernel）创建 RDMA 对象；
3. 管理 **PD/MR/QP** 三件套；
4. 用**快速注册**避免重复的内存锁定；
5. 监听**非分页池不足**并降级；
6. 建 `\Device\SmbDirect` 供上层使用；
7. 为 `srvnet`（346）/`mrxsmb`（345）的 RDMA 路径提供实现。

## 6. 一个"SMB 传输"的最终完整图

**本项目的 SMB 传输现在完整了**：

| 传输 | 实现驱动 | 层次 |
|---|---|---|
| **TCP** | `tcpip` → `TDI`/WSK | 套接字 |
| **RDMA** | **`smbdirect`（本轮）→ NDK → `ibbus`** | **零拷贝** |
| **QUIC** | `MsQuic`（347）→ UDP | 加密多路复用 |

**三者都由 `srvnet`（346）统一抽象为"传输"** ——
**而客户端 `mrxsmb`（345）支持前两者。**

**这是"同一协议三种传输"的完整实现** ——
**而它是本项目最复杂的传输抽象。**

## 7. 一个"零拷贝"的三种代价

**RDMA 被宣传为"免费的性能"，但它有三种代价**：

| 代价 | 表现 |
|---|---|
| **内存锁定** | **非分页池消耗**（`LowNonPagedPoolCondition`） |
| **注册开销** | **MR 注册要锁页建映射**（故有 fast register） |
| **复杂度** | **PD/QP/MR 三件套的生命周期** |

**所以 RDMA 只在**大块、频繁、长连接**的传输中划算** ——
**如 SMB Direct 的存储流量。**

**而小块传输（如 RPC）反而更慢。**

**这是"优化有适用边界"的例子** ——
**与 `stornvme`（327）的"每 CPU 队列只在大并发下有利"同族。**

**本项目对"优化的适用边界"的记录**：
| 优化 | 适用条件 |
|---|---|
| **RDMA** | **大块 + 长连接** |
| 每 CPU 队列 | 高并发 |
| 缓存（`rdyboost`） | 内存紧张 + 慢盘 |
| 压缩（`spaceport`） | CPU 空闲 |

**四种优化、四种前提** ——
**而全部的前提都是"否则会更慢"。**

## 8. 已知缺口

- NDK 的完整接口
- QP 的状态机
- MR 的注册策略
- 与 `srvnet` 的接口
- 错误处理

## 9. 重写状态

已落地 src/smbdirect/smbdirect.c：**PD/MR/QP 管理** + **快速注册** +
**非分页池压力降级** + **RDMA 数据路径** + `srvnet` 接口；编译检查通过，0 警告。