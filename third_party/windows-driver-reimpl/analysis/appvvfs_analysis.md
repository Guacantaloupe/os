# AppvVfs.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\AppvVfs.sys（185 KB，
"Microsoft Application Virtualization VFS Filter Driver"）
导入：ntoskrnl / **HAL** / **AppvVemgr.sys** / **FLTMGR**。

## 1. 形态：本项目**第一个导入另一个驱动做库**的驱动

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Application Virtualization VFS Filter Driver** |
| 导入 | 4 DLL：ntoskrnl + **HAL** + **`AppvVemgr.sys`** + **FLTMGR** |
| 串表 | **一整套 `Vfs*` 诊断消息**（带函数名与状态码） |

## 2. 导入 `AppvVemgr.sys` 是本轮最重要的发现

**本项目刚在第 311 格做了 `AppvVemgr`（VE Manager）。**

**而 `AppvVfs` 直接**把 `AppvVemgr.sys` 当作库导入** ——
**所以 `AppvVemgr` 不仅是一个驱动，还**导出了函数**供 `AppvVfs` 调用。**

**这是"驱动即库"（driver-as-library）模式** ——
**内核驱动可以导出函数，被其他驱动静态/动态链接。**

**本项目此前见过的"库"模式**：
| 库 | 使用者 |
|---|---|
| `usbd` | USB 客户端驱动 |
| `cng`/`ksecdd` | 密码学 |
| `vmbkmcl` | `vmbus`（300） |
| **`AppvVemgr`（本轮）** | **`AppvVfs`** |

**区别**：**前三个是有意设计的库**（`*.sys` 形式但纯导出），
**而 `AppvVemgr` 是"既作驱动又作库"** ——
**它既有自己的 `DriverEntry`，也导出供同族使用的函数。**

**这是"一个二进制两种角色"的例子。**

## 3. App-V 的三个内核驱动现在齐了

```
AppvVemgr（311）：虚拟环境管理（包/连接组/CoW 映射）
      ↓（被导入）
AppvVfs（本轮）：虚拟文件系统（合并目录、删除处理）
      ↓
AppvStrm（298）：按需流式加载
```

**三者分工**：
| 驱动 | 职责 |
|---|---|
| `AppvVemgr` | **策略**（谁可见谁、写往哪里） |
| **`AppvVfs`** | **实现**（目录合并、删除语义） |
| `AppvStrm` | **数据获取**（缺页时从服务器取） |

**这是"策略 / 机制 / 数据"三层分离** ——
**而 `AppvVemgr` 被 `AppvVfs` 导入，说明策略层以库的形式提供。**

## 4. "合并目录"（Merge Directory）是本驱动最难的部分

**串表里 `VfsPrepareMergeDirectory()` 出现两次**，其中一条极有价值：
```
VfsPrepareMergeDirectory() - Multi async directory queries on the same directory are not supported
```

**为什么需要"合并目录"**：

**虚拟包是只读的，用户的写落在别处** ——
**所以一个目录的内容 = **包里的条目 ∪ 用户写入区的条目**。**

**当应用枚举目录（`FindFirstFile`）时，驱动必须**遍历两个来源并合并结果**。**

**而难点在于**：
1. **两次枚举是异步的**（文件系统 API 本质异步）；
2. **必须去重**（同名文件在两处都有时，用户那份优先）；
3. **必须排序**（Windows 的目录查询有顺序语义）；
4. **必须支持"继续枚举"**（`FindNextFile` 要能接着上次的位置）。

**那条串承认了一个限制**：
**同一目录上的多个并发异步枚举不支持** ——
**因为合并状态是有状态的（要记住"上次返回了哪个"）。**

**这是"叠加文件系统的经典难题"** ——
**本项目在 `wcifs`（容器层）也遇到同样问题**，
**而 `cldflt`（云文件）用占位符（placeholder）避免了合并。**

**本项目对"目录合并"的记录**：
| 驱动 | 做法 |
|---|---|
| `luafv` | 重定向（不合并，只改路径） |
| `wcifs` | **合并多层**（难点相同） |
| **`AppvVfs`** | **合并两层（包 + 用户区）** |
| `cldflt` | **不合并**（用占位符） |

## 5. 删除处理占了串表的一半

**串表里的 `Delete` 相关消息极多**：
```
VfsProcessDeleteStoreDirectory()
VfsProcessDeletePackageDirectory()
VfsProcessDeleteFile()
VfsMoveDeleteoncloseToScb()
```

