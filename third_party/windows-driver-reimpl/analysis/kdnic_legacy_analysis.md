# kdnic_legacy.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\kdnic_legacy.sys`（64 KB，**"Microsoft Kernel Debugger Network Miniport"**）
`.text` 9079 字节。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Microsoft Kernel Debugger Network Miniport"** |
| 依赖 | 只从 `NDIS.SYS` 取**一个**函数 `NdisAllocateRWLock` → NDIS 依赖是**薄壳** |

## 2. 决定性证据：调试器传输

```
KdPollBreakIn            ← 轮询是否有"中断进入调试器"的请求
DbgBreakPointWithStatus  ← 收到请求后直接断点
```

这两条同时出现，基本唯一地指向**内核调试器的网络传输层**：调试通路不能依赖普通驱动栈，
必须自己轮询 break-in 标志，命中即断点。这也解释了全部其它导入的选择：

| 导入 | 为什么调试路径必须要它 |
|---|---|
| **SLIST**（`ExpInterlockedPushEntrySList`/`PopEntrySList`/`FlushSList`） | 无锁栈式队列，调试路径里不能阻塞 |
| **NPaged lookaside**（`ExInitialize/AllocateFrom/FreeTo/Delete`） | **不能按需分配**：调试时堆可能不可用，必须预分配后循环复用 |
| `MmGetVirtualForPhysical` | 预分配缓冲的物理→虚拟映射（DMA 描述符） |
| `KeFlushQueuedDpcs` | 卸载前把排队 DPC 排空 |
| `KeDelayExecutionThread` + `ExSetTimerResolution` | 轮询间隔与高分辨率定时 |
| `EtwRegister/WriteTransfer/SetInformation/Unregister` | 传输层自身诊断 |
| `IoCreateDevice`/`Attach`/`Detach`/`Delete`、`IofCallDriver`、`PoStartNextPowerIrp` | 常规设备栈与电源 |
| `RtlQueryRegistryValues` + `RtlInitUnicodeString` | 从注册表读 MAC/IP/端口等配置 |
| `MmGetSystemRoutineAddress` | 跨版本入口解析 |

## 3. 判断

1. `DriverEntry` 建控制设备并挂到下层（NDIS 迷你端口设备之上）；
2. 用**预分配的 lookaside 块**构成包缓冲池；
3. **SLIST** 作无锁收发队列；
4. 轮询循环：`KeDelayExecutionThread(短)` → `KdPollBreakIn()` → 命中则 `DbgBreakPointWithStatus()`；
5. 收发包通过 `NdisAllocateRWLock` 保护的共享状态；
6. `MmGetVirtualForPhysical` 把预分配缓冲的物理地址转成虚拟地址填入 DMA 描述符。

## 4. 已知缺口

- KDNET 包头格式与握手（版本协商）
- 预分配缓冲的大小与数量
- 轮询间隔的具体值
- `NdisAllocateRWLock` 保护的数据结构
- 与 `kdnet.dll`/`kd_02_*.dll` 的用户态协议

## 5. 重写状态

已落地 `src/kdnic_legacy/kdnic_legacy.c`：lookaside 缓冲池 + SLIST 队列 + 轮询循环（`KdPollBreakIn` →
`DbgBreakPointWithStatus`）+ 设备栈 + 注册表配置骨架；编译检查通过，0 警告。