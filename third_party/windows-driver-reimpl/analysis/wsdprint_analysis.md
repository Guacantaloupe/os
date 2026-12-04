# WSDPrint.sys 逆向分析记录

目标文件：`C:\Windows\System32\DriverStore\FileRepository\wsdprint.inf_amd64_1f9e32519098c0b6\WSDPrint.sys`（56 KB，PE32+ x86-64，~65 个函数，纯 ntoskrnl 导入）
身份：**WSD（Web Services for Devices）打印设备功能驱动**——引用计数 IRP 重定向器 + 完整 PNP 状态机 + WMI 提供方。

## 分发注册（DriverEntry 0xa078）

PNP=0x8480、POWER=0x9570、CREATE=0x82d0、CLOSE=0x8250、READ/WRITE/DEVICE_CONTROL=0x8370（共享）、CLEANUP=0x13f0、SYSTEM_CONTROL=0x8c60、AddDevice=0x8010、Unload=0x8d00。注册表路径存入 'WsDP' 池全局。

## 设备扩展（0x190 字节，签名 'WsPF'）

| 偏移 | 字段 |
|---|---|
| +0x00 | 'WsPF' 签名 |
| +0x08/0x10/0x18 | Self / PDO / LowerDevice |
| +0x20/0x24 | State（0 初始,2 已启动,3 停止,4 查询移除,6 已移除）/ SavedState |
| +0x28 | 接口符号链接名（GUID `{550558F8-8CDF-4396-BAEA-A937CFF94D5A}`，.rdata 0x4508 实测） |
| +0x38 | Accepting（0=入队；非 0=快速完成） |
| +0x40/0x50 | IRP 队列 + 自旋锁 |
| +0x58/0x70 | DrainedEvent（refs→0 置位）/ IdleEvent（refs→1 置位，1→2 清除） |
| +0x88 | References（初值 1；0x161c 获取 / 0x15d4 释放） |
| +0x90/0x94 | 设备电源状态(初 1) / 系统电源状态(初 4) |
| +0x128 | WaitWakeIrp |

## 核心机制

- **引用计数**：每个分发入口 0x161c(+1，1→2 时清 IdleEvent)，出口 0x15d4(−1，→1 置 IdleEvent，→0 置 DrainedEvent)。QUERY_REMOVE 等 IdleEvent，REMOVE 等 DrainedEvent——优雅排空。
- **IRP 队列**(0x182c)：MarkPending → 锁内装取消例程(0x1320) → 处理取消竞态 → 尾插入队 → 返回 PENDING。取消例程：放取消锁→锁内摘链→CANCELLED 完成。
- **共享读写/IOCTL**(0x8370)：Accepting==0 → 入队；否则 READ/WRITE 成功 0 字节、DEVCTL `STATUS_INVALID_DEVICE_REQUEST`、state==6 `NO_SUCH_DEVICE`。
- **CLEANUP**(0x13f0)：按 FileObject 匹配取消队列中的 IRP。
- **PNP**：START=同步下传+启动处理(0x8a20 解析记录资源列表)；QUERY_REMOVE=state→4+等空闲+下传；REMOVE=state→6+排空+禁接口+等排干+下传+分离+释放+删设备；CANCEL_REMOVE=state 4→恢复+Accepting=1+排空；STOP=state→3+下传。
- **POWER**：state==6 → PoStartNext+NO_SUCH_DEVICE；state==0 → PoStartNext+跳栈+PoCallDriver；SET_POWER(D0) 完成挂起的 WaitWakeIrp；QUERY_POWER 用 PoRequestPowerIrp。

## 已知缺口（诚实记录）

- SET_POWER 系统态路径(0x9868)与 QUERY_POWER 的 PoRequestPowerIrp 细节(0x976c/0x93b8 尾部)只部分反汇编——重写中使用标准的"带完成例程下传"模式并标注 GAP
- START 的资源列表遍历仅用于调试日志，重写省略
- WPP 跟踪助手（0x1198/0x11c4/0x1264/0x12ac）无行为影响，省略

## 符号地址表（PDB 实证，第 64 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`c0001010 |
| PnPMinorFunctionString | 00000001`c0001020 |
| WPP_SF_ | 00000001`c0001198 |
| WPP_SF_D | 00000001`c00011c4 |
| WPP_SF_Dd | 00000001`c000120c |
| WPP_SF_q | 00000001`c0001264 |
| WPP_SF_s | 00000001`c00012ac |
| WSDPrintCanStopDevice | 00000001`c0001310 |
| WSDPrintCanRemoveDevice | 00000001`c0001310 |
| WSDPrintCancelQueued | 00000001`c0001320 |
| WSDPrintCleanup | 00000001`c00013f0 |
| WSDPrintDispatchPnpComplete | 00000001`c00015a0 |
| WSDPrintIoDecrement | 00000001`c00015d4 |
| WSDPrintIoIncrement | 00000001`c000161c |
| WSDPrintProcessQueuedRequests | 00000001`c0001658 |
| WSDPrintQueueRequest | 00000001`c000182c |
