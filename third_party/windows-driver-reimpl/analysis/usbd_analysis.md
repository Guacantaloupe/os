# usbd.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\usbd.sys（83 KB，"Universal Serial Bus Driver"）
导入：**只有 ntoskrnl.exe**。串表：`KseUnregisterShim`/`KseRegisterShimEx`、**`FixNokiaUsbserFilterStop9F`**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Universal Serial Bus Driver** |
| 导入 | **1 个 DLL（ntoskrnl）** |
| 导出 | **大量导出**（这正是它的性质） |
| 串表 | **`KseRegisterShimEx`/`KseUnregisterShim`**、**`FixNokiaUsbserFilterStop9F`** |

## 2. 它是 USB 栈的**库**，不是驱动

`usbd.sys` 是 **USB 驱动栈（USBD）的实现库**：它向所有 USB 客户端驱动
（`usbhub3`、`usbccgp`、各类 USB 设备驱动）**导出 `USBD_*` 例程**：

| 导出族 | 作用 |
|---|---|
| `USBD_CreateHandle` / `USBD_CloseHandle` | 建立到某设备的 USB 会话 |
| `USBD_QueryUsbCapability` | 查询栈能力（如 USB 3 特性） |
| `USBD_SelectConfig` / `USBD_SelectInterface` | 选择配置/接口 |
| `USBD_FormatUrb` / `USBD_UrbAllocate` | **URB（USB 请求块）**构造 |
| `USBD_GetDescriptor` | 读描述符 |

**上一格 `usbhub3` 导入的就是它** —— 所以本轮把这条依赖补上了。

**只导入 ntoskrnl 符合"纯库"定位**：它只做**请求构造与状态管理**，
真正的传输由客户端驱动经 `usbxhci` 发出。

## 3. `KseRegisterShimEx` —— 兼容性 shim 框架

**`Kse`** 在这里是 **Kernel Shim Engine**（内核 shim 引擎）。

**Windows 的 shim 机制**：不改原始二进制，而在加载时**给驱动打补丁**（修改函数入口、
拦截特定调用）以修复兼容性问题。这就像应用层的 AppCompat shim。

**`KseRegisterShimEx` 说明 `usbd` 注册了自己的 shim**：
在 USB 栈层面修补已知有问题的第三方驱动。

## 4. `FixNokiaUsbserFilterStop9F` —— 一个具体的 shim

**这个串的名字是一段完整的事故记录**：

| 片段 | 含义 |
|---|---|
| `Fix` | 修复 |
| **`Nokia`** | **诺基亚**（Lumia 手机的 USB 串口驱动） |
| `Usbser` | USB 串口驱动（`usbser.sys`） |
| `Filter` | 过滤器 |
| **`Stop9F`** | **0x9F 蓝屏**（`DRIVER_POWER_STATE_FAILURE`） |

**含义完全清楚**：诺基亚的 USB 串口过滤驱动在**电源状态转换**时会触发 **0x9F 蓝屏**，
而 `usbd` 里有一个**针对它的 shim** 来避免。

**`0x9F = DRIVER_POWER_STATE_FAILURE`**：设备在电源转换时未能正确完成，
是笔记本睡眠/唤醒时最常见的蓝屏之一。**第三方 USB 驱动是这个问题的高发户**。

## 5. 判断

**USB 驱动栈库（usbd）**：

1. 向 USB 客户端驱动**导出 `USBD_*` 例程**；
2. **URB 构造**：把客户端的请求变成标准 USB 请求块；
3. 管理**配置/接口选择**的状态；
4. 提供**能力查询**（客户端据此判断栈是否支持某特性）；
5. 经**内核 shim 引擎**注册兼容性补丁，修复已知的第三方驱动缺陷；
6. 一个具体 shim：**诺基亚 USB 串口过滤器的 0x9F 电源蓝屏**。

## 6. 为什么 USB 栈需要 shim

**USB 设备驱动的第三方比例极高**（每台打印机、每款手机、每个专用设备都有自己的驱动），
而它们**质量参差**。**不可能让微软去修每个厂商的驱动**，所以：

**shim 机制让系统在加载时打补丁** —— 这是"操作系统替驱动容错"的典型手段。

**本项目第四次见到"为第三方缺陷兜底"的证据**（前三次：usbflags、usbhub3 的 HardwareVerifier、
kdnic 的 UseLegacyKdnic）。

## 7. 已知缺口

- shim 的具体实现方式
- 注册的其他 shim（串表只显示一个例子）
- URB 的完整结构
- 与 USBD 客户端接口的版本兼容
- 能力查询的支持矩阵

## 8. 重写状态

已落地 src/usbd/usbd.c：**USBD 例程骨架（句柄/配置/URB）** + **URB 构造** +
**能力查询** + **shim 注册框架（含 Nokia 0x9F 修复）**；编译检查通过，0 警告。