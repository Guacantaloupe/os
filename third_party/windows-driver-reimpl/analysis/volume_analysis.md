# volume.sys 逆向分析记录

目标文件：`C:\Windows\System32\drivers\volume.sys`（53.4 KB 文件，但**实际代码仅 ~0x560 字节**，其余为对齐填充）
身份：**卷设备栈上层过滤 shim**——并非卷类驱动本体（那是 volmgr/volmgrx）。Boot 启动、正在运行。纯 WDM。

## 结构

- `DriverEntry`(0x7078)：`AddDevice=0x6010`；28 个 MajorFunction 全部 = 0x1010（下传）；`IRP_MJ_PNP=0x6170`；`DriverUnload=0x6160`（空函数）
- 设备扩展 0x18 字节：`{Self(+0x00), LowerDevice(+0x08), UsageCount(+0x10)}`

## 行为

| 函数 | 行为 |
|---|---|
| 0x1010 默认分发 | 跳栈 + `IofCallDriver(ext->LowerDevice)` |
| 0x6010 AddDevice | IoCreateDevice(ext=0x18, type=**0x2D**, SECURE_OPEN) → Attach → 继承 Lower 的 DeviceType；`Flags |= 0x10 (DO_VERIFY_VOLUME)`；并入 Lower 的 `0x6000`（POWER_PAGABLE\|INRUSH）与 PDO 的 `Characteristics & 0x5010F`；清 INITIALIZING |
| 0x6170 PNP | START→0x61dc；REMOVE→0x62e0；USAGE_NOTIFICATION→0x6220；SURPRISE_REMOVAL/其他→下传 |
| START 路径 | `IoForwardIrpSynchronously(Lower, Irp)` → 读 Irp->IoStatus.Status → IoCompleteRequest |
| 0x62e0 REMOVE | 下传 → IoDetachDevice → IoDeleteDevice(Self) |
| 0x6220 USAGE_NOTIFICATION | 先 `IoForwardIrpSynchronously`；成功且 `Type==1`（dump 文件）时：`InUse=TRUE` → `lock xadd UsageCount,+1`，0→1 跳变**清除 DO_POWER_PAGABLE**（位 0x0D）；`InUse=FALSE` → 减 1，1→0 跳变**恢复 DO_POWER_PAGABLE** |

## 要点

这个驱动的存在意义：当卷上有崩溃转储/分页文件时，整个卷栈必须常驻内存（不可分页）。它用 interlocked 计数跟踪 dump 使用者数量，在 0↔1 跳变点切换 `DO_POWER_PAGABLE`。53KB 的文件里真正的逻辑不到 600 字节——Boot 驱动不等于大驱动。

## 剔除

GS cookie、CFG、重定位填充。

## 符号地址表（PDB 实证，第 60 轮补录）

| 符号 | RVA |
|---|---|
| VolumePassThrough | 00000001`40001010 |
| _report_gsfailure | 00000001`40001050 |
| guard_check_icall_nop | 00000001`40001070 |
| _security_check_cookie | 00000001`40001090 |
| guard_dispatch_icall_nop | 00000001`400010d0 |
| guard_xfg_dispatch_icall_nop | 00000001`40001100 |
| load_config_used | 00000001`40002000 |
| _security_cookie | 00000001`40003000 |
| _security_cookie_complement | 00000001`40003008 |
| HotPatchSpareGlobals | 00000001`40003020 |
| _imp_IoDeleteDevice | 00000001`40005000 |
| _imp_IoForwardIrpSynchronously | 00000001`40005008 |
| _imp_IoAttachDeviceToDeviceStack | 00000001`40005010 |
| _imp_IoCreateDevice | 00000001`40005018 |
