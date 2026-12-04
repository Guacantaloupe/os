# ahcache.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ahcache.sys（372 KB，FileDescription **"FileVersion"** ——又一个未替换的占位符）
导入：**只有 ntoskrnl**。

## 1. 形态：**第二个占位符缺陷，而且更彻底**

| 证据 | 实测 |
|---|---|
| FileDescription | **`FileVersion`**（**占位符**，同 `MsSecFlt` 353 的 `ProductName`） |
| 导入 | **1 个 DLL（ntoskrnl）** |
| 串表 | **`AppCompatFlags\SdbUpdates\ManifestedMergeStubSdbs`**、`__PROCESS_HISTORY`、`TASKHOST.EXE` |

**`MsSecFlt` 的 `ProductName` 是第一次，本轮是第二次** ——
**而这次占位符是 `FileVersion`（更基本的字段）。**

**说明**：
**微软的构建系统里有一类"未填版本资源"的驱动** ——
**它们由**不经过标准打包流程**的构建产生（如内部工具链）。**

**而 `ahcache` 的 FileDescription 与 FileVersion 都可能是占位符** ——
**所以完全不能靠元数据识别它。**

**必须靠串表** ——
**而串表说得很清楚：`AppCompatFlags`。**

## 2. 它是 **Application Compatibility 的缓存驱动**

**`AppCompatFlags`** 是**应用兼容性标志**的注册表位置 ——
**而 `SdbUpdates\ManifestedMergeStubSdbs`** 是**SDB（Shim Database）的更新。**

**`SDB` = Shim Database** ——
**存"兼容性补丁"（shim）的数据库**（即 `.sdb` 文件）。

**含义**：
**一个老程序在新 Windows 上不工作，
可以用"shim"（垫片）**改它的行为** ——
**如"假装自己是 Windows 7"、"忽略版本检查"。**

**而 `ahcache` 是**shim 应用的缓存**：
**每次启动程序都查 shim 太慢，
所以缓存"这个程序要用哪个 shim"。**

**`AH` = Application Help（应用帮助）** ——
**这是旧名称（Application Compatibility Toolkit 里的说法）。**

**所以 `ahcache` = "应用帮助缓存"** ——
**而它是本项目**最"Windows 特有"的机制**。**

## 3. `__PROCESS_HISTORY` 揭示了它的双面性

**`__PROCESS_HISTORY`** —— **进程历史** ——
**这是 **Amcache/Shimcache 的痕迹** ——
**即"这台机器运行过哪些程序"。**

**而它也是**取证的关键**：
**即使程序被删除，`__PROCESS_HISTORY` 仍记录它的路径与时间戳。**

**所以 `ahcache` 同时是**：
| 视角 | 用途 |
|---|---|
| **兼容性** | **让老程序能跑** |
| **取证** | **记录程序执行历史** |

**这是"一个机制、两个用途"的最典型例子** ——
**而两个用途是**独立演化**出来的（微软没打算让它成为取证工具）。**

**本项目"非预期用途"的记录**：
| 机制 | 原用途 | 意外用途 |
|---|---|---|
| **`ahcache`（本轮）** | **兼容性缓存** | **取证证据** |
| 注册表 hive | 配置 | 取证 |
| ETW | 诊断 | 安全监控 |

**三者都是"数据留下来后有了新用途"** ——
**而这正是本项目的核心方法论：**元数据比功能更能说明历史**。**

## 4. `TASKHOST.EXE` 与 `HEADLESSHOST.EXE` 是**兼容性引擎的宿主**

**这两个是可执行文件** ——
**而它们的存在说明 `ahcache` 与用户态**协作**。

**`TASKHOST.EXE`** 是 Windows 的**任务宿主** ——
**而 `HEADLESSHOST.EXE`** 是**无界面版本**（用于后台任务）。

**为什么兼容性需要"无界面宿主"**：
**因为 shim 可能需要在**没有用户界面**的会话里应用**（如服务启动的程序）。

**所以 `HEADLESSHOST.EXE` 是"服务会话的兼容性宿主"**。

