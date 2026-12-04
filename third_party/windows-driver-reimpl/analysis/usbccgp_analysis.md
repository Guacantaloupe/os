# usbccgp.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\usbccgp.sys`（204 KB，**"USB Common Class Generic Parent Driver"** 10.0.26100.9818）
`.text` **84151 字节**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"USB Common Class Generic Parent Driver"** |
| 导入 DLL | 4 个：ntoskrnl(110) + **WMILIB(2)** + **USBD(2)** + WppRecorder(8) |
| 串表 | `USB:USB\VID_%04X&PID_%04X`、接口 GUID `{6AA3BDAC-3C99-4BA3-B2CA-A751DB8B808D}`、`UsbVerifier*` 族、`IdleTimeoutPeriodInMilliSec`、`AllowIdleIrpInD3`、`WinUsbMon\OptInModels` |

## 2. 导入表 → 机制

| 类别 | 导入 | 使能了什么 |
|---|---|---|
| **取消安全队列** | **`IoCsqInitialize`/`IoCsqInsertIrp`/`IoCsqRemoveNextIrp`** + `IoAcquireCancelSpinLock`/`IoReleaseCancelSpinLock` | 复合设备的读请求长期挂起，取消交给 CSQ |
| **子设备关系** | **`IoInvalidateDeviceRelations`**、`IoInvalidateDeviceState` | 接口集合变化时让 PnP 重新枚举子 PDO（**复合设备父驱动的核心**） |
| **WMI** | `WmiSystemControl`、`WmiCompleteRequest` + `IoWMIRegistrationControl` | 向 WMI 暴露复合设备信息 |
| USB | `USBD_ParseConfigurationDescriptorEx`、`USBD_ParseDescriptors` | 拆配置描述符成多个接口 |
| 电源 | `PoFxNotifySurprisePowerOn`、**`PoDirectedDripsSetDeviceFlags`**（Directed Drips）、`PoRequestPowerIrp`、`PoSetPowerState` | 现代电源模型（DRIPS = 深度待机） |
| IRP | `IoBuildSynchronousFsdRequest`、`IoForwardIrpSynchronously`、`IoAllocateIrp`/`IoReuseIrp`/`IoCancelIrp`、`IoSetCompletionRoutineEx` | 同步/异步下发 |
| 移除锁 | 四件套（含 `ReleaseRemoveLockAndWaitEx`） | 子设备并发移除 |
| 同步 | 排队自旋锁（`KeAcquire/ReleaseInStackQueuedSpinLock`）、互斥体、事件、**`RtlRunOnceExecuteOnce`** | 一次性初始化 |
| 其它 | `IoRegisterDeviceInterface`、`KeSetCoalescableTimer`、`MmIsDriverVerifying`、`ProbeForRead`、`__C_specific_handler`、`swscanf_s`/`_vsnprintf`/`_vsnwprintf`、`RtlQueryRegistryValues`、Wil 七件套、WPP | 接口、定时、校验、诊断 |

## 3. 判断

**USB 复合设备通用父驱动**：一个物理 USB 设备包含多个接口时，由它创建**每个接口一个子 PDO**。

1. 解析配置描述符，得到接口列表（`USBD_ParseDescriptors`）；
2. 为每个接口建子 PDO，通过 **`IoInvalidateDeviceRelations`** 让 PnP 枚举它们；
3. 每个子设备的读请求进 **CSQ**（取消安全）；
4. 电源用 **Directed Drips**（`PoDirectedDripsSetDeviceFlags`）+ 惊讶上电通知；
5. 接口 GUID `{6AA3BDAC-...}` 发布给上层；
6. `UsbVerifier*` 是一组**驱动验证器开关**（`UsbVerifierEnabled`/`FailChainedMdlSupport`/`StaticStreamCountOverride`），用于测试 USB 栈的容错。

## 4. 已知缺口

- 接口到子 PDO 的映射与硬件 ID 构成
- CSQ 与各接口队列的关系（每接口一条还是共享）
- Directed Drips 的进入/退出条件
- UsbVerifier 开关的实现点
- WMI MOF 类

## 5. 重写状态

已落地 `src/usbccgp/usbccgp.c`：复合设备父 FDO + 接口枚举建子 PDO + **`IoInvalidateDeviceRelations`** +
**CSQ 取消安全队列** + 移除锁 + Directed Drips 电源桩 + WMI 注册；编译检查通过，0 警告。**骨架级**。