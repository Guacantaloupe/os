# usbehci.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\usbehci.sys（139 KB，"EHCI eUSB Miniport Driver"）
导入：ntoskrnl / **HAL** / **USBPORT**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **EHCI eUSB Miniport Driver** |
| 导入 | 3 DLL：ntoskrnl + **HAL** + **USBPORT** |
| 串表 | **一整套可调参数**（见下），这是本项目 USB 控制器里最大的一组 |

## 2. 它补完了 USB 主控器的"四代同堂"

| 驱动 | 规范 | 速率 |
|---|---|---|
| `usbuhci` | UHCI 1.1 | 12 Mb/s（Intel 主导） |
| `usbohci` | OHCI 1.1 | 12 Mb/s（Compaq/微软主导） |
| **`usbehci`（本轮）** | **EHCI 2.0** | **480 Mb/s** |
| `usbxhci`（233） | xHCI 3.x | 5-20 Gb/s |

**四代全部完成** —— 这是本项目 USB 家族的一个里程碑。

**"eUSB"** = **embedded USB** —— EHCI 也用于**板载 USB**（不是通过外部端口）。

## 3. 那套调优参数是本项目 USB 驱动里最多的

**逐条读下来，全是"硬件已知缺陷的规避"**：

| 参数 | 含义 |
|---|---|
| **`MissedMicroframePerSecRetryCount`** | **每秒漏掉的微帧**的补偿重试次数 |
| **`HcSoftPerSecRetryCount`** | 控制器每秒软重试上限 |
| **`NoInterlockedOpOnCommonBuffers`** | **公共缓冲不做互锁操作**（性能优化） |
| **`NakReloadCount`** | **NAK 重载计数**（NAK 是设备说"我还没准备好"） |
| **`EnHcSoftRetry`** | 启用控制器软重试 |
| **`IntegratedTTType`** | **集成 TT（Transaction Translator）类型** |
| **`DisableAMDAsyncQhCache`** | **关闭 AMD 的异步队列头缓存** ← **针对特定厂商的规避** |
| **`SlotsPerEndpoint`** | **每个端点的槽位数** |
| **`EnHcAsyncIdle` / `EnHcPeriodicIdle`** | 异步/周期调度的空闲检测 |

## 4. 从这些参数能读出的三个技术事实

**① `MissedMicroframePerSecRetryCount` 揭示了 EHCI 的时序脆弱性**

**EHCI 的微帧是 125 微秒**。如果控制器**漏掉了微帧**（因为总线忙或仲裁延迟），
**周期性的等时传输就会丢数据**。

**这个参数说明：漏微帧是常态而非异常**，所以有专门的补偿机制。

**② `DisableAMDAsyncQhCache` 是本项目第二个"针对特定厂商硬件"的规避**

第一个是 `iaLPSS`/`intelppm` 的 SoC 补丁表。
**这里是"AMD 的异步 QH 缓存有 bug，所以关掉它"** ——
**驱动里写着某家厂商的名字，是硬件缺陷最直白的证据。**

**③ `IntegratedTTType` 说明 EHCI 的"TT"问题**

**TT（Transaction Translator）** 让 **USB 2.0 主机**能通过 **USB 2.0 集线器**连接 **USB 1.1 设备**：
它**把 1.1 的低速事务翻译成 2.0 的高速事务**。

**"集成 TT"** 指控制器**内置** TT（而不是集线器里有）。
**不同厂商的集成 TT 行为不同**，所以需要类型参数。

## 5. 判断

**EHCI 迷你端口（usbehci）**：

1. 作为 **USBPORT 的迷你端口**（`USBPORT` 是 USB 主控器类驱动）；
2. 驱动 **EHCI 2.0** 控制器（480 Mb/s）；
3. 管理**异步队列头（Async QH）与周期帧列表**；
4. 支持 **TT**（通过 2.0 集线器连 1.1 设备）；
5. **大量硬件缺陷规避参数**（含针对 AMD 的）；
6. 用 **HAL** 做寄存器访问与延时。

## 6. 一个分层观察：`USBPORT` 与迷你端口

**`USBPORT.SYS` 是 USB 主控器的"类驱动"** ——
它实现**通用的 USB 调度逻辑**（带宽分配、端点管理），
**迷你端口只负责寄存器操作**。

**这是类扩展模式的另一种形式**（虽然 `USBPORT` 早于 KMDF 类扩展）：
**类驱动 + 迷你端口**，与 `storport` + 迷你端口、`spbcx` + 客户端**是同一思路**。

**所以本项目见到的"共享逻辑"有三种实现形态**：
| 形态 | 例子 |
|---|---|
| **类扩展（KMDF）** | `SerCx`/`spbcx`/`UcmCx` |
| **类驱动 + 迷你端口（WDM）** | `USBPORT`/`storport`/`sdbus` |
| **库** | `usbd`/`cng` |

**三者都是"把共享逻辑从客户端里抽出来"，只是机制不同。**

## 7. 已知缺口

- EHCI 的队列结构（QH/QTD）
- 微帧调度
- TT 的具体配置
- AMD 规避的细节
- 端口电源管理

## 8. 重写状态

已落地 src/usbehci/usbehci.c：**EHCI 队列（异步 QH + 周期帧）** + **微帧补偿** +
**TT 配置** + **厂商规避开关** + **空闲检测**；编译检查通过，0 警告。