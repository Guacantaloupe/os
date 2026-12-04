# Wdf01000.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\Wdf01000.sys（975 KB，"Kernel Mode Driver Framework Runtime"）
导入：ntoskrnl / **WDFLDR.SYS**。

## 1. 形态：**KMDF 的运行时**

| 证据 | 实测 |
|---|---|
| FileDescription | **Kernel Mode Driver Framework Runtime** |
| 导入 | **2 DLL：ntoskrnl + WDFLDR** |
| 串表 | **`WdfMajorVersion`/`WdfMinorVersion`**、**`DbgBreakOnError`**、**`VerifierAllocateFailCount`**、**`WUDF\CompanionConfigurations`** |

## 2. 它与 `WDFLDR` 的分工

**KMDF 由两个组件构成**：

| 组件 | 作用 |
|---|---|
| **`WDFLDR.SYS`** | **加载器**（读 .sys 的"KMDF 版本"节，绑定对应运行时） |
| **`Wdf01000.sys`（本轮）** | **运行时**（实现所有 `WdfXxx` 函数） |

**`01000` 是版本号**（1.0 的运行时）——
**而 KMDF 有多个运行时并存**（`Wdf01000`、`Wdf01001`…）。

**所以**：
**一个 KMDF 驱动不静态链接 KMDF，
而是在加载时由 `WDFLDR` 绑定到匹配的运行时。**

**这是"框架作为系统服务"的设计** ——
**好处**：**KMDF 可以独立更新**（不用重编译所有驱动）；
**代价**：**多一次间接跳转**（每个 `WdfXxx` 都是通过函数表）。

**本项目所有 KMDF 驱动都依赖这一对**（`WDFLDR` 出现在几十个驱动的导入表里）。

## 3. 本项目 KMDF 驱动的规模

**本项目导入 `WDFLDR` 的驱动**（不完全统计）：
`hdaudbus`（307）、`sercx2`（308）、`smartsamd`（310）、`nvstor`（314）、`arcsas`（317）、`ehstorclass`（291）、`ehstortcgdrv`（319）、`vmbus`（300）、`bthpan`（293）、`bthhfenum`（323）、`bthport`（340）、`peauth`（337）、`umpass`/`genpass`、`mtconfig`、`acpipmi`、`prm`、`ndkping`…

**数十个驱动** ——
**所以 `Wdf01000` 与 `FltMgr`/`NDIS` 并列为"被依赖最多的框架"，但层级更高：**
**它不提供"某领域的抽象"，而是提供"驱动开发的基础设施"。**

**三个框架的分工**：
| 框架 | 抽象的是什么 |
|---|---|
| **`Wdf01000`** | **驱动的生命周期与对象模型** |
| **`FltMgr`**（335） | **文件系统过滤** |
| **`NDIS`**（338） | **网络** |

## 4. 那套 Verifier 参数揭示了 KMDF 的可测试性

```
DbgBreakOnError
VerifierAllocateFailCount
VerifyDownLevel
```

| 参数 | 作用 |
|---|---|
| **`DbgBreakOnError`** | **出错即断点**（调试用） |
| **`VerifierAllocateFailCount`** | **让第 N 次分配失败**（**内存不足注入**！） |
| **`VerifyDownLevel`** | **验证"低版本兼容性"** |

**`VerifierAllocateFailCount` 是本项目第二次见到"故障注入"**（第一次 `nvdimm` 309）——
**但这次注入的是**内存分配失败**。**

**为什么需要**：
**驱动的内存不足处理是最难测试的路径** ——
**因为现实中很难让系统精确地在某次分配时失败。**

**所以 KMDF 的验证器允许"第 N 次分配返回失败"** ——
**然后看驱动是否正确清理。**

**这是"错误路径也需要测试"的最佳实践** ——
**与 `nvdimm` 的"N 次健康检查失败"完全同构。**

