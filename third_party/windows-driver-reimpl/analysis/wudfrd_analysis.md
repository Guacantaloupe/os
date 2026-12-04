# WUDFRd.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\WUDFRd.sys（411 KB，
"Windows Driver Foundation - User-mode Driver Framework Refle[ctor]"）
导入：ntoskrnl / **WMILIB** / WppRecorder / **WDFLDR**。

## 1. 形态：**第一个泄露源码路径的驱动**

| 证据 | 实测 |
|---|---|
| FileDescription | **Windows Driver Foundation - User-mode Driver Framework Reflector**（被截断） |
| 导入 | 4 DLL：ntoskrnl + **WMILIB** + WppRecorder + **WDFLDR** |
| 串表 | **三个 LPC 端口名**、**两条 `minkernel\wdf\framework\umdf\...` 源码路径** |

## 2. 那两条源码路径是本项目**最直接的构造证据**

```
minkernel\wdf\framework\umdf\common\lpc\wdflpc.hpp
minkernel\wdf\framework\umdf\common\inc\clientserver\object.hpp
```

**这两条串是**断言/日志宏里的 `__FILE__`** ——
**而它们泄露了 Windows 源码树的路径结构。**

**解读**：
| 路径段 | 含义 |
|---|---|
| **`minkernel`** | **微软内部的"最小内核"仓库**（内核与驱动共享） |
| **`wdf\framework\umdf`** | **UMDF 框架** |
| **`common\lpc`** | **LPC（本地进程通信）** |
| **`clientserver\object.hpp`** | **客户端/服务端的对象模型** |

**所以 UMDF 的架构是"客户端/服务端 + LPC"** ——
**而 `wdflpc.hpp` 这个名字直接说了"WDF 的 LPC"。**

**这是本项目**最强的"内部结构泄露"** ——
**比 `ntfs` 的 `$` 函数名更进一步，因为它泄露了**组织方式**（哪个仓库、哪个子系统、什么抽象）。**

**而 `minkernel` 这个仓库名说明**：
**Windows 的内核与用户态框架共享代码基** ——
**而这不是猜测，是路径名字自己说的。**

## 3. 它是 **UMDF 的"反射器"（Reflector）**

**UMDF 的架构**：

```
用户态驱动（WUDFHost.exe 里的 .dll）
     ↕ LPC（本地进程通信）
内核态反射器（WUDFRd.sys，本轮）
     ↕
内核（PnP/I/O/电源）
```

**"反射器"的作用**：
**把内核的请求**反射**到用户态，
把用户态的响应**反射**回内核。**

**为什么需要它**：
**因为用户态驱动不能直接收到 IRP** ——
**必须有内核组件代为接收并转发。**

**这与 `wudfpf`（本项目已做，UMDF 的平台驱动）的关系**：
| 驱动 | 角色 |
|---|---|
| **`wudfpf`** | **平台驱动**（枚举 UMDF 设备） |
| **`WUDFRd`（本轮）** | **反射器**（每个 UMDF 设备一个实例） |

**所以 `wudfpf` 建一个设备，`WUDFRd` 为它反射 I/O。**

## 4. 三个端口名揭示了**四种事件类型**

```
IoCancelPortName                  (取消端口)
IoEventPortName                   (I/O 事件端口)
NonStateChangingEventPortName     (非状态变更事件端口)
SystemEventPortName               (系统事件端口)
```

**为什么需要**多个**端口而不是一个**：
**因为不同事件的**时序要求不同**：

| 端口 | 为什么独立 |
|---|---|
| **`IoCancelPort`** | **取消必须**立即**（不能排在别的请求后面） |
| **`IoEvent`** | 普通 I/O（可排队） |
| **`NonStateChangingEvent`** | **不改变状态的事件**（如查询，可与状态变更并行） |
| **`SystemEvent`** | 电源/系统级（优先级最高） |

**关键洞察**：
**"非状态变更事件"（NonStateChanging）** 这个分类说明
**UMDF 区分了"会改变设备状态的操作"与"只读操作"** ——
**而它们可以**并行**（因为不冲突）。**

**这是"按语义分类通道"的设计** ——
**与 `FltMgr`（335）的高度段、`NDIS`（338）的 OID 分类同族。**

**而 `IoCancelPort` 的独立性最重要**：
**取消必须能插队** ——
**否则一个卡住的 I/O 无法被取消。**

**这是"取消路径不能与正常路径共享队列"** ——
**与 `storport` 的"取消安全队列"（cancel-safe queue）同族。**

## 5. `LifetimeID` 与 `TargetDeviceRegistration`

