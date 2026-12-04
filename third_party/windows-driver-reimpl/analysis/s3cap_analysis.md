# vms3cap.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\vms3cap.sys`（57.4 KB，PE32+ x86-64，10.0.26100.1150，~15 个函数）
身份：**Microsoft S3 Emulated Device Cap Driver**——Hyper-V S3 模拟设备的"能力占位"驱动（capability stub）：其实际功能就是**绑定到设备本身**（使设备有驱动认领），不提供任何接口。
框架：真 KMDF（FxStub 样板），业务代码共两个函数。

## 全部业务逻辑（完整、无遗漏）

- `0xa03c` 真实 DriverEntry：WDF_DRIVER_CONFIG {Size=0x20, EvtDriverDeviceAdd=**0x7010**, EvtDriverUnload=NULL, Flags=0, PoolTag=**'vS3W'**(0x57335376)} → WdfDriverCreate
- `0x7010` EvtDriverDeviceAdd（全部）：**WdfDeviceCreate(&DeviceInit, NULL 属性, &out)** → 返回。无设备接口、无队列、无 IOCTL、无任何回调、无卸载例程

其余为 FxStub 绑定样板（0x1154 DriverEntry 包装/0x1314 BindClasses/0x149c InitTypes/0x1020 UnbindClass/0x12e0 Unload 包装）与 CRT/CFG 噪音。

## 结论

该驱动是"存在即功能"的占位驱动：S3 模拟设备只需要一个签名驱动绑定即完成设备契约（能力由总线/hypervisor 侧提供）。可观察契约 = 创建一个默认 KMDF 设备（FILE_DEVICE_UNKNOWN + SECURE_OPEN，KMDF 默认）并完成 PNP 挂载。

## 重写策略

WDM 直译：AddDevice 建无名 FDO + 附加 + 清初始化标志；PNP/POWER 默认下传；CREATE/CLOSE 成功。池标签按观察 'vS3W'（WDM 侧无池分配，仅记录）。

## 已知缺口

无（业务逻辑完整覆盖）。FxStub/CRT 按惯例剔除。

## 显示/设备回调地址（PDB 实证，第 47 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| 显示/VRAM | S3CapEvtDeviceAdd | 00000001`c0007010 |
| 设备/PNP | FxDriverEntry | 00000001`c0001120 |
| 设备/PNP | FxDriverEntryWorker | 00000001`c0001154 |
| 设备/PNP | S3CapEvtDeviceAdd | 00000001`c0007010 |
| 设备/PNP | DriverEntry | 00000001`c000803c |

## 符号地址表（PDB 实证，第 60 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`c0001010 |
| FxStubDriverUnloadCommon | 00000001`c0001020 |
| FxDriverEntry | 00000001`c0001120 |
| FxDriverEntryWorker | 00000001`c0001154 |
| FxStubDriverUnload | 00000001`c00012e0 |
| FxStubBindClasses | 00000001`c0001314 |
| FxStubInitTypes | 00000001`c000149c |
| guard_check_icall_nop | 00000001`c0001570 |
| _security_check_cookie | 00000001`c0001590 |
| guard_dispatch_icall | 00000001`c00015d0 |
| guard_dispatch_icall_nop | 00000001`c0001600 |
| guard_xfg_dispatch_icall_nop | 00000001`c0001630 |
| guard_dispatch_icall$thunk$10345483385596137414 | 00000001`c0002010 |
| load_config_used | 00000001`c0003000 |
