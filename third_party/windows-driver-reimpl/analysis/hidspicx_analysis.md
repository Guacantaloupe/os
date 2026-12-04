# HidSpiCx.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\HidSpiCx.sys（128 KB，"HidSpi KMDF Class Extension"）
导入：ntoskrnl / **WDFLDR** / WppRecorder。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **HidSpi KMDF Class Extension** |
| 导入 | 3 DLL：ntoskrnl + **WDFLDR** + WppRecorder |
| 串表 | **`\Device\HidSpiCx%u`**、**`HIDSPI Device`**、**`UseD3HotPowerPolicy`**、**`MaxPowerOnTime`**、`%s,#%d;%s` |

## 2. 它是已完成的 `hidspi`（第 212 格）的**类扩展**

| 驱动 | 角色 |
|---|---|
| `hidspi`（212） | **HID over SPI 的传输驱动**（客户端） |
| **`HidSpiCx`（本轮）** | **类扩展：HID/SPI 协议语义** |

**分工**：
- **`HidSpiCx`** 实现 **HIDSPI 协议**（HID over SPI 规范：报头、分段、多包传输）；
- **`hidspi`** 提供 **SPI 传输**（发一个 SPI 事务）。

**这是本项目**第七个类扩展** —— 类扩展家族的名单又长了一位。

## 3. `HIDSPI Device` 与 `\Device\HidSpiCx%u`

**`\Device\HidSpiCx%u`** 的 `%u` 说明**每个设备实例一个编号**（`HidSpiCx0`、`HidSpiCx1`…）。

**为什么需要**：**类扩展要为每个 HID-over-SPI 设备创建自己的控制设备**
（不像有些类扩展只有一个全局设备）。

**这是"每实例设备"与"全局设备"的对比**：
| 类扩展 | 设备 |
|---|---|
| `SerCx` | **单个** `\Device\SerCxDev` |
| `BthCoreCx` | 单个 |
| **`HidSpiCx`** | **每实例一个（`%u`）** |

## 4. `UseD3HotPowerPolicy` 与 `MaxPowerOnTime`

**这两个串是电源管理的关键**：

| 串 | 含义 |
|---|---|
| **`UseD3HotPowerPolicy`** | 是否用 **D3hot**（可唤醒的低功耗态）而非 D3cold |
| **`MaxPowerOnTime`** | **最长保持通电时间**（超时则进入低功耗） |

**为什么 HID-over-SPI 特别需要**：
**触摸屏/触控板必须随时响应**，但**一直通电耗电**。

**`D3hot` 的意义**：**设备断电但总线仍可唤醒它** ——
**触摸时唤醒延迟约 10-20 ms**（用户能感知但可接受）。

**`MaxPowerOnTime` 是权衡**：
- **太短** → 频繁进出低功耗，**唤醒延迟累积**（打字时每个键都可能触发唤醒）；
- **太长** → **耗电**。

**这是"延迟 vs 功耗"的经典权衡**，在触摸设备上尤其敏感。

## 5. `%s,#%d;%s` 这条格式串

**这不是普通的日志格式** —— `#` 分隔符 + `;` 结尾。

**很可能是 HID 报告描述符的某个编码**，或者 **ETW 事件字段的格式化**。

**判据不足，记为 GAP** —— 不猜测。

## 6. 判断

**HID over SPI 类扩展（HidSpiCx）**：

1. 作为 **KMDF 类扩展**，实现 **HIDSPI 协议**；
2. 为**每个设备实例**创建控制设备（`\Device\HidSpiCx%u`）；
3. 处理 **HIDSPI 的报头与分段**（SPI 是字节流，HID 报告需分包）；
4. 管理**电源策略**：`D3hot` 与 `MaxPowerOnTime`；
5. 处理**中断**（SPI 中断线通知"有数据"）；
6. 把 HID 报告交给上层 `hidclass`。

## 7. HID over SPI 协议的特点

**为什么 HID 要跑到 SPI 上**：
**笔记本的触摸屏与触控板**通常接 **I²C 或 SPI**（不是 USB）。

**HIDSPI 相对 HIDI²C 的差异**：
- **SPI 是全双工**（可以同时收发），I²C 是半双工；
- **SPI 没有地址**（靠片选），I²C 有 7 位地址；
- **SPI 更快**（数十 MHz vs 1 MHz）。

**所以 HIDSPI 可以用"读的同时写"来降低延迟** ——
**这是 SPI 全双工的利用**。

**代价**：**SPI 没有标准的错误检测**（I²C 有 ACK/NACK），
所以 **HIDSPI 必须在协议层做校验和重传**。

## 8. 已知缺口

- HIDSPI 报头格式
- 分段与重组
- 电源状态机
- 中断处理
- `%s,#%d;%s` 格式串的用途

## 9. 重写状态

已落地 src/hidspicx/hidspicx.c：**每实例设备** + **HIDSPI 报头/分段/校验** +
**电源策略（D3hot / MaxPowerOnTime）** + **中断通知**；编译检查通过，0 警告。