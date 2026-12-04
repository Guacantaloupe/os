# hvsocket.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\hvsocket.sys`（200 KB，**"Microsoft Hyper-V Socket Provider"** 10.0.26100.9974）
`.text` **49591 字节**。无 companion INF。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Microsoft Hyper-V Socket Provider"** |
| 导入 DLL | **仅 3 个**：ntoskrnl.exe、**NETIO.SYS**、**NDIS.SYS** |
| 逐函数导入名 | **未取到**（代理的过滤正则失效，已如实报告；第 114 轮另派重取） |

## 2. 串表（形态判据的主要来源）

```
\Registry\Machine\Software\Microsoft\Windows NT\CurrentVersion\Virtualization
\Registry\Machine\Software\Microsoft\Windows NT\CurrentVersion\Virtualization\HvSocket\Addresses
GuestHostProvider
GuestHostClient
AzureFeatureSet
LocalAddress
ParentAddress
TELASSERT
```

## 3. 推断（基于 DLL 组合 + 串表，逐条标注依据）

| 结论 | 依据 |
|---|---|
| **它是一个网络提供方（provider），通过 NETIO 注册** | 导入 `NETIO.SYS`（网络模块注册器 NMR 所在）+ 名称 "Socket Provider" |
| **地址族为 AF_HYPERV，地址是 GUID+服务 ID** | 串 `Addresses` 键 + `LocalAddress`/`ParentAddress`（父子分区地址对） |
| **区分"来宾侧"与"宿主侧"两种角色** | 串 `GuestHostProvider` / `GuestHostClient` |
| **带特性门控（Azure 定制）** | 串 `AzureFeatureSet` |
| **底层走 NDIS** | 导入 `NDIS.SYS`——HvSocket 最终封装在 VMBus 通道上，而通道由 NDIS 侧的 NBL 承载 |

## 4. 已知缺口

- **逐函数导入名**（本轮阻塞于此；已派重取）
- AF_HYPERV 的地址结构（GUID + ServiceId 的字节序与长度）
- 与 `vmbusr` 的 `HvSocketProviderStart`/`HvSocketFillInterface` 的接口约定（由 vmbusr 侧报告得知这三个导出）
- `AzureFeatureSet` 的具体开关
- 连接建立的消息序列

## 5. 重写状态

已落地 `src/hvsocket/hvsocket.c`：NETIO 提供方注册骨架（本地声明 Nmr* 原型）+ AF_HYPERV 地址结构 +
来宾/宿主角色 + `HvSocket\Addresses` 注册表读取 + 特性门控；编译检查通过，0 警告。
**注意**：因逐函数导入名缺失，本实现只按"NETIO 提供方"这一主干建模，细节待重取报告补齐。
---

## 第 114 轮补正：逐函数导入名已取到（92 个）

上一版的"逐函数导入名未取到"已解决。**根因**：objdump 的成员行有 4 列
（`vma | Ordinal(<none>) | hint | Name`），任何把第 2 列当十六进制、或把名字放在第 3 列的正则都会 0 命中。

### ntoskrnl.exe（80）——按族归并

| 族 | 代表导入 | 说明 |
|---|---|---|
| **NETIO 传输层** | （见下 NETIO） | 本驱动是 **TL provider** |
| **Silo 监视器** | **`PsRegisterSiloMonitor` / `PsStartSiloMonitor` / `PsUnregisterSiloMonitor`**、`PsGetSiloContainerId`、`PsGetProcessServerSilo`、`PsGetThreadServerSilo` | **每个容器（silo）一个 HvSocket 命名空间** —— 这是核心 |
| **访问控制** | **`SeAccessCheck`**、`SeCaptureSecurityDescriptor`、`SeCaptureSubjectContextEx`、`SeLockSubjectContext`/`SeUnlockSubjectContext`/`SeReleaseSubjectContext`、**`SeConvertStringSecurityDescriptorToSecurityDescriptor`**、`IoGetFileObjectGenericMapping` | 连接建立时**做完整的安全检查**（不是只靠设备 DACL） |
| **进程配额** | **`PsChargeProcessPoolQuota` / `PsReturnPoolQuota`** | 把连接/缓冲的内存记到**发起进程**名下（防越权耗尽） |
| **AVL 通用表** | `RtlInitializeGenericTableAvl` / `Insert` / `Lookup` / `Delete` / `Enumerate` / `IsEmpty` | 连接表/地址表用 AVL 树 |
| **标识** | **`ExUuidCreate`**、`RtlStringFromGUID` | 服务/分区 GUID |
| 同步 | 快互斥（含 Unsafe）、自旋锁、Dpc 级锁、事件、定时器、Dpc | — |
| 其它 | lookaside、IRP 生命周期、`Etw*`、Wil 七件套、`DbgkWerCaptureLiveKernelDump` | — |

### NETIO.SYS（11）——**这 11 个把形态钉死了**

```
NmrRegisterProvider / NmrDeregisterProvider / NmrWaitForProviderDeregisterComplete
TlDefaultRequestConnectAndSend / TlDefaultRequestMessage / TlDefaultRequestResume
TlDefaultRequestQueryDispatch / TlDefaultRequestQueryDispatchEndpoint
NetioInitializeWorkQueue / NetioInsertWorkQueue / NetioShutdownWorkQueue
```

`TlDefaultRequest*` 是 **NETIO 传输层（TL）的默认请求处理集**——所以 hvsocket 不是普通 NPI 提供方，
而是**注册了一个传输层提供方**，由 NETIO 把 socket 请求派发进来，默认派生实现处理连接/发送/消息/恢复。

### NDIS.SYS（1）

`NdisGetProcessObjectCompartmentId` —— 取**发起进程的网络隔离舱 ID**，与上面的 Silo 机制配套。

## 修正后的判断

hvsocket = **NETIO 传输层提供方 + Silo 隔离 + 完整访问检查 + 进程配额记账**：

1. `PsRegisterSiloMonitor` 注册 silo 监视器：每个容器获得独立 HvSocket 命名空间；
2. `NmrRegisterProvider` 注册 TL 提供方，`TlDefaultRequestConnectAndSend`/`Message`/`Resume` 处理连接、消息、恢复；
3. 连接时 `SeAccessCheck` + 安全描述符（由 SDDL 文本转换）判定是否允许；
4. 内存走 `PsChargeProcessPoolQuota` 记到发起进程；
5. 地址用 `ExUuidCreate` 生成的 GUID（partition + service id）；
6. `NdisGetProcessObjectCompartmentId` 处理网络隔离舱。

**上一版把它说成"普通 NETIO 提供方"是不完整的**——漏掉了 TL 层与 silo 隔离这两块最核心的东西。