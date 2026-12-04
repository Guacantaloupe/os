# mouhid.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\mouhid.sys（"HID Mouse Filter Driver"）
无 Group。导入 DLL：ntoskrnl / **WMILIB** / **HIDPARSE** / WppRecorder。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **HID Mouse Filter Driver** |
| 导入 | 4 个：ntoskrnl + WMILIB + **HIDPARSE** + WppRecorder |
| 串表 | **一串"设备兼容性开关"**（见下） |

## 2. 它做什么

`mouhid` 是 **HID 鼠标的功能驱动（上层过滤器）**：它挂在 `hidclass` 之上，
把 HID 报告（一个字节数组）解析成鼠标输入数据（X/Y/按键/滚轮），再交给 `mouclass`。

**`HIDPARSE` 这个导入就是关键**：HID 报告描述符是**自描述的**——设备用一段字节码声明
"第 3 个字节的第 1 位是左键"。`HIDPARSE` 提供**描述符解释器**，`mouhid` 用它把报告字段定位出来。
所以它不需要硬编码任何设备的报告格式。

## 3. 串表：兼容性开关清单

```
UseOnlyMice                              ← 只接受鼠标设备（拒绝其他用途）
TreatAbsoluteAsRelative                  ← 绝对坐标当相对处理（修复某些平板/触控板）
TreatAbsolutePointerAsAbsolute           ← 绝对指针保持绝对
FlipFlopWheel                            ← 反转滚轮方向
Kernel-OneCore-DeviceFamilyID            ← 设备家族 ID（特性门）
```

前四个都是**设备行为修正**，与 `usbhub` 的 `usbflags`、`usbstor` 的 `usbstor\%04x%04x` 是同一类设计：
**按设备/策略修正异常行为**。

`TreatAbsoluteAsRelative` 特别值得注意：绝对坐标设备（数位板）若被当成相对设备，
光标会"跳"，所以需要显式开关控制。

## 4. 导入表其余要点

- **标准 HID 客户端**：`IoAttachDeviceToDeviceStack`、`IoBuildDeviceIoControlRequest`（向 hidclass 发 IOCTL 取报告）
- **注册表**：`IoOpenDeviceRegistryKey` + `ZwQueryValueKey`（读上表那些开关）
  与 `ZwQueryLicenseValue`（**按 Windows 版本/许可证门控行为**）
- **电源**：`PoStartNextPowerIrp`/`PoCallDriver`
- **MDL**：`IoAllocateMdl`/`MmBuildMdlForNonPagedPool`（报告缓冲）
- **WMI**：`IoWMIRegistrationControl` + WMILIB

## 5. 判断

**HID 鼠标过滤器（mouhid）**：

1. 挂到 hidclass 之上，打开其 HID 报告接口；
2. 用 **HIDPARSE 解释描述符**，定位 X/Y/按键/滚轮字段的位偏移；
3. 收 HID 报告 → 解析成鼠标数据 → 交给 mouclass；
4. 按注册表开关修正行为（绝对/相对、滚轮方向、只接受鼠标）；
5. 按许可证值门控部分行为（版本差异）；
6. 电源与 WMI 标准处理。

**它与本项目已完成的 `mouclass`（鼠标类驱动）配对**：
`mouhid`（HID 设备侧）↔ `mouclass`（类层）↔ 用户态。

## 6. 已知缺口

- HID 报告描述符的字段提取细节（在 HIDPARSE 里）
- 绝对/相对坐标的换算
- 报告速率与缓冲策略
- `Kernel-OneCore-DeviceFamilyID` 的判定
- WMI 类定义

## 7. 重写状态

已落地 src/mouhid/mouhid.c：**HID 报告字段表（X/Y/按键/滚轮偏移）** + **报告解析** +
**四个兼容性开关的判定** + 许可证门 + 设备附加 + MDL 报告缓冲 + 电源/WMI；编译检查通过，0 警告。