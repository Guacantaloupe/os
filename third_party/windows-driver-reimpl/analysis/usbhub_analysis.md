# usbhub.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\usbhub.sys`（563 KB，**"Default Hub Driver for USB"** 10.0.26100.1）
`.text` **392951 字节**（本项目最大，约为第二名的 3 倍）。INF：`usbhub3.inf` → **Class = USB**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Default Hub Driver for USB"** |
| INF `Class` | **USB** |
| 导入 DLL | 6 个：ntoskrnl.exe、HAL.dll、**WMILIB.SYS**、**ksecdd.sys**、**USBD.SYS**、WppRecorder.sys |
| 逐函数导入名 | **未取到**（objdump 对 393 KB 的 .text 先输出 `.pdata` 洪水，代理如实报告失败） |

## 2. 由 DLL 组合 + 串表推断的机制

| DLL | 说明 |
|---|---|
| **USBD.SYS** | 用 `USBD_ParseConfigurationDescriptor*`/`CreateConfigurationRequest*`/`AllocateHubNumber`/`CalculateUsbBandwidth` 等**导出库**——hub 驱动正是它最主要的消费者 |
| **WMILIB.SYS** | WMI 系统控制（hub 端口状态暴露给管理面） |
| **ksecdd.sys** | 内核安全（设备安装/描述符校验用哈希或证书） |
| **HAL.dll** | `KeStallExecutionProcessor`（端口复位后的微秒级延时） |
| WppRecorder | WPP 飞行记录器 |

## 3. 串表 —— 这是一个**兼容性规则数据库**

```
USB\VID_nnnn
IgnoreHWSerNum%04x%04x
\Registry\Machine\System\CurrentControlSet\Control\usbflags
usbflags
UxdGlobalDeleteOnDisconnect
ResetOnResume
DisableOnSoftRemove
RequestConfigDescOnReset
SkipBOSDescriptorQuery
MSOSDescriptorHang
MSFT100
```

`usbflags` 键 + 这些值名，构成了 **USB 设备兼容性覆盖（compat overrides）**：
按 VID/PID 决定"是否忽略硬件序列号、恢复时是否复位、软移除是否禁用、复位时是否重新请求配置描述符、
是否跳过 BOS 描述符查询、MS OS 描述符是否会导致挂起"。`MSFT100` 是微软 OS 描述符的签名。

## 4. 判断

**USB hub 类驱动**（本项目代码量最大的目标）：

1. 为每个 hub 建 FDO，为每个**下游端口**建 PDO（这是 `IoInvalidateDeviceRelations` 类操作的来源）；
2. 端口枚举与复位：`KeStallExecutionProcessor` 做复位后的稳定延时；
3. 用 **usbflags 兼容性规则**修正设备行为（VID/PID 粒度，`%04x%04x` 即 VID+PID）；
4. 通过 **WMILIB** 暴露端口/连接状态；
5. **ksecdd** 参与设备安装与描述符的可信判定；
6. 带宽仲裁（`USBD_CalculateUsbBandwidth`）与 hub 编号分配（`USBD_AllocateHubNumber`）。

## 5. 已知缺口

- **逐函数导入名**（阻塞，需改用 dumpbin / 直接解析 IAT）
- 端口状态机（复位→使能→枚举→挂起）
- 带宽分配表与周期调度（等时/中断端点）
- usbflags 各值的判定顺序
- WMILIB 的 MOF 类
- ksecdd 的具体用法（签名验证？）

## 6. 重写状态

已落地 `src/usbhub/usbhub.c`：hub FDO + 端口 PDO 骨架 + 端口复位（含短延时）+ **usbflags 兼容性规则读取与应用** +
WMI 注册 + 带宽/hub 编号调用桩；编译检查通过，0 警告。
**骨架级**：393 KB 的 .text 只能取主干，逐函数导入名待补。