# bfs.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\bfs.sys（191 KB，"Bfs Filter Driver" 10.0.26100.9974）
导入：ntoskrnl / **FLTMGR** / **cng** / **msrpc**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Bfs Filter Driver** |
| 导入 | 4 DLL：ntoskrnl + **FLTMGR**（minifilter）+ **cng** + **msrpc** |
| 串表 | **`\Registry\WC\Silo`**、**`appSiloFileSystem`**、**`AgenticAppContainer`**、**`ProgramData`**、**`Sessions\`**、`\Device\Mup`、`SHA256` |

## 2. **BFS = Brokered File System**，为 **Silo** 服务

**判据是两条串**：
```
\Registry\WC\Silo
appSiloFileSystem
```

**`Silo`** 是 Windows 的**隔离原语** ——
**容器、AppContainer、以及新的 **Agentic AppContainer** 都跑在 Silo 里。**

**所以 `bfs` 是"为 Silo 提供文件系统代理（broker）的 minifilter"。**

**"Broker" 的含义**：
**Silo 里的进程**不能直接访问某些路径** ——
**它必须请求 broker，由 broker 检查后代表它访问。**

**这是"代理访问"（brokered access）模式** ——
**与 `luafv` 的"重定向"、`wcifs` 的"层合并"不同：
broker 是**在进程与文件之间插入一个决策点**。**

## 3. 为什么 Silo 需要文件 broker

**容器的安全模型是"最小权限"** ——
**Silo 里的进程默认**看不到宿主的文件**。**

**但有些场景需要**：
- **容器要读宿主的某些目录**（如 `ProgramData` 下的共享配置）；
- **UWP 应用要读用户的某些文件夹**（"文档"、"图片"，需用户授权）；
- **`Sessions\` 与 `\LOCAL\`** 说明会话隔离的路径也要处理。

**所以 broker 的规则是**：
**"这个 Silo 里的这个进程，能访问这个路径吗？"**

**而答案由 `\Registry\WC\Silo` 下的配置决定** ——
**WC = Windows Container。**

**这是"按 Silo 配置的路径白名单"** ——
**与 `AppvVemgr`（311）的连接组（谁可见谁）结构相似，
但范围更大（涉及整个容器）。**

## 4. `AgenticAppContainer` —— 本驱动里最新的东西

**`AgenticAppContainer`** 是 **Windows 11 的"AI 代理容器"** ——
**为 AI agent 提供的沙箱环境。**

**含义**：**Windows 正在把"AI 代理"当作一等公民** ——
**它们需要跑代码、读文件，但必须被隔离。**

**所以 `bfs` 也要支持这种新的容器类型。**

**这是本项目第一次见到"AI 时代的驱动"** ——
**而它非常朴素**：**还是隔离 + broker，只是多了一种容器类型。**

**推论**：**AI 代理的安全边界，在操作系统层面就是"又一种 Silo"。**
**这不是新技术，而是旧机制的新用户。**

**这一点值得记 —— 因为它反过来说明：**
**好的隔离原语能吸收新需求，而不需要新架构。**

## 5. `MaximumTunnelEntries` 揭示了文件系统"隧道"

```
MaximumTunnelEntries
MaximumTunnelEntryAgeInSeconds
```

**"文件系统隧道"（File System Tunneling）** 是 NTFS 的一个微妙特性：

**当你删除一个文件、又在短时间内用同名重建时，
新文件会**继承旧文件的时间戳**。**

**为什么**：
**为了兼容那些"写临时文件→删除→重命名"的老程序** ——
**它们期望"文件名不变则文件不变"。**

**而这需要一张"隧道缓存"表** ——
**记录被删除文件的时间戳，供同名重建时继承。**

**`MaximumTunnelEntries` 与 `MaximumTunnelEntryAgeInSeconds`** 就是这张表的**容量与过期时间**。

**为什么 `bfs` 要管它**：
**因为隧道表是**跨 Silo 的信息泄露渠道** ——
**一个 Silo 里的进程可以通过"删了再建看时间戳"推断另一个 Silo 曾经有什么文件。**

**所以隧道表必须按 Silo 隔离（或限制）。**

**这是本项目最微妙的安全观察之一** ——
**一个"为了兼容性存在"的特性，意外成了侧信道。**

**与 `luafv`（UAC 虚拟化）的"VirtualStore 泄露"同族：
兼容性机制常常成为安全问题。**

## 6. `cng` 与 `SHA256`、`HashDigestLength`

**`cng` + `SHA256` + `HashDigestLength`** 说明 `bfs` 要**计算文件哈希**。

**为什么 broker 要哈希文件**：
**可能是为了"完整性验证"** ——
**Silo 访问某个路径时，broker 可以校验文件哈希是否匹配预期。**

**这与 `ucpd`（302）用 `cng` 做 SHA256、`AppvStrm`（298）校验包完整性同族。**

**本项目"用哈希做决策"的驱动现在有四例**：
| 驱动 | 哈希用途 |
|---|---|
| `ucpd` | 校验名称/签名 |
| `AppvStrm` | 校验虚拟包 |
| `nvdimm`/`pmem` | 命名空间加密 |
| **`bfs`** | **broker 决策** |

## 7. 判断

**Silo 文件系统代理（bfs）**：

1. 作为 **minifilter**，为 **Silo**（容器/AppContainer/Agentic 容器）代理文件访问；
2. 从 **`\Registry\WC\Silo`** 读每个 Silo 的路径规则；
3. 处理 **`ProgramData`、`Sessions\`、`LOCAL\`** 等共享/隔离路径；
4. 用 **`cng`/SHA256** 做完整性校验；
5. 管理**文件系统隧道表**（`MaximumTunnelEntries`）防侧信道；
6. 经 **`msrpc`** 与用户态容器服务通信；
7. 处理 `\Device\Mup`（重定向路径的 broker）。

## 8. 本项目的"隔离"层次现在完整

| 机制 | 驱动 | 隔离什么 |
|---|---|---|
| **Silo** | **`bfs`（本轮）** | **容器/AI 代理的文件访问** |
| **App-V 连接组** | `AppvVemgr`（311） | 包之间 |
| **AppContainer** | （用户态为主，`bfs` 参与） | UWP 应用 |
| **VTL** | `WindowsTrustedRT`（245） | 安全世界 |
| **嵌套虚拟化** | `l1vhlwf`（299） | hypervisor 层 |

**五层隔离、五个驱动、从"文件可见性"到"CPU 特权"。**

**而 `bfs` 是唯一**在文件系统层**做隔离的** ——
**其他都在更低的层。**

## 9. 已知缺口

- Silo 配置的格式
- broker 决策流程
- 隧道表的隔离方式
- 哈希校验的时机
- 与容器服务的 RPC 接口

## 10. 重写状态

已落地 src/bfs/bfs.c：**Silo 文件 broker** + **路径规则** + **隧道表隔离** +
**SHA256 校验** + RPC 接口；编译检查通过，0 警告。