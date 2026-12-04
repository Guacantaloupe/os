# sermouse.sys 逆向分析记录

> **第 78 轮更正**：初版（第 73 轮）把它判为"串口鼠标类驱动"。版本资源串实测为
> **"Serial Mouse Filter Driver"**，且注册表值多出一项 **`WaitEventMask`** —— 说明它是
> **串口端口设备之上的上层过滤驱动**，不是自建设备栈的类驱动。据此更正下述结构与两条 GAP。

目标文件：`C:\Windows\system32\drivers\sermouse.sys`（64 KB，串口鼠标类驱动）`.text` 7607 字节。

## 串表

```
Parameters / NumberOfButtons / SampleRate / WaitEventMask   ← 注册表标定
RtlQueryRegistryValuesEx（动态解析，一次取多项）
```

## 导入表（节选）

| 类别 | 导入 |
|---|---|
| **移除锁** | `IoReleaseRemoveLockEx`、`IoReleaseRemoveLockAndWaitEx` |
| **自旋锁** | `KeInitializeSpinLock`、**`KeAcquireSpinLockRaiseToDpc`**（在 DIRQL 下取锁，说明 ISR 直接处理串口数据） |
| IRP 生命周期 | `IoCancelIrp`、`IoFreeIrp`（取消挂起的读，典型串口轮询） |
| 电源 | `PoCallDriver` |
| 错误日志 | `IoWriteErrorLogEntry` |
| 设备 | `IoDetachDevice`（+ 未列出的 Create/Attach/Delete） |

## 结构判断

**串口鼠标过滤驱动（挂在串口端口设备之上，向 mouclass 上报）**：

1. 按 `NumberOfButtons` / `SampleRate` 注册表值标定（`SampleRate` 决定串口轮询率）；
2. 用**移除锁**保护：卸载与在途 IRP 并发；
3. `KeAcquireSpinLockRaiseToDpc` 在 ISR/DPC 层取锁处理串口字节流 —— 因为串口中断是 DIRQL；
4. `IoCancelIrp` + `IoFreeIrp`：取消挂起的读 IRP（串口读常常是长期挂起的）；
5. 通过 mouclass 的内部连接把 `MOUSE_INPUT_DATA` 交给类驱动；
6. `PoCallDriver` 走电源路径。

## 第 78 轮消掉的缺口

| 原缺口 | 证据 | 结论 |
|---|---|---|
| 驱动形态（类驱动 vs 过滤驱动） | 版本资源串 "Serial Mouse Filter Driver" | **上层过滤驱动**，不是自建栈的类驱动 |
| 串口读如何等待 | 注册表值 **`WaitEventMask`** + 动态解析的 `RtlQueryRegistryValuesEx` | 用 `IOCTL_SERIAL_WAIT_ON_MASK` 等事件掩码（EV_RXCHAR 等），而非忙轮询 |

## 已知缺口（剩余）

- 波特率与帧格式
- `SampleRate` 到轮询周期的换算
- 与 mouclass 的连接握手细节（`IOCTL_INTERNAL_MOUSE_CONNECT` 的服务回调）
- 电源子状态机

## 重写状态

已落地 `src/sermouse/sermouse.c`：移除锁 + DIRQL 自旋锁保护的报文解析 + 注册表标定 +
mouclass 服务回调（`MOUSE_INPUT_DATA` 上报）+ 挂起读取消骨架；编译检查通过，0 警告。