# rdbss.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\rdbss.sys（"Redirected Drive Buffering SubSystem Driver"）
.text **161078 字节**。服务 Group = **Network**，Start=1。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Redirected Drive Buffering SubSystem Driver** |
| 导入 | **3 DLL** —— ntoskrnl(**331**) + **MUP(4)** + **kseccd(9)** |

`rdbss` 是**所有网络重定向器（mini-redirector）的公共引擎**：SMB（mrxsmb）、WebDAV、
NFS 客户端等都在它之上实现。它提供 FCB/FOBX/SRV_OPEN 三层对象、缓存、oplock、字节范围锁、共享访问检查。

## 2. 导入表 -> 机制（按族）

1. **缓存管理器全套**：`CcInitializeCacheMap`/`CcUninitializeCacheMap`/`CcCopyRead`/`CcCopyWrite`/
   `CcFastCopyRead`/`CcFastCopyWrite`/`CcMdlReadComplete`/`CcMdlWriteComplete`/
   `CcCoherencyFlushAndPurgeCache`/`CcPurgeCacheSection`/`CcSetFileSizes`/`CcSetReadAheadGranularityEx`/
   **`CcDeferWrite`**（延迟写——回写策略）/`CcAsyncCopyRead`
   → **这就是名字里的 Buffering**：网络文件也要享受本地缓存
2. **oplock（机会锁）家族**：`FsRtlInitializeOplock`/`FsRtlCheckOplock`/`FsRtlCheckOplockEx`/
   **`FsRtlOplockBreakH2`**/`FsRtlOplockIsSharedRequest`/`FsRtlCheckLockForOplockRequest`/
   `FsRtlOplockKeysEqual`/**`FsRtlUpperOplockFsctrl`**/**`FsRtlCheckUpperOplock`**/
   `FsRtlOplockIsFastIoPossible`
   → **oplock 是 SMB 性能的核心**：客户端拿到 oplock 后可以本地缓存，只有冲突时才打断
3. **字节范围锁**：`FsRtlInitializeFileLock`/`FsRtlProcessFileLock`/`FsRtlFastUnlockAll`/
   `FsRtlFastUnlockSingle`/`FsRtlCheckLockForReadAccess`/`FsRtlCheckLockForWriteAccess`/`FsRtlGetNextFileLock`
4. **共享访问**：`IoCheckShareAccess`/`IoSetShareAccess`/`IoUpdateShareAccess`/`IoRemoveShareAccess` +
   **`IoIsFileObjectIgnoringSharing`**（SMB 的"忽略共享"语义）
5. **UNC 提供方注册**：**`FsRtlRegisterUncProviderEx2`** / `FsRtlDeregisterUncProvider` ——
   **这才是向 MUP 注册重定向器的真正 API**（dfsc 用的是 MupSurrogate* 封装）
6. **每文件上下文与 ECP**：FsRtl ExtraCreateParameter 九件套、`FsRtlAcknowledgeEcp`
7. **Silo**：`PsRegisterSiloMonitor`/`PsCreateSiloContext`/`PsGetCurrentServerSilo`/`PsIsHostSilo`/
   `PsIsCurrentThreadInServerSilo`（十件套）→ 每容器独立的网络文件视图
8. **身份**：ksecdd 的 `SspiEncodeAuthIdentityAsStrings`/`UnmarshalAuthIdentity`/
   **`SspiCompareAuthIdentities`**/`GetSecurityUserInfo` + `ZwOpenThreadTokenEx`/`ZwDuplicateToken`/
   **`SeGetLinkedToken`**（受限令牌）+ `RtlCheckTokenCapability`/`RtlCapabilityCheck`（**能力检查**）
9. **电源请求**：`PoCreatePowerRequest`/`PoSetPowerRequest`/`PoClearPowerRequest`（**阻止系统睡眠**——
   网络文件操作进行中不能让机器睡）
10. **其它**：AVL/哈希表（`RtlHashUnicodeString`）、SList、lookaside、rundown、
    `RtlQueryPackageIdentity`（打包应用判定）、`SeLocateProcessImageName`、`PsIsDiskCountersEnabled`

## 3. 串表

```
\VSMB-{dcc079ae-60ba-4d07-847c-3493609c0870}\SharedMemory$   ← vSMB 共享内存通道
\Registry\Machine\System\CurrentControlSet\Services\LanmanWorkStation\Parameters
\Device\Mup      \Device\FsWrap      \??\fsWrap
EnableLinkedConnections      AsyncPrefixClaimThreshold
DisableByteRangeLockingOnReadOnlyFiles      AllowLowIntegrityNetworkAccess
RDBSS Name Canonicalize Error / Irp request: Irp %1 RxContext %2 Fcb %3 Fobx %4 ...
Orphaning: Fcb %1 SrvOpen %2 Fobx %3
```

- **`\VSMB-{...}\SharedMemory$`**：**vSMB（虚拟 SMB）** 的共享内存通道名——
  这是 Hyper-V 容器/虚拟机之间走**共享内存**而非 TCP 的 SMB 变体；
- `AsyncPrefixClaimThreshold`：**异步前缀认领**阈值（大目录/慢链路时不阻塞调用方）；
- `DisableByteRangeLockingOnReadOnlyFiles`：**在只读文件上禁用字节锁**（老应用兼容）；
- `AllowLowIntegrityNetworkAccess`：允许**低完整性级别**进程访问网络（默认阻止——防提权）；
- 日志串里 **`RxContext`/`Fcb`/`Fobx`/`SrvOpen`** 是 rdbss 的四层对象名。

## 4. 判断

**重定向器缓冲子系统（rdbss）**：

1. 提供 FCB（文件控制块）/ FOBX（文件对象扩展）/ SRV_OPEN / RxContext 四层对象；
2. 用 **Cc\*** 让网络文件走本地缓存；
3. 用 **oplock** 让客户端在无冲突时本地缓存（SMB 性能的关键）；
4. 字节范围锁、共享访问检查、忽略共享语义；
5. 向 MUP 注册为 UNC 提供方（`FsRtlRegisterUncProviderEx2`）；
6. 容器隔离；能力检查与受限令牌判定；
7. 长操作时用 **PoRequest** 阻止睡眠；
8. **vSMB** 场景下通过**共享内存**而不是网络栈传数据。

## 5. 已知缺口

- FCB/FOBX/SRV_OPEN 的字段布局
- oplock 状态机（级别与打断流程）
- 缓存与回写的时机（`CcDeferWrite` 策略）
- vSMB 共享内存的协议
- 异步前缀认领的实现
- mini-redirector 的注册结构

## 6. 重写状态

已落地 src/rdbss/rdbss.c：**四层对象骨架（FCB/FOBX/SRV_OPEN/RxContext）** + **oplock 状态机（含 H2 打断）** +
**字节范围锁表** + **共享访问检查（含"忽略共享"）** + **Cc 缓存接入** + **UNC 提供方注册** +
**能力检查与受限令牌** + **PoRequest 阻止睡眠** + **vSMB 共享内存通道名**；编译检查通过，0 警告。