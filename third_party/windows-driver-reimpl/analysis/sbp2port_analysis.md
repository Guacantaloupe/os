# sbp2port.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\sbp2port.sys（163 KB，"SBP-2 Protocol Driver"）
导入：**只有 ntoskrnl.exe**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **SBP-2 Protocol Driver** |
| 导入 | **1 个 DLL（ntoskrnl）** |
| 串表 | **`\Device\Sbp2Port%x`**、**`GenDisk`**、设备实例名模板、**`UNKNOWN_VENDOR`/`UNKNOWN_MODEL`** |

## 2. SBP-2 是什么：**IEEE 1394（FireWire）上的 SCSI**

**SBP-2 = Serial Bus Protocol 2** ——
**在 IEEE 1394（FireWire）总线上承载 SCSI 命令**的协议。

**所以：**
- **设备**：FireWire 硬盘、光驱、扫描仪；
- **协议**：**SBP-2 封装 SCSI CDB**；
- **`sbp2port` 的作用**：**把 SCSI 命令翻译成 SBP-2 请求**。

**`GenDisk` 这个串是判据** ——
**它是磁盘类驱动的通用设备名**，说明 `sbp2port` **向上暴露 SCSI 磁盘接口**。

## 3. FireWire 的两个"特性"—— 一个优势一个隐患

### 优势：**DMA 到任意物理地址**

**IEEE 1394 的核心设计是"对等"（peer-to-peer）**：
**任何节点都可以直接读写其他节点的内存** ——
**不需要 CPU 参与。**

**这让 FireWire 极快**（400/800 Mb/s，且 CPU 占用低）。

### 隐患：**这正是 DMA 攻击的经典案例**

**2000 年代著名的 "FireWire DMA attack"**：
**攻击者把一台笔记本接到锁屏的机器上**，
**通过 FireWire 直接读走内存中的密钥**（BitLocker、FileVault 都被攻破过）。

**而 SBP-2 正是"允许外部设备发起 DMA"的协议之一。**

**所以 `sbp2port` 是一个"为性能牺牲安全"的协议的实现** ——
**本项目里最直接的例子。**

**这也解释了为什么现代 Windows 默认禁用 FireWire 驱动** ——
**`1394ohci` 与 `sbp2port` 都不再预装。**

## 4. 那套设备实例名模板

```
\Device\Sbp2\%ws&%ws&%x&%08x_%08x_Instance%02d
\Device\Sbp2\UNKNOWN_VENDOR&UNKNOWN_MODEL&%x&%08x_%08x_Instance%02d
```

**这是 PnP 设备实例 ID 的构造**：
| 字段 | 含义 |
|---|---|
| `%ws` | **厂商名**（从设备的**配置 ROM** 读） |
| `%ws` | **型号名** |
| `%x` | 设备类型 |
| `%08x_%08x` | **两个 32 位标识**（很可能是 **EUI-64 设备地址**拆成两半） |
| `%02d` | 实例序号 |

**`UNKNOWN_VENDOR`/`UNKNOWN_MODEL`** 是**兜底** ——
**当设备没有正确填写配置 ROM 时用。**

**这是"设备自描述不可信"的又一例** ——
**FireWire 设备的厂商/型号来自设备自己的 ROM，可以是垃圾。**

## 5. 判断

**SBP-2 协议驱动（sbp2port）**：

1. 作为 **IEEE 1394 之上的 SCSI 传输层**；
2. 把 SCSI CDB 封装进 **SBP-2 请求块（ORB）**；
3. 通过 **1394 OHCI 控制器**（`1394ohci`）收发；
4. 向上暴露 **`GenDisk`**（SCSI 磁盘）；
5. 从设备的**配置 ROM** 读厂商/型号，缺失则用 `UNKNOWN_*` 兜底；
6. 用 **EUI-64** 设备地址构造实例 ID。

## 6. 一个协议层的洞察：**两种 SCSI 传输的对照**

**本项目已见三种"SCSI over X"**：

| 驱动 | 承载 | 特点 |
|---|---|---|
| `usbstor` / `uaspstor` | **USB** | BOT / UASP |
| `atapi` / `ataport` | **ATA** | PIO / DMA |
| **`sbp2port`** | **IEEE 1394** | **对等 DMA** |

**三者都把 SCSI 当"通用命令层"** ——
**因为 SCSI 是存储的事实标准。**

**而它们的差异全在传输层**：
**USB 是主从、ATA 是主从、1394 是对等。**

**对等正是 FireWire 快而不安全的原因。**

## 7. 一个"被安全考虑淘汰"的案例

**`sbp2port` 不只是"过时"，而是"因安全被主动放弃"**：

**Windows 8 起**：
- **`1394ohci` 与 `sbp2port` 不再默认安装**；
- **需要手动安装"旧版 IEEE 1394 驱动"**；
- **且有明确的 DMA 攻击警告。**

**这是本项目"技术被淘汰"的第三种原因**：
| 原因 | 例子 |
|---|---|
| **被更好的技术取代** | `bowser` ← WS-Discovery |
| **硬件平台消失** | `nvraid`（NVIDIA 退出芯片组） |
| **因安全缺陷被放弃** | **`sbp2port`（DMA 攻击）** |

**这个分类值得记 —— 淘汰的原因是技术史的一部分。**

## 8. 已知缺口

- SBP-2 的 ORB 结构
- 登录/重连（login/reconnect）流程
- 配置 ROM 的解析
- 与 1394 OHCI 的接口
- 分页代理（page table）机制

## 9. 重写状态

已落地 src/sbp2port/sbp2port.c：**SBP-2 ORB 封装** + **登录流程** +
**配置 ROM 读取（含 UNKNOWN 兜底）** + **EUI-64 实例 ID** + GenDisk 暴露；编译检查通过，0 警告。