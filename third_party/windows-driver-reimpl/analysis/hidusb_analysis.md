# hidusb.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\hidusb.sys`（128 KB，**"USB Miniport Driver for Input Devices"** 10.0.26100.9974）
`.text` 28023 字节。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"USB Miniport Driver for Input Devices"** |
| INF `Class` | 本机未找到（inbox 驱动 INF 以 oemNN.inf 暂存） |
| **决定性导入** | **`HIDCLASS.SYS!HidRegisterMinidriver`**（唯一一个 HIDCLASS 导入）+ `USBD.SYS!USBD_ParseConfigurationDescriptorEx`、`USBD_CreateConfigurationRequestEx` |

结论：**HID 类迷你驱动**（HIDCLASS 是类驱动，USBD 提供 USB 描述符解析与配置请求构造）。

## 2. 导入表 → 机制

| DLL | 导入 | 使能了什么 |
|---|---|---|
| **HIDCLASS.SYS** | **`HidRegisterMinidriver`** | 向 HID 类驱动注册迷你驱动——HID 报告处理、集合解析、IOCTL 面全归 HIDCLASS |
| **USBD.SYS** | `USBD_ParseConfigurationDescriptorEx`、`USBD_CreateConfigurationRequestEx` | 从配置描述符里找 HID 接口，构造 `URB_FUNCTION_SELECT_CONFIGURATION` 选择它 |
| ntoskrnl | **移除锁**（`IoInitialize/Acquire/ReleaseRemoveLockEx`、`ReleaseRemoveLockAndWaitEx`） | PnP 移除与在途请求保护（HID 迷你驱动必备） |
| ntoskrnl | `IoAllocateWorkItem`/`IoQueueWorkItem`/`IoFreeWorkItem` | 把非分页/高 IRQL 事件推迟到工作项 |
| ntoskrnl | `MmMapLockedPagesSpecifyCache` | 把 HID 报告缓冲映射给调用方 |
| ntoskrnl | `IoBuildDeviceIoControlRequest`、`IoSetCompletionRoutineEx`、`IofCallDriver`、`IoCancelIrp`、`KeWaitForSingleObject` | 同步/异步下发 URB 与内部控制 |
| ntoskrnl | `IoInvalidateDeviceState` | 设备状态变化时通知 PnP |
| ntoskrnl | `PoStartNextPowerIrp`/`PoCallDriver` | 电源路径 |
| ntoskrnl | **ETW 四件套 + Wil 七件套** | 诊断与灰度（Wil 第 8 例） |
| WppRecorder | `WppAutoLog*`/`WppRecorderReplay` | WPP 飞行记录器 |

## 3. 判断

**USB HID 迷你驱动**（HIDCLASS 之下的 USB 传输层）：

1. `DriverEntry` 填充 `HID_MINIDRIVER_REGISTRATION` 并调 `HidRegisterMinidriver` —— 之后所有 HID 语义（报告描述符、集合、IOCTL）由 HIDCLASS 处理；
2. `AddDevice` 建 FDO/PDO 并初始化移除锁；
3. 启动设备时：`USBD_ParseConfigurationDescriptorEx` 找 HID 接口 → `USBD_CreateConfigurationRequestEx` 构造选择配置的 URB → 下发；
4. 之后 HIDCLASS 通过本驱动的回调提交中断 IN/OUT 传输；
5. 高 IRQL 事件经工作项推迟；报告缓冲用 `MmMapLockedPagesSpecifyCache` 映射。

## 4. 已知缺口

- `HID_MINIDRIVER_REGISTRATION` 的字段布局与回调集
- URB 提交/完成的具体分支（中断 IN、SET_REPORT 等）
- 工作项承载的具体工作
- Wil feature id、ETW 事件、WPP GUID

## 5. 重写状态

已落地 `src/hidusb/hidusb.c`：本地重建 `HID_MINIDRIVER_REGISTRATION` + `HidRegisterMinidriver` 调用 +
移除锁 + 描述符解析/配置请求骨架 + 工作项与报告映射桩；编译检查通过，0 警告。