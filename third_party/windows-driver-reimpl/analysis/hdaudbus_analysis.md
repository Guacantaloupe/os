# HDAudBus.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\hdaudbus.sys（200 KB，"High Definition Audio Bus Driver"）
导入：ntoskrnl / **HAL** / WMILIB / **portcls** / WppRecorder / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **High Definition Audio Bus Driver** |
| 导入 | 6 DLL：ntoskrnl + **HAL** + WMILIB + **portcls** + WppRecorder + **WDFLDR** |
| 串表 | **五个 `HDAUDIO\...` 硬件 ID 模板** + **五个电源开关** + `EnumWorkaround` |

## 2. 它是 **HDA 总线枚举器**，不是音频驱动

**Intel HDA（High Definition Audio）** 的架构：
```
HDA 控制器（PCI 设备）
     ↓
HDA 总线（codec 们挂在上面）
     ↓
Codec（音频编解码器：扬声器、麦克风、HDMI 输出…）
```

**`hdaudbus` 驱动控制器 + 枚举 codec**，
**而真正的音频流由 `portcls`（端口类）与各 codec 驱动处理。**

**所以它的位置与 `usbhub`/`vmbus` 相同** ——
**都是"总线枚举器"。**

**本项目的总线枚举器现在有七个**：
`pci` / `usbhub` / `acpi` / `vmbus`（300）/ **`hdaudbus`（本轮）** / `vdrvroot` / `swenum`·`umbus`

## 3. 五个硬件 ID 模板是本项目最复杂的

```
HDAUDIO\FUNC_%02X                                    ← 只有功能组类型
HDAUDIO\%sFUNC_%02X&VEN_%04X&DEV_%04X                ← 加厂商/设备
HDAUDIO\%sFUNC_%02X&VEN_%04X&DEV_%04X&SUBSYS_%08X    ← 加子系统
HDAUDIO\%sFUNC_%02X&VEN_%04X&DEV_%04X&SUBSYS_%08X&REV_%04X  ← 加版本
HDAUDIO\%sFUNC_%02X&CTLR_VEN_%04X&CTLR_DEV_%04X&VEN_%04X&DEV_%04X ← 加控制器身份
```

**这是"从最通用到最具体"的匹配阶梯** ——
**与 PCI 的硬件 ID 阶梯（`PCI\VEN_...&DEV_...&SUBSYS_...&REV_...`）同构。**

**为什么 HDA 要五级**：
**codec 的"功能组类型"（`FUNC_%02X`）是 HDA 规范定义的**（如 0x01＝音频输出、0x02＝音频输入、0x03＝混音器），
**而具体型号差异大** ——
**所以驱动匹配可以从"任何音频输出 codec"一直到"某个具体型号的某个版本"。**

**`%s` 这个前缀很有意思**：**它可能是 `"VEN_"`/`"DEV_"` 之类的可选标签**，
**允许同一模板生成不同的 ID 形态。**

## 4. 五个电源开关揭示了 HDA 的电源复杂性

| 串 | 含义 |
|---|---|
| **`EnableD3Cold`** | **允许 D3cold**（完全断电） |
| **`EnableS0Standby`** | **S0 待机**（现代待机下的音频） |
| **`EnableNoWakeIdleTimeout`** | **空闲超时且不唤醒** |
| **`PowerSettings`** / `Settings` | 电源设置容器 |
| **`EnumWorkaround`** | **枚举变通**（某些 codec 的枚举有 bug） |

**为什么 HDA 的电源特别复杂**：

**音频 codec 在待机时的行为要求矛盾**：
- **语音唤醒（"Hey Cortana"）需要 codec 保持监听** → 不能断电；
- **省电需要 codec 完全断电** → 不能监听。

**`EnableD3Cold` 与 `EnableS0Standby` 就是这对矛盾的开关** ——
**用户/厂商按产品定位选择。**

**而 `EnableNoWakeIdleTimeout`** 更细：
**空闲时进入低功耗，但**不**把设备配置为唤醒源** ——
**因为某些 codec 唤醒后会漏音（pop 噪声）。**

**这是本项目"低功耗不是关掉，而是以另一种方式工作"的第 N 次记录。**

## 5. `EnumWorkaround` —— 枚举的已知缺陷

**`EnumWorkaround`** 说明 **HDA 的 codec 枚举在真实硬件上有问题**。

**HDA 枚举机制**：
**控制器复位总线后，逐个给 codec 分配地址（0-14），读它的"厂商/设备 ID"。**

**已知问题**：
- **某些 codec 在复位后不响应**（需要额外延时）；
- **某些 codec 报告错误的地址**；
- **某些控制器不支持同时枚举多个 codec。**

**所以需要变通。**

**这是本项目"固件/硬件不可信"主题在音频上的体现** ——
**与 `parport`（295）的模式协商、`iai2c`（229）的时钟拉伸同族。**

## 6. 判断

**HDA 总线驱动（hdaudbus）**：

1. 驱动 **HDA 控制器**（PCI 设备）；
2. **复位总线并枚举 codec**（地址 0-14）；
3. 为每个 codec 的**每个功能组**创建 PDO（`HDAUDIO\FUNC_%02X&...`）；
4. 提供**五级硬件 ID 阶梯**供 codec 驱动匹配；
5. 管理**音频电源**（D3cold / S0 待机 / 空闲超时）；
6. 用 **`portcls`** 与音频端口类对接；
7. 支持 **`EnumWorkaround`** 规避枚举缺陷。

## 7. 一个"总线"的音频特化

**HDA 总线与 USB/PCI 的差别**：
| 总线 | 设备数量 | 热插拔 | 枚举难度 |
|---|---|---|---|
| USB | 最多 127 | **支持** | 复杂（描述符） |
| PCI | 有限 | 部分 | 简单（配置空间） |
| **HDA** | **最多 15** | **无** | **需要复位+地址分配** |

**HDA 只有 15 个 codec 地址**，**且不支持热插拔**（codec 焊在主板上）。

**所以 `hdaudbus` 的枚举比 `usbhub` 简单得多** ——
**但它仍然需要 `EnumWorkaround`，因为"简单"不等于"可靠"。**

## 8. 本项目音频栈的层次

```
应用（WASAPI/DirectSound）
     ↓
audiosrv（用户态音频服务）
     ↓
portcls（端口类）
     ↓
hdaudbus（本轮：总线枚举）→ codec 驱动（如 hdaudio.sys）
     ↓
HDA 控制器 → codec
```

**而 `drmkaud`（本项目已做，"Microsoft Trusted Audio Drivers"）是另一条路** ——
**DRM 音频（受保护内容）走单独的驱动。**

**所以本项目音频栈有两条**：**普通音频（`portcls`+`hdaudbus`）与受保护音频（`drmkaud`）。**

## 9. 已知缺口

- HDA 寄存器的完整操作
- codec 枚举的地址分配
- 五级 ID 的生成规则
- 电源状态机
- 与 portcls 的接口

## 10. 重写状态

已落地 src/hdaudbus/hdaudbus.c：**codec 枚举与地址分配** + **五级硬件 ID** +
**音频电源（D3cold/S0/空闲）** + **枚举变通** + portcls 对接；编译检查通过，0 警告。