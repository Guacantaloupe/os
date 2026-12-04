# MTConfig.sys 逆向分析记录（符号优先）

目标文件：`C:\Windows\system32\drivers\MTConfig.sys`（52 KB，"Microsoft Multi-Touch HID Driver" 10.0.26100.1150）
方法：公开 PDB + 反汇编。KMDF；无 WDFLDR 之外的框架依赖，代码量很小（只有 6 个真函数）。

## 一、唯一 IOCTL（实测）

`MTConfigEvtIoDeviceControl`（0x83f0）第一个动作就是拿 IOCTL 码比较：

```
cmp $0xb0191, 0xa0(%rsp)     ; 0x8479
jne <done>
```

**IOCTL = `0x000B0191`**，解码：DeviceType = **0x0B (11)**、Function = **0x64**、Method = **1 (METHOD_IN_DIRECT)**、Access = 0。

其余码一律走出口（不处理）。

## 二、前置门禁（同一函数 0x8486-0x84ed）

```
if (fileCtx->[0x40] != 1)          -> 退出            ; 0x8488
if (deviceCtx->[0x28] != 0)        -> 退出            ; 0x848f
if (InputBufferLength == 0)        -> 记日志并退出     ; 0x84be
```

即：**文件上下文必须是"已就绪"态（值 1），设备上下文的重试标志必须为 0，输入长度必须非零**。

## 三、命令块构造（MTConfigBuildCommand 0x11f0）

```c
*out = NULL;
cmd = ExAllocatePool2(NON_PAGED, 0x40, 'TMco');    // 池标签 0x6f634d54 = "TMco"
if (!cmd) return FALSE;
RtlZeroMemory(cmd, 0x40);
cmd->[0x08] = ExAllocatePool2(NON_PAGED, length, 'TMco');   // 独立数据缓冲
if (!cmd->[0x08]) { WPP 日志; ExFreePoolWithTag(cmd,'TMco'); return FALSE; }
cmd->[0x00] = length;      // dword
cmd->[0x14] = length;      // dword
cmd->[0x20] = source;      // 指针
*out = cmd; return TRUE;
```

**命令块固定 0x40 字节**，数据缓冲单独分配，两者同一池标签 `'TMco'`。

## 四、执行链（0x8504-0x8560）

```c
if (!MTConfigBuildCommand(deviceCtx, ioctl, inBuf, &cmd)) { ... }
status = WdfRequestRetrieveInputBuffer? (表槽 0x868, request, len, &ptr, NULL)
if (NT_SUCCESS(status)) {
    memcpy(cmd->[0x08], ptr, cmd->[0x00]);          // 0x2140 = memcpy
    MTConfigRepeatConfigCmd(cmd);                    // 0x131c
    deviceCtx->[0x20] = InputBufferLength;           // 记录已下发长度
} else { WPP ... }
```

`MTConfigSendCmd`(0x1420) 是真正的下发（向父设备/子 HID 栈发请求），`MTConfigRepeatConfigCmd`(0x131c)
负责重试/重复下发；`IoctlRequestCompletion`(0x1020) 是完成例程（注意 0x1020 处还有
`cmp $0xc0000120` = STATUS_CANCELLED 的分支）。

## 五、其他

- `MTConfigEvtDeviceD0Entry`(0x12e0)：D0 时触发一次配置下发。
- `MTConfigEvtDeviceAdd`(0x8000)、`MTConfigEvtDriverContextCleanup`(0x8350)、`DriverEntry`(0x903c)。
- 导入里 `IoAllocateErrorLogEntry`/`IoWriteErrorLogEntry` → 失败会写**错误日志**；
  `ZwQuerySystemInformation` → 某处查询系统信息（GAP）；
  `EtwRegisterClassicProvider`/`WmiTraceMessage`/`WmiQueryTraceInformation` → classic ETW/WMI 跟踪。
- WPP：`WPP_SF_`/`WppInitKm`/`WppCleanupKm`/`WppTraceCallback`。

## 六、已知缺口

- `MTConfigSendCmd`(0x1420) 的目标设备与请求格式（HID IOCTL 码）
- `MTConfigRepeatConfigCmd`(0x131c) 的重试策略与上限
- `ZwQuerySystemInformation` 的查询类别
- 错误日志的结构（`IO_ERROR_LOG_PACKET` 字段）

## 七、重写状态

已落地 `src/mtconfig/mtconfig.c`：单 IOCTL + 三重门禁 + 0x40 字节命令块（'TMco'）+ 数据缓冲 + 下发/重复 + 错误日志；
编译检查通过，0 警告。

## 符号地址表（PDB 实证，第 62 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`c0001010 |
| IoctlRequestCompletion | 00000001`c0001020 |
| MTConfigBuildCommand | 00000001`c00011f0 |
| MTConfigEvtDeviceD0Entry | 00000001`c00012e0 |
| MTConfigRepeatConfigCmd | 00000001`c000131c |
| MTConfigSendCmd | 00000001`c0001420 |
| WPP_SF_ | 00000001`c0001868 |
| WPP_SF_D | 00000001`c000189c |
| WPP_SF_d | 00000001`c00018e4 |
| WppClassicProviderCallback | 00000001`c0001930 |
| FxStubDriverUnloadCommon | 00000001`c0001964 |
| FxDriverEntry | 00000001`c0001a60 |
| FxDriverEntryWorker | 00000001`c0001a94 |
| FxStubDriverUnload | 00000001`c0001c20 |
