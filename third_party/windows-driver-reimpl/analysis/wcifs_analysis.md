# wcifs.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\wcifs.sys（263 KB，"Windows Container Isolation FS Filter Driver" 10.0.26100.9818）
.text 34167 字节，**PAGE 段 134541**（可分页代码是主段 4 倍）。服务 Group = **FSFilter Virtualization**，Start=2，依赖 FltMgr。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Windows Container Isolation FS Filter Driver** |
| 服务 Group | **FSFilter Virtualization** |
| 导入 | **4 DLL / 238 函数** —— ntoskrnl(130) + **FLTMGR(101)** + WppRecorder(6) + HAL(1) |

## 2. 判断：容器的分层文件系统

Windows 容器的镜像由**多层只读层 + 一个可写层**叠成，容器里看到的是**合并视图**。
`wcifs` 就是实现这个合并的 minifilter：它把对某路径的访问**解析到具体的层**，
并在需要写入时让写落到可写层（copy-on-write），而**不改变文件路径**。

它与 `bindflt`（容器卷挂载重定向）、`cldflt`（云占位文件）、`luafv`（UAC 虚拟化）同在
**FSFilter Virtualization** 这一族，但各自解决的问题不同。

## 3. 导入表 -> 机制

1. **silo（容器）上下文十件套**：`PsAllocSiloContextSlot`/`PsCreateSiloContext`/`PsInsertSiloContext`/
   `PsGetSiloContext`/`PsGetCurrentServerSilo`/`PsGetJobSilo`/`PsGetHostSilo`/`PsIsCurrentThreadInServerSilo`/
   `PsGetSiloIdentifier`/`PsGetParentSilo` → **每个容器一份层映射**
2. **minifilter（101 个 Flt*）**：注册/实例/流/流句柄/文件上下文五层、
   **`FltAttachVolume`/`FltOpenVolume`**（自己打开层卷）、`FltCreateFileEx2`、
   `FltReadFileEx`/`FltWriteFile`、`FltQueryVolumeInformation`/`FltGetVolumeGuidName`、
   **`FltIsVolumeSnapshot`**（层可以是快照）、**`FltVetoBypassIo`**、
   **`FltRemoveOpenReparseEntry`/`FltAddOpenReparseEntry`**（重解析点）
3. **重定向**：`FsRtlChangeBackingFileObject`（**改后备文件**——与 luafv 同一手法）、
   `FltAdjustDeviceStackSizeForIoRedirection` + `FltIsIoRedirectionAllowed`（**与 bindflt 同一对**）、
   `IoReplaceFileObjectName`
4. **索引结构**：**AVL 通用表** + **哈希表六件套**（`RtlCreateHashTable(Ex)`/`InsertEntryHashTable`/
   `LookupEntryHashTable`/`RemoveEntryHashTable`/`EnumerateEntryHashTable`/`Enumerate` 初始化与结束）
   → 两层索引：AVL 按路径、哈希按句柄
5. **EA（扩展属性）**：`FsRtlSetKernelEaFile`/`FsRtlQueryKernelEaFile` → 层元数据存 EA
6. **重解析点校验**：`FsRtlValidateReparsePointBuffer`
7. **影子文件**：`IoSetShadowFileInformation`（层合并的另一种表达）

## 4. 串表

```
\System Volume Information\Wcifs.md     ← 容器层元数据清单
::$DATA                                  ← 默认数据流（NTFS 备用流语法）
wcifs Instance / wcifs Outer Instance    ← 双实例（内层合并 + 外层）
\WcifsPort                               ← 用户态通信端口
\Device\vmsmb\VSMB-{dcc079ae-60ba-4d07-847c-3493609c0870}\os\   ← vSMB 层的物理位置
WCIFSContainerMode       BootContainerGuid
Bypass not supported on virtualized file
WCIFS filter registratiion failed...     ← 二进制里的拼写错误（与 bindflt 同款）
MaxEntriesStored / NumFlushes / TotalEntriesFlushed / NumBucketLimitReached / MaxEntriesFlushed / MinEntriesFlushed
ReparseTag
```

- **`\Device\vmsmb\VSMB-{dcc079ae-...}\os\`**：容器层通过 **vSMB（共享内存 SMB）** 访问宿主上的层目录。
  注意这个 GUID `dcc079ae-60ba-4d07-847c-3493609c0870` **与 rdbss 里的 vSMB 共享内存串完全相同** ——
  容器文件系统的层就放在 vSMB 共享上。
- **`Wcifs.md`**：层清单文件，放在 `System Volume Information` 里（那里受保护、普通进程不可见）。
- **`MaxEntriesStored`/`NumBucketLimitReached`/`NumFlushes`**：与 cimfs 完全相同的**有界桶缓冲**计数器。
- **`registratiion` 拼写错误**与 bindflt 一模一样 → 两者共用同一套 WPP/日志模板代码。

## 5. 判断

**容器隔离文件系统过滤器（wcifs）**：

1. 挂在 FSFilter Virtualization，为每个容器（silo）维护**层映射表**；
2. 路径解析：请求路径 → 查 AVL 表 → 找到所在层 → 打开该层的文件；
3. 层物理位置在 **vSMB 共享**（`\Device\vmsmb\VSMB-{dcc079ae-...}`），通过共享内存而非网络访问；
4. 写入时 **copy-on-write** 到可写层（`FsRtlChangeBackingFileObject` + 重解析点）；
5. 双层实例（`wcifs Instance` 内层 + `wcifs Outer Instance` 外层）；
6. 通过 `\WcifsPort` 与容器运行时通信；
7. **禁止 bypass IO**（否则会绕过合并直接看到某层）；
8. 层元数据存 EA 与 `Wcifs.md` 清单。

## 6. 已知缺口

- 层映射表结构（AVL 键与哈希键）
- 重解析点/EA 里的层标识格式
- vSMB 层访问协议
- copy-on-write 的触发与合并顺序
- 双实例分工
- 桶缓冲容量

## 7. 重写状态

已落地 src/wcifs/wcifs.c：minifilter 骨架 + **silo 层映射（AVL + 哈希双索引）** + **vSMB 层路径** +
**copy-on-write 重定向（含重解析点）** + **EA 层元数据** + **有界桶缓冲** + 双实例 + **bypass IO 否决** +
`\WcifsPort` 通信端口；编译检查通过，0 警告。