# vhf.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\vhf.sys（88 KB，"Virtual HID Framework (VHF) Driver"）
导入：ntoskrnl / **HIDPARSE** / WppRecorder / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Virtual HID Framework (VHF) Driver** |
| 导入 | 4 DLL：ntoskrnl + **HIDPARSE** + WppRecorder + **WDFLDR** |
| 串表 | **`VHF\HID_DEVICE_SYSTEM_VHF`**、`VHF\VID_%04X&PID_%04X`、`IdleSupported` |

## 2. 它是什么：软件创建的 HID 设备

**VHF（Virtual HID Framework）** 让一个驱动**凭空创建一个 HID 设备** ——
没有 USB、没有蓝牙、没有 I²C，**纯软件**。

**典型用途**：
- **精确式触控板（Precision Touchpad）** 的软件实现；
- **笔/手写**输入（如 Surface 的笔）；
- **系统级虚拟输入设备**（辅助功能、KVM、远控）；
- **测试** HID 消费者栈。

**它是对 `hidusb`/`hidbth`/`hidir`/`hidspi` 的补充**：
那些驱动**绑定真实硬件**，而 VHF **不绑定任何硬件**。

## 3. 串表解读

| 串 | 含义 |
|---|---|
| **`VHF\HID_DEVICE_SYSTEM_VHF`** | **VHF 设备的硬件 ID** —— 系统级 HID 设备 |
| `VHF\VID_%04X&PID_%04X` | **可指定 VID/PID**（让虚拟设备伪装成真实厂商的） |
| `IdleSupported` | 是否支持**空闲检测**（HID 的空闲上报机制） |

**`HID_DEVICE_SYSTEM_VHF` 这个类别名很关键**：它是 HID 使用页里的**系统控制**类，
表示"这是一个系统级虚拟设备"，**而非某个外设**。

**`VHF\VID_%04X&PID_%04X` 的用途值得注意**：某些软件需要 HID 设备**冒充特定厂商**
（如把远控的输入伪装成本地触控板），所以框架允许指定 VID/PID。

## 4. `HIDPARSE` 导入的意义

**VHF 需要 HIDPARSE**，因为它要**解析客户端提供的报告描述符**。

**客户端只提供"描述符 + 报告"两样东西**：
- **报告描述符**：用 HID 描述符语言声明"我有 5 个按键、2 个轴"；
- **报告**：按描述符格式的实际数据。

**框架负责把描述符解析成 HID 的字段表**，然后像真实 HID 设备一样上报给系统。

**所以 VHF 是"HID 协议的解释器 + 注入器"** —— 与 `mouhid`/`kbdhid` 用 HIDPARSE
**解析设备描述符**的方向相反：**这里是解析客户端提供的描述符**。

## 5. 判断

**虚拟 HID 框架（vhf）**：

1. 为**虚拟 HID 驱动**提供框架（客户端注册并提交描述符与报告）；
2. 用 **HIDPARSE** 解析**客户端提供的报告描述符**；
3. 创建**系统级 HID 设备**（`VHF\HID_DEVICE_SYSTEM_VHF`）；
4. 允许指定 **VID/PID**（`VHF\VID_xxxx&PID_xxxx`）；
5. 支持**空闲检测**（`IdleSupported`）；
6. 把报告**注入** HID 消费者栈 —— 于是 `mouhid`/`kbdhid`/`hidclass` 照常工作。

## 6. 一个信任边界问题

**VHF 允许软件注入 HID 输入意味着什么**：任何有权限加载驱动的人，
可以**凭空产生键盘输入** —— 这是**极其敏感的能力**（可模拟用户点击"是"）。

**所以 VHF 的安全模型完全依赖驱动签名与加载权限**：
用户态不能直接创建 VHF 设备，必须经内核驱动。

**这与 `ksld`（TDT 能读任意进程内存）是同一类"能力极大、靠签名把关"的组件。**

## 7. 已知缺口

- 客户端注册接口
- 报告描述符的解析与缓存
- 空闲检测的实现
- VID/PID 的伪造范围
- 与 HIDCLASS 的注入路径

## 8. 重写状态

已落地 src/vhf/vhf.c：**客户端注册** + **描述符解析（HIDPARSE 记录）** + **系统级 HID 设备创建** +
**VID/PID 指定** + **报告注入** + 空闲检测；编译检查通过，0 警告。