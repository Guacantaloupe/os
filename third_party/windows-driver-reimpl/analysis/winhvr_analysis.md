# winhvr.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\winhvr.sys（159 KB，"Windows Hypervisor Root Interface Driver" 10.0.26100.9818）
导入：ntoskrnl / **HAL**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Windows Hypervisor Root Interface Driver** |
| 导入 | 2 DLL：ntoskrnl + **HAL** |
| 串表 | `\Driver\WinHvr`、**`\KernelObjects\HvlWithdrawAllowed`**、**`DfssDisabled`** |

## 2. 它是什么：根分区（root partition）与 hypervisor 的接口

Hyper-V 是 **Type-1 hypervisor**：hypervisor 在最底层，**根分区（root partition）** 是唯一
能直接访问硬件的分区，**其他分区（子分区/客户机）通过 VMBus 与根分区通信**。

**`winhvr` 就是根分区这一侧的接口驱动**：
- `\Driver\WinHvr` —— 它作为驱动对象存在；
- `HAL` 导入说明它需要**直接访问硬件与 hypervisor 的调用接口**。

**它是本项目已多次见到的"下游"**：`vmswitch` 导入它，`vmbkmcl` 家族也都依赖它。
**没有 `winhvr`，客户机连一条消息都发不出去。**

## 3. 串表的关键：`HvlWithdrawAllowed`

**`\KernelObjects\HvlWithdrawAllowed`** —— 这是一个**内核事件对象**（`\KernelObjects\` 命名空间）。

`Hvl` = **H**yper**v**isor **L**ayer。`WithdrawAllowed` = **允许撤回**。

**含义**：某个 hypervisor 层的**资源撤回**被授权了。
典型场景：**hypervisor 要把一块物理内存从根分区收回**（用于其他用途），
或**要把某个 CPU 从根分区撤走**（热移除 / 电源管理）。

**这是一个"协调点"**：hypervisor 与根分区通过这个事件对象协商"现在可以撤了吗"。

**这是虚拟化里最微妙的问题之一**：根分区正用着某块内存/CPU，hypervisor 想收回，
必须**先确认根分区已放手**——否则会破坏正在运行的内核。

## 4. `DfssDisabled` 这个串

`DFSS` = **D**ynamic **F**requency/**S**... 或 **D**ynamic **F**unction **S**tores **S**...
不确定。**但它的形式（`xxxDisabled`）是本项目已见的"关闭特性"开关**：
即使某项优化可用，也可能因稳定性原因被关闭。

（本项目同类：`pacer` 的 `DisableRecursionFix`、`tdx` 的 `TdxPrematureConnectIndDisabled`、
`battc` 的 `BatteryAcDcUpdateStormPingWindowMilliSec`、`kdnic` 的 `UseLegacyKdnic`。）

## 5. 判断

**Hypervisor 根接口（winhvr）**：

1. 作为**根分区**侧的 hypervisor 接口驱动；
2. 通过 **HAL** 访问硬件与 hypervisor 调用（`HvCall*` 系列）；
3. 提供**资源协调**：内存/CPU 的撤回需经 `HvlWithdrawAllowed` 事件协商；
4. 为上层（`vmswitch`、`vmbkmcl` 客户端、`hvservice`）提供**hypervisor 调用通道**；
5. 参与**根分区的电源与热插拔**协调（撤回 CPU/内存）。

## 6. 根分区模型（本项目已见的完整图景）

```
hypervisor（Microvisor / Hyper-V）
    ↑ HvCall（hypercall）
winhvr.sys          ← 本驱动：根分区接口
    ↑
├─ vmswitch         （虚拟交换机，已完成）
├─ vmbkmcl 家族     （VMBus 客户端库）
├─ hvcrash          （崩溃转储，已完成）
└─ vkrnlintvsc      （跨 VM 同步原语，已完成）
```

**`winhvr` 是这个家族的地基**。

## 7. 已知缺口

- `HvCall` 的具体调用集
- 撤回协议的状态机
- `DfssDisabled` 的确切含义
- 与根分区调度器的交互
- 内存撤回的粒度

## 8. 重写状态

已落地 src/winhvr/winhvr.c：**hypervisor 调用通道骨架** + **撤回协调（内存/CPU，经内核事件对象）** +
**特性开关** + 根分区资源表；编译检查通过，0 警告。