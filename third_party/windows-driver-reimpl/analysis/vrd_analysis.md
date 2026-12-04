# vrd.sys (VirtualRender) 逆向分析记录

目标文件：`C:\Windows\System32\DriverStore\FileRepository\vrd.inf_amd64_4dd0e6d66a75bb7e\vrd.sys`（52 KB，PE32+ x86-64）
身份：**WDDM "Virtual Render" 注册 shim**——本身不创建设备、不处理 IRP，唯一职责是把一个回调表注册进 dxgkrnl。纯 WDM（仅导入 ntoskrnl）。

## 关键字符串

- `\Device\DxgKrnl`（要打开的设备）
- `\Registry\Machine\System\CurrentControlSet\Services\DXGKrnl`（ZwLoadDriver/ZwUnloadDriver 的服务路径）
- 池标签 `'VRDE'`（上下文分配）、`'Dlmp'`（路径缓冲）

## 执行流程

1. **DriverEntry**(0x12f0)：栈上构建 0x608 字节注册表（版本 `0x11007` + ~45 个回调槽，绝大多数是桩），调用注册函数 0x18a0。
2. **注册**(0x18a0)：
   - 版本白名单校验（0x1052/0x1053/0x2005/0x300e/0x4002/0x4003/0x5023/0x6003/0x6010/0x6011/0x700a/0x8001/0x9006/0xa00b/0xb004/0xc004/0xd001/0xe003/0xf003/0x10004 或 ≥0x11007），否则 `STATUS_REVISION_MISMATCH`
   - 加载并打开 dxgkrnl（0x1700）
   - 选 IOCTL（0x15c0）：OS ≥ 6.2 → `0x230047`，否则 `0x23003f`
   - 同步内部 IOCTL（0x801c）：8 字节输出 = dxgkrnl 注册入口函数指针；`STATUS_INVALID_DEVICE_REQUEST` 且当前是新码时回退旧码重试
   - 保存表槽 0x10 原值到全局，替换为调用约定 shim（0x8120）
   - 调用 dxgkrnl 入口点 `(DriverObject, RegistryPath, &table)`
   - 失败且是自己加载的 dxgkrnl → `ZwUnloadDriver`
3. **加载/打开**(0x1700)：ZwLoadDriver（容忍 `STATUS_IMAGE_ALREADY_LOADED`）→ `IoGetDeviceObjectPointer(\Device\DxgKrnl, GENERIC_ALL)`，最多 10 次重试、间隔 5ms（仅当加载返回 ALREADY_LOADED 时才重试）；打开失败时若自己加载则卸载；成功时返回 SUCCESS（自己加载）或 IMAGE_ALREADY_LOADED（已在）。
4. **shim**(0x8120)：把栈上第 12 个参数搬到第 5 个参数位，尾调保存的原槽 0x10 函数——为 dxgkrnl 不同版本回调签名差异做适配。

## 注册表回调（全部原样复刻）

| 槽 | 函数 | 行为 |
|---|---|---|
| 0x08 | 0x1170 | 分配 0x260 字节上下文（'VRDE'），+0x258 存父指针，经 arg2 返回 |
| 0x10 | 0x1240 | 拷贝 0x230 字节描述 + 0x18 字节附加，清零两个输出 dword |
| 0x18 | 0x1230 | return 0 |
| 0x20 | 0x1200 | ExFreePoolWithTag('VRDE') |
| 0x290 | 0x8010 | return 0 |
| 其余 ~40 槽 | 0x11d0/0x11e0/0x11f0 | 桩：NOT_SUPPORTED / void / FALSE |

## 剔除

CPU 特性检测（cpuid/xgetbv 热补丁初始化）、GS cookie、fothk 节。

## 符号地址表（PDB 实证，第 60 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`c0001010 |
| _cpu_features_init | 00000001`c0001020 |
| _GSHandlerCheck | 00000001`c00010dc |
| _GSHandlerCheckCommon | 00000001`c0001100 |
| VrdAddDevice | 00000001`c0001170 |
| VrdQueryDependentEngineGroup | 00000001`c00011d0 |
| VrdSubmitCommandVirtual | 00000001`c00011d0 |
| VrdResetFromTimeout | 00000001`c00011d0 |
| VrdDescribeAllocation | 00000001`c00011d0 |
| VrdQueryDeviceDescriptor | 00000001`c00011d0 |
| VrdDestroyDevice | 00000001`c00011d0 |
| VrdDestroyAllocation | 00000001`c00011d0 |
| VrdQueryEngineStatus | 00000001`c00011d0 |
| VrdBuildPagingBuffer | 00000001`c00011d0 |
