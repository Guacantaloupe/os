# usbprint.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\usbprint.sys`（116 KB，**"USB Printer driver"** 10.0.26100.9818）
`.text` 45056 字节（raw）/ 42039（virtual）。INF：`usbprint.inf` → **Class = USB**，SvcDesc = "Microsoft USB PRINTER Class"。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"USB Printer driver"** |
| INF `Class` | **USB** |
| 导入 DLL | **只有 2 个**：ntoskrnl(66) + **USBD(2)** |

## 2. 导入表 → 机制

| 类别 | 导入 | 使能了什么 |
|---|---|---|
| **USB 描述符** | `USBD_ParseConfigurationDescriptorEx`、`USBD_CreateConfigurationRequestEx` | 找打印机接口、构造选择配置 URB（与 hidusb 同型） |
| **设备接口** | `IoRegisterDeviceInterface`、`IoSetDeviceInterfaceState`、`IoInvalidateDeviceRelations` | 按**打印机接口类**发布；子设备关系变化时通知 PnP |
| **WNF 状态** | **`ZwUpdateWnfStateData`** | 向 WNF（Windows Notification Facility）发布**打印机状态变化**——现代 Windows 的状态订阅机制 |
| **属性持久化** | `IoSetDevicePropertyData`、`ZwSetValueKey`/`ZwDeleteValueKey`、`IoOpenDeviceRegistryKey`/`IoOpenDeviceInterfaceRegistryKey` | 把 1284 ID 等写进设备属性/注册表 |
| **电源** | `PoStartNextPowerIrp`/`PoCallDriver`/`PoRequestPowerIrp` | 打印机常需 D3 唤醒 |
| **工作项/引用计数** | `IoAllocateWorkItem`/`IoQueueWorkItem`/`IoFreeWorkItem`、`KeWaitForSingleObject`/`KeSetEvent` | **复位工作项** + 挂起 I/O 计数（串表 `Pending iocount`） |
| Wil/ETW | 七件套 + `Etw*` | 灰度与诊断 |
| 其它 | `RtlAnsiStringToUnicodeString`/`RtlFreeUnicodeString`、`_vsnprintf`/`_vsnwprintf`、`RtlLogUnexpectedCodepath`、`strncmp`/`wcscmp`/`RtlCompareMemory` | 字符串与校验 |

## 3. 串表信息量罕见地大（等于自带流程注释）

```
USBPRINT.SYS: entering DriverEntry / exiting DriverEntry (%x)
USBPRINT_GetStringDescriptor: urb allocation failed
USBPRINT.SYS: IRP_MN_QUERY_DEVICE_TEXT: DeviceID=%ws
USBPRINT.SYS: Invalid length 1284 Id - ParPnpGetId
USBPRINT.SYS: DeviceIdString exceeded the writer-enforced MAX_ID_SIZE invariant.
USBPRINT.SYS: p1284Id exceeded the writer-enforced MAX_ID_SIZE invariant.
USBPRINT_PoRequestCompletion
USBPRINT.SYS: Entering USBPRINT_ResetWorkItem
USBPRINT.SYS: Pending iocount = %xp
USBPRINT.SYS: urb->Hdr.Status=%d
\SystemRoot\System32\DafIppUsb.Dll
```

## 4. 判断

**USB 打印机类驱动**：

1. 找打印机接口并选择配置；
2. 处理 **`IRP_MN_QUERY_DEVICE_TEXT`**：把 USB 字符串描述符读成 **DeviceID / 1284 ID**（IEEE 1284 设备标识），
   并做 **`MAX_ID_SIZE` 不变式校验**（防缓冲区溢出，`RtlLogUnexpectedCodepath` 兜底）；
3. 把 ID 写入设备属性/注册表，并通过 **WNF 发布状态**；
4. 打印作业期间维护**挂起 I/O 计数**；出错时 `USBPRINT_ResetWorkItem` 走工作项复位管线（USB 打印机经典的 bulk-out 卡死恢复）；
5. 电源路径支持 D3 唤醒；
6. 可选加载 `DafIppUsb.Dll`（IPP over USB 的用户态组件）。

## 5. 已知缺口

- 1284 ID 的解析规则（`ParPnpGetId` 的字段）
- 复位管线的重试与超时
- WNF 状态 ID
- DafIppUsb 的加载条件
- bulk 传输的分块与零长度包

## 6. 重写状态

已落地 `src/usbprint/usbprint.c`：设备接口注册 + `IRP_MN_QUERY_DEVICE_TEXT` 分支 + ID 长度不变式校验 +
挂起 I/O 计数 + 复位工作项 + WNF 发布骨架；编译检查通过，0 警告。