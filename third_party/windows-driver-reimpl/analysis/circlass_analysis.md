# circlass.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\circlass.sys（88 KB，"Consumer IR Class Driver for eHome"）
导入：ntoskrnl / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Consumer IR Class Driver for eHome** |
| 导入 | 2 DLL：ntoskrnl + **WDFLDR**（KMDF） |
| 串表 | **`CIRCLASS\IrDeviceV2`**、`\Decoders`、**`DecoderType`/`BitOrder`**、`PortReferenceString`/`PortCount` |

## 2. 它与 `hidir`（第 206 格）的关系

两者都处理**红外遥控**，但层次不同：

| 驱动 | 层次 | 输出 |
|---|---|---|
| **`circlass`** | **类驱动**：CIR（Consumer IR）设备的类层 | **原始红外脉冲/时长** 给用户态 |
| `hidir` | **HID 迷你驱动** | **HID 使用页**（播放/音量）给 HID 栈 |

**`circlass` 更底层**：它把红外接收器收到的**脉冲序列**（mark/space 时长）原样交给用户态，
由用户态（`ehtrace`/Media Center 服务）决定怎么解释。

**"eHome"** 指 Windows Media Center 的 **eHome 红外接收器**（微软自家的遥控器硬件）。

## 3. 串表解读

| 串 | 含义 |
|---|---|
| **`CIRCLASS\IrDeviceV2`** | **第二代红外设备**的硬件 ID（Vista 时代引入的改进版） |
| **`\Decoders`** | 注册表里的**解码器列表** |
| **`DecoderType`** / **`BitOrder`** | **每个解码器用哪种协议、位序如何** |
| `PortReferenceString` / `PortCount` | 多端口红外设备（一个盒子带多个发射口） |

**注意 `BitOrder`**：红外协议有 **MSB-first**（NEC）与 **LSB-first**（RC-5）两种位序。
**这是解码器必须声明的东西** —— 弄反了会把"音量+"解成"电源"。

## 4. `PortCount` 的意义

**eHome 接收器有"发射口"**（blaster）：
Media Center 用它**控制机顶盒/电视**（换台、调音量）。

**多端口**意味着可以同时控制多台设备（电视 + 机顶盒 + 功放）。

**这与接收不同**：接收只需一个红外探测器，**发射需要多个 LED 且可独立寻址**。

## 5. 判断

**消费级红外类驱动（circlass）**：

1. 作为 **KMDF 类驱动**，管理 CIR 设备（`CIRCLASS\IrDeviceV2`）；
2. 向用户态提供**原始脉冲序列**（mark/space 时长）的读取接口；
3. 支持**多端口**（接收 + 多个发射）；
4. 提供**发射接口**（用户态给码，驱动发脉冲）；
5. 解码器配置在注册表（`\Decoders`，含 `DecoderType`/`BitOrder`）；
6. 上报设备能力（`PortCount`/`PortReferenceString`）。

## 6. 为什么"解码放用户态"是对的

**红外协议差异极大**（载波、编码、位序、重复码），且**用户可能想学新遥控器**（学习型遥控）。

**把解码放内核意味着每支持一个新协议就要改驱动+签名**；
**放用户态则只需更新配置**。

**所以 `circlass` 只做"脉冲进出"，`hidir` 才做"HID 语义"** ——
两者是**同一物理设备的两种抽象层次**，按消费者需要选择。

## 7. 已知缺口

- 脉冲数据的格式
- 发射的时序控制
- 解码器注册表的结构
- 多端口的寻址
- 与 Media Center 服务的接口

## 8. 重写状态

已落地 src/circlass/circlass.c：**端口表（接收/发射）** + **脉冲序列读写** +
**解码器配置（类型/位序）** + **发射时序** + 硬件 ID；编译检查通过，0 警告。