# vmbushid.sys 逆向分析记录

目标文件：`C:\Windows\system32\Drivers\vmbushid.sys`（71 KB，**"Microsoft VMBus HID Miniport"** 10.0.26100.1150）
`.text` 11703 字节。INF：`wvmbushid.inf` → **Class = HIDClass**（`{745A17A0-74D3-11D0-B6FE-00A0C90F57DA}`）。
硬件 ID：`VMBUS\{CFA8B69E-5B4A-4cc0-B98B-8BA1A1F3F95A}`。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Microsoft VMBus HID Miniport"** |
| INF `Class` | **HIDClass** |
| 导入 DLL | **只有 2 个**：ntoskrnl(33) + **HIDCLASS.SYS(1)** |
| 串表 | 全镜像仅 7 个可打印 UTF-16 串（都是版本资源）——**配置不来自串** |

## 2. 导入表 → 机制

**① HID 类关系（1 个导入定形态）**
`HIDCLASS.SYS!HidRegisterMinidriver` —— 它是 **HID 迷你驱动**，报告描述符/集合/IOCTL 面归 HIDCLASS。

**② 关键：没有 `VmbChannel*` 导入**
尽管名字叫 VMBus HID，33 个 ntoskrnl 导入里**没有任何 `vmbkmcl` 通道调用**。
说明 VMBus 传输由**父总线设备**承担，本驱动只做 HID 侧——与 hypervideo 同一现象（名字带 VMBus 但通信在别处）。

**③ 取消安全队列（`IoCsq*` 四件套）**
`IoCsqInitialize`、`IoCsqInsertIrp`、`IoCsqRemoveNextIrp` + `IoAcquireCancelSpinLock`/`IoReleaseCancelSpinLock`
→ HID 读请求长期挂起，必须用**取消安全队列**而不是手工取消例程。

**④ 移除锁 + 电源 + MDL**
移除锁三件套（`IoInitialize/Acquire/ReleaseRemoveLockEx`、`ReleaseRemoveLockAndWaitEx`）、
`PoStartNextPowerIrp`/`PoSetPowerState`/`PoCallDriver`、
`IoAllocateMdl`/`MmBuildMdlForNonPagedPool`/`MmMapLockedPagesSpecifyCache`/`MmUnmapLockedPages`（报告缓冲共享）、
`IoAllocateIrp`/`IoReuseIrp`/`IoFreeIrp`/`IoSetCompletionRoutineEx`/`IofCallDriver`（下发）、
`KeAcquireSpinLockRaiseToDpc`、`RtlGetVersion`。

## 3. 判断

**HID 迷你驱动（VMBus 枚举的 HID 设备）**：
1. `DriverEntry` 填 `HID_MINIDRIVER_REGISTRATION` 并调 `HidRegisterMinidriver`；
2. `AddDevice` 建 FDO、初始化移除锁与**取消安全队列**；
3. HIDCLASS 下发的读请求进 CSQ；数据到达（由父总线/VMBus 侧触发）时从 CSQ 取出并完成；
4. 报告缓冲通过 MDL 映射给调用方；
5. 电源路径转发 + `PoSetPowerState`。

## 4. 已知缺口

- `HID_MINIDRIVER_REGISTRATION` 回调集
- 与父总线（VMBus HID 通道）的接口：谁把 HID 报告送进来
- CSQ 的取出时机（工作项？DPC？父总线回调？）
- 电源子状态机

## 5. 重写状态

已落地 `src/vmbushid/vmbushid.c`：本地重建注册块 + `HidRegisterMinidriver` + 移除锁 + **取消安全队列** +
MDL 报告映射 + 电源分发；编译检查通过，0 警告。