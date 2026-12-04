# dfsc.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\dfsc.sys（215 KB，"DFS Namespace Client Driver" 10.0.26100.9974）
.text 25267 字节，但 **PAGE 段 103975** —— 代码**大部分可分页**（引用解析在网络往返后才用）。
服务 Group = **Network**，Start=1。

## 1. 形态

- FileDescription：**DFS Namespace Client Driver**
- 导入：**4 DLL / 166 函数** —— ntoskrnl(146) + **MUP(7)** + **ksecdd(5)** + **msrpc(8)**

## 2. 三个 DLL 各自说明一件事

**① MUP 的 7 个 `MupSurrogate*`（关键接口证据）**
```
MupSurrogateRegisterProviderEx      MupSurrogateDeregisterProvider
MupSurrogateResolvePrefix           MupSurrogateGetUncProviderDeviceObject
MupSurrogateCheckNegativeCache      MupSurrogatePurgeNegativeCacheEntry
MupSurrogateRestoreFileNameInFileObject
```
→ **dfsc 就是一个 MUP 提供方**：它注册自己（`RegisterProviderEx`）、解析前缀、查/清**负缓存**
（"这个路径没人认领"的结果也要缓存，避免反复尝试）。

**② ksecdd 的 5 个（SSPI 身份）**：`SspiEncodeStringsAsAuthIdentity`/`MarshalAuthIdentity`/
`SspiFreeAuthIdentity`/`SspiLocalFree`/`MapSecurityError`
→ 构造**身份结构**去访问引用服务器（DFS 引用查询要走 SMB，需要凭据）。

**③ msrpc 的 8 个（RPC 到 Netlogon）**：`RpcBindingCreateW`/`RpcBindingBind`/`Ndr64AsyncClientCall`/
`RpcAsyncCompleteCall`/**`Ndr64`**（64 位 NDR）
→ **通过 RPC 向域控的 Netlogon 服务查询 DFS 引用**（`GetSysvolNetlogonReferral`）。

## 3. 导入表其余要点

1. **创建转发**：`IoCreateFileEx` + ECP 九件套（`FsRtlAllocate/Insert/Find/Remove/Free` +
   `IoSetIrpExtraCreateParameter`/`FsRtlAcknowledgeEcp`）→ 解析出目标后**带着 ECP 重新发起创建**
2. **引用缓存**：**AVL 通用表**全套（`RtlInitializeGenericTableAvl`/`Lookup`/`Insert`/`Delete`/`Enumerate`/
   `NumberGenericTableElementsAvl` + `FullAvl` 变体）→ 按命名空间前缀索引引用
3. **Silo 十件套**：`PsRegisterSiloMonitor`/`PsCreateSiloContext`/`PsAttachSiloToCurrentThread`/
   `PsGetPermanentSiloContext`/`PsGetSiloMonitorContextSlot`…→ **每个容器独立的 DFS 客户端实例**
4. **模拟**：`SeCaptureSubjectContextEx` + **`SeCreateClientSecurityFromSubjectContext`** +
   **`SeImpersonateClientEx`** + `PsRevertToSelf` → 用**调用方身份**去查引用
5. **安全**：`RtlInitializeSid`/`RtlCreateAcl`/`RtlAddAccessAllowedAce`/`ObSetSecurityObjectByPointer`
   → `\Device\DfsClient` 的 ACL
6. **负缓存与清理**：`KeSetCoalescableTimer`（合并定时器）+ 串 **`ScavengerThreadIntervalSeconds`**、
   `MaxEntriesDeletedPerInterval` → 有个**清道夫线程**定期删除过期条目
7. **符号链接**：`ZwCreateSymbolicLinkObject`/`ZwOpenSymbolicLinkObject`/`ZwMakeTemporaryObject`

## 4. 串表：缓存与站点策略

```
\Device\DfsClient    \Device\Mup    \??\X:
Services\Mup    Services\Netlogon\Parameters    Policies\System
DisableDfs              EnableDfsLoopbackTargets     EnableLinkedConnections
GetSysvolNetlogonReferral
MaxReferralTTLInSeconds      ReferralTTLMultiplier
MaxDomainTTLInSeconds        DomainTTLMultiplier
MaxReferralCacheKBytes       MaxDomainCacheKBytes
MaxEntriesDeletedPerInterval ScavengerThreadIntervalSeconds
UseDcLocatorSiteName         SiteName
ADMIN$   NETLOGON   SYSVOL   MAILSLOT   TSCLIENT   WSL.LOCALHOST
InterLink   CheckRefType   GetRootReferral   GetLinkReferral   ROOT_REF   LINK_REF
```

- **两类 TTL**（referral / domain）各带一个乘数，还有**两类缓存上限**（KB）；
- **`UseDcLocatorSiteName` + `SiteName`**：按 **AD 站点**选择域控（跨站点查询慢，要就近）；
- **`ROOT_REF`/`LINK_REF`** 是两种引用类型（命名空间根 vs 链接目标）；
- **`TSCLIENT`**/**`WSL.LOCALHOST`** 是特殊提供方名（远程桌面 / WSL 的本地转发）。

## 5. 判断

**DFS 命名空间客户端**：

1. 作为 MUP 提供方注册，认领 `\\domain\namespace` 形式的路径；
2. 查引用：先在 AVL 缓存里找，未命中则用**调用方身份**（模拟）向域控 **Netlogon** 发 RPC；
3. 得到引用（`ROOT_REF` / `LINK_REF`）后，缓存带 TTL（referral 与 domain 两套），
   并用**清道夫线程**按 `MaxEntriesDeletedPerInterval` 批量清理过期项；
4. 用 `IoCreateFileEx` + ECP **重新发起创建**，把路径重定向到实际服务器；
5. 失败的结果进**负缓存**（`MupSurrogateCheckNegativeCache`），避免反复尝试；
6. 每个容器（silo）一个独立实例；
7. 按 AD 站点就近选域控；
8. `DisableDfs` 可整体关闭；`EnableDfsLoopbackTargets` 允许引用指向本机；
   `EnableLinkedConnections` 处理映射驱动器在提升进程中的可见性。

## 6. 已知缺口

- 引用报文结构（`ROOT_REF`/`LINK_REF` 的字段）
- 缓存键（前缀）的规范化规则
- 站点选择的输入来源
- 清道夫的调度与预算
- Netlogon RPC 接口定义

## 7. 重写状态

已落地 src/dfsc/dfsc.c：**MUP 提供方注册（7 个 Surrogate 接口形状）** + **AVL 式引用缓存（带 TTL 双套）** +
**负缓存** + **清道夫（按预算批量删除）** + **模拟调用方身份** + ECP 重定向 + silo 实例 + 站点选择；
编译检查通过，0 警告。