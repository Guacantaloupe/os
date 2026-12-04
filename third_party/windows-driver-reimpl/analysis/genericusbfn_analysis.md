# genericusbfn.sys 逆向分析记录（符号优先）

目标文件：`C:\Windows\system32\DriverStore\FileRepository\genericusbfn.inf_amd64_71c810ddc0116541\genericusbfn.sys`
（60 KB，"Generic USB Function Class Driver" 10.0.26100.4202，KMDF）

## 一、身份

**USB Function（设备侧 USB）通用类驱动骨架**：基于 Ufx（USB Function 类扩展）库 `UsbFnKmClassLib*`，
把固件/上层描述的一组 USB 端点（pipe）注册成一个"功能类设备"，并向用户态暴露
`\DosDevices\GenericUsbFn_<name>` 形式的符号链接。

UTF-16 串表关键项：`\DosDevices\GenericUsbFn_`、`KmdfLibrary`（KMDF 类扩展绑定）。
**没有 WPP/ETW 导入**（只有 ntoskrnl + WDFLDR），说明跟踪完全依赖 KMDF 自身。

## 二、回调与库（PDB 全量）

| 符号 | 地址 | 说明 |
|---|---|---|
| DriverEntry | 0xb03c | |
| OnDeviceAdd | 0xa010 | EvtDeviceAdd |
| OnDevicePrepareHardware | 0xa2a0 | 资源准备 + Ufx 类注册 |
| OnDeviceCleanup | 0x1e80 | |
| OnIoDeviceControl | 0x1ec0 | `IRP_MJ_DEVICE_CONTROL` |
| AssignS0IdleSettings | 0x1dc8 | **S0 空闲电源策略**（WdfDeviceAssignS0IdleSettings） |
| UsbFnKmClassLibGetClassInformation | 0x2784 | 类信息查询 |
| UsbFnKmClassLibHelperAllocatePipeMemoryForDeviceSpeed | 0x2940 | **按设备速度分配 pipe 内存** |
| UsbFnKmClassLibHelperCreateClassRegistrationObjectWithContext | 0x2adc | 创建类注册对象（带上下文） |
| UsbFnKmClassLibHelperPipeIdWdfMemoryDestroy | 0x2d64 | pipe 内存销毁 |
| UsbFnKmClassLibHelperSendDeviceIoControlSynchronous | 0x2ec8 | 同步下发 IOCTL 给 Ufx |
| UsbFnKmClassLibRegisterClassDevice | 0x2fec | **注册功能类设备** |
| UsbFnKmClassLibUnregisterClassDevice | 0x32a4 | 注销 |
| RtlUnicodeStringPrintf | 0x21a4 | 构造 `\DosDevices\GenericUsbFn_` 名字 |
| vsnwprintf / woutput_l / flsbuf 等 | 0x1020… | CRT 格式化（名字拼接） |

## 三、观察到的结构

1. **类注册流程**（由库函数名直接给出）：
   `GetClassInformation → CreateClassRegistrationObjectWithContext → AllocatePipeMemoryForDeviceSpeed → RegisterClassDevice`
   注销对称：`UnregisterClassDevice` + `PipeIdWdfMemoryDestroy`。
2. **符号链接**：`\DosDevices\GenericUsbFn_` 前缀 + `RtlUnicodeStringPrintf` 拼后缀（实例名）。
3. **电源**：`AssignS0IdleSettings` 表明该驱动参与 S0 空闲（设备空闲时进低功耗），
   对 USB function 类设备是典型配置。
4. **无 WPP**：与 MTConfig/amdi2c 不同，这个驱动连 WPP 都没有，只有 KMDF 内建跟踪。

## 四、已知缺口

- `OnIoDeviceControl`(0x1ec0) 接受的 IOCTL 集合（本次未逐条比对；符号层面只见单个处理函数）
- Ufx 类注册结构体（`UFX_CLASS_*`）的具体字段与 `ClassInformation` 内容
- `OnDevicePrepareHardware`(0xa2a0) 的资源解析（端点/pipe 数量来自 INF 还是固件）
- `AssignS0IdleSettings` 的空闲超时/深度参数

## 五、重写状态

已落地 `src/genericusbfn/genericusbfn.c`：OnDeviceAdd（设备 + 符号链接构造）、OnDevicePrepareHardware（类注册骨架）、
OnDeviceCleanup、OnIoDeviceControl、AssignS0IdleSettings、DriverEntry；编译检查通过，0 警告。

## 符号地址表（PDB 实证，第 62 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`c0001010 |
| vsnwprintf | 00000001`c0001020 |
| vsnwprintf_l | 00000001`c0001040 |
| flsbuf | 00000001`c0001138 |
| woutput_l | 00000001`c0001148 |
| write_char | 00000001`c0001a54 |
| write_multi_char | 00000001`c0001aa8 |
| write_string | 00000001`c0001b00 |
| guard_check_icall_nop | 00000001`c0001b80 |
| invalid_parameter | 00000001`c0001b80 |
| get_printf_count_output | 00000001`c0001b8c |
| fputwc_nolock | 00000001`c0001bac |
| mbtowc | 00000001`c0001bf8 |
| _GSHandlerCheck | 00000001`c0001c4c |
