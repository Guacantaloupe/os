# hidbth.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\hidbth.sys`（152 KB，**"Bluetooth Miniport Driver for HID Devices"**）
`.text` 52727 字节。INF：`hidbth.inf` → **Class = HIDClass**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Bluetooth Miniport Driver for HID Devices"** |
| INF `Class` | **HIDClass** |
| 导入 DLL | 4 个：ntoskrnl(67) + **HIDCLASS(2)** + WppRecorder(4) + **ksecdd.sys(7：BCrypt）** |

## 2. 导入表 → 机制

**① HID 类关系（2 个导入）**
`HidRegisterMinidriver`（注册迷你驱动）+ **`HidNotifyPresence`**（**存在性通知**——HID 设备上线/下线，
蓝牙链路断开时用它告诉 HIDCLASS）。

**② 蓝牙侧**
`IoRegisterPlugPlayNotification`/`IoUnregisterPlugPlayNotification`（监视蓝牙设备到达/移除）、
`IoGetDeviceInterfaces`（按接口类找蓝牙栈）、`IoGetDeviceObjectPointer`（打开目标）、
`IoBuildDeviceIoControlRequest`（向蓝牙栈发控制）、`KseQueryDeviceFlags`（读 shim 标志）。

**③ 密码学（ksecdd 的 BCrypt 全套）**
`BCryptOpenAlgorithmProvider`、`BCryptCreateHash`、`BCryptHashData`、`BCryptFinishHash`、
`BCryptGetProperty`、`BCryptDestroyHash`、`BCryptCloseAlgorithmProvider`
→ **对 HID 报告做哈希**（蓝牙 HID 的报告完整性/去重校验，或配对绑定）。

**④ QoS 与定时**
`KeInitializeTimer`/`KeSetTimer`/`KeCancelTimer` + `KeInitializeDpc` + 工作项
→ 串表里的 `HostMaxLatency`/`HostMinTimeout`/`HostPageScanWindow`/`SSRSupportLevel`/`QosSetting`
说明它按蓝牙 QoS 参数（嗅探间隔、延迟上限）调定时器。

**⑤ 其它**
移除锁、自旋锁、`IoAllocateMdl`/`MmMapLockedPagesSpecifyCache`（报告缓冲）、
`IoAllocateErrorLogEntry`/`IoWriteErrorLogEntry`、`RtlCompareMemory`（ID 比较）、
Wil 七件套、ETW、`MmIsDriverVerifyingByAddress`（驱动校验）。

## 3. 串表

```
BTHENUM / BTHENUM:            ← 蓝牙枚举器 ID 前缀
%04x%08x                      ← 蓝牙地址 + 属性 ID 组合
\...\Services\HIDBTH\Parameters
BluetoothAddress
BthBrDevice                   ← 蓝牙 BR/EDR 设备
VirtuallyCabled
QosSetting / SSRSupportLevel
HostMaxLatency / HostMinTimeout / HostPageScanWindow
```

## 4. 判断

**蓝牙 HID 迷你驱动**：把蓝牙链路上的 HID 报告变成 HIDCLASS 认识的形式。

1. `DriverEntry` 注册 HID 迷你驱动；
2. 用 PnP 通知监视蓝牙设备，按 `BTHENUM` 硬件 ID 匹配 HID 设备；
3. 建立到蓝牙栈的控制通道（`IoBuildDeviceIoControlRequest`）订阅 HID 通道；
4. 收到的报告先经 **BCrypt 哈希**校验，再交给 HIDCLASS；
5. 按 QoS 参数（`HostMaxLatency`/`HostMinTimeout`）配置嗅探/延迟；
6. 链路断开时 `HidNotifyPresence` 通知下线。

## 5. 已知缺口

- 哈希用途的确切语义（完整性 vs 去重 vs 配对）
- 蓝牙 HID 通道协议的报文格式
- QoS 参数到嗅探间隔的换算
- `SSRSupportLevel`（sniff subrating）的实现
- PnP 通知的过滤条件

## 6. 重写状态

已落地 `src/hidbth/hidbth.c`：本地重建 HID 注册块 + PnP 通知监视 + BCrypt 哈希路径 + QoS 定时器 +
报告 MDL + `HidNotifyPresence` 通知骨架；编译检查通过，0 警告。**骨架级**。