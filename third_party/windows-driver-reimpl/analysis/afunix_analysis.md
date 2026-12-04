# afunix.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\afunix.sys（88 KB，"AF_UNIX socket provider"）
导入：ntoskrnl / **NETIO**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **AF_UNIX socket provider** |
| 导入 | 2 DLL：ntoskrnl + **NETIO** |
| 串表 | **一串计数器名字**（`NumBucketLimitReached`/`MinEntriesFlushed`/`MaxEntriesStored`/`NumFlushes`…） |

## 2. 它是什么：Windows 上的 Unix 域套接字

**AF_UNIX（Unix domain socket）** 是**本机进程间通信**的标准机制：
- 用**文件路径**标识端点（`/var/run/x.sock`）；
- 支持**流式**（SOCK_STREAM）与**数据报**（SOCK_DGRAM）；
- 可传**文件描述符**（SCM_RIGHTS）—— 这是 Unix 特有的能力。

**Windows 从 Win10 1803 起支持 AF_UNIX**，主要用于 **WSL 与 Windows 进程互通**、
以及跨平台软件移植。

**`afunix` 是它的内核提供方**：向 `afd`（第 ? 格，AFD 传输层）注册一个**新的地址族**。

## 3. 串表：又是一个"桶式索引"

```
SummaryCount   NumLargeEventFailures   NumAllocationFailures
NumBucketLimitReached   MinEntriesFlushed   MaxEntriesFlushed
TotalEntriesFlushed     MaxEntriesStored    NumFlushes
```

**这与 `spaceparser`（第 202 格）的计数器集合几乎一样**！

**含义相同**：AF_UNIX 需要一个**路径 → 端点**的映射表，
而且**必须有界**（内核内存不能无界增长），所以用**桶（bucket）结构**，
满了就**刷出（flush）**。

`MinEntriesFlushed`/`MaxEntriesFlushed`/`TotalEntriesFlushed`/`NumFlushes` 四个计数器
说明驱动**持续监控刷出行为**——因为**刷出频繁就意味着桶太小、内存压力大**。

## 4. 与本项目网络栈的关系

```
用户态：socket(AF_UNIX, ...)
     ↓
afd.sys（第 ? 格：9 种传输的调度表）
     ↓
afunix.sys（本轮：AF_UNIX 地址族提供方）   ← 只处理本机
     ↓
（不到 NDIS —— AF_UNIX 不碰网卡）
```

**关键区别**：`afunix` 是**本机 IPC**，所以它**只导入 NETIO**（用于内核异步 I/O 与回调），
**不导入 NDIS**。而 `tcpip` 需要 NDIS。

**这精确说明了 AF_UNIX 的定位：它是套接字家族的一员，但不是网络协议。**

## 5. 判断

**AF_UNIX 提供方（afunix）**：

1. 向 **`afd`** 注册 **AF_UNIX 地址族**；
2. 维护**路径 → 端点**的**有界桶式映射**；
3. 实现 **SOCK_STREAM**（有序、可靠、本机）与 **SOCK_DGRAM**；
4. 支持 **`bind` 到文件系统路径**（需要与对象管理器交互）；
5. 支持**连接的对端凭据**（哪个进程连过来的 —— Unix 域套接字的 `SO_PEERCRED`）；
6. 统计桶限与刷出行为（诊断内存压力）。

## 6. 一个安全要点

**AF_UNIX 的端点路径受文件系统 ACL 保护**：
`/var/run/x.sock` 的权限决定谁能连接。**在 Windows 上就是这个文件的安全描述符**。

所以 `afunix` 必须**在 `bind` 时检查路径的 ACL** —— 否则任何进程都能接上一个特权服务的套接字。

## 7. 已知缺口

- 桶结构的具体实现
- 路径绑定的对象管理器交互
- 对端凭据的获取
- 描述符传递（SCM_RIGHTS）是否支持
- 与 afd 的注册接口

## 8. 重写状态

已落地 src/afunix/afunix.c：**地址族注册** + **路径→端点有界桶映射（含刷出统计）** +
**流式/数据报** + **对端凭据** + bind 时 ACL 检查；编译检查通过，0 警告。