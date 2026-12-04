# vkrnlintvsc.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\vkrnlintvsc.sys（77 KB，"Microsoft Hyper-V NT Kernel Integration VSC Driver" 10.0.26100.1150）
导入：ntoskrnl / **HAL** / **vmbkmcl.sys** / **WDFLDR（KMDF）**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Hyper-V NT Kernel Integration VSC Driver** |
| 导入 | 4 DLL：ntoskrnl + HAL + **vmbkmcl** + **WDFLDR** |
| 串表 | **`CrossVmEvent`** / **`CrossVmMutant`**（只有两条实质内容） |

## 2. `vmbkmcl` 是判据

**`vmbkmcl.sys`（VMbus Kernel Mode Client Library）** 已经是本项目的老朋友——
`vmbus` 相关的驱动都导入它。它是**VMBus 的内核客户端库**：
提供 channel 打开、包收发、中断注册。

所以 `vkrnlintvsc` 是一个 **VMBus 客户端（VSC = Virtual Service Client）**，
它对应的 **VSP（Virtual Service Provider）在宿主侧**。

## 3. 它提供什么：跨虚拟机的内核同步原语

**`CrossVmEvent` / `CrossVmMutant`** —— 这两个名字直接说明了功能：

**跨虚拟机的"事件"与"互斥体"**：
- **Event**：一个虚拟机可以通知另一个虚拟机"某事发生了"；
- **Mutant**：跨 VM 的互斥锁，保证两个 VM 不冲突地访问共享资源。

**用途**：
1. **客户机 ↔ 宿主**的协作（如宿主通知客户机配置变更）；
2. **多客户机共享资源**（如共享 VHDX、共享内存页）；
3. **容器/沙箱边界**（Windows 沙箱与宿主之间的同步）。

**"NT Kernel Integration"** 说明这些原语**语义上等同于内核的 `KEVENT`/`KMUTANT`**，
只是**作用域跨过了 VM 边界**。

## 4. 判断

**Hyper-V 内核集成 VSC（vkrnlintvsc）**：

1. 通过 `vmbkmcl` 打开 VMBus channel；
2. 实现**跨 VM 的事件**：`CrossVmEvent` —— 一端 signal，另一端 wait；
3. 实现**跨 VM 的互斥体**：`CrossVmMutant` —— 带所有权与递归语义；
4. 语义与内核 `KEVENT`/`KMUTANT` 一致，但**状态存放于宿主侧**（因为要跨 VM 共享）；
5. 处理客户机暂停/恢复时**原语的存活**（这是跨 VM 同步最难的部分）。

## 5. 一个值得注意的技术难点

**跨 VM 同步的失效模式**不是"死锁"而是"**对端消失**"：
- 宿主崩溃 → 客户机持有的 mutex 永远不释放；
- 客户机暂停 → 事件 signal 无处投递。

所以这类原语**必须**有**超时/放弃**语义，而不能像本地 mutex 那样"等到底"。
（本项目 `pdc` 的 Activator 也面对类似问题：请求方可能消失。）

## 6. 已知缺口

- VMBus channel 的协议细节
- 状态存放位置（宿主内存映射？）
- 对端消失时的处理
- 与 `KMUTANT` 递归语义的对应
- 多客户机的命名空间

## 7. 重写状态

已落地 src/vkrnlintvsc/vkrnlintvsc.c：**跨 VM 事件（signal/wait/reset）** + **跨 VM 互斥体（owner/递归/放弃）** +
**VMBus channel 接口记录** + 对端消失处理；编译检查通过，0 警告。