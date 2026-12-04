# cimfs.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\cimfs.sys（295 KB，"CimFS driver" 10.0.26100.9818）
.text 177094 字节。无 INF（inbox；容器镜像文件系统，随 OS 安装）。

## 1. 形态

- FileDescription：CimFS driver
- 导入：**只有 1 个 DLL** —— ntoskrnl.exe（约 167 个函数）
- 无任何用户态 DLL、无网络、无存储端口依赖 —— **自成一体的文件系统驱动**

## 2. 导入表 -> 机制

1. **文件系统注册**：**IoRegisterFileSystem**、IoCreateDeviceSecure、IoAcquireVpbSpinLock/ReleaseVpbSpinLock
   （VPB = 卷参数块，文件系统挂载的经典并发点）、IoGetBaseFileSystemDeviceObject、IoGetRelatedDeviceObject
2. **缓存管理**：CcCoherencyFlushAndPurgeCache、**CcPurgeCacheSection**、CcUninitializeCacheMap、
   CcWaitForCurrentLazyWriterActivity → 镜像流是**缓存映射的文件**，按需刷与清
3. **区段与内存映射**：**ZwCreateSection + MmMapViewInSystemSpaceEx / MmUnmapViewInSystemSpace**、
   MmFlushImageSection、ZwQueryInformationFile/ZwReadFile/ZwFsControlFile
4. **FsRtl 全套**：FsRtlAcquireFileExclusive、AllocateFileLock/ProcessFileLock（字节范围锁）、
   **FsRtlGetFileExtents**（取物理簇区间——镜像需要直接读盘）、
   NotifyFullChangeDirectory/Notify*（目录变更通知）、
   **RegisterFileSystemFilterCallbacks**、TeardownPerFileContexts/PerStreamContexts
5. **安全**：**IoCreateDeviceSecure** + **SeConvertStringSecurityDescriptorToSecurityDescriptor** +
   **IoValidateDeviceIoControlAccess** → 设备与 IOCTL **双层的访问校验**，
   串表里就是 SDDL：`D:P(A;;GA;;;SY)(A;;GA;;;BA)`（仅 SYSTEM 与 Administrators）
6. **索引结构**：ExInitializeNPagedLookasideList/Ex（对象池）、rundown、KeEnterCriticalRegion
7. **ETW 计数器**（串表）：SummaryCount / NumFlushes / TotalEntriesFlushed / MaxEntriesFlushed /
   MinEntriesFlushed / MaxEntriesStored / NumAllocationFailures / NumLargeEventFailures / NumBucketLimitReached
   → **有界的桶式缓冲**，达到上限即刷

## 3. 串表

```
\Device\cimfs          \Device\cimfs\control      \DosDevices\CimfsControl
\Device\MountPointManager
$INDEX_ALLOCATION      :$DATA
D:P(A;;GA;;;SY)(A;;GA;;;BA)
\Registry\Machine\System\CurrentControlSet\Control\Class
%wZ\%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x
```

`$INDEX_ALLOCATION` 与 `:$DATA` 是 **NTFS 流名**：镜像内容存在宿主 NTFS 上的命名流里，
`%wZ\%08x-...` 是镜像 ID 的 GUID 文本形式。

## 4. 判断

**CimFS（Container Image File System）驱动**：容器镜像的分层只读文件系统。

1. 把容器镜像存成宿主 NTFS 上的**命名流**（`$INDEX_ALLOCATION` / `:$DATA`）；
2. 通过 `ZwCreateSection` + `MmMapViewInSystemSpaceEx` 把镜像映射进系统空间，按需刷（Cc* 函数）；
3. `FsRtlGetFileExtents` 让镜像直接按物理簇读，避免额外拷贝；
4. 注册为正式文件系统（`IoRegisterFileSystem` + VPB 自旋锁），对上层是真正可挂载的卷；
5. 设备与控制通道都用 SDDL 加固（仅 SYSTEM/Administrators），IOCTL 再做一次 `IoValidateDeviceIoControlAccess`；
6. ETW 计数器反映**有界桶缓冲**的刷写压力（`NumBucketLimitReached`）。

## 5. 已知缺口

- 镜像的元数据格式（CIM 格式的区段表/索引）
- 分层（layer）合并语义
- VPB 挂载/卸载时序
- 桶缓冲的容量与刷写策略
- IOCTL 集合

## 6. 重写状态

已落地 src/cimfs/cimfs.c：文件系统注册骨架 + **命名流（$INDEX_ALLOCATION/:$DATA）镜像描述** +
**区段映射（section + system-space view）** + **SDDL 加固设备 + IOCTL 双层校验** +
**有界桶缓冲（含 NumBucketLimitReached 语义）** + 目录变更通知；编译检查通过，0 警告。