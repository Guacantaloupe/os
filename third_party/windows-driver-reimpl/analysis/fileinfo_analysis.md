# fileinfo.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\fileinfo.sys（"FileInfo Filter Driver"）
无 INF；服务 Group 为 FSFilter 类（minifilter）。导入 DLL：ntoskrnl + **FLTMGR**。

## 1. 形态

- FileDescription：FileInfo Filter Driver
- 串表：`\Device\FileInfo` + `...\Session Manager\Memory Management\PrefetchParameters`
- **参数名全部以 FI 开头**，这本身就是设计说明：`FIPrefetchDelayMs`、`FIFSOpMaxBlockTimeMs`、
  `FIMaxQueryWorkers`、`FIForcedNameTracking`，以及 **`FIDbg*` 五个故障注入开关**

## 2. 导入表 -> 机制

1. **minifilter**：FltRegisterFilter/FltStartFiltering/FltGetFileNameInformation/FltGetVolumeFrom* /
   FltAllocateContext/Set/Get（实例/流/流句柄）+ FltCreateCommunicationPort
2. **名称追踪**：FltGetFileNameInformation + FltParseFileNameInformation + **IoReplaceFileObjectName** +
   **RtlUpcaseUnicodeChar**（大小写归一的名称表）
3. **索引结构**：**RtlRbInsertNodeEx**（红黑树）——按卷/流的名称索引
4. **预取（Prefetch）联动**：读到 `PrefetchParameters` 键 + **`PsSetCurrentThreadPrefetching`** +
   **`KeSetKernelStackSwapEnable`**（预取线程要用更小的栈、可换出）→
   它把**文件名**提供给预取器，让系统按名字提前读入
5. **安全**：手工描述符（RtlCreateSecurityDescriptor/Acl/AddAccessAllowedAce/LengthSid/
   AbsoluteToSelfRelativeSD/SetDaclSecurityDescriptor）+ ObOpenObjectByPointer + **ZwSetSecurityObject**
   → 给 \Device\FileInfo 设 ACL（用户态查询接口）
6. **诊断**：DbgPrint/DbgPrompt/KdDebuggerEnabled + **五个 FIDbg\* 故障注入开关**
   （流失败率/卷失败率/二次尝试）—— 说明这是**可按百分比注入故障**的测试向驱动
7. **线程/进程**：PsIsSystemThread、PsGetCurrentProcessId/ThreadId、ExGetPreviousMode、
   IoSetThreadHardErrorMode、IoGetCurrentProcess

## 3. 判断

**文件信息服务过滤器（fileinfo）**：为**预取与查询**提供文件名信息的 minifilter。

1. 挂载后跟踪每次创建/打开的**最终文件名**（`FltGetFileNameInformation` + 规范化大小写）；
2. 把名称按红黑树索引存起来，供 `\Device\FileInfo` 上的查询 IOCTL 返回；
3. 与**预取器**协作：`PsSetCurrentThreadPrefetching` + `PrefetchParameters` 键 + `FIPrefetchDelayMs`；
4. 用 `FIMaxQueryWorkers` 限制并发查询线程数，`FIFSOpMaxBlockTimeMs` 限制回调阻塞时长
   （minifilter 回调不能长时间阻塞，这个参数就是上限）；
5. `FIForcedNameTracking` 强制开启名称追踪（覆盖默认的按需策略）；
6. `FIDbg*` 五个开关可按百分比注入失败——**测试用**；
7. 设备 ACL 用 `SeExports` + 手工描述符设置。

## 4. 已知缺口

- 名称表的红黑树键与条目结构
- IOCTL 集合（查询名称、查询卷）
- 预取协作的确切数据流
- FIDbg* 的注入点
- FIMaxQueryWorkers 的默认值

## 5. 重写状态

已落地 src/fileinfo/fileinfo.c：minifilter 注册骨架 + **名称表（红黑树式链表）+ 大小写归一** +
**查询 worker 上限** + 回调阻塞上限 + 预取参数读取 + **故障注入开关（百分比）** + 设备 ACL 记录；
编译检查通过，0 警告。
## 第 140 轮补正（代理实测）

| 项 | 值 |
|---|---|
| 服务组 | **Group = FSFilter Bottom**，Type=2，**Start=0（boot）** —— 位于过滤栈**底部**，因此能看到最终解析后的路径 |
| FileVersion | 10.0.26100.1150 |
| 导入 | **143 个 / 2 DLL**：ntoskrnl(**97**) + FLTMGR(**46**) |
| .text | **12535**，PAGE 段 **45757** |

两处对本实现的重要更正：

1. **预取接口是 `PfFileInfoNotify`**（原实现只提了 `PsSetCurrentThreadPrefetching`）。
   `PfFileInfoNotify` 才是把文件信息直接告知预取器的入口；`PsSetCurrentThreadPrefetching`
   只是标记当前线程处于预取上下文。两者分工不同。
2. 另有 `PsIsCurrentThreadPrefetching`（查询）与 `FsRtlAreVolumeStartupApplicationsComplete`
   （等待卷启动应用完成——boot 启动的过滤器必须等这一条件）。

其它代理给出的新证据：`\FI_UNKNOWN`（未知流的占位名）、ETW 提供方
`fi:FileNameCreate`/`fi:FileNameRundown`/`fi:FileNameDelete`、SDDL
`D:P(A;;GA;;;SY)(A;;GA;;;BA)`、`FltGetDestinationFileNameInformation`（**重命名目的地**的名称）、
`FltAllocateExtraCreateParameterList`（ECP——与 bindflt 同样的手法）。