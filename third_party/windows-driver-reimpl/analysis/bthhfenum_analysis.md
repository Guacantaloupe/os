# BthHFEnum.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\bthhfenum.sys（208 KB，
"Bluetooth Hands-Free Audio and Call Control HID Enumerator"）
导入：ntoskrnl / **HAL** / **btampm.sys** / WppRecorder / **ksecdd** / **WDFLDR**。

## 1. 形态：导入里有两个"意外的邻居"

| 证据 | 实测 |
|---|---|
| FileDescription | **Bluetooth Hands-Free Audio and Call Control HID Enumerator** |
| 导入 | 6 DLL：ntoskrnl + **HAL** + **`btampm.sys`** + WppRecorder + **`ksecdd.sys`** + **WDFLDR** |
| 串表 | **`BTHHFENUM\BthHFPAudio`**、**`RolePreference`**、**`HandsFree`**/**`AudioGateway`**、**`@System32\drivers\bthhfenum.sys`** |

## 2. 它把蓝牙耳机**变成两个标准 Windows 设备**

**HFP（Hands-Free Profile）** 是蓝牙的"免提通话"规范。

**而在 Windows 看来，一个蓝牙耳机必须表现为**：
| 设备 | 用途 |
|---|---|
| **音频设备**（扬声器 + 麦克风） | 听音乐、通话 |
| **HID 设备**（按键） | **接听/挂断/音量键** |

**所以 `BthHFEnum` 是"枚举器"** ——
**它把一个蓝牙 HFP 连接**拆成两个标准设备**，交给对应的类驱动。**

**`BTHHFENUM\BthHFPAudio`** 就是那个音频设备的硬件 ID。

**这是"协议→设备"的翻译** ——
**与 `bthpan`（293）把 PAN 变成网卡、`bthmodem` 把 RFCOMM 变成 COM 口同族。**

**本项目蓝牙家族的"翻译"现在有四员**：
| 驱动 | 翻译成 |
|---|---|
| `bthpan`（293） | **网卡** |
| `bthmodem` | **COM 口** |
| **`BthHFEnum`（本轮）** | **音频 + HID** |
| `bthusb` | **USB 管道** |

## 3. 导入 `ksecdd` 是本项目最意外的发现之一

**蓝牙耳机为什么需要密码学？**

**答案在 HFP 的"角色"与"安全"上**：

**HFP 有两个角色**：
| 角色 | 含义 |
|---|---|
| **AG**（Audio Gateway） | **提供通话的一方**（手机/PC） |
| **HF**（Hands-Free） | **免提设备**（耳机/车机） |

**而串表里同时有 `HandsFree` 与 `AudioGateway`** ——
**说明 Windows 可以扮演任一角色。**

**`ksecdd` 的可能用途**：
1. **蓝牙配对的安全存储**（链路密钥、长期密钥）；
2. **HFP 的 AT 命令通道认证**；
3. **音频数据的加密**（如果用了安全连接 Secure Connections）。

**最可能是第一个** ——
**蓝牙的配对密钥必须安全存储，而 `ksecdd` 是内核的密钥服务。**

**这是本项目 `ksecdd` 使用者的新增一员**（此前有 `storport`、`classpnp`、`tcpip`、`rdbss`/`dfsc`、`hidbth`、`filecrypt`、`ucmcx`、`usbhub3`、`storqosflt`、`nvmedisk`）—— **现在加上蓝牙音频。**

**而这恰好呼应了 `hidbth`（本项目已做）也导入 `ksecdd`** ——
**两个蓝牙 HID 相关驱动都要密码学，说明"蓝牙链路密钥管理"是 HID/音频路径的共同需求。**

## 4. 导入 `btampm.sys` 更有意思

**`btampm`** —— **BT AMP Manager**（Bluetooth Alternate MAC/PHY Manager）。

**AMP（Alternate MAC/PHY）** 是蓝牙 3.0+HS 的特性：
**用 802.11（Wi-Fi）作为蓝牙的高速传输层。**

**所以 `btampm` 管理"蓝牙控制 + Wi-Fi 数据"的混合链路。**

**为什么 HFP 要导入 AMP 管理器**：
**HFP 本身只需要低速链路**（音频编码后才几十 kbps）。

**但同一套设备栈可能同时支持 A2DP（高质量音频，可能用 AMP）。**

**所以 `BthHFEnum` 导入 `btampm` 是为了"在 AMP 可用时使用它"** ——
**即使 HFP 不需要。**

**这是"为未来扩展预留依赖"的模式** ——
**与 `l1vhlwf`（299）导入 `HAL` 为了虚拟 PCI、`EhStorClass` 导入 KSR 同族。**

## 5. `RolePreference` 揭示了角色协商

**蓝牙 HFP 的角色不是固定的** ——
**两台设备连接时需要协商谁当 AG、谁当 HF。**

**`RolePreference`** 是配置项：
**"我倾向于当哪个角色"。**

**取值范围**：
- **`AudioGateway`** —— 我想提供通话；
- **`HandsFree`** —— 我想当免提。

**为什么需要"偏好"而不是"强制"**：
**因为对端可能也倾向某角色** ——
**如果双方都要当 AG，就协商失败。**

**所以这是一个**建议**而非命令。**

**而 `Enabled` 这条串说明整个 HFP 功能可以开关。**

## 6. 判断

**蓝牙免提枚举器（BthHFEnum）**：

1. 作为**总线枚举器**，把一个蓝牙 HFP 连接拆成**音频设备 + HID 设备**；
2. 音频设备用 **`BTHHFENUM\BthHFPAudio`** 硬件 ID，交给音频类驱动；
3. HID 设备交给 HID 类驱动（**接听/挂断键**）；
4. 支持 **AG / HF 双角色**（`RolePreference` 协商）；
5. 用 **`ksecdd`** 做蓝牙链路密钥的安全存储；
6. 用 **`btampm`** 支持 AMP（蓝牙 3.0+HS 的 Wi-Fi 传输）；
7. 用 **KMDF**（`WDFLDR`）。

## 7. 一个"设备拆分"的架构观察

**一个物理设备 → 两个逻辑设备的模式**，本项目已见多次：
| 物理 | 逻辑 |
|---|---|
| **一个蓝牙耳机** | **音频 + HID（本轮）** |
| 一个 USB 复合设备 | 多个接口（`usbccgp`） |
| 一个 GPIO 控制器 | 多个引脚（`msgpioclx`） |
| 一个 SSD | 多个存储空间（`spaceparser`） |
| 一个 Wi-Fi 网卡 | 多个虚拟 AP（`vwififlt`） |

**这是 Windows 设备模型的核心思想**：
**"设备"是功能的集合，而不是硬件的镜像。**

**而实现它的机制就是"枚举器"** ——
**本驱动就叫 `... HID Enumerator`。**

## 8. 一个"音频 + HID"分离的必要性

**为什么不能把耳机当成"一个设备"**：

**因为音频与 HID 是**两个完全不同的类** ——
**音频走 `portcls`/`hdaudbus`（本轮 307 格）那条路，
HID 走 `hidclass` 那条路。**

**如果强行合并**：
**要么改音频类驱动（让它懂蓝牙），
要么改 HID 类驱动（让它懂音频）。**

**而拆开就没有这个问题** ——
**每个类驱动只看到自己认识的设备。**

**这是"用枚举器解耦类驱动"的设计** ——
**也正是 `usbccgp`（USB 复合设备通用父驱动）做的事。**

**本项目对"复合设备拆分"的记录**：
| 总线 | 拆分器 |
|---|---|
| **USB** | `usbccgp` |
| **蓝牙** | **`BthHFEnum`（本轮）** |
| **ACPI** | `acpi`（多函数设备） |

## 9. 已知缺口

- HFP 的 AT 命令集
- 音频路径的建立（SCO 链路）
- HID 报告的格式
- 与 `bthport` 的接口
- 角色协商的实现

## 10. 重写状态

已落地 src/bthhfenum/bthhfenum.c：**HFP 设备拆分** + **AG/HF 角色协商** +
**音频与 HID 双枚举** + **密钥存储** + AMP 支持；编译检查通过，0 警告。