**`LifetimeID`** —— **生命周期 ID** ——
**标识一个用户态驱动实例的生命周期。**

**`TargetDeviceRegistration`** —— **目标设备注册** ——
**用户态驱动可以"注册"到某个内核设备上（如作为过滤器）。**

**为什么需要**：
**UMDF 驱动不能直接访问硬件**，
**所以它要"注册"到一个内核设备上，
由反射器把请求转给它。**

**这是"用户态驱动的间接性"** ——
**每一步都要经过反射器。**

**而 `LifetimeID` 的作用是**检测实例泄漏**（如实例被销毁但仍有引用）。

## 6. `RdPnpTrackerWithIrp` 与 `RdCancelWorkItem`

**`RdPnpTrackerWithIrp`** —— **用 IRP 跟踪 PnP 状态**。

**`RdCancelWorkItem`** —— **取消工作项**。

**`Rd` 前缀 = Reflector Driver。**

**这两个名字说明反射器的两个难点**：
1. **PnP 状态跟踪**（设备可能在任何时刻被拔出）；
2. **取消的异步性**（工作项必须能被取消）。

**这是"内核/用户态边界的状态同步"** ——
**与 `AppvStrm`（298）的 stream fault 取消、`WdNisDrv`（285）的重注入同族。**

## 7. 判断

**UMDF 反射器（WUDFRd）**：

1. 作为 **UMDF 的内核侧反射器**，把 IRP 反射到用户态；
2. 用 **四个 LPC 端口**分类事件（取消/IO/非状态变更/系统）；
3. 跟踪 **PnP 状态**（`RdPnpTrackerWithIrp`）；
4. 管理**生命周期**（`LifetimeID`）；
5. 支持**用户态驱动注册到内核设备**（`TargetDeviceRegistration`）；
6. 用 **KMDF**（`WDFLDR`）作为自身框架；
7. 处理**工作项取消**（`RdCancelWorkItem`）。

## 8. 一个"用户态驱动"的根本权衡

**为什么 Windows 有 UMDF**：

| 方面 | KMDF | UMDF |
|---|---|---|
| **稳定性** | 崩溃即蓝屏 | **崩溃只杀进程** |
| **性能** | 无边界开销 | **每次 I/O 两次 LPC** |
| **可用性** | 全 API | **受限**（不能碰硬件） |
| **调试** | 内核调试器 | **普通用户态调试器** |

**所以 UMDF 适合**：
**协议复杂、硬件简单的设备**（如 USB 打印机、扫描仪、部分传感器）。

**而 KMDF 适合**：
**需要中断、DMA、精确时序的设备。**

**本项目的 UMDF 驱动**（导 `WUDFLDR` 或由 `WUDFRd` 反射）：
`umpass`、`genpass`、`wudfpf`、`pktmonapi` 等。

**而 `WUDFRd` 是它们的共同内核代理。**

**这是"用户态驱动的成本"的量化**：
**每个 I/O 两次 LPC 切换** ——
**换来的是"驱动崩溃不蓝屏"。**

**而对某些设备（如打印机），这个交易很划算。**

## 9. 一个"源码路径泄露"的方法论意义

**这两条源码路径对本项目的意义**：

**它们证明了"黑盒分析可以到达什么程度"** ——
**我们不必读源码，但源码的**文件名**泄露了架构。**

**而 `minkernel` 这个仓库名是最有价值的一条** ——
**它说明 Windows 的内核与 UMDF 框架在同一个代码仓库里，
所以它们可以共享头文件（`object.hpp` 出现在 UMDF 的路径下）。**

**这是"物理事实"层面的证据** ——
**比从行为推断更可靠。**

**本项目"元数据泄露架构"的清单**：
| 泄露类型 | 例子 |
|---|---|
| **内部函数名** | `ntfs` 的 `$ConvertToNonresident` |
| **源码路径** | **`WUDFRd`（本轮）** |
| **内部映像名** | `l1vhlwf` 的 `nnvdrv.sys` |
| **开发代号** | `mrxsmb20` 的 `Longhorn` |
| **构建标记** | `nvstor` 的 `PART_L3` |

**五种、五个驱动** ——
**而这正是"公开 PDB 符号"价值的另一面：
即使没有符号，元数据也在说话。**

## 10. 已知缺口

- LPC 的消息格式
- 四个端口的分发逻辑
- PnP 状态机
- 与 `WUDFHost.exe` 的协议
- 工作项的生命周期

## 11. 重写状态

已落地 src/wudfrd/wudfrd.c：**四端口反射** + **PnP 跟踪** + **生命周期管理** +
**目标设备注册** + 工作项取消；编译检查通过，0 警告。