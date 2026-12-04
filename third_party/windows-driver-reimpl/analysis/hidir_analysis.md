# hidir.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\hidir.sys（80 KB，"Infrared Miniport Driver for Input Devices"）
导入：ntoskrnl / **HIDCLASS**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Infrared Miniport Driver for Input Devices** |
| 导入 | 2 DLL：ntoskrnl + **HIDCLASS** |
| 串表 | **红外解码参数**（`DecoderID`/`CodeSetID`/`CodeSetNum`/`CodeBitLen`）+ 映射表 + 去抖 |

## 2. 它是什么：红外遥控器的 HID 迷你驱动

**`hidir` 把红外遥控器的按键变成 HID 输入上报给系统。**

**为什么需要专门驱动**：红外遥控**不是标准 HID**。
不同厂商用不同的**红外协议**（NEC、RC-5、RC-6、Sony SIRC…），每种有自己的：
- **载波频率**（36–40 kHz，Sony 是 40 kHz）；
- **编码方式**（脉冲距离 vs 脉冲宽度）；
- **位长**（NEC 32 位，RC-5 14 位）。

驱动必须**解码**这些波形，再把结果**映射成 HID 使用页**（Consumer Page 的"播放""音量+"等）。

## 3. 串表逐项：这是一份红外协议配置面

| 串 | 含义 |
|---|---|
| **`DecoderID`** | 用哪个解码器（对应某种红外协议） |
| **`CodeSetID`** / **`CodeSetNum`** | 码集标识（同一协议下不同厂商的码表） |
| **`CodeBitLen`** | **码位长度**（NEC 32、RC-5 14…） |
| **`ReportMappingTable`** / **`ExtraReportMappings`** | **红外码 → HID 使用页的映射表** |
| **`EnableDebounce`** | **去抖**（遥控器按键会重复触发，且红外本身有重发码） |
| **`ForceUniqueReport`** | 强制唯一报告（避免重复上报） |
| **`DataSwapBytes`** | 字节序交换（某些解码器输出顺序相反） |
| `Priority` | 多解码器时的优先级 |

**这份串表比大多数驱动都"配置密集"** —— 因为**红外协议必须按设备定制**。

## 4. 与本项目 HID 家族的关系

| 驱动 | 解析什么 |
|---|---|
| `hidusb` | USB HID 报告 |
| `hidbth` | 蓝牙 HID 报告 |
| **`hidir`** | **红外遥控码 → HID** |
| `mouhid` / `kbdhid` | 鼠标/键盘语义（在 HIDCLASS 之上） |
| `hidbatt` | 电池（BATTC 迷你驱动） |

**`hidir` 是 HID 家族的"第四种传输"**（USB / 蓝牙 / 红外 / I²C）。

## 5. 判断

**红外输入迷你驱动（hidir）**：

1. 作为 **HIDCLASS 迷你驱动**，把红外接收器的按键上报为 HID 设备；
2. 按 `DecoderID`/`CodeSetID`/`CodeBitLen` 选择并配置**红外协议解码器**；
3. 用 `ReportMappingTable` 把红外码**映射成 HID 使用页**；
4. **去抖**（`EnableDebounce`）处理红外重发与按键抖动；
5. 可选 `DataSwapBytes` 修正字节序；
6. 支持多个解码器与优先级（一台机器可能接多个红外源）。

## 6. 一个设计观察

**红外解码必须容错**：红外是**单向、低速、易受干扰**的链路。
遥控器发出的同一个码**通常是重复的**（按住不放时发重复码），
所以 `EnableDebounce` 与 `ForceUniqueReport` 不是优化，**是正确性要求**——
否则按一次"音量+"会上报十几次。

## 7. 已知缺口

- 支持的红外协议清单
- 映射表的格式
- 去抖窗口
- 载波检测（如果硬件不做）
- 与 HIDCLASS 的接口版本

## 8. 重写状态

已落地 src/hidir/hidir.c：**红外解码配置（解码器/码集/位长）** + **码 → HID 映射表** +
**去抖与唯一报告** + **字节序交换** + 多解码器优先级；编译检查通过，0 警告。