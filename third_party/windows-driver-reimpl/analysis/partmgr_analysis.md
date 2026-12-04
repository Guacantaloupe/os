# partmgr.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\partmgr.sys（235 KB，"Partition driver" 10.0.26100.8875）
.text 75316 字节。**没有 partmgr 自己的 INF**（由磁盘类安装器 c_diskdrive.inf / c_nvmedisk.inf /
c_scmdisk.inf / c_smrdisk.inf 作为上层过滤器引用），所以 Class= 不可归属。

## 1. 形态

- FileDescription：Partition driver
- 导入：146 个 / 3 个 DLL —— ntoskrnl(143) + HAL(1) + WMILIB(2)

## 2. 导入表 -> 机制

1. 分区表与卷管理：IoReadPartitionTableEx（在 classpnp 侧）、IoCreateArcName（ARC 名，Itanium/EFI 遗留）、
   IoGetBootDiskInformationLite、ExIsSoftBoot
2. 安全：**RtlAddProcessTrustLabelAce**（进程信任标签 ACE）+ RtlSetSaclSecurityDescriptor /
   RtlSetDaclSecurityDescriptor / RtlAddAccessAllowedAce / RtlLengthSid / ObSetSecurityObjectByPointer / SeExports
   → 分区设备对象带**完整 ACL，且支持信任标签**（高安全场景）
3. 一致性校验：**RtlComputeCrc32** + RtlCompareMemory
4. 索引结构：AVL 通用表（分区/卷索引）
5. 电源：PoEnergyEstimationEnabled、PsUpdateComponentPower、PoStartNextPowerIrp/PoCallDriver/PoSetPowerState
6. 运行保护：缓存感知 rundown（ExInitialize/Acquire/Release/ReInitialize/SizeOf/WaitForRelease）
7. 其它：IoRegisterPlugPlayNotification（磁盘到达）、IoReportTargetDeviceChangeAsynchronous、
   IoInvalidateDeviceState、IoIs32bitProcess（32 位 IOCTL）、ZwSetValueKey/RtlWriteRegistryValue（策略落盘）

## 3. 串表（策略与限制）

```
ConflictPolicy      SanPolicy           VolumeManagerAltitudes
Stitched partition not supported
SnapshotDataCache   AttributesTableCache   EnableCounterForIoctl
Network storage on Adapter %u           PCI Slot %u     Integrated
 : Bus %u : Device %u : Function %u
```

- ConflictPolicy / SanPolicy：**存储区域网络（SAN）策略**——哪些磁盘允许挂载、是否只让基线磁盘在线；
- VolumeManagerAltitudes：卷管理器在过滤驱动栈中的**高度（altitude）**；
- "Stitched partition not supported"：不支持缝合分区（跨盘拼接）；
- Network storage / PCI Slot / Integrated：**存储拓扑的三种形态**（网络/iSCSI、PCI 插槽、板载），
  用于把磁盘归类并套用不同策略。

## 4. 判断

分区驱动（partmgr）：

1. 作为磁盘类的**上层过滤器**，把分区表解析成分区设备；
2. 用 SanPolicy/ConflictPolicy 决定**哪些磁盘可以被挂载**（SAN 环境下防止多主机同时挂同一 LUN）；
3. 给分区设备对象建带**进程信任标签**的 ACL；
4. 用 CRC32 校验分区信息一致性；
5. 识别存储拓扑（网络/iSCSI、PCI 插槽、板载）以套用策略；
6. 缓存感知 rundown 保护分区上下文。

## 5. 已知缺口

- SanPolicy / ConflictPolicy 的具体取值与判定顺序
- 分区表（MBR/GPT）解析细节（大量在 classpnp）
- 信任标签 ACE 的用法
- altitude 的具体数值与分配规则
- 缝合分区的判定

## 6. 重写状态

已落地 src/partmgr/partmgr.c：分区索引（AVL 式链表）+ **信任标签 ACE 构建** + CRC32 校验 +
San/Conflict 策略读取 + 存储拓扑归类 + 缓存感知 rundown；编译检查通过，0 警告。