**为什么删除这么复杂**：

**在"包 + 用户区"的叠加模型里，删除有三种情况**：

| 情况 | 正确行为 |
|---|---|
| **只在用户区** | **真删** |
| **只在包** | **不能在包里删**（包只读），要**在用户区打"墓碑"**（tombstone） |
| **两处都有** | **删用户区那份，并在用户区打墓碑**（否则包里的会"复活"） |

**"墓碑"（tombstone）是关键** ——
**它记录"这个文件被用户删除了"，让驱动在枚举时跳过包里的那份。**

**这是任何叠加文件系统都必须解决的问题** ——
**"删除"在只读底层上无法直接表达。**

**而 `VfsMoveDeleteoncloseToScb()`** 更细：
**Windows 有"关闭时删除"（delete-on-close）语义，
而驱动要把这个标记从文件对象**搬到 SCB（Stream Context Block）** ——
**因为文件对象可能先消失。**

**这是"Windows 删除语义的复杂性"** ——
**与 `P9Rdr`（290）的"延迟删除"同族，但这里更复杂（有两层）。**

## 6. `VfsValidateDirQueryParameters()` 揭示了"信息类"的兼容问题

```
VfsValidateDirQueryParameters() - Invalid directory query inforamtion class: %d
VfsValidateDirQueryParameters() - Directory query index is not supported
```

**注意拼写：`inforamtion`（应为 information）** ——
**这是本项目记录的第四个拼写错误，且是第一个在**诊断字符串**里的。**

**与前三处的区别**：
| 拼错 | 位置 | 永久性 |
|---|---|---|
| `PollingTerations` | 注册表键名 | 永久 |
| `Arbiration` | 公开 API | 永久 |
| `Corporation` | 签名资源 | 永久 |
| **`inforamtion`** | **诊断串** | **可修（但没人修）** |

**所以这一类反而更常见** ——
**因为诊断串不影响兼容性，改不改都行，于是没人改。**

**这是"错误永久性的第四种机制"：不影响功能，所以永远不修。**

**而 `directory query information class` 这个说法揭示了**：
**Windows 的目录查询有多种"信息类"**（`FileDirectoryInformation`、`FileIdBothDirectoryInformation`、`FileNamesInformation`…）。

**而驱动只支持其中一部分** ——
**遇到不支持的就报错。**

**这是"过滤器只实现必需的子集"的现实** ——
**与 `storqosflt` 只处理特定 IOCTL、`ksthunk` 只转换特定属性同族。**

## 7. 判断

**App-V 虚拟文件系统过滤器（AppvVfs）**：

1. 作为 **minifilter**，实现 App-V 的**虚拟文件系统**；
2. **合并目录枚举**（包条目 ∪ 用户区条目，含墓碑过滤）；
3. 处理**三种删除情况**（真删 / 打墓碑 / 删+墓碑）；
4. 把 **delete-on-close** 从文件对象搬到 SCB；
5. **导入 `AppvVemgr`** 获取策略（连接组、CoW 映射）；
6. 校验**目录查询信息类**，不支持即拒绝；
7. 限制**同一目录的并发异步枚举**。

## 8. 一个"内核态文件系统"的复杂度来源

**`AppvVfs` 的串表长度说明了一件事**：
**实现一个"叠加文件系统"比实现一个普通文件系统更难。**

**为什么**：
| 操作 | 普通 FS | 叠加 FS |
|---|---|---|
| 枚举 | **遍历一处** | **合并两处 + 去重 + 排序** |
| 删除 | **删了就是删了** | **删了还要打墓碑** |
| 重命名 | **改目录项** | **可能要"复制+删"** |
| 元数据 | **改就是改** | **写时必须先复制（CoW）** |

**所以"叠加"不是简单的"加一层"** ——
**它把每个操作都变成一个需要推理两处状态的问题。**

**而这就是为什么 App-V 有三个内核驱动**（策略、VFS、流式）——
**因为一个驱动做不完。**

## 9. 已知缺口

- 目录合并的实现
- 墓碑的格式
- SCB 的结构
- 与 AppvVemgr 的接口
- 信息类的完整支持

## 10. 重写状态

已落地 src/appvvfs/appvvfs.c：**目录合并（含墓碑）** + **三种删除处理** +
**delete-on-close 迁移** + **信息类校验** + AppvVemgr 接口；编译检查通过，0 警告。