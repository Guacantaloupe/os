# BthMini.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\bthmini.sys（92 KB，"Bluetooth Transport Extensibility Miniport Driver"）
导入：ntoskrnl / WppRecorder / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Bluetooth Transport Extensibility Miniport Driver** |
| 导入 | 3 DLL：ntoskrnl + WppRecorder + **WDFLDR** |
| 串表 | **`BthCoreCx`**、**`Microsoft-Windows-Bluetooth-Bthmini/Operational`** 事件通道、`BthMiniVerifierDisable`、`ExpectedLengthMin`、`TELASSERT` |

## 2. 它是什么：蓝牙的"传输可扩展性"层

**`BthCoreCx`** 这个串是判据 —— **Bluetooth Core Class Extension**。

蓝牙栈的架构：

```
蓝牙配置文件（HFP/A2DP/HID…）→ 用户态
     ↑
bthport.sys（蓝牙端口驱动：L2CAP、HCI 命令）
     ↑
bthmini.sys（本驱动：传输可扩展性层）      ← 在这里
     ↑
传输驱动（USB: bthusb / UART: bthuart / SDIO: bthsdio）
     ↑
蓝牙控制器
```

**"Transport Extensibility"的含义**：蓝牙控制器有多种物理接口
（**USB、UART、SDIO、PCIe**），`bthmini` 提供**统一的传输抽象**，
让 `bthport` 不必关心控制器接在哪。

## 3. 与本项目已做的蓝牙驱动的关系

| 驱动 | 层 |
|---|---|
| `bthhfenum` | 蓝牙 HID（HOGP）枚举 |
| `hidbth` | 蓝牙 HID 迷你驱动 |
| **`bthmini`** | **传输可扩展性（本驱动）** |
| `BthA2dp`/`BthHFEnum` 等 | 配置文件（未做） |

**`bthmini` 是这些驱动中最底层的一个** —— 它直接面向控制器。

## 4. 串表解读

| 串 | 含义 |
|---|---|
| **`BthCoreCx`** | 类扩展名（本驱动是其客户端/实现） |
| **`Microsoft-Windows-Bluetooth-Bthmini/Operational`** | **ETW 事件通道**（运维日志） |
| `BthMiniVerifierDisable` | **关闭验证器**的开关（Driver Verifier 会额外检查此驱动） |
| `ExpectedLengthMin` | **HCI 事件的最小长度**校验 |
| `TELASSERT` | 内核完整性断言（**第四次出现**） |

## 5. `ExpectedLengthMin` 是蓝牙特有的校验

**HCI（Host Controller Interface）事件有严格长度**：
每个事件码对应固定的载荷长度（如 `Command Complete` 有 N 个字节）。

**控制器可能发来长度不符的事件**（固件 bug、线路干扰）。
**驱动必须校验 `ExpectedLengthMin`**，否则会把垃圾当参数解析。

**这是 HCI 层最重要的健壮性检查之一** —— 一个坏长度的包可能导致上层解析越界。

## 6. 判断

**蓝牙传输可扩展性迷你驱动（bthmini）**：

1. 为**传输驱动**（USB/UART/SDIO 控制器驱动）提供统一抽象；
2. 向 `bthport` 提供**HCI 命令/事件**通道；
3. **校验 HCI 事件长度**（`ExpectedLengthMin`）；
4. 处理**控制器初始化**（HCI Reset、Read Buffer Size、Set Event Mask）；
5. 上报**运维事件**（`Microsoft-Windows-Bluetooth-Bthmini/Operational`）；
6. 可被 **Driver Verifier** 检查（`BthMiniVerifierDisable` 是逃生开关）。

## 7. `TELASSERT` 第四次出现

前三次：`ksecdd`（154）、`hidspi`（212）、`IntelPMT`（220）。

**四次出现、四个领域**（密码学/输入/遥测/蓝牙）—— **确认它是跨组件共用的完整性断言宏**，
几乎肯定由 WDK 或内部头文件提供，被各驱动团队沿用。

## 8. 已知缺口

- HCI 命令/事件的完整处理
- 控制器初始化序列
- 与传输驱动的接口
- ETW 事件的字段
- 验证器集成方式

## 9. 重写状态

已落地 src/bthmini/bthmini.c：**HCI 命令/事件通道** + **长度校验（`ExpectedLengthMin`）** +
**控制器初始化序列** + **传输抽象** + ETW 事件通道 + 验证器开关；编译检查通过，0 警告。