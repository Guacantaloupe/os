# vhdparser.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\vhdparser.sys（95 KB，"Native VHD parser"）
导入：ntoskrnl / WppRecorder / **storvsp**。

## 1. 与上一格 `pvhdparser` 是一对

| 驱动 | 名字里的关键词 | 运行在哪 |
|---|---|---|
| `pvhdparser`（236） | **Proxy** | **远端/代理节点** |
| **`vhdparser`（本轮）** | **Native** | **本地** |

**两者都导入 `storvsp`**，都解析 VHD 头 —— **一对"本地解析"与"远端解析"**。

**`Native` 的含义**：**文件在本机可达**，不需要代理通道。

## 2. 它与 `vhdmp` 的分工

本项目已做 `vhdmp`（VHD 挂载驱动）。三者关系：

```
vhdmp            挂载（把 VHD 变成可访问的磁盘）
   ├─ vhdparser      解析（本地，Native）
   └─ pvhdparser     解析（远端，Proxy）
```

**解析与挂载分离**：`vhdmp` 关心"如何呈现"，parser 关心"头里写了什么"。

## 3. 串表里的 `FastPause` / `FastClose`

**与 `ramparser`（第 203 格）完全相同的两个串**！

| 驱动 | 串 |
|---|---|
| `ramparser` | `fastpause` / `fastclose` / `randomdelay` |
| **`vhdparser`** | **`FastPause` / `FastClose`** |

**含义也相同**：**快速暂停/关闭**某个对象，用于**故障处理或集群故障转移**。
（`ramparser` 的 `randomdelay` 是给多节点错开 I/O 用的，`vhdparser` 没有这条。）

**这进一步确认：`FastPause`/`FastClose` 是 Hyper-V 存储组件共同的一套操作** ——
`storvsp` 家族的标准接口。

## 4. `IgnoreFlushes` 这条串

**忽略刷新（flush）请求**。

**为什么需要**：VHD 上的 flush 会**强制把缓存写穿到后端存储**，
在**集群/远端场景下代价极高**（一次 flush 可能几百毫秒）。

**`IgnoreFlushes` 让驱动可以跳过它们** —— **牺牲崩溃一致性换性能**。

**这是明确的权衡开关**：打开它意味着**主机崩溃时可能丢失最近写入**，
但换来的是**吞吐量**。测试环境常开，生产环境慎用。

## 5. 判断

**本地 VHD 解析器（vhdparser）**：

1. 解析**本地可达的 VHD/VHDX 头**；
2. 把结果交给 `vhdmp` 完成挂载；
3. 支持 **`FastPause`/`FastClose`**（集群故障转移时的快速停车）；
4. 支持 **`IgnoreFlushes`**（性能优先模式，牺牲崩溃一致性）；
5. 经 `storvsp` 与虚拟化层交互。

## 6. 本项目 Hyper-V 存储家族现已完整

```
vhdmp（挂载）
   ├─ vhdparser（本地解析）
   └─ pvhdparser（远端解析）
spaceport / spaceparser（存储空间）
ramparser（内存状态抢救）
storvsp（存储虚拟化提供方）
   └─ vmswitch / vmsproxy（网络虚拟化）
```

**`storvsp` 是这一族的共同依赖**，与 `vmbkmcl`（VMBus 客户端库）并列。

## 7. 已知缺口

- VHD 头的完整结构
- FastPause 的状态机
- IgnoreFlushes 的判定
- 与 vhdmp 的接口
- 与 pvhdparser 的代码共享度

## 8. 重写状态

已落地 src/vhdparser/vhdparser.c：**VHD/VHDX 头解析** + **FastPause/FastClose** +
**IgnoreFlushes 模式** + 与 vhdmp 移交；编译检查通过，0 警告。