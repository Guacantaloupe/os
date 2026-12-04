# mpsdrv.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\mpsdrv.sys（116 KB，"Microsoft Protection Service Driver"）
导入：ntoskrnl / **fwpkclnt** / **NDIS**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Protection Service Driver** |
| 导入 | 3 DLL：ntoskrnl + **fwpkclnt**（WFP 内核客户端）+ **NDIS** |
| 串表 | **`\Device\MPS`**、**行为描述串**（见下）、**`filecoauth`/`sihost`**（进程名！） |

## 2. 那些"行为描述串"是判据

```
"Notifies the user."
"Performs logging."
"Allows secondary connections."
"Initiates deep protocol inspection on the flow."
"Connection-oriented protocol packet inspection."
```

**这些是 WFP 的 callout 描述** ——
每一句对应一种**防火墙可以执行的动作**。

**所以 `mpsdrv` 是 Windows 防火墙的「动作执行层」**：

**WFP（Windows Filtering Platform）分三层**：
| 层 | 职责 |
|---|---|
| **WFP 框架**（`fwpkclnt`/`netio`） | 分类与决策管线 |
| **策略**（`mpssvc` 服务 + 用户态） | 规则（哪些流量允许/阻止） |
| **`mpsdrv`（本轮）** | **执行动作**：通知用户、记日志、深度检查、允许二次连接 |

**注意 `mpsdrv` 导入 `NDIS`** —— 因为它要**在数据包层面工作**（不只是流层面）。

## 3. `filecoauth` 与 `sihost` 这两个进程名

**这两个串很值得注意**：

| 进程 | 是什么 |
|---|---|
| **`filecoauth.exe`** | **OneDrive 的文件同步协助进程**（OAuth 登录） |
| **`sihost.exe`** | **Shell Infrastructure Host**（系统托盘、通知） |

**为什么防火墙驱动里有进程名**：

**这两个进程有特殊的网络行为需求**：
- `filecoauth` **在登录前就要联网**（用户还没登录时同步）；
- `sihost` **需要接收通知**（可能涉及网络）。

**所以 `mpsdrv` 里有针对它们的特例** —— 在特定状态下允许它们的连接。

**这是本项目第一次见到"以进程名为键的特例"** ——
与 `ipt` 的 IFEO（按可执行文件名配置）同族，但**这里是安全策略的特例**。

**这也说明一件事**：**通用策略总有例外，而例外往往以硬编码名字的形式存在。**

## 4. 判断

**保护服务驱动（mpsdrv）**：

1. 向 **WFP** 注册 **callout**（`fwpkclnt`）；
2. 在**流层**与**包层**（NDIS）执行防火墙动作；
3. 支持的动作：**通知用户、记日志、允许二次连接、深度协议检查、面向连接的包检查**；
4. 对**特定系统进程**（`filecoauth`、`sihost`）有**硬编码例外**；
5. 建 `\Device\MPS` 供 `mpssvc` 服务配置；
6. 向上报告**连接信息**给用户态决策层。

## 5. "深度协议检查"的含义

**普通包过滤只看五元组**（源/目的 IP 端口 + 协议）。

**深度检查要理解协议语义**：
- **HTTP 的 `CONNECT` 方法**（代理隧道）；
- **FTP 的 `PORT` 命令**（**防火墙必须打开反向连接**）；
- **SIP 的 SDP 里声明的媒体端口**。

**这条串 + "Allows secondary connections"** 精确描述了这件事：
**FTP 要开第二个连接，防火墙必须看懂协商才能允许它。**

**这是状态防火墙与包过滤器的本质区别。**

## 6. 一个安全架构观察

**Windows 防火墙的"策略"与"执行"是分开的**：
- **策略在 `mpssvc`（用户态服务）** —— 可以更新、可以界面配置；
- **执行在 `mpsdrv`（内核）** —— 不能绕过。

**为什么这样分**：
**策略变化频繁（用户点"允许"），执行必须在内核（否则可被绕过）。**

**这是本项目"策略/机制分离"的最重要一例** ——
因为**它决定了 Windows 防火墙的安全性**：即使用户态服务被攻破，
**攻击者也只能改策略，不能在驱动里加后门**（驱动是签名的）。

## 7. 已知缺口

- callout 的具体注册与分类
- 深度检查的协议覆盖面
- 特例进程的处理逻辑
- 与 mpssvc 的接口
- 二次连接的跟踪

## 8. 重写状态

已落地 src/mpsdrv/mpsdrv.c：**callout 注册** + **五类动作** + **流/包双层检查** +
**深度协议检查（FTP/SIP 类二次连接）** + **特例进程表**；编译检查通过，0 警告。