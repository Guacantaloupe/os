# rspndr.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\rspndr.sys（"Link-Layer Topology Responder Driver for NDIS 6"）
服务 Group = **NDIS**。导入 DLL：ntoskrnl / HAL / **NDIS.SYS** / **NETIO.SYS**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Link-Layer Topology Responder Driver for NDIS 6** |
| 服务 Group | **NDIS** |
| 导入 DLL | 4 个：ntoskrnl + HAL + NDIS + NETIO |
| 串表 | `Rspndr`、**`Mapper`**、**`\Callback\LLTDCallback`**、`SupportInfo`、`Services\Tcpip\Parameters`、`HostName`、`Services\Qwave\Parameters` |

## 2. 判断：它是 LLTD 的**应答方**

LLTD（Link-Layer Topology Discovery，链路层拓扑发现）是 Windows 的"网络地图"协议：
Windows 上用 `lltdio.sys`（**I/O 发起方**）与 `rspndr.sys`（**Responder 应答方**）两个驱动实现。
`rspndr` 只回答拓扑查询，不主动发起——这正是名字里 "Responder" 的含义。

## 3. 导入表 → 机制

1. **NDIS 协议驱动**：`IoCreateDevice`/`IoDeleteDevice` + NDIS 绑定
2. **回调对象**：**`ExNotifyCallback`** + 串 **`\Callback\LLTDCallback`**
   → lltdio（发起方）与 rspndr（应答方）**通过回调对象通信**，而不是直接调用。
   这是两者解耦的关键机制。
3. **线程与等待**：`PsCreateSystemThread`/`PsTerminateSystemThread`、`KeWaitForMultipleObjects`、
   `KeSetPriorityThread` → 一个常驻工作线程处理应答
4. **定时器与 DPC**：`KeInitializeTimer`/`KeSetTimer`/`KeCancelTimer`/`KeInitializeDpc`/`KeFlushQueuedDpcs`
5. **lookaside**：NPaged lookaside（应答包缓冲）
6. **注册表**：`Services\Tcpip\Parameters` 的 **`HostName`**（应答里要报主机名）、
   `Services\Qwave\Parameters`（**QoS 波形**，LLTD 的带宽信息来自 Qwave）、`SupportInfo`
7. **文件 I/O**：`ZwCreateFile`/`ZwReadFile`/`ZwQueryInformationFile` → 读某个文件（**推测是图标/元数据**，GAP）
8. **诊断**：ETW + WMI + Wil 七件套、`InitSafeBootMode`（安全模式下的行为差异）

## 4. 已知缺口

- LLTD 协议报文格式（TLV 结构）
- `\Callback\LLTDCallback` 的回调接口签名
- 用 `ZwReadFile` 读的到底是什么文件
- Qwave 带宽信息的获取方式
- SupportInfo 的结构

## 5. 重写状态

已落地 src/rspndr/rspndr.c：NDIS 协议驱动骨架（本地声明 Ndis* 原型）+ **回调对象注册（\Callback\LLTDCallback）** +
常驻应答线程 + 定时器/DPC + HostName 读取 + Qwave 参数 + NPaged lookaside；编译检查通过，0 警告。