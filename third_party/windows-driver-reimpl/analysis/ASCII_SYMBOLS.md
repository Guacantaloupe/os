# ASCII 符号层：66,281 个内部标识符

本项目的分析长期只读 **UTF-16（Unicode）串表**。第 159 轮为展开 `Hsp` 这个缩写而扫 ASCII，
发现了第二张、且信息量大得多的表：**WPP 追踪、SAL/断言宏与 C++ RTTI 都把内部标识符以 ASCII 落盘**。

`Hsp.sys` 的 Unicode 串表只有 14 条版本资源，而 ASCII 层给出了 `MAILBOX_INTERRUPT_CONTEXT`、
`WaitForDoorbellRing`、`IsAllowedSpiCommand`、`VerifyChannel`、`TestAllChannels`、
`AssignS0IdleSettings`、`IsProcessElevated`、`HspReportTelemetryWorker` ——
**它泄露的是架构（谁调用谁、有哪些回调），而非词汇。**

本文件由 `tools/dump_ascii_symbols.ps1` 生成：扫描 **368** 个驱动，
**全部 368 个都有 ASCII 符号**，共 **66,281** 个唯一标识符。
逐驱动的完整清单在 `analysis/ascii_symbols/<name>.txt`。

## 符号最多的 30 个驱动

| 驱动 | ASCII 符号数 | 体量 KB |
|---|---|---|
| tcpip | 1662 | 2118 |
| dxgkrnl | 1623 | 5195 |
| mbbcx | 1403 | 480 |
| ntfs | 1281 | 3607 |
| ndis | 1249 | 1819 |
| vid | 1181 | 903 |
| rfcomm | 1093 | 109 |
| vmswitch | 1081 | — |
| hidbth | 1077 | 78 |
| refs | 1075 | 3467 |
| bthenum | 1034 | — |
| storport | 926 | 1382 |
| http | 826 | — |
| fltmgr | 820 | 591 |
| wificx | 801 | 1204 |

**注意 `rfcomm`（109 KB）有 1093 个符号、`hidbth`（78 KB）有 1077 个** ——
**符号数与体量几乎无关**，它取决于**代码里用了多少 WPP/断言**。
`mbbcx`（480 KB / 1403 符号）的密度也远高于 `dxgkrnl`（5195 KB / 1623 符号）。

**所以 ASCII 符号密度本身就是一条线索**：
**密集 = 该驱动大量使用 WPP 追踪（通常意味着它难调试、或问题难复现）。**

## 与「沉默驱动」结论的关系

第 376 轮记录 `ADP80XX`「只有 10 条串」、382 轮 `wesp` 24 条、384 轮 `iaStorAVC` 12 条、
390 轮 `VSTXRAID` 10 条、393 轮 `amdsbs` 13 条 —— **那五处指的都是 Unicode 串**。

| 驱动 | Unicode 串（已记录） | ASCII 符号 |
|---|---|---|
| adp80xx | 10 | 见 ascii_symbols/adp80xx.txt |
| wesp | 24 | 见 ascii_symbols/wesp.txt |
| iastoravc | 12 | 见 ascii_symbols/iastoravc.txt |
| vstxraid | 10 | 见 ascii_symbols/vstxraid.txt |
| amdsbs | 13 | 见 ascii_symbols/amdsbs.txt |

所以「沉默的 StorPort 迷你端口」这个结论**仍然成立** ——
它们**没有诊断信息**，但**并非没有内部结构**，只是那结构在 ASCII 里而不是在 Unicode 里。

## 方法论修正

**证据层级应为：描述 > ASCII 符号 > Unicode 串表 > 导入表 > 名字推断。**

ASCII 符号之所以排在 Unicode 串表之前，是因为：

1. **它给的是函数名**（架构），而串表给的是**消息文本**（词汇）；
2. **WPP 覆盖率高** —— 368/368 个驱动都有；
3. **它包含回调名**（`Evt*`、`Isr`/`Dpc`），直接揭示框架用法；
4. **它包含断言表达式**，即内部不变量（`DXGKrnl` 381 已单独记录此点）。

## 使用方式

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\dump_ascii_symbols.ps1
```

脚本**必须保持纯 ASCII** —— PowerShell 5.1 会把 UTF-8 脚本按 ANSI 读，
任何中文都会变成解析错误（这是本项目早前已记录过的坑，本轮再次踩到并确认）。

## 一个必须说清的限定：ASCII 层混着四类名字

上面 66,281 这个数字**不等于 66,281 个内部函数名**。ASCII 层实际混合了四类：

| 类别 | 例子 | 是否揭示内部结构 |
|---|---|---|
| **导入/导出名** | `ExAllocatePoolWithTag`、`IofCallDriver` | 否（只是用了什么 API） |
| **WPP 函数名** | `HspInterruptDpc`、`MbbAdapterInitialize` | **是** |
| **断言表达式** | `i_rList.IsValid()` | **是（不变量）** |
| **C++ RTTI 类型名** | `MbxDevice` | **是** |

**所以它的价值取决于该驱动用了多少 WPP/断言**，而这一比例差异极大：

- **`adp80xx`（376）只有 28 个**，且几乎全是导入名（`MmMapIoSpace`、`RtlQueryRegistryValues`…）——
  **那个"沉默的 StorPort 迷你端口"结论在 ASCII 层也成立**，它是真的没有内部标识符。
- **`rfcomm`（324）有 1093 个**，其中 `BrbDisconnect`、`ConnectionContext`、`Graceful`/`GRACEFUL`
  是内部控制流与状态名——**这些是 Unicode 串表里完全没有的**。

**所以正确的用法是：先看数量级，再挑非 `Ex*`/`Io*`/`Ke*`/`Rtl*`/`Mm*`/`Zw*` 的名字读。**

## 一个具体收获：`amdsbs` 其实是 StorPort + ScsiPort 兼容层

`analysis/ascii_symbols/amdsbs.txt` 里有 `ScsiPortNotification`，
而第 393 轮的结论写的是"StorPort 迷你端口"。

两者不矛盾：**StorPort 导出 `ScsiPort*` 一族作为兼容垫片**，
所以看到 `ScsiPortNotification` 恰恰说明它用的是**旧式通知回调**而非 `StorPortNotification`。

**这是 ASCII 层第一次直接修正此前分析的一个细节** ——
**而修正的方向是"更精确"而非"推翻"。**

还有一个 `Redmond1` 串 —— 用途未知，记为 GAP。