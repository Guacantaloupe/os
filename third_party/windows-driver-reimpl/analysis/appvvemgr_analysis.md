# AppvVemgr.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\AppvVemgr.sys（213 KB，"Microsoft Application Virtualization VE Manager Driver"）
导入：ntoskrnl / **FLTMGR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Application Virtualization VE Manager Driver** |
| 导入 | 2 DLL：ntoskrnl + **FLTMGR** |
| 串表 | **`Packages`/`Groups` 配置键**、**`CopyOnWriteMappings`**、**`SourceVolumeName`/`TargetVolumeName`**、**`SourceLongName`/`SourceShortName`/`TargetLongName`/`TargetShortName`** |

## 2. 与 `AppvStrm`（298 格）的分工

**App-V 有两个内核驱动**：

| 驱动 | 职责 |
|---|---|
| `AppvStrm`（298） | **按需流式加载**（文件不在本地时向服务器取） |
| **`AppvVemgr`（本轮）** | **虚拟环境管理**（VE Manager） |

**"VE" = Virtual Environment。**

**所以 `AppvVemgr` 管的是**：
**"哪些包可以在哪个环境里看到、它们之间怎么共享文件"。**

**两者都是 minifilter，但目标不同** ——
**一个管"取"，一个管"呈现"。**

## 3. `Packages` 与 `Groups` 揭示了 App-V 的分组模型

```
\REGISTRY\MACHINE\SOFTWARE\Microsoft\AppV\MAV\Configuration\Packages
\REGISTRY\MACHINE\SOFTWARE\Microsoft\AppV\MAV\Configuration\Groups
```

**App-V 的核心概念**：
| 概念 | 含义 |
|---|---|
| **Package** | 一个虚拟应用包（如 "Office 2016"） |
| **Group** | **一组包的"连接组"（Connection Group）** |

**"连接组"的作用**：
**默认情况下每个 App-V 包是隔离的** ——
**A 包的应用看不到 B 包的文件。**

**但有时需要它们互相可见**（如插件需要宿主应用的文件）——
**这时把它们放进同一个"连接组"。**

**所以 `Groups` 定义"谁能看见谁"** ——
**这是"虚拟化隔离的边界可配置"的体现。**

## 4. `CopyOnWriteMappings` 是本轮的关键串

**`CopyOnWrite`（写时复制）** ——
**多个包共享同一个文件，但谁写谁得自己的副本。**

**为什么 App-V 需要 CoW**：
**虚拟包是**只读**的（它们不可变，否则无法校验）。**
**但应用**会写**（配置文件、缓存、日志）。**

**所以**：
1. **读**：直接从虚拟包读（共享、只读）；
2. **写**：**重定向到用户的"虚拟存储"**（`CopyOnWriteMappings` 就是这张映射表）。

**这与 `luafv`（UAC 虚拟化）的机制**完全同构** ——
**都是"把写重定向到别处，让只读源看起来可写"。**

**这是本项目"写时复制/写重定向"的第三例**：
| 驱动 | 重定向什么 |
|---|---|
| `luafv` | **UAC 提权失败的写** → VirtualStore |
| `wcifs` | **容器层的写** → 可写层 |
| **`AppvVemgr`** | **虚拟包的写** → 用户虚拟存储 |

**三者都是 minifilter，都用重解析点，但触发条件不同。**

## 5. 那八个 `Source*/Target*` 字段是什么

```
SourceVolumeName   TargetVolumeName
SourceLongName     TargetLongName
SourceShortName    TargetShortName
```

**这是"重定向映射"的完整描述**：
| 字段 | 作用 |
|---|---|
| **Volume** | 源卷 → 目标卷（**包可能在另一个卷上**） |
| **LongName** | 长路径（完整文件名） |
| **ShortName** | **8.3 短名**（**老应用需要**） |

**`ShortName` 又一次出现** ——
**与 `AppvStrm`（298）的 `Could not set short name` 呼应**：
**两个 App-V 驱动都要处理 8.3 短名，因为虚拟包路径长、而老应用只认短名。**

**而 Volume 字段说明**：
**虚拟包可以放在任意卷上，映射要记录"从哪个卷到哪个卷"** ——
**所以重解析点必须跨卷有效。**

## 6. 判断

**App-V 虚拟环境管理器（AppvVemgr）**：

1. 作为 **minifilter**，管理 App-V 的**虚拟环境**；
2. 从注册表读 **Packages**（包）与 **Groups**（连接组）配置；
3. 实现 **连接组** —— 让指定的一组包互相可见；
4. 用 **`CopyOnWriteMappings`** 把对只读包的写重定向到用户存储；
5. 维护**源→目标的跨卷映射**（Volume/LongName/ShortName）；
6. 处理 **`UserConfigEx`**（用户级配置例外）。

## 7. 一个"连接组"的隔离哲学

**App-V 的连接组是一个有意思的中间态**：

| 隔离级别 | 例子 |
|---|---|
| **完全隔离** | 每个 App-V 包独立 |
| **连接组** | **一组包互相可见** |
| **完全共享** | 传统安装（所有应用共享一个文件系统） |

**中间态的价值**：
**"默认隔离，需要时成组"** ——
**既避免 DLL 地狱（不同版本冲突），又允许插件化。**

**这是"隔离粒度可调"的设计** ——
**与 `wcifs` 的容器层（多容器共享部分文件）、`storqosflt` 的按流 QoS 同族：
不是"全隔离"或"全共享"，而是"按需划分"。**

**而它的实现代价是**：**驱动必须维护一张"谁可见谁"的表**（就是 `Groups`）——
**而每次文件访问都要查这张表。**

## 8. 一个"注册表作为策略源"的观察

**两个配置键都在 `HKLM\SOFTWARE\Microsoft\AppV\MAV\Configuration\` 下** ——
**注意是 `MAV`（Microsoft Application Virtualization）。**

**为什么策略放注册表而不是打包进驱动**：
**因为包装了哪些、怎么分组，是企业管理员动态决定的。**

**所以驱动是"策略的执行者"，注册表是"策略的存储"。**

**这与 `cdd`/`ucpd`（302）把名单硬编码形成对照**：
| 驱动 | 策略来源 |
|---|---|
| **`ucpd`（302）** | **硬编码在驱动里** |
| **`AppvVemgr`** | **注册表（管理员可改）** |

**同一类"谁被允许做什么"的问题，两种相反的存储选择** ——
**而理由分别是"不能被篡改"（`ucpd`）与"必须可配置"（`AppvVemgr`）。**

**这个对照值得记 —— 策略位置的选择反映威胁模型。**

## 9. 已知缺口

- 连接组的匹配逻辑
- CopyOnWrite 的实现
- 重解析点的格式
- 与 AppvStrm 的协作
- 用户配置的优先级

## 10. 重写状态

已落地 src/appvvemgr/appvvemgr.c：**包与连接组** + **写时复制映射** +
**跨卷源/目标映射（长名+短名）** + **用户配置例外**；编译检查通过，0 警告。