# tdx.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\tdx.sys（187 KB，"TDI Translation Driver"）
.text 99356 字节。服务 Group = **PNP_TDI**，Start=1。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **TDI Translation Driver** |
| 服务 Group | PNP_TDI |
| 导入 | **4 DLL / 122 函数** —— ntoskrnl(93) + **NETIO(19)** + **TDI.SYS(9)** + NDIS(1) |

## 2. 判断：TDI 到新传输接口的翻译层

TDI（Transport Driver Interface）是 NT 4 时代的网络传输接口。Vista 之后内核网络栈改为
**WFP + NSI + NMR**，但**大量老接口（socket、NetBIOS、RAS）仍以 TDI 形式存在**。
`tdx` 就是这层的翻译器：**对上提供 TDI，对下用 NMR/NSI**。

这也解释了它为什么**同时是 NMR 提供方和 NMR 客户端**（NETIO 19 个导入里两种角色都有）：
对上它是"提供 TDI 的提供方"，对下它是"使用新传输的客户端"。

## 3. 导入表 -> 机制

**TDI.SYS 的 9 个（对上暴露 TDI）**：
```
TdiRegisterProvider          TdiDeregisterProvider        TdiProviderReady
TdiRegisterDeviceObject      TdiDeregisterDeviceObject
TdiRegisterNetAddress        TdiDeregisterNetAddress
TdiPnPPowerRequest           TdiMapUserRequest
```
→ 注册成 TDI 提供方、注册设备对象与**网络地址**（NetAddress = TDI 的地址绑定）、处理 PnP 电源、
把用户态请求映射进来。

**NETIO 的 19 个（对下用新接口）**：
- NMR 双角色：`NmrRegisterProvider`/`NmrProviderDetachClientComplete`/`NmrWaitForProviderDeregisterComplete`
  **和** `NmrRegisterClient`/`NmrClientAttachProvider`/`NmrWaitForClientDeregisterComplete`
- NSI：`NsiGetParameter`/`NsiGetAllParameters`/`NsiSetAllParameters`/`NsiAllocateAndGetTable`/`NsiFreeTable`
- 参数变化通知：`NsiRegisterChangeNotification`/`NsiDeregisterChangeNotification`
- MDL 拷贝：`RtlCopyMdlToBuffer`/`RtlCopyBufferToMdl`/`RtlCopyMdlToMdl`

**ntoskrnl 93 个**：I/O、MDL 锁页（`MmProbeAndLockPages`/`MmMapLockedPagesSpecifyCache`）、
安全（`SeAssignSecurity`/`ObLogSecurityDescriptor`/`ObDereferenceSecurityDescriptor`——
**参考监控器日志**，TDI 对象要记审计）、排队自旋锁、定时器/DPC、工作项。

**NDIS 1 个**：`NdisIfGetInterfaceIndexFromNetLuid`（把 LUID 换成接口索引）。

## 4. 串表

```
\Device\Tdx              \DosDevices\Tcp
\DEVICE\TCPIP_           \DEVICE\TCPIP6_        ← 老式设备名前缀（兼容）
\Device\Ip  \Device\Tcp  \Device\Udp  \Device\RawIp    及其 6 版本
\Callback\AfdTdxCallback                        ← 与 afd 的联动通道
TdxPrematureConnectIndDisabled                  ← 过早连接指示禁用开关
DisabledComponents        (Tcpip/Tcpip6 Parameters)
```

- **`\DEVICE\TCPIP_` / `\DEVICE\TCPIP6_`**：完全是大写的**老式 NT 设备名前缀**——
  某些老程序硬编码了这些名字，tdx 必须认。
- **`\Callback\AfdTdxCallback`**：**与 afd 的联动通道**——afd 通过这个回调对象与 tdx 通信
  （afd 的 TDI 请求要经过 tdx 翻译）。
- **`TdxPrematureConnectIndDisabled`**：禁用"过早连接指示"——指在连接真正完成前就向上报告连接成功。
  这个开关存在说明**曾经有过假阳性连接指示的兼容性问题**。
- **`DisabledComponents`**：IPv6 组件禁用位掩码（与 Tcpip6 参数同源）。

## 5. 判断

**TDI 翻译层**：

1. 在 PNP_TDI 组加载，对 TDI.SYS 注册为提供方，暴露 `\Device\Tdx` 与 `\DosDevices\Tcp`；
2. 同时注册旧式设备名 `\DEVICE\TCPIP_*`，让硬编码老名字的调用方仍能工作；
3. 对上接收 TDI 请求（地址注册、连接、发送、接收），转换成 NMR/NSI 的新接口调用；
4. 通过 `\Callback\AfdTdxCallback` 与 afd 协同；
5. 用 `NsiRegisterChangeNotification` 跟踪参数变化；
6. TDI 对象带安全描述符并写审计日志；
7. `TdxPrematureConnectIndDisabled` 控制是否允许"提前报告连接"。

## 6. 已知缺碍

- TDI 请求到 NMR 调用的具体映射表
- `TdiMapUserRequest` 的用法
- 提前连接指示的判定
- NetAddress 注册与绑定语义
- 审计日志的事件格式

## 7. 重写状态

已落地 src/tdx/tdx.c：TDI 提供方注册骨架（9 个 Tdi* 形状）+ **NMR 双角色（提供方 + 客户端）** +
**NSI 参数读写** + **旧式设备名表** + **与 afd 的回调通道** + **提前连接指示开关** + MDL 拷贝路径 +
安全描述符记录；编译检查通过，0 警告。