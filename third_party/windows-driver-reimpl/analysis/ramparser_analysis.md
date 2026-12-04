# ramparser.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ramparser.sys（83 KB，"RAM parser"）
导入：ntoskrnl / **storvsp.sys**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **RAM parser** |
| 导入 | 2 DLL：ntoskrnl + **storvsp** |
| 串表 | `\Device\RamParser`、**`fastpause`/`fastclose`/`randomdelay`**、SDDL + 两条安全 API |

## 2. 它与 spaceparser 是**同一族的兄弟**

上一格 `spaceparser` 解析**存储空间元数据**；`ramparser` 解析 **RAM**——
两者都是"把某种**不透明的持久状态**读出来变成结构化信息"，
且**都导入 `storvsp`**（Hyper-V 存储虚拟化）。

**`ramparser` 名字里的 RAM** 在存储语境下最可能指：
- **宿主的内存**作为虚拟机的"RAM 磁盘"来源，或
- **内存中的元数据副本**（比磁盘副本更新，因为掉电前未刷盘）。

**注意 SDDL 与 `spaceparser` 不同**：这里加了 `IoValidateDeviceIoControlAccess` 与 SDDL，
说明它的操作**更敏感**。

## 3. 三个串最值得注意：`fastpause` / `fastclose` / `randomdelay`

这**不是**配置项的形状，而是**内部操作名**：

| 串 | 暗示 |
|---|---|
| **`fastpause`** | **快速暂停**——某个对象（VM？卷？）能被立即暂停 |
| **`fastclose`** | **快速关闭** |
| **`randomdelay`** | **随机延迟** |

**`randomdelay` 出现在内核驱动里很不寻常**，但它有明确的技术用途：
**避免同步**。多个主机/多个卷同时启动或恢复时，若都在同一时刻发起 I/O，
会形成**雷群（thundering herd）**。加一个**随机延迟**把它们的动作错开。

**这是分布式系统的经典手法**，本项目是第一次在内核驱动串表里见到它。

## 4. 判断

**RAM 解析器（ramparser）**：

1. 建 `\Device\RamParser`，ACL 只给 SYSTEM/Administrators，且**每个 IOCTL 再校验**；
2. 读取**内存中的存储状态**（比磁盘副本更新）；
3. 支持**快速暂停**（`fastpause`）与**快速关闭**（`fastclose`）——用于故障处理或电源事件；
4. 用**随机延迟**（`randomdelay`）错开并发动作，避免雷群；
5. 经 `storvsp` 把结果交给虚拟化层。

**它像是存储空间的"应急入口"**：当正常路径不可用（盘离线、元数据损坏），
从内存里抢救出状态，并支持快速把相关对象停下来。

## 5. 与 spaceparser 的对比

| | spaceparser | **ramparser** |
|---|---|---|
| 读取源 | **磁盘上的元数据副本** | **内存中的状态** |
| ACL | — | **SY/BA + 每 IOCTL 校验** |
| 特殊操作 | — | **fastpause / fastclose / randomdelay** |

**两者都导 storvsp**，说明这对兄弟都服务于虚拟化存储场景。

## 6. 已知缺口

- 内存状态的布局
- fastpause/fastclose 的作用对象
- randomdelay 的取值范围
- 与 spaceparser 的协同
- 与 storvsp 的接口

## 7. 重写状态

已落地 src/ramparser/ramparser.c：**内存状态读取** + **快速暂停/关闭** + **随机延迟（去雷群）** +
**SDDL + 每 IOCTL 校验**；编译检查通过，0 警告。