# ataport.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ataport.sys（287 KB，"ATAPI Driver Extension"）
导入：ntoskrnl / **HAL** / **WMILIB**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **ATAPI Driver Extension** |
| 导入 | 3 DLL：ntoskrnl + **HAL** + **WMILIB** |
| 串表 | **三个配套驱动的名字** + 一堆设备/时序参数 + **存储遥测键** |

## 2. 它在 ATA 栈里的位置

串表直接给出了整条链：
```
pciidex.sys   ← PCI IDE 控制器驱动（总线枚举）
ataport.sys   ← 本驱动（ATA 端口/协议层）
atapi.sys     ← ATAPI 迷你端口（上一轮，SCSI CDB ↔ ATA 寄存器）
dumpata.sys   ← 崩溃转储专用 ATA 驱动
```

**`ataport` 是"端口驱动"**：它提供**迷你端口接口**（`atapi` 填空），
并实现**ATA 协议层**（命令排队、超时、错误处理、时序）。
HAL 导入说明它要**直接访问 I/O 端口与中断**（ATA 是端口映射 I/O，不是内存映射）。

## 3. 串表：设备参数与遥测

| 串 | 含义 |
|---|---|
| **`ScsiDeviceType`** / `DeviceType` | 设备类型（磁盘/光驱/磁带）——ATA 的 IDENTIFY 数据里解析出来 |
| **`DeviceTimingMode`** / `DeviceTimingModeSupported` | **时序模式**：ATA 的 PIO 0-4 / MWDMA 0-2 / UDMA 0-6，每档对应不同的传输周期 |
| `ScanCount` | 扫描次数（设备枚举重试） |
| `DeviceDumpLevel` / `DeviceDumpMaxSize` / **`DeviceDumpVendorGPLogAddress`** | **崩溃转储参数**：`GPLogAddress` = General Purpose Log 地址，说明它支持**从设备的 SMART/日志区取诊断数据用于转储** |
| **`\...\Control\Storage\StorageTelemetry`** | 存储遥测上报 |

**`DeviceTimingModeSupported` 是 ATA 时代最关键的兼容性信息**：老硬盘只支持 PIO 模式 0（极慢），
新盘支持 UDMA 6；驱动必须按设备能力选择，选错了要么超时要么数据错。

## 4. 判断

**ATA 端口驱动（ataport）**：

1. 向 `atapi` 等迷你端口提供**回调接口集**（读/写/执行 ATA 命令、内存、中断）；
2. 实现 **ATA 协议层**：命令排队、设备选择（master/slave）、状态机、超时重试；
3. 解析 **IDENTIFY** 数据得到 `ScsiDeviceType`/`DeviceTimingModeSupported`，据此选择时序模式；
4. 通过 **HAL** 访问 I/O 端口与中断（ATA 是端口映射）；
5. 处理**崩溃转储路径**（配合 `dumpata.sys`），可从设备日志区取诊断数据；
6. 上报存储遥测；
7. 提供 WMI 接口。

## 5. 与其他端口驱动的对比

| 端口驱动 | 下层 | 迷你端口 |
|---|---|---|
| `USBPORT` | PCI/USB 控制器 | usbuhci/usbohci |
| `StorPort` | 存储控制器 | 各厂商 miniport |
| **`ataport`** | **HAL（I/O 端口）** | **atapi** |
| NDIS | 网卡 | netvsc |

**`ataport` 是唯一通过 HAL 直接访问端口 I/O 的**，因为它服务的是 ISA 时代的架构。

## 6. 已知缺口

- 迷你端口接口的回调表内容
- 时序模式的选择算法与降级策略
- 命令排队与设备选择的时序
- 崩溃转储路径的实现
- 遥测的字段与上报格式

## 7. 重写状态

已落地 src/ataport/ataport.c：**ATA 命令队列（含 master/slave 选择）** + **时序模式表与能力匹配** +
**IDENTIFY 数据解析（设备类型）** + **超时重试** + **端口 I/O 访问（HAL 记录）** + 崩溃转储参数 + 遥测；
编译检查通过，0 警告。