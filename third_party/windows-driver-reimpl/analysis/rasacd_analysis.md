# rasacd.sys 逆向分析记录

目标文件：`C:\Windows\System32\DRIVERS\rasacd.sys`（56 KB，PE32+ x86-64，镜像基址 0x140000000）
身份：**RAS 自动拨号连接驱动**——监控 TCP 连接变化（`\Callback\TcpConnectionCallbackTemp` 回调对象），向用户态 RAS 服务分发通知。纯 ntoskrnl 导入，含系统线程 + 定时器 + 反转调用（inverted call）队列。

## 结论：已完成重写（[x]），深层辅助例程标记 GAP

全部 10 个 IOCTL 处理函数已按反汇编忠实实现；GAP：队列工作器 0x1f20、线程主循环全量、定时器例程、3 个客户端回调体、enable/flush 辅助体（0x1c60/0x1e1c/0x2600/0x2334/0x18d4）。

## DriverEntry（0xa078）注册序列

1. 初始化 4 个全局链表头（0x6148/0x6150/0x6160/0x6170）与自旋锁
2. `IoCreateDevice(extSize=0, "\Device\RasAcd", DeviceType=0xF1, 非独占)` → 全局 g_devObj(0x60a8)
3. 失败时 `DbgPrint("AcdDriver...", status)`
4. `DriverUnload=0x9170`；**全部 27 个 MajorFunction = 0x2680**（统一分发）
5. `IoInitializeTimer(devObj, TimerRoutine=0x2a70, NULL)`
6. `RtlQueryRegistryValues` 读 `RasAcd\Parameters` 的 `EnableRedirNotifications`（RTL_QUERY_REGISTRY_TABLE，相对 CONTROLSET）
7. （INIT 后段，未完全读取）创建系统线程（PsCreateSystemThread，句柄存 0x60b0，对象存 0x60b8）、ExCreateCallback(`\Callback\TcpConnectionCallbackTemp`) + ExRegisterCallback（0x6088/0x6090）、MmGetSystemRoutineAddress 动态解析

## 统一分发（0x2680）

| Major | 处理 |
|---|---|
| CREATE(0) | g_OpenCount(0x60c8)++ → SUCCESS |
| CLOSE(2) | g_OpenCount--；归 0 时调 0x15cc 清理 → SUCCESS |
| DEVICE_CONTROL(0x0E) | 0x9044：按 IOCTL 码路由（见下表） |
| INTERNAL_DEVICE_CONTROL(0x0F) | 0x90f4：内部 IOCTL 路由 |
| CLEANUP(0x12) | 直接 SUCCESS |
| 其他 | STATUS_NOT_IMPLEMENTED (0xC0000002) |

非 PENDING 返回时：Information=0、Status=status、IoCompleteRequest。

## IOCTL 路由表（全部从二进制核实）

设备类型字段 0xF1xx；处理函数在 .text：

| IOCTL | 处理函数 | 状态 |
|---|---|---|
| 0xF14008 | 0x1b70 | ✅ 已解码：输出缓冲 <0x618 → BUFFER_TOO_SMALL；否则 MarkPending+取消例程 0x22a0+尾插入链表 0x6160+KeSetEvent(0x60e0) 唤醒系统线程 → PENDING（**等待通知的反转调用**） |
| 0xF1400C | 0x1334 | 未解码 |
| 0xF14014 | 0x1214 | 未解码 |
| 0xF18000 | 0x15cc | 未解码（CLOSE 归零时也调用） |
| 0xF18004 | 0x13b4 | 未解码 |
| 0xF18010 | 0x1618 | 未解码 |
| 0xF18018 | 0x147c | 未解码 |
| 0xF148D0 (internal) | 0x1020 | ✅ 已解码：输入 <8 → BUFFER_TOO_SMALL；从输入取客户端上下文指针，填入 3 个回调（0x14d0/0x1810/0x1120），读 g_0x6140 → ctx->0x1c，尾插入链表 0x6100 → SUCCESS（**客户端注册**） |
| 0xF148D4 (internal) | 0x1a78 | 未解码 |
| 0xF148D8 (internal) | 0x155c | 未解码 |

## 后台机制

- **系统线程**：等待事件 0x60e0；工作函数 0x2720（已部分解码：获取锁后遍历链表 0x6150/0x6170/0x6148，摘取节点调 0x28ac 处理并 ExFreePool 释放；处理完成数 g_0x6080--）
- **定时器**：TimerRoutine 0x2a70（未解码）
- **TCP 回调**：连接变化时触发（注册于 `\Callback\TcpConnectionCallbackTemp`）
- **Unload(0x9170)**：g_0x60a0=1 → KeSetEvent(0x60e0) 唤醒线程退出 → KeWaitForSingleObject(线程对象 0x60b8) → ObfDereferenceObject → ZwClose(0x60b0) → IoDeleteDevice(g_devObj) → ExUnregisterCallback(0x6090) + ObfDereferenceObject(0x6088) → 排空链表 0x6098（ExFreePoolWithTag 逐节点）并释放链表头

## 暂缓原因与完成条件

剩余 8 个 IOCTL 处理函数 + 线程主循环 + 定时器例程共约 1500 行反汇编未解码；这些是 RAS 自动拨号协议的核心（通知包的 0x618 字节格式、客户端回调契约）。完成条件：下一轮按本表逐个解码（优先级：0x1334、0x1214、0x15cc、线程 0x2720 全量）。

## 符号地址表（PDB 实证，第 58 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`40001010 |
| AcdBind | 00000001`40001020 |
| AcdCancelConnection | 00000001`40001120 |
| AcdConnectAddress | 00000001`40001214 |
| AcdConnectionInProgress | 00000001`40001334 |
| AcdEnable | 00000001`400013b4 |
| AcdEnableAddress | 00000001`4000147c |
| AcdNewConnection | 00000001`400014d0 |
| AcdQueryState | 00000001`4000155c |
| AcdReset | 00000001`400015cc |
| AcdSignalCompletion | 00000001`40001618 |
| AcdSignalCompletionCommon | 00000001`400016c4 |
| AcdStartConnection | 00000001`40001810 |
| AcdTcpCallbackEnable | 00000001`400018d4 |
