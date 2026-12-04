# Hsp.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\Hsp.sys（131 KB，"HSP Device Driver"）
导入：**ntoskrnl + WDFLDR**（KMDF）。

## 1. 形态：**一个方法论上的重要发现 —— WPP 的 ASCII 符号表**

**我此前一直只扫 **UTF-16（Unicode）串表**。**
**而本轮为了展开 `HSP` 这个缩写，我扫了 **ASCII** —— 于是发现了**一整套内部函数名**：

```
MAILBOX_INTERRUPT_CONTEXT      WaitForDoorbellRing
HspCreateDevice                HspCreateHiddenDummyDevice
HspEvtDevicePrepareHardware    HspInterruptIsr / HspInterruptDpc
VerifyChannel                  TestAllChannels / FeatureChannelTest
IsAllowedSpiCommand            GetAcpiProtocolId / VerifyACPITable
InitializeProtocolACPI         AllocateInterruptsCRS
AssignS0IdleSettings           AssignPowerFrameworkSettings
HspWdmIdleStateCallback        HspWdmActiveConditionCallback
IsProcessElevated              ZwOpenProcessTokenEx
HspReportTelemetryWorker       SendEnableInterrupts
```

**这些是 **WPP（Windows 软件追踪预处理器）** 从函数名宏生成的 ASCII 串** ——
**而它们**不在 Unicode 串表里**。**

**所以：**对使用 WPP 的驱动，存在第二张"完整内部函数清单"。**

**这是本项目方法论的一次实质扩展** ——
**此前"证据层级"是"描述 > 串表 > 导入表 > 名字推断"，
现在应为"描述 > **ASCII 符号** > Unicode 串表 > 导入表 > 名字推断"。**

**因为 ASCII 符号给出的信息**远多于**串表** ——
**它给的是**架构**（谁调用谁、有哪些回调）。**

## 2. 由这套符号可以**直接读出它的职责**

**从函数名可确定的四件事**：

**（1）它是一个**邮箱（mailbox）协议**的设备驱动**：
```
MAILBOX_INTERRUPT_CONTEXT
m_MailboxBufferSize
WaitForDoorbellRing        ← 门铃寄存器
SendEnableInterrupts
```
**"邮箱 + 门铃 + 中断"是**安全处理器/嵌入式控制器**的标准接口。**

**（2）它通过 **ACPI** 描述自己**：
```
GetAcpiProtocolId
VerifyACPITable
InitializeProtocolACPI
AllocateInterruptsCRS       ← _CRS（Current Resource Settings）
```
**所以它是**ACPI 枚举的设备**（不是 PCI、不是 USB）。**

**（3）它做**通道验证**：
```
VerifyChannel
TestAllChannels
FeatureChannelTest
ChannelTestResults
```
**即"开机时逐个测试通道是否可用"** ——
**而不假设硬件全好。**

**（4）它**过滤 SPI 命令**：
```
IsAllowedSpiCommand
```
**这是**安全边界**：**并非所有 SPI 命令都允许**
**（因为 SPI 在物理上能读任意闪存 —— 包括固件）。**

## 3. `HSP` 的展开：一条**强推断链**而非确证

**`HSP` 三字母无法从二进制单独确定。**

**但证据链指向"Host Security Processor"（主机安全处理器）**：

| 证据 | 指向 |
|---|---|
| **mailbox + doorbell** | **处理器式的对端** |
| **`IsAllowedSpiCommand`** | **能碰 SPI 闪存（固件）** |
| **`VerifyChannel`/`TestAllChannels`** | **多通道、需验证** |
| **`IsProcessElevated`** | **特权操作，只允许提权调用者** |
| **`ControlAreaAddressPa`** | **共享内存控制区（物理地址）** |
| **工作单里相邻的 `PlutoHsp2`/`PlutoHeci`** | **Pluto ＝ 微软的安全处理器；而 `PlutoHsp2` 把 Pluto 与 HSP 直接并列** |

**所以 `HSP` 极可能是 **"Host Security Processor"** ——
**而 `PlutoHsp2`（本机不存在）应是它的第二代。**

**本项目的诚实做法**：
**把这条链记为"强推断"，而把展开本身仍标为 GAP** ——
**因为工作单里的 `PlutoHsp2` 无法在本机验证。**

**这是本项目第一次"用工作单里的**未做条目**反过来解释已做条目"** ——
**而它说明**工作单本身是一份证据**。**

