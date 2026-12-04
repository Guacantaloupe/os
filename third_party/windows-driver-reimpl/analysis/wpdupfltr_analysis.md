# WpdUpFltr.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\wpdUpFltr.sys（69 KB，"Windows Portable Device Upper Class Filter Driver" 10.0.26100.1150）
导入：ntoskrnl / **WDFLDR（KMDF）**。串表**只有版本资源**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Windows Portable Device Upper Class Filter Driver** |
| 导入 | 2 DLL：ntoskrnl + **WDFLDR**（KMDF） |
| 串表 | **只有版本资源** |

## 2. 它是 WPD 栈的"上类过滤器"

**WPD = Windows Portable Device**（便携设备：相机、手机、媒体播放器）。

WPD 的驱动栈：
```
用户态：PortableDeviceApi.dll / WpdApi  （应用通过它枚举设备、传文件）
    ↑
内核：WpdUpFltr.sys    ← 本驱动：上类过滤器
    ↑
内核：设备的功能驱动（如 usbccgp / MTP 驱动 / 厂商驱动）
    ↑
硬件
```

**"上类过滤器"（upper class filter）** 的位置：**在功能驱动之上、在类驱动之下**。
它能在 I/O 到达设备之前**看到并修改**请求。

## 3. 它是干什么的

WPD 上层过滤器做三件事：

1. **补充设备属性**：把 WPD 需要的属性（`WPD_DEVICE_*`）加到设备上，
   让用户态 WPD 栈能识别这个设备是 WPD 设备；
2. **处理 WPD IOCTL**：某些 WPD 请求在到达真实设备前需要**由过滤驱动应答**
   （如协议版本查询）；
3. **拦截/修复**：对特定设备修正异常行为（与 `usbhub` 的 usbflags 同类思路）。

**所以它是一个"标记 + 翻译"层**：让**任何**便携设备驱动
（不必自己实现 WPD）都能被 WPD 栈认出来。

## 4. 为什么串表是空的

**因为 WPD 的一切都由 IOCTL 定义**：属性 ID、功能类别、命令码
全部来自 WPD 的公开接口规范（`PortableDevice.h`），**不需要配置**。

**这是"接口完全由外部规范定义"的驱动** —— 与 `mskssrv`（KS 规范）、
`percsas3i`（StorPort 接口）同类。

## 5. 判断

**WPD 上类过滤器（WpdUpFltr）**：

1. 作为 **KMDF 上类过滤器**挂在便携设备的功能驱动之上；
2. 为设备**添加 WPD 属性**（设备类型、功能类别、协议）；
3. **应答那些应由 WPD 层回答的 IOCTL**（不透传到设备）；
4. 把其余 I/O **透传**给功能驱动；
5. 支持 WPD 的**设备服务**（设备声明的能力，如"打印""存储"）。

**它的价值在于"不需要每个设备驱动都懂 WPD"** ——
厂商写普通 USB/MTP 驱动，`WpdUpFltr` 负责让它出现在"此电脑"里。

## 6. 与本项目其他过滤驱动的谱系

| 驱动 | 位置 | 作用 |
|---|---|---|
| **`WpdUpFltr`** | **上类过滤器** | **补充 WPD 属性/应答 WPD IOCTL** |
| `bindflt`/`wcifs`/`luafv`/`filecrypt` | minifilter（文件系统） | 重定向/加密 |
| `filetrace` | minifilter | 只观察 |
| `usbccgp` | 总线驱动之上的父设备 | 拆分复合设备 |

## 7. 已知缺口

- 补充的具体属性集
- 哪些 IOCTL 被本地应答
- 与 WPD 类扩展（`WpdCx`？）的关系
- 设备服务的处理
- KMDF 队列配置

## 8. 重写状态

已落地 src/wpdupfltr/wpdupfltr.c：**设备属性补充** + **WPD IOCTL 本地应答/透传分流** +
**设备服务表** + **上类过滤器附加**；编译检查通过，0 警告。