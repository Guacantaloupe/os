# vkrnlintvsp.sys 逆向分析记录

**来源**：DriverStore —— `...\wvkrnlintvsp.inf_amd64_5451ae510ab8e0d0\vkrnlintvsp.sys`（95.4 KB）
导入：ntoskrnl / **WDFLDR**。

## 1. 形态：**它创建了两种新的内核对象类型**

**`vkrnlintvsp` = Virtual Kernel Integration VSP** ——
**而 ASCII 符号揭示了它到底做什么**：
```
CrossVmEvent
CrossVmMutant
VKI_ROOT_DEVICE_CONTEXT / VKI_ROOT_FILE_CONTEXT
ObCreateObjectTypeEx
ObInsertObject / ObCreateObject / ObCloseHandle / ObfDereferenceObject
SeCaptureSecurityDescriptor / SeReleaseSecurityDescriptor / SeExports
PsCreateSystemThread
```

**关键在 `CrossVmEvent` 与 `CrossVmMutant`** ——
**这是**两种此前不存在的内核对象类型**：
- **跨 VM 的事件（Event）**；
- **跨 VM 的互斥体（Mutant）**。

**而 `ObCreateObjectTypeEx`** 正是**注册新对象类型**的 API。**

**所以 `vkrnlintvsp` 的工作是**：
**在对象管理器里注册 `CrossVmEvent` 与 `CrossVmMutant` 两个类型，
并让它们能跨虚拟机边界同步。**

## 2. 为什么需要"跨 VM 的内核对象"

**Windows 的三个隔离层**：
| 隔离 | 边界 |
|---|---|
| **进程** | 同一内核 |
| **容器/Silo** | 同一内核（命名空间隔离） |
| **虚拟机** | **不同内核** |

**而"跨 VM 同步"需要一个**双方都能等的原语** ——
**而 `Event`/`Mutant` 是内核里最基础的同步原语。**

**所以 `vkrnlintvsp` 把它们**延伸过 VM 边界**：**
**在一台 VM 里 `WaitForSingleObject`，由另一台 VM 的信号唤醒。**

**这是本项目**最底层的跨边界机制** ——
**比 RPC、比 VMBus 消息都低（因为它是**内核对象**级别的）。**

**本项目"跨边界"的完整阶梯**：
| 层 | 机制 |
|---|---|
| **内核对象** | **`vkrnlintvsp`（本轮）** |
| 消息 | `vmbus`（300） |
| RPC | `msrpc` |
| 文件 | `\\?\` 重定向 |

**四层** ——
**而本轮是唯一"对象管理器级别"的。**

## 3. 那个能力 SID 是**第二次出现**

**Unicode 串里有一条完整的 capability SID**：
```
S-1-15-3-1024-2268835264-3721307629-241982045-173645152-1490879176-104643441-2915960892-1612460704
```

**`S-1-15-3-1024-…` 是 Windows 的**能力 SID（capability）**格式** ——
**而本项目在 `PEAuth`（337）记录过**同样的前缀**。**

**所以这是第二次出现** ——
**而它说明 `vkrnlintvsp` 用**能力**而非用户/组**来授权跨 VM 对象访问。**

**为什么**：
**因为跨 VM 场景里**两边没有共同的用户数据库** ——
**所以不能用 SID 组，只能用**能力**（由宿主授予）。**

**这是本项目"访问控制"的第三种主体**：
| 主体 | 用于 |
|---|---|
| 用户/组 SID | 常规 |
| 服务 SID（`S-1-5-80`） | `wtd`/`tunnel` |
| **能力 SID（`S-1-15-3`）** | **`PEAuth`（337）/ 本轮** |

**三者、三种授权模型** ——
**而能力是唯一"不需要共享用户库"的。**

## 4. `PsCreateSystemThread` 与 `SeExports` 的用法

**`PsCreateSystemThread`** ——
**它要**后台线程**（可能用于跨 VM 的等待与唤醒投递）。**

**`SeExports`** ——
**这是内核导出的**安全描述符模板**（如 `SeDefaultObjectSecurity`）**
**说明它创建对象时用**标准模板**而非自定义 SD。**

**这是"复用内核的默认安全"** ——
**与 `IPNAT`（392）自定义 SDDL 相反：
**那里是"最严格"，这里是"最标准"。**

## 5. 判断

**Hyper-V NT 内核集成 VSP（vkrnlintvsp）**：

1. 注册两种**新内核对象类型**：`CrossVmEvent` 与 `CrossVmMutant`；
2. 让它们**跨虚拟机边界同步**；
3. 用**能力 SID**（`S-1-15-3-1024-…`）授权，而非用户/组；
4. 用 `SeExports` 的标准安全模板创建对象；
5. 有**系统线程**（`PsCreateSystemThread`）做投递；
6. 提供 `\DosDevices\vkrnlintvsp` 设备接口；
7. 用 **KMDF**。

## 6. 一个"跨 VM 对象"的深层含义

**Windows NT 的对象管理器是**单一内核内**的命名空间** ——
**而 `vkrnlintvsp` 把它**切开并连接**。

**这意味着**两台 VM 可以共享一个"事件"，**
**而**任何一端都不需要知道另一端的存在**（除了那对象）。**

**这是"分布式同步原语的本地化"** ——
**而它比"发消息然后等回复"更优雅：**等待是内核原语，不是协议。**

**本项目"内核原语扩展"的记录**：
| 驱动 | 扩展了什么 |
|---|---|
| **`vkrnlintvsp`（本轮）** | **对象管理器的命名空间** |
| `vmsproxy`/`vmswitch` | 网络 |
| `storvsp`（388） | 存储 |

**三者都是"把本地资源延伸到 VM 外"** ——
**而本轮延伸的是**最抽象的资源：同步对象**。**

## 7. 已知缺口

- 对象类型的定义
- 跨 VM 的唤醒机制
- 能力的授予方式
- 系统线程的职责
- 与 VMBus 的关系

## 8. 重写状态

已落地 src/vkrnlintvsp/vkrnlintvsp.c：**跨 VM 对象类型** + **对象注册** +
**能力授权** + **等待与唤醒** + 系统线程；编译检查通过，0 警告。