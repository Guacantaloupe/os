# disk.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\disk.sys（PnP Disk Driver）
导入 DLL：只有 2 个 —— ntoskrnl.exe + CLASSPNP.SYS

## 1. 形态

- FileDescription：PnP Disk Driver
- 导入：ntoskrnl（约 60 个）+ CLASSPNP.SYS（类驱动库）
- 串表：\Device\Harddisk%d、CacheIsPowerProtected、UserWriteCacheSetting、RootPartitionMountable

## 2. 导入表 -> 机制

- CLASSPNP.SYS：磁盘类驱动库。disk.sys 只提供磁盘特有的策略，读写缓冲、SRB、媒介变更全部交给 classpnp。
- \Device\Harddisk%d：每个物理磁盘一个设备名（编号来自 IoGetConfigurationInformation）。
- 写缓存策略：CacheIsPowerProtected / UserWriteCacheSetting ——
  FUA（Force Unit Access）与写缓存的决策依据：如果缓存有掉电保护就可以不强制刷写。
- RootPartitionMountable：根分区可挂载标志（WinPE/恢复环境用）。
- ExUuidCreate + RtlStringFromGUID：为磁盘生成签名（用于分区表识别）。
- KeExpandKernelStackAndCalloutEx：栈扩容（磁盘栈可能很深）。
- IoSetHardErrorOrVerifyDevice：硬错误与校验弹窗目标设备。
- 特性门与诊断：Rtl*Feature* 七件套、Etw、WMI。

## 3. 判断

PnP 磁盘驱动：

1. 作为 classpnp 的下层，把物理磁盘暴露成 \Device\Harddisk%d；
2. 决定写缓存与 FUA 行为（依据缓存是否有掉电保护）；
3. 生成/读取磁盘签名；
4. 通过 IoInvalidateDeviceRelations 反映分区的到达与移除；
5. 硬错误重试与校验走 IoSetHardErrorOrVerifyDevice。

## 4. 已知缺口

- 磁盘签名结构（MBR/GPT 相关字段）
- FUA 与写缓存的具体判定公式
- 分区表的读取与合成分区 PDO
- 硬错误重试次数与超时
- CLASSPNP 的接口契约细节

## 5. 重写状态

已落地 src/disk/disk.c：Harddisk%d 设备命名 + 磁盘签名生成 + 写缓存/FUA 决策 + 分区关系通知 + 硬错误桩；
编译检查通过，0 警告。