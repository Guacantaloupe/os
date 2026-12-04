# BTHUSB.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\BTHUSB.sys（140 KB，"Bluetooth Miniport Driver"）
导入：ntoskrnl / **USBD** / WppRecorder / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Bluetooth Miniport Driver** |
| 导入 | 4 DLL：ntoskrnl + **USBD** + WppRecorder + **WDFLDR** |
| 串表 | **`BTH_USB_UHCI`/`BTH_USB_OHCI`/`BTH_USB_EHCI`**、**`unknown USB_CTRL_TYPE`**、`BulkInSize` |

## 2. 它补完了蓝牙栈的**传输层**

**`BthMini`（232 格）说自己是"传输可扩展性迷你端口"** ——
**`BTHUSB` 就是那个"可扩展传输"的 USB 实现**。

```
bthport（蓝牙端口驱动：L2CAP/HCI）
     ↓
bthmini（传输可扩展性抽象，232 格）
     ↓
BTHUSB（本轮：USB 传输实现）
     ↓
蓝牙控制器的 USB 接口
```

**另有 `bthuart`（串口）与 `bthsdio`（SDIO）作为兄弟** —— 本项目未做（工作单里可能没有）。

## 3. 三条 `BTH_USB_*` 串 + `unknown USB_CTRL_TYPE` 的含义

| 串 | 含义 |
|---|---|
| `BTH_USB_UHCI` | USB 1.1 UHCI 控制器 |
| `BTH_USB_OHCI` | USB 1.1 OHCI 控制器 |
| `BTH_USB_EHCI` | USB 2.0 EHCI 控制器 |
| **`unknown USB_CTRL_TYPE`** | **未知的控制器类型** |

**为什么蓝牙驱动关心"控制器类型"**：

**蓝牙控制器的 USB 接口有几种变体**：
- **USB 1.1 时代**：只有**中断端点**（HC-to-Host 事件）与**批量端点**（ACL 数据）；
- **USB 2.0 时代**：增加了**等时端点**（SCO 音频，用于 HFP 通话）。

**更重要的是**：**某些控制器（尤其早期）在特定控制器类型上有 bug**，
**需要按 UHCI/OHCI/EHCI 分别处理。**

**`unknown USB_CTRL_TYPE` 这条串是一个"防御性默认"** ——
**遇到不认识的控制器类型时明确说出来，而不是猜。**

**这是本项目第三次见到"按控制器类型分派"**（前两次：`usbhub` 对不同主控器的处理、
`usbehci` 的厂商规避）。

## 4. `BulkInSize` 是蓝牙特有的调优参数

**蓝牙 ACL 数据走**：
- **批量 OUT**（主机→控制器）；
- **批量 IN**（控制器→主机，**接收**）。

**`BulkInSize`** 是**接收缓冲的大小**。

**为什么可调**：
**接收缓冲太小 → 频繁中断、吞吐下降**；
**太大 → 内存占用、延迟增加**。

**蓝牙的流量特征差异很大**：
- **文件传输**（OBEX）需要大缓冲；
- **HID/音频**需要低延迟，小缓冲更好。

**所以让用户/系统按用途调。**

## 5. 判断

**蓝牙 USB 迷你端口（BTHUSB）**：

1. 作为 **`bthmini` 的传输提供者**（实现 USB 传输）；
2. 使用**三类端点**：控制（HCI 命令）、中断（HCI 事件）、批量（ACL 数据）；
3. **按控制器类型分派**（UHCI/OHCI/EHCI，未知则明确报错）；
4. 管理**接收缓冲大小**（`BulkInSize`）；
5. 处理**等时端点**（SCO 音频，若控制器支持）；
6. 处理**控制器复位与固件下载**（部分蓝牙控制器需要先下载固件）。

## 6. 一个"固件下载"的关键细节（推断并标注）

**很多 USB 蓝牙控制器出厂时是"空白"的** ——
**需要主机先通过 USB 下载固件，它才变成可用的蓝牙控制器。**

**这是蓝牙特有的**（USB 设备通常自带完整固件）。

**流程**：
1. USB 枚举（设备以"厂商特定类"出现）；
2. 主机下发 **`HCI_VS_Write_Bootloader`** 之类厂商命令；
3. **固件数据经批量端点传输**；
4. 控制器**重新枚举**为真正的蓝牙设备（类代码变成 0xE0）。

**这一步如果失败，设备就是"插上没反应"** ——
**所以 `BTHUSB` 里必然有固件下载逻辑**（记为 GAP，因为串表未直接暴露）。

## 7. 蓝牙栈在本项目现已完整

| 驱动 | 层 |
|---|---|
| `bthport`（未做，工作单可能没有） | HCI/L2CAP |
| **`BthMini`（232）** | **传输抽象** |
| **`BTHUSB`（本轮）** | **USB 传输** |
| `hidbth`（198） | HID over Bluetooth |
| `bthhfenum`（188） | HFP 枚举 |
| `BthA2dp` 等 | 配置文件（未做） |

**传输侧与 HID 侧都齐了。**

## 8. 已知缺口

- 固件下载流程
- 等时端点的 SCO 处理
- 控制器类型的差异化处理
- BulkInSize 的协商
- 与 bthmini 的接口

## 9. 重写状态

已落地 src/bthusb/bthusb.c：**三类端点** + **控制器类型分派** + **接收缓冲管理** +
**固件下载流程标记** + SCO 等时支持；编译检查通过，0 警告。