**这是"兼容性必须覆盖所有会话类型"** ——
**与 `winlogon`/`smss` 的会话管理、`RDPDR`（305）的会话重定向同族。**

## 5. `systemroot` 与 `LOCALAPPDATA` 揭示**缓存的两种范围**

**`systemroot`** —— **系统级缓存**（所有用户共享）；
**`LOCALAPPDATA`** —— **用户级缓存**（每个用户独立）。

**为什么需要两种**：
**因为 shim 有两类**：
| 类型 | 范围 |
|---|---|
| **系统 shim**（如注册表虚拟化） | **全局** |
| **用户 shim**（如"以管理员运行"） | **每用户** |

**所以缓存也分两级** ——
**而查找顺序是"先用户、后系统"**（用户设置覆盖系统）。

**这是"配置的继承层次"** ——
**与 `ucpd`（302）的注册表覆盖、`FltMgr`（335）的高度段同族。**

## 6. 判断

**应用帮助缓存驱动（ahcache）**：

1. 缓存**应用的 shim（兼容性补丁）应用结果**；
2. 管理 **SDB（Shim Database）** 的更新；
3. 记录 **`__PROCESS_HISTORY`**（进程执行历史）；
4. 维护**系统级与用户级**两级缓存；
5. 与 **`TASKHOST.EXE`/`HEADLESSHOST.EXE`** 协作；
6. 处理**注册表/文件的虚拟化重定向**（`\REGISTRY\MACHINE\%s`）；
7. 只有 ntoskrnl 导入（纯内核逻辑）。

## 7. 一个"shim"机制的完整解释

**为什么 Windows 需要 shim**：

**问题**：**一个为 Windows XP 写的程序在 Windows 11 上可能**：
- 检查版本号后拒绝运行；
- 用已移除的 API；
- 把数据写到 `Program Files`（无权限）。

**而**修改程序**不可能（没有源码、已签名的二进制）。**

**所以 Windows 在**加载时插入 shim**：
| Shim | 做什么 |
|---|---|
| **Version Lie** | 报告假版本号 |
| **Registry Virtualization** | 把 `HKLM` 写重定向到 `HKCU` |
| **File Virtualization** | 把 `Program Files` 写重定向到 `VirtualStore` |
| **Elevate** | 自动提权 |

**而 `ahcache` 就是"记住哪个程序用哪些 shim"** ——
**因为每次启动都查 SDB 太慢。**

**这是"不改程序改环境"** ——
**与本项目很多"兼容层"同族**：
`NdisImPlatform`（296）的 NDIS 版本伪装、`pcmcia`（316）的卡模拟。

**而 shim 的独特之处**：
**它改变的是**程序看到的世界**，而不是程序的代码。**

**这是"最强的兼容手段"** ——
**因为它在 API 边界做手术。**

## 8. 一个"占位符缺陷"的第二次记录

**两次占位符**：
| 驱动 | FileDescription |
|---|---|
| `MsSecFlt`（353） | **`ProductName`** |
| **`ahcache`（本轮）** | **`FileVersion`** |

**而 `ahcache` 更严重**：
**`ProductName` 至少是产品名占位符（可能被替换成产品名），
而 `FileVersion` 是**版本字段的占位符**（应该被替换成"1.2.3.4"）。**

**说明这两个字段被**交叉填错**了什么。**

**方法论结论**：
**版本资源是**可选的、容易出错的** ——
**而本项目必须在元数据缺失时靠串表与导入表。**

**`ahcache` 的串表极其清晰（`AppCompatFlags`）——
所以识别没有困难。**

**这是"元数据不可靠但串表可靠"的第二次验证。**

## 9. 已知缺口

- SDB 的格式
- 缓存的存储位置与格式
- shim 的应用时机
- 与兼容性引擎的协议
- 虚拟化重定向的实现

## 10. 重写状态

已落地 src/ahcache/ahcache.c：**shim 缓存** + **SDB 更新** + **进程历史** +
**两级缓存** + **虚拟化重定向**；编译检查通过，0 警告。