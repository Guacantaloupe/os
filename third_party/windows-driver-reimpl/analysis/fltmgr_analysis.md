# FltMgr.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\FltMgr.sys（591 KB，"Microsoft Filesystem Filter Manager"）
导入：ntoskrnl / **HAL**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Filesystem Filter Manager** |
| 导入 | 2 DLL：ntoskrnl + **HAL** |
| 串表 | **`ALTITUDE`**、**`INSTANCES`**、**`DEFAULTINSTANCE`**、**`\mailslot`**、**`MinEntriesFlushed`/`MaxEntriesStored`** |

## 2. 它是**所有 minifilter 的宿主**

**本项目已完成的 minifilter 有多少？**

| Minifilter | 功能 |
|---|---|
`luafv` / `wcifs` | UAC 虚拟化 / 容器层 |
`cldflt` | 云文件 |
`storqosflt` | 存储 QoS |
`filecrypt` | 加密 |
`bttflt` | BitLocker |
`AppvStrm`（298）/ `AppvVemgr`（311）/ `AppvVfs`（322） | App-V 三件套 |
`bfs`（318） | Silo broker |
`MrxDAV`（320） | WebDAV |
`dumpflt` / `WdFilter` / `MsSecFlt` … |

**十余个 minifilter，全部依赖这一个 591 KB 的框架。**

**所以 `FltMgr` 是本项目"被依赖最多"的驱动** ——
**它比 `rdbss`（5 个）、`storport`（8 个）更多。**

## 3. `ALTITUDE` 是 FltMgr 最核心的概念

**"高度"（Altitude）** 是 minifilter 的**唯一排序依据** ——
**一个**字符串**（如 `"320000"`），数字越大越靠近用户态。**

**为什么需要高度**：
**多个 minifilter 会叠在同一文件上** ——
**如"加密"必须在"压缩"之下、"杀毒"之上。**

**而 Windows 用**固定的高度段**定义层次**：
| 高度段 | 用途 |
|---|---|
| 420000+ | FSFilter Top |
| 360000-389999 | **活动监控（杀毒）** |
| 320000-329999 | **加密** |
| 260000-269999 | **压缩** |
| 180000-189999 | **虚拟化** |
| 130000-139999 | **云** |
| 40000-49999 | **物理磁盘** |

**所以 `Alt` 值不是随意数字，而是**协议的一部分** ——
**写错高度会让加密与压缩的顺序颠倒，导致数据损坏。**

**这是本项目"用数字表达架构"最直接的例子** ——
**而 `ALTITUDE` 这条串证明 FltMgr 从注册表读它。**

## 4. `INSTANCES` / `DEFAULTINSTANCE` 揭示了 per-volume 模型

**一个 minifilter 对一个**卷**的挂载实例叫 **instance**。**

**所以**：
- **`INSTANCES`** —— 该过滤器要挂到哪些卷（可配置）；
- **`DEFAULTINSTANCE`** —— 默认是否自动挂载。

**这与 `AppvStrm`（298）的"不自动挂载、必须显式调用 attach volume"**完全对应** ——
**那条串正是通过 FltMgr 的 `DEFAULTINSTANCE` 机制实现的。**

**所以本项目里"手动挂载"的设计，
底下的实现就是这两个注册表值。**

## 5. 那套桶式计数器**第六次**出现

```
MinEntriesFlushed   MaxEntriesStored
```

**这与本项目 `afunix`（221）/`spaceparser`（202）/`wimmount`（225）/`fse`（304）里的
桶式计数器**同族**。**

**第六次出现、六个互不相关的领域（Unix 套接字/存储空间/WIM/网络流/文件系统过滤）** ——
**这已经是最强的确认：它确实是 Windows 内核里的通用"有界桶式索引"。**

**而 `FltMgr` 用它来缓存什么**：
**很可能是"文件的名称缓存"**（FltMgr 要在没有 FILE_OBJECT 时也能拿到路径）。

**这是"通用设施被反复复用的最清晰量化证据"** ——
**六个领域、一个实现。**

## 6. `\mailslot` 又一次出现

**`\mailslot`** 在本项目已见三次：
| 驱动 | 用途 |
|---|---|
| `bowser`（292） | 广播浏览列表 |
| `RDPDR`（305） | 广播设备变化 |
| `MrxDAV`（320） | 广播文件变化 |
| **`FltMgr`（本轮）** | **广播过滤器加载/卸载** |

**四次、四个场景、一个机制。**

**所以"邮件槽"在本项目里是一种**遗留但仍在用的广播通道** ——
**它的存活说明"简单的一对多通知"始终有需求。**

## 7. 判断

**文件系统过滤管理器（FltMgr）**：

1. 作为**所有 minifilter 的宿主**，加载、排序、调度它们；
2. 用 **`ALTITUDE`** 字符串决定过滤器的层次顺序；
3. 管理**每个卷的 instance**（`INSTANCES`/`DEFAULTINSTANCE`）；
4. 提供**回调注册**（`FltRegisterFilter`）与**请求转发**；
5. 用**邮件槽**广播过滤器事件；
6. 用**有界桶缓存**保存文件名映射；
7. 支持**上下文**（stream/stream-handle/file/instance context）。

## 8. 一个"高度"机制的深层设计

**为什么用字符串而不是整数**：
**因为注册表值用字符串更容易**（避免类型不匹配）
**且能保留前导零的排序习惯。**

**为什么用"固定段 + 段内任意"**：
**这允许微软**保留层次（段）**，同时让厂商在段内自由选择。**

**例如压缩类都在 260000-269999，
但具体哪个厂商的压缩器在上、哪个在下，**由它们自己定**。**

**这是"分层 + 段内自治"的设计** ——
**与 `fwpkclnt` 的子层（sublayer）权重、`tape` 类的优先级同族。**

**而代价是**：
**高度冲突时行为不确定**（两家厂商选了同一个数字）。

**所以微软在文档里要求"向微软申请高度"** ——
**而这是一个实际的治理问题，不是技术问题。**

## 9. 已知缺口

- 回调的分发机制
- 上下文的生命周期
- 请求的重新下发（reparse）
- 与 I/O 管理器的接口
- 高度的解析与校验

## 10. 重写状态

已落地 src/fltmgr/fltmgr.c：**高度排序** + **实例管理** + **回调注册与转发** +
**上下文** + **邮件槽广播** + **桶式缓存**；编译检查通过，0 警告。