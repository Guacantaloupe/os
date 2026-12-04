# winmad.sys 逆向分析记录（符号优先）

目标文件：`C:\Windows\system32\drivers\winmad.sys`（36.3 KB，"Kernel WinMad 5.50.14695"，Mellanox / OpenFabrics WinOF）
方法：公开 PDB（206 符号）+ 串表 + 反汇编。构建路径残留在镜像里：`Y:\BUILDS\winof\5_50\14695\MLNX_WinOF-5_50\core\winmad\kernel\...`

## 一、身份与接口契约（实测）

**厂商自有的 MAD（Management Datagram）代理驱动**：用户态打开控制设备 → 用 IOCTL 向 IB 栈注册/注销/取消 MAD 提供者；内核侧通过 `WmReg*` 与 IB 总线（`mlx4_bus`）对接。

| 项 | 值 | 出处 |
|---|---|---|
| 设备名 | `\Device\WinMad` + 符号链接 `\DosDevices\WinMad` | UTF-16 串表 |
| 设备 SDDL | `D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGW;;;WD)(A;;GR;;;RC)` | UTF-16 串表 |
| IOCTL 1 | **0x3be004** → `WmRegister`(0x4288) | 0x1ffe `sub $0x3be004` |
| IOCTL 2 | **0x3be008** → `WmDeregister`(0x3ccc) | 0x2005 `sub $4` |
| IOCTL 3 | **0x3be00c** → `WmProviderCancel`(0x30e0) | 0x200a `cmp $4` |
| 未知 IOCTL | 完成状态 **0xC000007A** | 0x2016 立即数 |
| 提供者缺失 | 完成状态 **0xC0000128** | 0x1fd8 立即数 |
| 注册表 | `\REGISTRY\MACHINE\SYSTEM\CurrentControlSet\Services\mlx4_bus\Parameters\`（`busy_wait_behavior`/`ModeFlags`/`RandomQpnAllocation`/`Debug\`）与 `\REGISTRY\MACHINE\SOFTWARE\Winof\`（`Level`/`Flags`/`Policy`/`PrintFromWpp`/`GU_INIT`） | UTF-16 串表 |

IOCTL 解码：`0x3be004` → DeviceType = 0x003b(59)、Function = 0x801、Method = **0（METHOD_BUFFERED）**、Access = 0；后两个是 0x802 / 0x803。

## 二、调用骨架（PDB 全量）

### 生命周期 / 设备
`DriverEntry` 0x1000、`WmCreateControlDevice` 0x174c、`WmDriverUnload` 0x1a90、
`WmFileCreate` 0x1c70、`WmFileCleanup` 0x1bc0、`WmFileClose` 0x1c60、
`WmIbDeviceAdd` 0x1d40、`WmIbDeviceGet` 0x1ec4、`WmIbDevicePut` 0x1f28

### I/O 分发
`WmIoDeviceControl` 0x1f50、`WmIoRead` 0x2070、`WmIoWrite` 0x2140

### 电源
`WmPowerD0Entry` 0x2210、`WmPowerD0Exit` 0x2360、`finish_d0_entry` 0x24d0、`finish_d0_exit` 0x2c00、
`ready_interface_*` 一族（`Defer` 0x44e8、`Initialize_Deferred_Initialization` 0x455c、`Release` 0x4588、
`Take` 0x4598、`Uninit_Deferred` 0x45e4、`Wait_Until_Ready` 0x463c、`wait_for_event` 0x465c）、
`call_deferred_initialization` 0x4450

### 提供者（MAD provider）/ 索引表
`WmProviderInit` 0x3458、`WmProviderGet/Put` 0x3400/0x3554、`WmProviderRead/Write` 0x357c/0x3818、
`WmProviderCancel/Cleanup/Deregister` 0x30e0/0x31dc/0x3298、`WmProviderDisableRemove`/`EnableRemove` 0x335c/0x33d4、
`WmProviderRemoveHandler` 0x36f0
`IndexListGrow/InsertHead/Remove` 0x2e5c/0x2f30/0x2fa0
`WmCopyMad` 0x3004、`WmSendMad` 0x3b34、`WmSendHandler` 0x3b00、`WmReceiveHandler` 0x38e0、
`WmAddCa` 0x1620、`WmRegister/WmDeregister` 0x4288/0x3ccc、`WmReg*`（`Acquire` 0x3dc8、`Free` 0x3e44、
`Init` 0x3e70、`Release` 0x4170、`RemoveHandler` 0x418c）

### 同步原语（导入表 + 符号）
`KeInitializeGuardedMutex`/`KeAcquireGuardedMutex`/`KeReleaseGuardedMutex`（**受保护互斥体**做提供者表）、
`KeAcquireSpinLockRaiseToDpc`/`KeReleaseSpinLock`、`KeInitializeEvent`/`KeSetEvent`/`KeClearEvent`/`KeWaitForSingleObject`、
`IoAllocateWorkItem`/`IoQueueWorkItem`/`IoFreeWorkItem`。

## 三、WmIoDeviceControl 实测流程（0x1f50）

```c
file = WdfRequestGetFileObject(request);        // 槽 0x8a8
ctx  = WdfFileObjectGetContext(file);           // 槽 0x650
if (WmProviderGet(ctx) == NULL) {               // 0x3400
    trace; WdfRequestComplete(request, 0xC0000128);
    return;
}
switch (ioctl - 0x3be004) {
case 0:  WmRegister(ctx);          break;       // 0x4288
case 4:  WmDeregister(ctx);        break;       // 0x3ccc
case 8:  WmProviderCancel(ctx);    break;       // 0x30e0
default: WdfRequestComplete(request, 0xC000007A);
}
WmProviderPut(ctx);                             // 0x3554
```

即：**每个控制请求都从 FileObject 上下文取一个提供者引用，处理完再 Put**（引用计数模型）。

## 四、已知缺口

- `WmRegister`/`WmDeregister` 与 IB 栈（`mlx4_bus`）的注册协议/结构体未展开
- `WmSendMad`/`WmReceiveHandler` 的 MAD 头布局、QPN/LID 字段偏移未读
- `WmIoRead`/`WmIoWrite`（0x2070/0x2140）的读/写语义（是否与 Cancel 相关）未读
- `ready_interface_*` 的延迟初始化状态机细节
- 注册表读取的具体键值语义（`busy_wait_behavior`/`ModeFlags`/`RandomQpnAllocation`）

## 五、重写状态

已落地 `src/winmad/winmad.c`：控制设备 + 符号链接 + 观测到的 SDDL、三个 IOCTL、提供者表（guarded mutex + 索引表）、
引用计数、D0 电源状态机、工作项与事件；编译检查通过，0 警告。

## 符号地址表（PDB 实证，第 63 轮补录）

| 符号 | RVA |
|---|---|
| DriverEntry | 00000001`40001000 |
| WPP_INIT_CONTROL_ARRAY | 00000001`400011a8 |
| WPP_SF_sD | 00000001`40001478 |
| WPP_SF_sDD | 00000001`400014f0 |
| WPP_SF_sDd | 00000001`400014f0 |
| WPP_SF_sDdd | 00000001`40001580 |
| WmAddCa | 00000001`40001620 |
| WmCreateControlDevice | 00000001`4000174c |
| WmDriverUnload | 00000001`40001a90 |
| WmFileCleanup | 00000001`40001bc0 |
| WmFileClose | 00000001`40001c60 |
| WmFileCreate | 00000001`40001c70 |
| WmIbDeviceAdd | 00000001`40001d40 |
| WmIbDeviceGet | 00000001`40001ec4 |
| WmIbDevicePut | 00000001`40001f28 |
| WmIoDeviceControl | 00000001`40001f50 |