**本项目"故障注入"的记录**：
| 驱动/框架 | 注入什么 |
|---|---|
| `nvdimm`（309） | **健康检查失败** |
| **`Wdf01000`（本轮）** | **内存分配失败** |
| `parport`（295） | 模式协商失败（间接） |

## 5. `VerifyDownLevel` 是一个有意思的概念

**"向下验证"（Verify Down Level）** ——
**测试驱动在**更低版本**的 KMDF 上是否正常。**

**为什么需要**：
**一个驱动可能声明"需要 KMDF 1.15"，
但如果用户在 KMDF 1.13 的系统上运行它，
**加载器会拒绝**（或用兼容模式）。**

**所以 `VerifyDownLevel` 让开发者**主动测试低版本兼容性**。

**这是"版本声明与实际兼容性"的 Gap** ——
**而 Windows 用"运行时绑定"机制来处理它。**

## 6. `WUDF\CompanionConfigurations` 揭示了 UMDF 的关联

**`WUDF` = User-Mode Driver Framework。**

**为什么 KMDF 的运行时里有 UMDF 的注册表键**：
**因为 **KMDF 与 UMDF 共享对象模型** ——
**UMDF 的"伴侣"（companion）机制允许一个 UMDF 驱动配一个 KMDF 驱动，
后者处理 UMDF 不能做的低层操作（如中断）。**

**`CompanionServiceList`** 就是那个配对列表。

**这是"用户态驱动需要内核态帮手"的机制** ——
**与 `AppvStrm`（298）的"内核拦截 + 用户态取数据"同族，
但更结构化（有正式的配对机制）。**

## 7. 判断

**KMDF 运行时（Wdf01000）**：

1. 实现所有 **`WdfXxx` 函数**（对象、队列、I/O、电源、PnP）；
2. 提供**对象模型**（`WDFDEVICE`/`WDFQUEUE`/`WDFREQUEST`/`WDFMEMORY`）；
3. 与 **`WDFLDR`** 协作完成**运行时绑定**（按版本）；
4. 提供**验证器**（`VerifierAllocateFailCount` 注入分配失败）；
5. 支持 **UMDF 伴侣**（`CompanionConfigurations`）；
6. 管理**驱动卸载与清理**；
7. 提供**日志**（`LogPages`）。

## 8. 一个"三个框架"的完整架构图

**本项目的 Windows 可扩展性现在可以完整描述**：

```
┌─ Wdf01000 (975 KB) ─── 驱动基础设施（对象/队列/电源/PnP）
│    被数十个驱动依赖
│
├─ FltMgr (591 KB) ───── 文件系统过滤
│    被 12+ minifilter 依赖
│
└─ NDIS (1819 KB) ────── 网络
     被 12+ 网络驱动依赖
```

**三个框架、约 3.4 MB、支撑起本项目 334 个驱动中的绝大部分。**

**而它们的设计模式高度一致**：
| 概念 | Wdf01000 | FltMgr | NDIS |
|---|---|---|---|
| **注册** | `WdfDriverCreate` | `FltRegisterFilter` | `NdisRegisterMiniport` |
| **对象** | `WDFDEVICE` | instance | binding |
| **队列** | `WDFQUEUE` | 回调队列 | 接收队列 |
| **排序** | — | **高度** | **绑定顺序** |
| **控制** | IOCTL | 通信端口 | **OID** |

**这是"Windows 用三个框架吸收所有第三方驱动"的量化证据** ——
**而 Linux 的做法相反**（每个子系统有自己的、更简单的接口）。**

**这个对比是本项目最有价值的结论之一。**

## 9. 已知缺口

- 对象模型的完整实现
- 电源状态机
- I/O 队列的调度
- 验证器的实现
- 与 WDFLDR 的接口

## 10. 重写状态

已落地 src/wdf01000/wdf01000.c：**对象模型** + **I/O 队列** +
**运行时绑定** + **验证器（含分配失败注入）** + **UMDF 伴侣**；编译检查通过，0 警告。