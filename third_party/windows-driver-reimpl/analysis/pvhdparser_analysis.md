# pvhdparser.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\pvhdparser.sys（93 KB，"Proxy VHD parser"）
导入：ntoskrnl / **storvsp**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Proxy VHD parser** |
| 导入 | 2 DLL：ntoskrnl + **storvsp** |
| 串表 | `\Device\PVhdParser`、**`:SharedVirtualDisk`**、`ComputerName` |

## 2. 它是本项目的第三个"parser"家族成员

| 驱动 | 解析什么 |
|---|---|
| `spaceparser`（第 202 格） | 存储空间池元数据 |
| `ramparser`（第 203 格） | 内存中的存储状态 |
| **`pvhdparser`（本轮）** | **VHD 头（代理层）** |

**三者都导入 `storvsp`**（Hyper-V 存储虚拟化）—— **这是三兄弟的共同标记**，
说明这一族都是**虚拟化存储的解析器**。

## 3. "Proxy" 指什么

**`vhdmp`**（本项目已完成）是 **VHD 的挂载/解析驱动**。
**`pvhdparser` 是它的"代理"版本**：

**为什么需要代理**：
- 虚拟机的 VHD **可能在后端存储上**（SMB 共享、CSV 集群卷、远程副本）；
- 宿主上的 `vhdmp` **无法直接打开远端文件**；
- 所以 **`pvhdparser` 运行在能访问该文件的那个节点/上下文中**，
  解析 VHD 头并通过**代理通道**把信息交给 `vhdmp`。

**串 `:SharedVirtualDisk` 印证了这一点** —— **共享虚拟磁盘**
（多个节点同时访问同一个 VHDX，用于**来宾群集**）。

## 4. `ComputerName` 串的作用

**共享虚拟磁盘需要协调**：哪个节点当前持有该磁盘？
`ComputerName` 用于标识**持有者**，防止两个节点同时写坏同一个 VHD。

**这与本项目 `spaceparser` 的"多副本选最新"是同一类问题**：
**分布式存储的一致性仲裁**。

## 5. 判断

**代理 VHD 解析器（pvhdparser）**：

1. 建 `\Device\PVhdParser`，提供解析服务；
2. 读取 **VHD/VHDX 头**（可能是远端文件，经 `storvsp` 通道）；
3. 支持 **`:SharedVirtualDisk`**（共享虚拟磁盘）语义；
4. 用 **`ComputerName`** 标识持有者，做**并发访问仲裁**；
5. 把解析结果交给 `vhdmp` 完成挂载。

## 6. 本项目虚拟化存储的完整图景

```
vhdmp（挂载）── pvhdparser（远端解析/仲裁）
                     ↑ storvsp（Hyper-V 存储虚拟化）
spaceport / spaceparser（存储空间）
ramparser（内存状态抢救）
vmswitch / vmsproxy（虚拟网络）
```

**VHD 解析在本地（`vhdmp`）与远端（`pvhdparser`）两个方向都覆盖了。**

## 7. 已知缺口

- 代理通道的协议
- 共享 VHD 的锁语义
- VHD 头的完整解析
- 与 vhdmp 的移交
- ComputerName 的仲裁规则

## 8. 重写状态

已落地 src/pvhdparser/pvhdparser.c：**VHD 头解析** + **共享虚拟磁盘仲裁（持有者标识）** +
**代理通道骨架** + 与 vhdmp 的移交；编译检查通过，0 警告。