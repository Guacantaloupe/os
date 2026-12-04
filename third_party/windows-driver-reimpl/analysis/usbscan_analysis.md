# usbscan.sys 逆向分析记录

目标文件：`C:\Windows\system32\DriverStore\FileRepository\sti.inf_amd64_312bafb486f400d1\usbscan.sys`
（116 KB，**"USB Scanner Driver"** 10.0.26100.9974）`.text` 15223 字节。
INF：`sti.inf` → **Class = Image**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"USB Scanner Driver"** |
| INF `Class` | **Image** |
| 导入 DLL | **2 个**：ntoskrnl(61) + **USBD(3)** |

## 2. 导入表 → 机制

| 类别 | 导入 | 使能了什么 |
|---|---|---|
| **设备命名** | — | 串表 `\Device\Usbscan%d` + `\DosDevices\Usbscan%d`（**每个扫描仪一个设备 + 一个 DOS 链接**） |
| **超时机制** | **`KeSetTimer`/`KeInitializeTimer`/`KeCancelTimer`/`KeReadStateTimer`** + `KeInitializeDpc`/`KeRemoveQueueDpc` + `KeInitializeEvent`/`KeSetEvent` | 串表的 **`TimeoutEvent`/`TimeoutRead`/`TimeoutWrite`** → **读/写各有独立超时**（扫描仪读取可长时间等待） |
| USB | `USBD_ParseDescriptors`、`USBD_ParseConfigurationDescriptorEx`、`USBD_CreateConfigurationRequestEx` | 批量传输的端点配置 |
| **32 位兼容** | **`IoIs32bitProcess`** | **区分 32/64 位调用方**（扫描仪 IOCTL 结构含指针，必须按调用方位宽解释） |
| **用户缓冲校验** | **`ProbeForRead`** + `__C_specific_handler` | 用户态传入的结构体必须先探测 |
| 设备接口 | `IoRegisterDeviceInterface`、`IoSetDeviceInterfaceState`、`IoCreateSymbolicLink`/`IoDeleteSymbolicLink` | 发布 STI（Still Image）接口 |
| 移除锁 | 三件套（`Initialize`/`Acquire`/`Release`/`ReleaseAndWaitEx`） | 拔插与在途 I/O |
| 电源 | `PoStartNextPowerIrp`/`PoCallDriver`/`PoRequestPowerIrp`/`PoSetPowerState` | 扫描仪休眠唤醒 |
| 工作项 | `IoAllocateWorkItem`/`IoQueueWorkItem`/`IoFreeWorkItem` | 延迟处理 |
| 注册表/字符串 | `IoOpenDeviceRegistryKey`、`ZwQueryValueKey`/`ZwSetValueKey`、`RtlQueryRegistryValuesEx`、`RtlUnicodeStringToInteger`、`wcsstr`、`_vsnwprintf`、`RtlInitUnicodeString`/`RtlFreeUnicodeString` | `CreateFileName`（图像文件命名模板）、超时值 |
| MDL | `MmMapLockedPagesSpecifyCache` | 图像缓冲映射给用户态 |
| 其它 | `IoWMIRegistrationControl`、`Etw*`、Wil 七件套、`IoBuildDeviceIoControlRequest`、`IoCancelIrp`、`MmGetSystemRoutineAddress` | 诊断、取消、动态解析 |

## 3. 判断

**USB 扫描仪驱动（WIA/STI 的 USB 传输层）**：

1. 为每台扫描仪建 `\Device\Usbscan%d` 与 `\DosDevices\Usbscan%d`，并注册 STI 设备接口；
2. 用批量传输端点收发扫描数据；**读/写各配一个定时器**（`TimeoutRead`/`TimeoutWrite`），
   超时后通过 `TimeoutEvent` 唤醒等待方；
3. **`IoIs32bitProcess` 是关键**：IOCTL 里带指针结构，32 位调用方进来时必须做位宽转换；
4. `ProbeForRead` + SEH 校验用户结构；
5. `CreateFileName` 决定扫描结果的默认文件名模板；
6. 图像缓冲通过 MDL 映射，避免大图拷贝。

## 4. 已知缺口

- IOCTL 集合与 32/64 位结构的转换细节
- `CreateFileName` 的模板格式
- 超时的默认值与是否可配
- 批量传输的分包与短包处理
- STI 接口 GUID

## 5. 重写状态

已落地 `src/usbscan/usbscan.c`：`\Device\Usbscan%d` 命名 + 设备接口 + 读/写双定时器（超时事件）+
32 位调用方判定 + ProbeForRead 校验 + 移除锁 + 电源分发骨架；编译检查通过，0 警告。