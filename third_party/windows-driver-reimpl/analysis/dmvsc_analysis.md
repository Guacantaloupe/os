# dmvsc.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\dmvsc.sys`（128 KB，**"Dynamic Memory"** 10.0.26100.5074）
`.text` 9527 字节。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Dynamic Memory"** |
| 导入 DLL | ntoskrnl(48) + **`vmbkmcl.sys`(11)** + WDFLDR(5) |
| 串表 | **性能计数器与任务名**（见下） |

## 2. 决定性导入 → 机制

**① VMBus 通道（`vmbkmcl.sys` = VMBus KMCL 库）**
`VmbChannelAllocate`/`Enable`/`Disable`/`Cleanup`、`VmbChannelGetRingBuffer`/`GetPointer`/`SetPointer`、
`VmbChannelInitSetRingBufferPageCount`、`VmbChannelInitSetStateChangeCallbacks`、
`VmbChannelInitSuppressQueueManagement`、`VmbChannelSendInterrupt`
→ 这是一个 **VMBus 客户端**，与宿主上的动态内存服务通信（环形缓冲 + 中断 + 状态回调）。

**② 热添加物理内存**
**`MmAddPhysicalMemory`**（把物理页范围加进系统）、`MmAllocateNodePagesForMdlEx`/`MmFreePagesFromMdl`、
`ZwManagePartition`（内存分区）、`MmProbeAndLockPages`/`MmMapLockedPagesSpecifyCache`
→ **热添加（hot add）**路径：从宿主拿到的页交给内核。

**③ 性能计数器（PCW）**
`PcwRegister`/`PcwCreateInstance`/`PcwCloseInstance`/`PcwUnregister`
→ 向性能监视器暴露动态内存统计（串表里的计数器描述印证）。

**④ 其它关键**
`ZwQueryLicenseValue`（许可上限——虚拟化授权决定可用内存）、`ZwPowerInformation`（第 4 例走 Zw 层）、
`\KernelObjects\LowMemoryCondition`（低内存事件，触发气球回收）、
`Kernel-MaxPhysicalPage`/`Kernel-WindowsMaxMemAllowedx64`（内核变量名，用于读上限）、
工作项 + 系统线程 + fast mutex（异步协议处理）、ETW 提供方
`Microsoft-Windows-Hyper-V-Guest-Drivers-Dynamic-Memory`。

## 3. 串表给出的协议任务（等于流程图）

```
Create KMCL channel → Create channel and worker → Protocol negotiation
Query NUMA node count → Query license limit
Hot add memory range(s) → Unballoon memory → Remove memory
```

## 4. 判断

**Hyper-V 动态内存集成服务**：
1. 通过 `vmbkmcl` 建 KMCL 通道，与宿主协商协议版本；
2. 读许可与 NUMA 信息（`ZwQueryLicenseValue`、`NtQuerySystemInformation`）；
3. 收到"热添加"消息 → `MmAddPhysicalMemory` 把页加入；收到"气球/移除" → 释放页归还；
4. 监听 `\KernelObjects\LowMemoryCondition` 主动气球回收；
5. 用 PCW 暴露统计；ETW 记录协议事件。

## 5. 已知缺口

- 协议消息格式（每条任务的消息 ID 与载荷）
- 注册表值（PageCount/MinPageCount/SupportsHotAdd 等 11 个）的语义
- 气球算法的目标页计算
- KMCL 环形缓冲的页数策略
- PCW 计数器集合定义

## 6. 重写状态

已落地 `src/dmvsc/dmvsc.c`：KMCL 通道初始化骨架（本地声明 Vmb* 原型）+ 热添加/气球路径 +
PCW 注册 + 低内存事件 + 工作项 + 注册表配置；编译检查通过，0 警告。**骨架级**。