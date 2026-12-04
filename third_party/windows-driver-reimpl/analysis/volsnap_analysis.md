# volsnap.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\volsnap.sys（551 KB，"Volume Shadow Copy driver" 10.0.26100.8875）
.text 65838 字节，另有 **PAGELK 段 0x42876**（可分页代码比主段还大）。INF：volsnap.inf -> Class = VolumeSnapshot。

## 1. 形态

- FileDescription：Volume Shadow Copy driver
- 导入：**只有 1 个 DLL** —— ntoskrnl(**248 个函数**)，本项目单 DLL 导入数最多之一

## 2. 导入表 -> 机制

1. 快照索引：**AVL 通用表**六件套（RtlInitialize/Lookup/Insert/Delete/Enumerate/InsertFull）
2. 差异区映射：**ZwCreateSection / ZwMapViewOfSection / ZwUnmapViewOfSection**、MmProbeAndLockPages、
   IoBuildPartialMdl（部分 MDL——只映射被写的那一页）
3. 位图记录：RtlInitializeBitMap / RtlSetBit / RtlSetBits / RtlClearBit / RtlNumberOfSetBits /
   RtlAreBitsClear / RtlAreBitsSet / RtlFindNextForwardRunClear → **哪些块已被复制到差异区**
4. 安全：SeAccessCheck / RtlCreateAcl / RtlAddAccessAllowedAce / RtlSetDaclSecurityDescriptor /
   ObSetSecurityObjectByPointer / SeLockSubjectContext / RtlGetAce / RtlEqualSid → 快照卷的访问控制
5. 运行保护：**缓存感知 rundown**（ExInitialize/Acquire/Release/ReInitialize/SizeOf/WaitForRelease）
6. 卷操作：ZwQueryVolumeInformationFile / ZwSetInformationFile、IoVolumeDeviceToDosName、
   RtlCreateSystemVolumeInformationFolder（在卷上建 System Volume Information）
7. 电源与启动：PoRegisterPowerSettingCallback、IoRegisterBootDriverReinitialization
8. 其它：KeExpandKernelStackAndCalloutEx、KeAllocateCalloutStackEx、FsRtlGetVirtualDiskNestingLevel、
   IoRegisterDeviceInterface、Etw、Wil 七件套

## 3. 串表

```
SnapshotGuid   TargetVolumeGuid   VolumeName   DiffVolumeName   DiffAreaCount
AddToReserveReason   SnapshotsDeletedOnDiskFull   PersistentDeleteReason
CommitTime   CountVisible   SourceLine/SourceFile/SourceTag（WPP 追踪清单）
ETW provider：Microsoft-Windows-VolumeSnapshot-Driver
```

`AddToReserveReason` / `SnapshotsDeletedOnDiskFull` / `PersistentDeleteReason` 三条最关键：
**差异区满时会自动删除最老的快照**，并把"为什么加进保留区 / 为什么被删"记进事件——
这是 volsnap 最容易出名的行为（用户发现旧快照莫名消失）。

## 4. 判断

卷影复制驱动（volsnap）：

1. 为每个受保护卷建差异区（DiffArea），用位图记录哪些块已复制；
2. 写操作前先把原块复制到差异区（copy-on-write），用部分 MDL 只映射相关页；
3. 快照索引用 AVL 表，按 SnapshotGuid 查找；
4. 差异区达上限时按策略删除最老快照并记录原因；
5. 快照卷设独立 ACL；`System Volume Information` 里存元数据；
6. 大量代码在 PAGELK 段（可分页），因为快照操作多在 PASSIVE_LEVEL。

## 5. 已知缺口

- 差异区文件格式与位图布局
- copy-on-write 的触发时机与批处理
- 保留区阈值计算（AddToReserveReason 的判定）
- 删除策略（最老优先？可持久化标记？）
- 快照卷的 IOCTL 集合（VSS 用户态接口）
- AVL 表键的构成

## 6. 重写状态

已落地 src/volsnap/volsnap.c：差异区位图（set/clear/find-run）+ AVL 式快照索引 + **保留区/删除原因枚举** +
部分 MDL 映射桩 + 缓存感知 rundown + ETW 提供方骨架；编译检查通过，0 警告。