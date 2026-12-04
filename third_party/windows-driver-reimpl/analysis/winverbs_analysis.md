# winverbs.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\winverbs.sys（72 KB，"Kernel WinVerbs"）
导入：ntoskrnl / **WDFLDR（KMDF）**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Kernel WinVerbs** |
| 导入 | 2 DLL：ntoskrnl + **WDFLDR**（KMDF） |
| 串表 | **`mlx4_bus`（Mellanox ConnectX-3 驱动名）** + `Winof` + 一条**不寻常的 SDDL** |

## 2. 它是什么：内核 RDMA verbs 提供方

**RDMA（Remote Direct Memory Access）** 让一台机器**直接读写另一台机器的内存**，绕过双方 CPU 与内核。
要使用它，应用需要 **verbs API**（建 QP、注册 MR、post send/recv）。

`WinVerbs` 就是**内核侧的 verbs 实现**——它把用户的 verbs 调用转成硬件操作。

**串表直接暴露了硬件**：
- **`mlx4_bus`** —— **Mellanox ConnectX-3**（mlx4）的驱动；
- **`Winof`** —— **WinOF（Windows OpenFabrics）**，开源的 InfiniBand/RoCE 驱动栈。

**这不是微软自己从零写的驱动**：它是**OpenFabrics 的 Windows 移植**（WinOF）的一部分，
微软把它收进了系统。`mlx4_bus\Parameters\` 下的 `busy_wait_behavior`、`ModeFlags`、`RandomQpnAllocation`
都是 mlx4 驱动的调参项。

## 3. 那条 SDDL 极不寻常

```
D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGW;;;WD)(A;;GR;;;RC)
```

| 主体 | 权限 |
|---|---|
| `SY`（SYSTEM） | `GA` 完全控制 |
| `BA`（Administrators） | `GRGWGX` 读/写/执行 |
| **`WD`（Everyone）** | **`GRGW` 读+写** |
| **`RC`（Restricted Code）** | **`GR` 只读** |

**`WD`（Everyone）拿读写权限是非常罕见的**——本项目其他 SDDL 里 Everyone 从没出现过。

原因：**RDMA verbs 设备必须允许普通用户进程打开**，否则只有管理员能用 RDMA，
而 RDMA 的典型用户（HPC、数据库、存储服务）跑在普通账户下。

**`RC`（Restricted Code，受限代码）拿只读**也很特别：这是给低完整性级别进程的访问权。

## 4. 判断

**内核 WinVerbs（winverbs）**：

1. 作为 KMDF 驱动，暴露 verbs 设备供用户态（`ndu`? 不，是 `winverbs.dll`/`ibverbs`）调用；
2. 实现 verbs 对象：**PD（保护域）、QP（队列对）、CQ（完成队列）、MR（内存区）**；
3. 把 verbs 调用转成硬件命令（经 `mlx4_bus` 等厂商驱动）；
4. **SDDL 允许 Everyone 读写**——普通用户必须能用 RDMA；
5. 参数在 `mlx4_bus\Parameters\`（`busy_wait_behavior` 等）。

## 5. RDMA 的核心对象（说明它要实现什么）

| 对象 | 作用 |
|---|---|
| **PD**（Protection Domain） | 隔离：只有同 PD 的 QP 能访问该 PD 的 MR |
| **MR**（Memory Region） | 注册的内存，含 `lkey`/`rkey`（本地/远端密钥） |
| **QP**（Queue Pair） | 发送队列 + 接收队列，状态机（RESET→INIT→RTR→RTS） |
| **CQ**（Completion Queue） | 完成事件队列 |

**`RandomQpnAllocation` 这个参数说明 QP 编号（QPN）可随机分配**——在容器/多租户环境下
顺序分配会导致冲突或信息泄露，随机化是缓解手段。

## 6. 已知缺口

- verbs 对象的结构与生命周期
- QP 状态机的实现
- 与 mlx4_bus 的接口
- `ModeFlags`/`busy_wait_behavior` 的语义
- 用户态 ABI

## 7. 重写状态

已落地 src/winverbs/winverbs.c：**verbs 对象模型（PD/MR/QP/CQ）** + **QP 状态机** +
**内存注册（lkey/rkey）** + **QPN 随机分配** + 宽松 ACL（Everyone 读写）记录；编译检查通过，0 警告。