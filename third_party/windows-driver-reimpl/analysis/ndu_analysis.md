# ndu.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ndu.sys（"Windows Network Data Usage Monitoring Driver"）
导入：ntoskrnl / **fwpkclnt** / NETIO。串表：**函数名与调用方向标记**（本项目的特例）。

## 1. 形态：串表里是**代码路径**，不是配置

```
==> NduFindOrAssociateNblContext        <== NduFindOrAssociateNblContext
==> NduInboundMacClassify               ==> NduOutboundMacClassify
==> NduOutboundMacClassifyProcessSingleNbl
==> NduHandleNblCloned
FwpsNetBufferListAssociateContext
FwpsNetBufferListRetrieveContext
NduHandleNblContextRemoved
Ran out of memory at: NduCreateNblContext
```

`==>` / `<==` 是**调用进入/返回**的调试标记，直接给出了函数的调用结构。
**这是本项目唯一一个串表主要由代码路径构成的驱动**——因为它的逻辑就是"在数据包路径上挂钩子"，
没有配置面可言。

## 2. 它做什么：按应用统计网络用量

**Windows 的"数据使用量"页面（设置 → 网络 → 数据使用量）** 的数据来源就是它。
它需要回答："**哪个应用**用了多少字节"。

而网络包在 NDIS 层是 **NBL（NET_BUFFER_LIST）**，本身不知道属于哪个进程。
所以它必须：
1. 在**发送/接收路径上**给每个 NBL **关联一个上下文**（`FwpsNetBufferListAssociateContext`）；
2. 上下文里记录**发起进程**（发送方向能拿到；接收方向只能按规则归属）；
3. 包完成后**取回上下文**并记账（`FwpsNetBufferListRetrieveContext`）；
4. 处理**克隆的 NBL**（一个包发给多个目标时会被克隆，不能重复计数——`NduHandleNblCloned`）。

## 3. 两个方向的差异（函数名说明了）

| 函数 | 方向 |
|---|---|
| **`NduInboundMacClassify`** | **接收**：只能按 **MAC 层**分类（拿不到进程） |
| **`NduOutboundMacClassify`** / `...ProcessSingleNbl` | **发送**：能拿到**发起进程**，所以能精确归属 |

**这是核心不对称**：发送方向知道是谁发的，接收方向不知道——所以接收流量只能按连接/端口反推。
这也是为什么"数据使用量"对下载的归因有时不准。

## 4. 判断

**网络数据用量监控（ndu）**：

1. 用 **WFP callout**（`fwpkclnt`）挂在 NDIS 层；
2. 对每个 NBL 用 `FwpsNetBufferListAssociateContext` **关联统计上下文**；
3. **发送方向**按发起进程归属（`NduOutboundMacClassify`）；**接收方向**按 MAC/连接归属（`NduInboundMacClassify`）；
4. **克隆 NBL 去重**（`NduHandleNblCloned`）——否则广播/多播会被重复计数；
5. 完成时取回上下文记账（`FwpsNetBufferListRetrieveContext`），并回收上下文（`NduHandleNblContextRemoved`）；
6. 上下文池耗尽时记录 `Ran out of memory at: NduCreateNblContext`。

## 5. 已知缺口

- NBL 上下文的结构
- 接收方向的归属算法
- 克隆去重的具体判定
- 统计的持久化与上报
- 上下文池大小与回收时机

## 6. 重写状态

已落地 src/ndu/ndu.c：**NBL 上下文表（关联/取回/回收）** + **入向 MAC 分类与出向进程分类两条路径** +
**克隆 NBL 去重** + **上下文池耗尽处理** + 记账；编译检查通过，0 警告。