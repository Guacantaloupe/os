# classpnp.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\classpnp.sys（515 KB，"SCSI Class System Dll" 10.0.26100.9974）
.text 272736 字节。**无 classpnp 自己的 INF**（inbox 组件，被各 SCSIAdapter 迷你端口包依赖）。

## 1. 形态

- FileDescription：SCSI Class System Dll
- 导入：**只有 2 个 DLL** —— ntoskrnl(187) + **ksecdd(4)**

## 2. 导入表 -> 机制

1. **经典 StartIo 队列**：IoStartPacket / IoStartNextPacket / IoSetStartIoAttributes（磁盘类驱动核心）
2. **取消安全队列**：IoCsqInitialize / InsertIrp / RemoveNextIrp + 取消自旋锁
3. **运行保护**：缓存感知 rundown 全套（ExInitialize/Acquire/Release/ReInitialize/SizeOf/WaitForRelease）
4. **SList 无锁栈**：ExpInterlockedPushEntrySList / PopEntrySList / FlushSList / QueryDepthSList、
   InitializeSListHead → SRB 空闲表
5. **分区表**：IoReadPartitionTableEx
6. **媒介变更通知（MCN）**：串表 MediaChangeNotification / AlwaysDisableMCN / AlwaysEnableMCN /
   AutoRunAlwaysDisable → 光盘/U 盘插入检测，且可被策略全局关闭
7. **空闲与电源**：IdleTimeoutInSeconds、DisableD3Cold、PoRegisterPowerSettingCallback、
   PoQueryWatchdogTime、PoStartNextPowerIrp/PoCallDriver/PoSetPowerState、KeSetCoalescableTimer
8. **I/O 归因**：IoRecordIoAttribution / IoGetIoAttributionHandle / IoGetPagingIoPriority /
   IoGetIoPriorityHint / IoPropagateIrpExtensionEx / IoSetGenericIrpExtension
9. **崩溃可诊断**：KeRegisterBugCheckReasonCallback / KeDeregisterBugCheckReasonCallback、
   IoAllocateErrorLogEntry / IoWriteErrorLogEntry
10. **密码学（ksecdd 4 个）**：BCryptCreateHash / BCryptHashData / BCryptFinishHash / BCryptDestroyHash
    → 对 SRB/数据做哈希（完整性/去重用途；与 storport 的 17 个形成对比：classpnp 只做哈希不做密钥）
11. **其它**：IoBuildPartialMdl、MmProbeAndLockPages、IoIs32bitProcess（32 位 SRB）、
    IoInvalidateDeviceRelations、IoSetHardErrorOrVerifyDevice、IoWMIDeviceObjectToProviderId/IoWMIWriteEvent

## 3. 串表

```
IdleTimeoutInSeconds   DisableD3Cold        IoThresholdTime
CopyOffloadMaxTargetDuration                IdlePrioritySupported
MMCDetectionState      MediaChangeNotification
AlwaysDisableMCN       AlwaysEnableMCN      AutoRunAlwaysDisable
Classpnp
```

`CopyOffloadMaxTargetDuration` 是**卸载复制（ODX）** 的时限参数——classpnp 负责 token 的生成与等待。

## 4. 判断

SCSI 类驱动库（classpnp）：

1. 为迷你端口提供统一的 StartIo 队列、SRB 提交/完成、错误重试与请求排队；
2. 解析分区表并按需暴露分区 PDO；
3. 处理媒介变更通知（可被注册表策略强制开/关）；
4. 空闲检测与 D3Cold 控制、监视器超时（PoQueryWatchdogTime）；
5. 支持卸载复制（ODX）与 I/O 优先级传播、I/O 归因；
6. 崩溃时通过 bugcheck 回调提供 SRB 状态；
7. 用 ksecdd 的哈希函数处理需要完整性的数据。

## 5. 已知缺口

- SRB 结构布局与各 opcode 的处理分支
- 错误重试策略（次数、退避、硬错误升级）
- MCN 的具体判定与媒体存在性查询
- ODX token 格式
- 哈希的具体用途
- 分区 PDO 的命名规则

## 6. 重写状态

已落地 src/classpnp/classpnp.c：StartIo 队列 + **取消安全队列** + **SList 空闲表** + 缓存感知 rundown +
MCN 策略四开关 + 空闲/D3Cold 参数 + ODX 时限 + 哈希桩；编译检查通过，0 警告。
骨架级（272 KB 的 SRB 分支只取主干）。