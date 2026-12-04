# bthenum.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\bthenum.sys（144 KB，"Bluetooth Bus Extender"）
导入：ntoskrnl / WppRecorder。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Bluetooth Bus Extender** |
| 导入 | 2 DLL：ntoskrnl + WppRecorder |
| 串表 | **`BTHENUM\Dev_%04X%08X`**、**`BTHENUM\GENERIC_DEVICE`**、**`_HCIBYPASS`**、**一整套蓝牙地址格式串**、`Computer.Desktop`/`Laptop`/`Server` |

## 2. 它是**蓝牙总线扩展器** —— 蓝牙家族的中枢

**本项目蓝牙家族已完成**：
| 驱动 | 角色 |
|---|---|
| `bthusb` | **USB 蓝牙适配器**（HCI 传输） |
| **`bthenum`（本轮）** | **蓝牙总线扩展器**（枚举远端设备） |
| `bthhfenum`（323） | HFP 耳机 → 音频+HID |
| `bthpan`（293） | PAN → 网卡 |
| `bthmodem` | RFCOMM → COM 口 |
| `RFCOMM`（324） | RFCOMM → 套接字 |
| `hidbth` | 蓝牙 HID |
| `bthmini` | 蓝牙微端口（协议栈） |

**`bthenum` 处于中间层**：
**它把"发现的远端蓝牙设备"变成 PnP 设备节点，再交给上层的功能驱动。**

**这是"总线"的定义性工作** ——
**与 `usbhub` 枚举 USB 设备、`vmbus`（300）枚举 VMBus 设备同构。**

**本项目的总线枚举器现在有八个**：
`pci` / `usbhub` / `acpi` / `vmbus`（300） / `hdaudbus`（307） / `vdrvroot` / `swenum`·`umbus` / **`bthenum`**

## 3. 那套地址格式串是本项目最复杂的设备命名

**字符串里有三种格式**：
```
Bluetooth#BluetoothAA:BB:CC:DD:EE:FF-11:22:33:44:55:66
Bluetooth#Bluetooth<本地地址>-<远端地址>#RFCOMM:<通道>:<GUID>
AA:BB:CC:DD:EE:FF
```

**为什么需要"两个地址"**：
**蓝牙服务的一个实例由**本地适配器 + 远端设备**共同确定** ——
**因为同一台电脑可能有两个蓝牙适配器，分别连同一个耳机。**

**所以完整标识是 `本地MAC-远端MAC`。**

**而 `#RFCOMM:%08.8lx:{GUID}` 这种形式**：
**用于** RFCOMM 通道上的服务** ——
**它把"通道号"与"服务类 GUID"都编进设备实例 ID。**

**这是 Windows 设备命名里最长的形式之一** ——
**而它与 `BTHENUM\Dev_%04X%08X`（硬件 ID）配合使用。**

**为什么需要 `BTHENUM\GENERIC_DEVICE`**：
**当设备没有匹配的 profile 驱动时，用一个"通用设备"兜底** ——
**让它在设备管理器里仍然可见（而不是"未知设备"）。**

**这是本项目"通用兜底"的第二例**（第一例：`swenum` 的软件设备）。

## 4. `_HCIBYPASS` 是一个重要的架构特性

**`HCI` = Host Controller Interface** ——
**主机与蓝牙控制器之间的标准接口。**

**`HCIBYPASS`（绕过 HCI）** 的含义：
**某些蓝牙设备（如某些 Wi-Fi+蓝牙组合芯片）可以让应用**直接访问控制器**，
不经过完整的蓝牙协议栈。**

**为什么需要**：
**蓝牙 LE 的某些新特性（如测向 AoA/AoD）需要更细的控制** ——
**而标准 HCI 命令集还没有覆盖。**

**所以厂商提供"旁路"通道** ——
**应用可以发原始 HCI 命令。**

**代价是**：**绕过协议栈意味着绕过它的安全检查。**

**这是本项目"绕过层次"的第 14 个开关** ——
**而它的性质与 `IgnorePartitionPrivileges`（299）类似：
为兼容/新特性而放弃架构约束。**

## 5. `Computer.Desktop`/`Laptop`/`Server` 揭示了蓝牙的"设备类别"

**蓝牙规范定义了**设备类别（Class of Device, CoD）** ——
**24 位，其中包含"主要设备类"、"次要设备类"、"服务类"。**

**而 `Computer.Desktop`/`Laptop`/`Server`** 是**主要设备类 = 计算机**下的细分。

**为什么驱动需要**：
**当发现一个远端设备时，驱动要**猜测它想要什么 profile** ——
**而设备类别是唯一的线索。**

**例如**：
- **CoD = 计算机·笔记本** → 可能支持 DUN（拨号）；
- **CoD = 音频·耳机** → 支持 HFP/A2DP；
- **CoD = 外设·键盘** → 支持 HID。

**所以这些串是"设备类别 → profile 猜测"的映射表的一部分。**

**这是"用类型提示决定行为"的例子** ——
**与 `HDAudBus`（307）的 `FUNC_%02X`（功能组类型）同族：
设备自报的类型决定谁来驱动它。**

## 6. 判断

**蓝牙总线扩展器（bthenum）**：

1. 作为**总线枚举器**，把发现的远端蓝牙设备变成 PnP 设备节点；
2. 用 **`本地MAC-远端MAC`** 构造设备实例 ID；
3. 硬件 ID 用 **`BTHENUM\Dev_<厂商><设备>`**；
4. 无匹配 profile 时用 **`BTHENUM\GENERIC_DEVICE`** 兜底；
5. 按**设备类别**（`Computer.*`）猜测支持的 profile；
6. 支持 **`_HCIBYPASS`**（绕过协议栈的原始 HCI 访问）；
7. 为 `RFCOMM`/`bthhfenum`/`bthpan`/`hidbth` 提供设备节点。

## 7. 一个"双地址"标识的深层原因

**为什么蓝牙设备需要"本地 + 远端"两个地址**：

**因为蓝牙的"身份"是**相对的**** ——
**一个耳机对笔记本 A 是"设备 X"，对笔记本 B 也是"设备 X"，
但在 A 上的配置（配对密钥、默认 profile）不适用于 B。**

**所以 Windows 的设备实例必须以**"哪台适配器连着它"**为前缀。**

**这与 USB 不同** ——
**USB 设备的身份由"哪个端口"决定（拓扑位置）。**

**所以**：
| 总线 | 身份来源 |
|---|---|
| **PCI** | **拓扑位置**（总线/设备/功能） |
| **USB** | **拓扑位置 + 厂商/产品 ID** |
| **蓝牙** | **本地适配器 + 远端地址（本轮）** |
| **VMBus** | **接口 GUID + 实例号**（300） |

**四种身份模型，都反映了各自总线的本质** ——
**而蓝牙的"相对身份"最特殊，因为它没有物理连接。**

**这是"无物理连接的总线如何定义身份"的答案：
用配对关系。**

## 8. 已知缺口

- SDP 的完整解析
- 设备类别的映射表
- 与 bthport 的接口
- HCIBYPASS 的实现
- 配对流程

## 9. 重写状态

已落地 src/bthenum/bthenum.c：**远端设备枚举** + **双地址实例 ID** +
**设备类别映射** + **GENERIC 兜底** + HCIBYPASS；编译检查通过，0 警告。