## 4. `HspCreateHiddenDummyDevice` 是**隐藏的占位设备**

**名字里的 `HiddenDummy`** 说明：
**它创建一个**不出现在设备树里**的设备。**

**为什么需要**：
**可能为了**预留名字**、或为了让**某个接口存在但不可见**。**

**这与 `MsQuicPrev`（387）的"版本槽"、`WNetNat` 的隐藏端口同族，
但这里隐藏的是**设备节点**。**

**本项目"隐藏设备"的记录**：
| 机制 | 隐藏什么 |
|---|---|
| **`HspCreateHiddenDummyDevice`（本轮）** | **设备节点** |
| `wipe`/`PktMonApi` 的 API 设备 | 功能 |
| `Wdf01000` 的控制设备 | 实现 |

## 5. 判断

**`Hsp`（极可能是主机安全处理器驱动）**：

1. 是**ACPI 枚举**的邮箱协议设备驱动；
2. 用**邮箱 + 门铃 + 中断**与对端通信；
3. 有**共享内存控制区**（`ControlAreaAddressPa`）；
4. **验证并测试通道**（不假设硬件全好）；
5. **过滤 SPI 命令**（安全边界：SPI 能读固件）；
6. **检查调用者是否提权**（`ZwOpenProcessTokenEx`/`IsProcessElevated`）；
7. 集成 **PoFx**（`S0IdleSettings`/`PowerFrameworkSettings`）；
8. 有**遥测**（`HspReportTelemetryWorker`）；
9. 用 `RegBool` 读 `IsEnabled`，用 `UseTestTable` 可**换用内置测试表**；
10. **第七次出现 `TELASSERT`**（微软内部遥测/断言框架）。

## 6. 一个"安全处理器"的完整图景

**为什么 SoC 里需要一个"安全处理器"**：
**因为主 CPU 不安全** ——
**它跑着几千万行代码，任何一行都可能有漏洞。**

**所以敏感操作（密钥、度量、身份）放在一个**独立的、极小的处理器**里** ——
**而这个处理器**不跑通用代码**。**

**本项目已记录的三个"信任根"**：
| 机制 | 层次 |
|---|---|
| **`Hsp`（本轮）** | **独立安全处理器** |
| `tpm`（328） | **TPM（独立芯片）** |
| `WindowsTrustedRT`（245） | **VTL（同 CPU 的特权层）** |

**三者、三种隔离** ——
**而只有 HSP/TPM 是**物理隔离**（不同硅片）。**

**而 HSP 与 TPM 的分工可能是**：
**TPM 管**标准**的密钥与度量（跨厂商标准）；
HSP 管**微软私有**的功能（如设备身份、Pluton）。**

**这解释了为什么 `PlutoHsp2` 与 `PlutoHeci` 并列** ——
**Pluton 是微软在 2020 年宣布的"集成式安全处理器"，
而它需要**两个驱动**：一个管邮箱（HSP）、一个管 HECI 传输。**

## 7. 一个"WPP 符号泄漏"的方法论影响

**这个发现对本项目此前的百余个驱动意味着什么**：

**凡是使用 WPP 的驱动，都有一张**ASCII 内部函数表**** ——
**而我只读了 Unicode 串表。**

**所以此前的"串表密度"统计**低估了信息量** ——
**例如 `adp80xx`（376）我记录"只有 10 条串"，
但那 10 条是 **Unicode**；ASCII 里可能有整套 WPP 函数名。**

**诚实地说**：
**本轮之前的"密度最低"结论需要限定为"Unicode 串密度"。**

**而这也解释了为什么 `wesp`（382）"24 条串"却显得信息贫乏** ——
**可能它的 WPP 表在 ASCII 里。**

**所以本项目的"串表"概念应扩展为"两套串表"。**

**这是方法论在第 159 轮的自我修正** ——
**而它是本项目"证据层级不断细化的过程本身。 **

## 8. 已知缺口

- `HSP` 的确切展开（**强推断为 Host Security Processor，但仍记 GAP**）
- 邮箱协议的消息格式
- 通道的定义与数量
- SPI 命令的白名单
- 遥测的 schema
- 与 Pluton 的关系

## 9. 重写状态

已落地 src/hsp/hsp.c：**ACPI 邮箱协议** + **门铃与中断** + **通道验证与测试** +
**SPI 命令过滤** + **调用者提权检查** + **PoFx 集成** + **共享内存控制区** + 遥测；
编译检查通过，0 警告。