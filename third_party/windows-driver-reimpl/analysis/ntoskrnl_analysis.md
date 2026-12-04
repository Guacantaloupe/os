# ntoskrnl.exe 逆向分析记录（分轮进行）

目标文件：`C:\Windows\System32\ntoskrnl.exe` —— **12.56 MB**，本项目最大单体（是本项目最大驱动 `DXGKrnl` 的 2.4 倍）。

**这是内核本体，不是驱动。** 它不在 `drivers\` 目录、不在原始工作单的 425 条里。
本文件记录的是一个**分子系统推进**的计划与第 1 轮成果。

## 1. 先纠正一处我自己说错的话

**我此前说过"FileDescription 是 `ProductVersion`（又一处占位符缺陷）"—— 这是错的。**

**真相**：`ntoskrnl` 的版本资源**完全正常**：

| 字段 | 值 |
|---|---|
| **CompanyName** | **Microsoft Corporation** |
| **FileDescription** | **NT Kernel & System** |
| FileVersion | **10.0.26100.9974 (WinBuild.160101.0800)** |
| **InternalName** | **ntkrnlmp.exe** |
| LegalCopyright | © Microsoft Corporation. All rights reserved. |
| **OriginalFilename** | **ntkrnlmp.exe** |
| ProductName | Microsoft® Windows® Operating System |
| ProductVersion | 10.0.26100.9974 |

**我错在把偏移 131652 处的一张"键名表"当成了版本资源。**

### 那张键名表本身反而是个发现

偏移 131652 附近是**一串只有键名、没有值的字符串**：

```
\StringFileInfo\040904B0\
\StringFileInfo\040904E4\
\StringFileInfo\000004B0\
\StringFileInfo\000004E4\
\VarFileInfo\Translation
LegalCopyright / InternalName / OriginalFilename / FileVersion
ProductName / CompanyName / FileDescription / ProductVersion
```

**这是内核自己内建的"版本资源查询器"** ——
**`\StringFileInfo\%04X%04X\%s` 正是 `VerQueryValue` 内部拼路径的格式。**

**所以内核**能在没有用户态帮助的情况下读任意文件的版本资源**。

**而这解释了一件贯穿本项目的事**：
**为什么那么多驱动都能读自己的版本号**（`adp80xx` 376、`mrxsmb20` 343、`dlp`…）——
**因为读版本资源的能力在内核里就有一套。**

## 2. `InternalName = ntkrnlmp.exe` 揭示了一件小事

**`ntoskrnl.exe` 的内部名是 `ntkrnlmp.exe`** ——
**"mp" = multiprocessor。**

**即：`ntoskrnl.exe` 是**多处理器内核的重命名副本**，
而不是一个独立构建。**

**历史上 Windows 有 `ntoskrnl.exe`（单处理器）与 `ntkrnlmp.exe`（多处理器）两份；
如今只剩后者，但内部名留着。**

**这是本项目"文件名是历史"的又一例**（同 `LSI_SAS3i` 372/397 保留 LSI、`iaStorV` 370 保留 MSSTor 词干）。

## 3. 22 个导入里有 **13 个是 `ext-ms-win-ntos-*`** —— 内核自己被 API Set 化了

| 导入 | 含义 |
|---|---|
| `ext-ms-win-ntos-**stateseparation**` | **状态分离**（VTL / 用户态隔离） |
| `ext-ms-win-ntos-**runlevels**` | **运行级别** |
| `ext-ms-win-ntos-**werkernel**` | **WER 内核上报** |
| `ext-ms-win-ntos-**ucode**` | **微码加载** |
| `ext-ms-win-ntos-**win32k**` | **win32k 边界** |
| `ext-ms-win-ntos-**globmerger**` | **联合文件系统**（`unionfs` 373 用它） |
| `ext-ms-win-ntos-**ksecurity**` | **内核安全** |
| `ext-ms-win-ntos-**ksr**` | **受保护消息**（本项目见过 6 次） |
| `ext-ms-win-ntos-**clipsp**` | **CLIPS 策略引擎** |
| `ext-ms-win-ntos-**accel-api-km**` | **硬件加速器** |
| `ext-ms-win-ntos-**tm**` | **事务管理器**（KTM） |
| `ext-ms-win-ntos-**processparameters**` | **进程参数** |
| `ext-ms-win-ntos-**kcminitcfg**` | **内核配置初始化** |
| `ext-ms-win-ntos-**trace**` | **追踪** |

**这是本轮最重要的结构性发现**：
**内核把**自己的**若干子系统也声明成 API Set，再**导入**它们。**

**为什么这么做**：
**因为这些子系统有**独立于内核的版本节奏**（如微码加载随 CPU 型号变、win32k 有单独的安全边界）。**

**所以 `ntoskrnl.exe` 不是一块巨石** ——
**它在链接期就被切成了十几个契约。**

**这与本项目记录的"类扩展把样板搬进框架"是同一个思路的极端形式：
**连内核都变成了若干可独立演进的部件。**

### 其余导入

| 导入 | 说明 |
|---|---|
| **`symcryptk.dll`** | **SymCrypt 内核版**（微软自研、已开源的密码库） |
| **`PSHED.dll`** | 平台特定硬件错误驱动（WHEA 的后端） |
| `BOOTVID.dll` | 启动期视频（蓝屏文字） |
| `kdcom.dll` | 内核调试通信 |
| **`CI.dll`** | **代码完整性** |
| `msrpc.sys` | 内核 RPC |
| **`cng.sys`** | **CNG 密码学** |
| `ext-ms-win-fs-clfs-l1-1-0.dll` | **CLFS**（内核自己用日志！） |

**注意 `ext-ms-win-fs-clfs`** ——
**内核**导入自己的日志文件系统**：
**说明注册表事务与内核事务（KTM）都建立在 CLFS 之上。**

## 4. 导出面：3360 个具名导出，按子系统分解

**用 `tools/dump_pe_exports.ps1` 解析 PE 导出目录得到**（objdump 只给地址表、不给名字）：

| 子系统 | 导出数 | 占比 | 是什么 |
|---|---|---|---|
| **Rtl** | **532** | **15.8%** | 运行时库（字符串、位图、安全描述符、AVL/散列表） |
| **Io** | **349** | **10.4%** | I/O 管理器（设备、IRP、完成、DMA） |
| **Ke** | **293** | **8.7%** | 内核核心（调度、锁、中断、DPC、定时器） |
| **Zw** | **268** | **8.0%** | 系统调用入口 |
| **Ex** | **236** | **7.0%** | 执行体支撑（池、推锁、工作项、回调） |
| **Fs**（FsRtl） | **234** | **7.0%** | 文件系统运行时库 |
| **Ps** | **216** | **6.4%** | 进程与线程 |
| **Mm** | **129** | **3.8%** | 内存管理器 |
| **Se** | **114** | **3.4%** | 安全引用监视器 |
| **Nt** | **114** | **3.4%** | 系统调用实现 |
| **Po** | 93 | 2.8% | 电源 |
| **Hal** | 77 | 2.3% | 硬件抽象 |
| **Cc** | 70 | 2.1% | 缓存管理器 |
| **Whea** | 50 | 1.5% | 硬件错误架构 |
| **Ob** | 45 | 1.3% | 对象管理器 |
| **Tm** | 39 | 1.2% | 事务管理器 |
| **Hvl** | 28 | 0.8% | Hypervisor 库 |
| **Kd** / **Etw** / **Car** / **IoWMI** / **Inbv** / **Dif** / **Cm** / **Dbg** / **Vf** | 10–21 各 | — | 调试、追踪、WMI、启动视频、设备标识、配置、验证器 |

**前 12 个子系统占 80%。**

**完整清单**：`analysis/ntoskrnl/exports.tsv`（3360 行，`名称 \t RVA \t 序号`）。

### 三条值得注意的比例

1. **`Rtl` 占了近六分之一** ——
   **运行时库比任何一个管理器都大**，因为内核里到处在做字符串、位图、安全描述符操作。

2. **`Io`（349）超过 `Ke`（293）** ——
   **I/O 管理器的 API 面比内核核心还宽**，这解释了本项目为什么能从 409 个驱动里读出那么多 Io* 调用。

3. **`Ob` 只有 45 个** ——
   **对象管理器是内核里"小而核心"的部件**：45 个导出支撑了所有命名对象。

## 5. 推进计划（按子系统分批）

| 轮次 | 子系统 | 导出数 | 理由 |
|---|---|---|---|
| **第 1 轮（本轮）** | **Ob + Ke 锁 + Io 设备/IRP** | **45 + 核心子集** | **本项目 409 个驱动都建立在这三块之上** |
| 后续 | Rtl | 532 | 体量最大、但纯算法、最容易验证 |
| 后续 | Ke 调度与中断 | 293 | 本项目反复记录的 IRQL、DPC、定时器都在这里 |
| 后续 | Mm | 129 | 页表、池、段对象 |
| 后续 | Io 的 DMA 与完成端口 | 349 剩余 | |
| 后续 | Fs（FsRtl） | 234 | 409 个驱动里文件系统那批的底座 |
| 后续 | Ps / Se / Cc / Po | 216/114/70/93 | |
| 后续 | Whea / Tm / Hvl / Etc | — | |

**这不是一个能在少数几轮内完成的量** ——
**`ntoskrnl` 单体的导出数是本项目最大驱动的 2 倍，且没有可参照的公开源码。**

**所以本项目对它的做法是**逐子系统给出结构化的重实现**，
**并在每一块上标注 GAP —— 与其余 409 个驱动同一标准。**

## 6. 已知缺口（整体）

- 调度器算法（就绪队列、优先级提升、公平性）
- 内存管理器的页替换与工作集
- 对象管理器的命名空间与类型系统细节
- I/O 管理器的 IRP 栈与重入规则
- 缓存管理器的读写预读
- 全部内部结构体布局

## 7. 第 1 轮重写状态

已落地 `src/ntoskrnl/ntoskrnl.c`：
**对象管理器**（类型注册、命名对象、句柄表、引用计数）+
**分发器与推锁**（`Ke` 的同步原语语义）+
**I/O 设备与 IRP 生命周期**（创建、栈位置、完成、取消）。
编译检查通过，0 警告。

---

# 第 2 轮：Ke（内核核心，293 个导出）

## 导出的动词分布本身就是结论

| 动词 | 个数 |
|---|---|
| **KeQuery** | **36** |
| KeSet | 24 |
| KeInitialize | 23 |
| KeAcquire / KeRelease / KeRemove | 13 / 13 / 13 |

**`Query` 36 个、`Set` 24 个、`Initialize` 23 个 —— 即 Ke 大部分是**访问器**，
核心逻辑很小而状态面很大。**

**这正是为什么 409 个驱动能把 Ke 当词汇表使用，而没有一家试图重实现它。**

## 发现一：**Windows 内核里有 RCU**

```
KeRcuReadLock / KeRcuReadUnlock / KeRcuSynchronize
KeSrcuAllocate / KeSrcuFree / KeSrcuReadLock / KeSrcuReadUnlock / KeSrcuSynchronize
ExRcuFreePool
```

**RCU（Read-Copy-Update）通常被认为是 Linux 的东西，而它在 Windows 内核里也存在，
并且还有**可睡眠版本 SRCU**。**

**机制**：读者**完全不加锁**；写者发布新副本，然后等一个**宽限期**过去，
保证所有可能看到旧对象的读者都已离开。

**代价从每个读者移到写者的一次同步** ——
**这就是为什么经典 RCU 的读侧**禁止阻塞**（否则宽限期永远不到），
而 SRCU 存在的理由正是"真实内核有时必须阻塞"。**

**这印证了本项目反复看到的同一件事：
这个内核对**读者**的偏好高于写者，而移除任何东西都要付宽限期的代价。**

## 发现二：**推锁赢了 —— 四个正交维度**

**约 40 个 `Ex*PushLock` 导出，分布在四个互相独立的轴上**：

| 维度 | 变体 | 目的 |
|---|---|---|
| **插桩** | `ExAcquirePushLockExclusiveEx` / **`ExfAcquirePushLockExclusive`** | 验证器可见 vs 发布版零开销 |
| **共享性** | `Shared` / `Exclusive` | 多读者 vs 单写者 |
| **缓存行** | **`CacheAware`** | **每个等待者独占一条缓存行** |
| **增长** | **`AutoExpand`** | **扩等待者数组而不是阻塞** |
| **转换** | `ConvertPushLockExclusiveToShared` / `TryConvert...SharedToExclusive` | 就地升降级 |
| **超时** | `ExTimedWaitForUnblockPushLock` | 可超时的阻塞 |

**这就是一把锁被调优十年后的样子。**

**核心洞察**：**推锁是一个**指针大小的锁字**，低位编码状态、其余位编码等待链**
**所以它可以**内嵌进结构体、快速路径不需要初始化调用**。**

**而共享与独占**不是两把锁，是**同一个状态字的两种读法**：
**负数 = N 个读者，正数 = 一个写者。**

**因此"升级"（共享→独占）**不是原子的** ——
**因为释放再获取之间别人可能插进来**，
**所以 API 叫 `TryConvert` 而不是 `Convert`：失败是**真实结果**，调用者必须处理。**

## 发现三：**亲和性是带代数运算的位图，以及"处理器组"问题**

```
KeInitializeAffinityEx / KeAndAffinityEx / KeOrAffinityEx / KeComplementAffinityEx
KeCopyAffinityEx / KeCountSetBitsAffinityEx
KeFindFirstSetLeftAffinityEx / KeFindFirstSetRightAffinityEx
KeInterlockedSetProcessorAffinityEx / KeInterlockedClearProcessorAffinityEx
KeFirstGroupAffinityEx / *GroupAffinity*（一批）
```

**内核把亲和性的**整套位运算**导出了** ——
**不只是查询，而是让调用者自己组合掩码。**

**而 `FirstGroupAffinityEx` 与那一批 `GroupAffinity` 变体暴露了**原因**：
**64 位掩码无法寻址超过 64 个处理器**，
**所以在更大的机器上，亲和性变成了**组索引 + 组内掩码**。**

**这是"一个类型被硬件规模逼着变形"** ——
**与 `AffinityEx`（扩展亲和性）这个名字自洽：`Ex` 就是"扩展过了"。**

**左右找位的差异不是随意的**：
**选当前处理器偏好从右找，选稳定处理器偏好从左找。**

## 发现四：**BugCheck 有回调**

```
KeRegisterBugCheckCallback / KeDeregisterBugCheckCallback
KeRegisterBugCheckReasonCallback / KeDeregisterBugCheckReasonCallback
KeBugCheck / KeBugCheckEx
```

**`KeBugCheckEx` 不是会返回的函数 —— 它是内核承认失败。**

**而它在倒下**之前**会调用所有已注册的回调** ——
**这就是为什么崩溃转储里会有**驱动提供**的状态，
而那些状态是任何其他机制都不可能在那个瞬间捕获的。**

**`ReasonCallback` 是**另一张注册表**，因为它们还会在**电源故障与硬件错误**时触发，
而那两种**不是** bug check。**

**为什么回调要"跳过失败者"**：
**因为此刻中断已关、不能分配、不能等待 —— 失败也无事可做，
所以只能记录下来，而其余回调仍然要拿到它们的机会。**

## 本轮实现的七块

1. **IRQL 阶梯**（六级 + 单调性：往低处"提升"永远是被拒绝的）；
2. **队列自旋锁**（FIFO 票据 + 每等待者自己的节点 —— 这就是比普通自旋锁公平的原因）；
3. **推锁四维**（共享/独占同字、就地转换、升级失败是真实结果）；
4. **RCU/SRCU**（读侧无锁、宽限期、SRCU 在 PASSIVE 以上同步必失败）；
5. **亲和性位图代数**（AND/计数/双向找位/跨组拒绝/越界拒绝）；
6. **DPC 队列与定时器**（预算上限、一次性 vs 周期性、取消未武装者要报告）；
7. **BugCheck 与回调**（故障回调跳过、二次 bug check 拒绝）。

**编译 0 警告。`src/ntoskrnl/ntoskrnl.c` 现 1290 行。**

## 已知缺口（Ke 部分）

- 调度器：就绪队列、优先级提升、饥饿避免
- APC 的投递与模式（内核/用户）
- 中断对象与 ISR 连接（`KeConnectInterruptForHal` 等）
- 系统时间与时钟中断的漂移修正
- 处理器组的分配策略
- `KeCapturePersistentThreadState`（持久线程状态）的协议
