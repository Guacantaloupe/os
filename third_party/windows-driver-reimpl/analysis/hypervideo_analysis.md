# hypervideo.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\hypervideo.sys`（128 KB，**"Microsoft VMBus Video Device Miniport Driver"** 10.0.26100.1150）
`.text` 7274 字节。INF：`wvmbusvideo.inf` → **Class = Display**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Microsoft VMBus Video Device Miniport Driver"** |
| INF `Class` | **Display** |
| 关键反常 | **没有任何 VMBus 通道导入**（无 `VmbChannel*`），却有 `\Device\DxgKrnl` 与 `IoGetDeviceObjectPointer` |

## 2. 导入表 → 机制

| 类别 | 导入 | 使能了什么 |
|---|---|---|
| **与显示栈通信** | `IoGetDeviceObjectPointer`（打开 `\Device\DxgKrnl`）、`IoBuildDeviceIoControlRequest`、`IoAllocateIrp`/`IoReuseIrp`/`IoFreeIrp`、`IofCallDriver`、`KeWaitForSingleObject` | **通过 DXGKrnl 的 IOCTL** 读写显示配置，而不是直接触碰 VMBus |
| **驱动加载** | **`ZwLoadDriver` / `ZwUnloadDriver`** | 自己**装载/卸载别的驱动**（用于按需加载显示合成器） |
| 运行保护 | `ExInitializeRundownProtection`/`Acquire`/`Release`/`WaitForRundownProtectionRelease` | 卸载安全 |
| 锁 | `ExAcquire/ReleaseFastMutex`（含 `Unsafe` 变体）、`KeEnter/LeaveCriticalRegion` | 配置表保护 |
| 异步 | `IoAllocate/Queue/FreeWorkItem`、`KeInitializeEvent`/`KeSetEvent`、`IoCancelIrp` | 工作项 + 取消 |
| MDL | `IoAllocateMdl`/`MmBuildMdlForNonPagedPool`/`IoFreeMdl` | 传递显示缓冲 |
| 其它 | `ZwOpenKey`/`ZwQueryValueKey`/`RtlQueryRegistryValues`、`RtlGetProductInfo`、`RtlGetVersion`、`KeDelayExecutionThread`、`__C_specific_handler`、`DbgPrint` | 配置、产品分支、延时、SEH |

## 3. 串表 = 配置面

```
\Registry\Machine\System\CurrentControlSet\Services\DXGKrnl
\Device\DxgKrnl
MonitorCount
Video\Virtualization
HorizontalSizeInCm / VerticalSizeInCm        ← 物理尺寸（EDID 用）
HorizontalResolution / VerticalResolution
HorizontalResolutionAuxiliary / VerticalResolutionAuxiliary
MaskWidth
InternalDisplay / VirtualModeSupport
HyperVNonStandardVideoResolution
```

## 4. 判断

**Hyper-V 虚拟视频设备迷你端口**（DXGKrnl 的迷你端口形态）：

1. 打开 `\Device\DxgKrnl`，用 IOCTL 把**虚拟显示器描述**交给内核显示栈（`MonitorCount` 决定虚拟显示器数量）；
2. 从注册表读分辨率与**物理尺寸（cm）**，合成 EDID 式的显示能力；
3. `HyperVNonStandardVideoResolution` / `VirtualModeSupport` 控制是否提供非标准模式；
4. 必要时 `ZwLoadDriver` 装载合成器驱动，卸载时 `ZwUnloadDriver`；
5. 全程 rundown 保护 + fast mutex 保护配置表。

**为什么不用 VMBus**：显示设备不需要独立通道——宿主侧的虚拟显卡已经由 VMBus 视频通道服务驱动，
本驱动只负责把"显示器能力"喂给 DXGKrnl。这与 storvsc/netvsc 走 VMBus 形成鲜明对比，
说明**同属 Hyper-V 家族，通信路径可以完全不同**。

## 5. 已知缺口

- 发给 DXGKrnl 的 IOCTL 码与结构
- EDID 合成的具体字段（时序表来源）
- `ZwLoadDriver` 加载的目标驱动名
- `RtlGetProductInfo` 的分支条件
- 多显示器（MonitorCount > 1）的分配策略

## 6. 重写状态

已落地 `src/hypervideo/hypervideo.c`：DXGKrnl 打开与 IOCTL 下发骨架 + 注册表配置读取 +
显示器能力结构 + rundown/fast mutex 保护 + 工作项；编译检查通过，0 警告。