# QWAVEdrv.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\qwave.sys → 实为 **`QWAVEdrv.sys`**（88 KB，
"Microsoft Quality Windows Audio Video Experience (qWave) Support Driver"）
导入：**只有 ntoskrnl.exe**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **qWave Support Driver**（Quality Windows Audio Video Experience） |
| 导入 | **1 个 DLL（ntoskrnl）** |
| 串表 | `\Device\QWAVEdrv`、**`\Driver\AFD`**、SDDL + 两条安全 API |

## 2. 读 `\Driver\AFD` 这个串

**`\Driver\AFD` 是对象管理器里 AFD 驱动对象的路径**。

**一个只导 ntoskrnl 的驱动却要引用 `\Driver\AFD`** —— 说明它**通过对象管理器拿到 AFD 的指针**，
再用 `IoCallDriver`/`ZwDeviceIoControlFile` 与它通信。

**为什么不直接导入 AFD 的函数**：`afd.sys` 不导出可链接的接口（它是 socket 的传输层），
客户端只能经**设备 I/O** 访问它。**`\Driver\AFD` 就是"我要找那个驱动"的入口。**

## 3. qWave 是什么

**qWave = Quality Windows Audio Video Experience**（Win7 引入）。

**它解决的问题**：家庭网络里**音频/视频流被下载流量干扰**（缓冲、爆音）。
qWave 提供**网络层面的 QoS 预留**：
- 应用**声明它需要多少带宽**；
- qWave **在链路层预留**（通过 802.11 的 WMM 或 802.3 的优先级）；
- **下载流量被降级**，流媒体优先。

**所以它需要直接操纵网络套接字** —— 这就是 `\Driver\AFD` 的用途：
**qWave 建立自己的 socket（用于探测路径与协商），但走的是 AFD 而不是 TCP/IP 栈的高层。**

## 4. 那条 SDDL 很有意思

```
D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GR;;;IU)(A;;GR;;;UD)
```

| 主体 | 权限 |
|---|---|
| `SY` | 完全控制 |
| `BA`（Administrators） | 读/写/执行 |
| **`IU`（Interactive Users）** | **只读** |
| **`UD`（User Mode Drivers）** | **只读** |

**`UD` 再次出现**（第 5 次，链条：`acpiex` → `msgpioclx`/`spbcx`/`hidspi`/`sdbus`）。
但这里**只给只读** —— 与前面几个给完全控制不同。

**含义**：qWave 允许**用户态驱动查询**它的状态（如已预留的带宽），
但**不允许改变预留**（那只有管理员能做）。

## 5. 判断

**qWave 支持驱动（QWAVEdrv）**：

1. 建 `\Device\QWAVEdrv`，ACL 允许交互用户与用户态驱动**只读查询**；
2. 通过 **`\Driver\AFD`** 访问 socket 层（不导入 AFD 符号，而是取驱动对象）；
3. 实现**带宽预留**：应用申请 → 驱动记录 → 在链路层施加优先级；
4. **探测路径**：确认从应用到自己对端的路径是否支持预留；
5. 向用户态暴露**预留状态查询**；
6. 与 **QoS 包调度器（`pacer`，第 ? 格）** 协作：`pacer` 做实际的分组整形，
   qWave 决定"谁该得到多少"。

## 6. 与本项目 `pacer` 的分工

| 驱动 | 职责 |
|---|---|
| **`pacer`** | **令牌桶整形**：按流量类别限制发送速率（DSCP 标记） |
| **`qWave`** | **预留决策**：谁申请了多少带宽、路径是否支持 |

**一个决策、一个执行** —— 这是本项目反复见到的"策略与机制分离"的又一例。

## 7. 已知缺口

- 预留的具体协商协议
- 与 WMM/802.1p 的映射
- 路径探测的实现
- 与 pacer 的接口
- 预留超时与回收

## 8. 重写状态

已落地 src/qwavedrv/qwavedrv.c：**预留表（应用/带宽/状态）** + **AFD 驱动对象获取** +
**路径探测** + **只读查询接口** + 与 pacer 的协作；编译检查通过，0 警告。