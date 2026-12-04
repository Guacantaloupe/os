# mup.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\mup.sys（"Multiple UNC Provider Driver"）
服务 Group = **Network**。导入：**只有 ntoskrnl.exe**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Multiple UNC Provider Driver** |
| 服务 Group | Network |
| 导入 DLL | **1 个（ntoskrnl）** |
| 串表 | `\Device\Mup`、`\Device\LanmanRedirector`、`DavWWWRoot`、`Mailslot`、**`$NOCSC$`**、**`NETLOGON`**/**`SYSVOL`**、`NET\NETLOGON` |

## 2. 它是"UNC 路径的仲裁者"

Windows 里 `\\server\share\path` 这类 **UNC 路径**不绑定具体协议：可能是 SMB、WebDAV（`DavWWWRoot`）、
或是邮件槽。**MUP 的职责就是问所有已注册的 UNC 提供方（redirector），谁认这个路径，然后把请求交给它**，
并把结果**缓存**起来（避免每次重新询问）。

这也解释了为什么它只导入 ntoskrnl：**它不自己收发网络数据**，只做路径分派与缓存。

## 3. 导入表 -> 机制

1. **ECP 全套（9 个 FsRtl*Ecp*）**：`FsRtlAllocateExtraCreateParameter(List)`、
   `Insert`/`Find`/`Free`、`GetEcpListFromIrp`/`SetEcpListIntoIrp`、**`FsRtlPrepareToReuseEcp`**
   → 把"该交给哪个提供方"的信息作为 **ECP 挂在创建 IRP 上**传递（与 bindflt 同一手法）
2. **每文件对象上下文**：`FsRtlInsert/Lookup/RemovePerFileObjectContext`
   → 每个已打开的 UNC 文件记住它属于哪个提供方，后续读写不必再问
3. **文件系统过滤回调**：**`FsRtlRegisterFileSystemFilterCallbacks`** + FsRtl MDL 读写
   （`MdlReadDev`/`MdlReadCompleteDev`/`PrepareMdlWriteDev`/`MdlWriteCompleteDev`）
4. **Silo 感知**：`PsGetCurrentServerSilo` → 容器内的 UNC 命名空间可隔离
5. **资源锁**：`ExAcquireResourceExclusiveLite`/`Release`（提供方表）
6. **NUMA**：`KeGetCurrentNodeNumber`（上下文分配按节点）
7. **顶层 IRP**：`IoSetTopLevelIrp`（重入标记——文件系统过滤器常见）

## 4. 串表揭示的具体提供方与路径

| 串 | 含义 |
|---|---|
| `\Device\Mup` | MUP 自身设备 |
| `\Device\LanmanRedirector` | **SMB 重定向器**（`\\server\share`） |
| `DavWWWRoot` | **WebDAV** 重定向器 |
| `Mailslot` | **邮件槽**（`\\server\mailslot\...`） |
| **`$NOCSC$`** | **DFS 的"无客户端缓存"标志**：`\\server\share$NOCSC$` 绕过脱机文件缓存 |
| **`NETLOGON`** / **`SYSVOL`** | 域控的两个特殊共享，MUP 对它们**特殊处理**（必须直连，不能走缓存） |

`NET\NETLOGON` 出现两次（可能一个用于比较、一个用于构造）。

## 5. 判断

**多 UNC 提供方驱动（MUP）**：

1. 建 `\Device\Mup`，拦截所有 UNC 路径的创建请求；
2. 把"目标路径"作为 **ECP** 分发给已注册的重定向器（SMB / WebDAV / 邮件槽…）；
3. **第一个认领者胜出**，结果记入该文件对象的上下文缓存；
4. 后续 I/O 直接按上下文转给对应提供方，不再询问；
5. 对 **`NETLOGON`/`SYSVOL`** 这种域控共享有专门分支（要求直连、拒绝缓存）；
6. `$NOCSC$` 后缀让调用方显式绕过脱机文件（CSC）缓存；
7. 容器（silo）内可隔离 UNC 命名空间。

## 6. 已知缺口

- 提供方注册接口（重定向器怎么注册到 MUP）
- 路径前缀匹配规则与优先级
- ECP 的 GUID 与结构
- NETLOGON/SYSVOL 特殊分支的具体判定
- 缓存条目的过期策略

## 7. 重写状态

已落地 src/mup/mup.c：`\Device\Mup` + **提供方前缀表（按最长前缀匹配）** + **ECP 携带分派信息** +
**每文件对象上下文缓存** + `$NOCSC$` 与 `NETLOGON`/`SYSVOL` 特殊分支 + silo 感知 + 资源锁；
编译检查通过，0 警告。