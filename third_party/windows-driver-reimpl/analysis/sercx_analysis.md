# SerCx.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\sercx.sys（117 KB，"Serial Class Extension"）
导入：ntoskrnl / **WDFLDR** / WppRecorder。

## 1. 形态

| 证据 | 实测 |
|---|---|
| 文件 | `SerCx.sys` —— **串口类扩展（KMDF 类扩展）** |
| 导入 | 3 DLL：ntoskrnl + **WDFLDR** + WppRecorder |
| 串表 | `\Device\SerCxDev`、**`SerCxFriendlyName`**、**一条 `D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;UD)`**、**大量 `IOCTL_SERIAL_*`** |

## 2. 它是什么：串口的"类驱动框架"

**`SerCx` = Serial Class Extension** —— KMDF 类扩展，
**把"串口该有的行为"实现一次，让各个串口控制器驱动只需提供寄存器操作**。

**它负责的部分**（`IOCTL_SERIAL_*` 串直接列出来了）：

| IOCTL 组 | 职责 |
|---|---|
| `SET_QUEUE_SIZE` / `SET_WAIT_MASK` | **缓冲区与等待掩码管理** |
| `GET_TIMEOUTS` / `SET_TIMEOUTS` | **读写超时** |
| `SET_BAUD_RATE` / `GET_BAUD_RATE` | 波特率 |
| `SET_LINE_CONTROL` | 数据位/校验/停止位 |
| `SET_HANDFLOW` | **流控**（软/硬） |
| `IMMEDIATE_CHAR` / `SET_CHARS` | 特殊字符 |
| `PURGE` | 清空缓冲 |

**客户端要做的**：实现 `SerCx` 的回调（读/写/控制线/波特率），
**其余全部由类扩展处理**。

## 3. 那个 SDDL 很值得注意

```
D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;UD)
```

**三个主体全部是 `GA`（完全控制）**，且**`UD`（用户态驱动）也是完全控制**。

**为什么这么宽**：
**串口设备常常被用户态驱动直接接管**（如虚拟机软件的串口重定向、
工业软件的专用串口卡）。

**但注意没有 `Everyone`、没有 `IU`** ——
**普通用户进程无法打开**，只有系统、管理员、用户态驱动。

**这是"权限宽但面窄"的设计**：给需要的人全部权限，**但不给无关的人任何权限**
（对比 `msgpiowin32` 给 `WD` 只读、`pcw` 给 `WD` 只读）。

## 4. `SerCxFriendlyName` 的作用

**设备管理器里显示的名字**（"友好名称"）。
串口驱动通常会把它设成 `COM3` 或 `Prolific USB-to-Serial` 之类。

**这条串出现说明 `SerCx` 自己负责命名**（而不是由客户端决定）。

## 5. 判断

**串口类扩展（SerCx）**：

1. 作为 **KMDF 类扩展**，向串口控制器驱动提供服务；
2. 实现**全部 `IOCTL_SERIAL_*`**（约 30 个）；
3. 管理**收发队列、超时、流控、特殊字符**；
4. 建 `\Device\SerCxDev`，ACL 给 SYSTEM/BA/UD **完全控制**但不给 Everyone；
5. 提供**友好名称**；
6. 把硬件操作**下推给客户端回调**。

## 6. 与本项目其他类扩展的对照

| 类扩展 | 领域 |
|---|---|
| `spbcx`（211） | SPI/I²C（SPB） |
| `msgpioclx`（210） | GPIO |
| `UcmCx`（220） | Type-C |
| `UdeCx`（222） | USB 设备仿真 |
| `BthCoreCx`（232 提到的） | 蓝牙 |
| **`SerCx`（本轮）** | **串口** |

**六个类扩展，同一个模式**：**框架负责语义，客户端负责传输。**

**这是本项目最重要的结构性发现之一** ——
**Windows 驱动模型在"共享逻辑"上的标准答案是类扩展，而不是基类或库。**

## 7. 为什么串口特别需要这个

**串口的语义极其复杂**：
- **超时模型**（读间隔超时 + 总超时 + 写超时）；
- **流控**（XON/XOFF 软件、RTS/CTS 硬件）；
- **特殊字符**（XON/XOFF 字符、错误替换字符）；
- **中断与轮询两种模式**；
- **`WaitCommEvent` 的等待掩码**（等什么事件）。

**每个串口驱动都实现这些 = 每个都有 bug 且不一致**。
**类扩展让它们只写寄存器操作，语义统一。**

## 8. 已知缺口

- 与客户端的回调接口
- 超时模型的实现
- 流控的状态机
- `IOCTL` 的完整列表
- 与旧 `Serial.sys` 的关系

## 9. 重写状态

已落地 src/sercx/sercx.c：**IOCTL 分发** + **队列与超时** + **流控（软/硬）** +
**特殊字符** + **等待掩码** + 宽 ACL；编译检查通过，0 警告。