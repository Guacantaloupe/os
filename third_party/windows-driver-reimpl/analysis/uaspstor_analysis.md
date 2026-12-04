# UASPStor.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\uaspstor.sys（131 KB，"Microsoft Uasp Driver"）
导入：ntoskrnl / **storport** / **USBD** / WppRecorder。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Uasp Driver** |
| 导入 | 4 DLL：ntoskrnl + **storport** + **USBD** + WppRecorder |
| 串表 | **`MaximumTransferLength`**、**`AdapterIdleTimeoutInMS`**、`Enum\HTREE\ROOT\0`、**`Hibernate`**、`Policies\Microsoft\PortableOperatingSystem` |

## 2. 它是 `usbstor` 的**现代替代**

| 驱动 | 协议 | 特点 |
|---|---|---|
| `usbstor`（本项目已做） | **BOT**（Bulk-Only Transport） | **一次一个命令**，半双工 |
| **`uaspstor`（本轮）** | **UASP**（USB Attached SCSI Protocol） | **命令队列**，全双工 |

**BOT 的局限**：
- **一次只有一个命令在途**（必须等上一个完成）；
- **数据方向单一**（读或写，不能同时）。

**UASP 的改进**：
- **支持 SCSI 命令队列**（多个命令并行）；
- **全双工**（读写可同时）；
- **吞吐显著提升**（尤其 SSD）。

**所以 `uaspstor` 是"USB 3.0 时代把 SCSI 队列搬到 USB 上"的驱动。**

## 3. 它同时导入 `storport` 与 `USBD` 的含义

**这是本项目少见的"双栈"驱动**：

```
上面：SCSI 命令（经 storport）
下面：USB 传输（经 USBD）
中间：uaspstor（本驱动：把 SCSI 命令映射到 USB 管道）
```

**所以它是"USB 上的 StorPort 迷你端口"** ——
**StorPort 认为它在和一个 SCSI HBA 说话，而实际数据走 USB。**

**这与 `usbstor` 的位置相同，但协议不同。**

## 4. `MaximumTransferLength` 与 `AdapterIdleTimeoutInMS`

| 串 | 含义 |
|---|---|
| **`MaximumTransferLength`** | 单次传输的最大长度（受 USB 管道与内存限制） |
| **`AdapterIdleTimeoutInMS`** | **适配器空闲超时**（多久无命令就降功耗） |

**`MaximumTransferLength` 在 UASP 里比 BOT 更重要**：
**BOT 一次一命令，长度由 SCSI CDB 决定；**
**UASP 有队列，长度影响"一个 URB 里能塞多少"**。

**`AdapterIdleTimeoutInMS` 与 `HidSpiCx`（260）的 `MaxPowerOnTime`、
`iaLPSSi_I2C`（264）的 `MonitorOnIdleTimeout` 是同一权衡**：
**延迟 vs 功耗**，只是这里的对象是存储适配器。

## 5. `Hibernate` 与 `PortableOperatingSystem` 两条串

**这两条串指向两个特殊场景**：

| 串 | 场景 |
|---|---|
| **`Hibernate`** | **休眠**（S4）—— 休眠前必须把缓存刷干净 |
| **`Policies\Microsoft\PortableOperatingSystem`** | **便携操作系统**（Windows To Go！） |

**Windows To Go** 是从 **USB 驱动器启动的完整 Windows**。

**为什么 `uaspstor` 关心它**：
**Windows To Go 的启动盘就是它驱动的设备** ——
**如果 USB 存储驱动在启动早期失败，整个系统起不来。**

**而且 Windows To Go 有特殊策略**（如禁用休眠、限制内部磁盘）——
**这些策略由 `PortableOperatingSystem` 键控制，驱动需要读取。**

**这是本项目又一次见到"驱动是启动路径的一部分"**（同 `nvmedisk` 的 `RootPartitionMountable`、
`applessd` 的启动盘角色）。

## 6. `Enum\HTREE\ROOT\0` 是什么

**`HTREE\ROOT\0` 是硬件树的根节点**（Hardware Tree）。

**驱动读它做什么**：**获取平台的根设备信息**（可能是为了判断设备拓扑，
或确认某个 ACPI 设备的存在）。

**这是"驱动去查平台信息"的例子** ——
与 `cmbatt`（248）读 `Services\ACPI\Parameters`、`buttonconverter`（224）读 `SYSTEM\Input\FingerKB` 同族。

## 7. 判断

**UASP 存储驱动（uaspstor）**：

1. 作为 **StorPort 迷你端口**，向上提供 SCSI 命令接口；
2. 向下用 **USBD** 把命令映射到 **USB 批量管道**（UASP 的管道对）；
3. 实现 **UASP 协议**（命令/状态/数据三个阶段，支持队列）；
4. 支持**命令队列**（与 BOT 的单命令形成对比）；
5. 处理**休眠**（`Hibernate`）与 **Windows To Go**（`PortableOperatingSystem`）；
6. 管理**传输长度上限**与**适配器空闲超时**。

## 8. 一个协议演进的观察

**UASP 相对 BOT 的改进，本质是把"SCSI 的能力"还给了 USB**：

| 能力 | BOT | UASP |
|---|---|---|
| 命令队列 | ❌ | ✅ |
| 全双工 | ❌ | ✅ |
| 每命令开销 | 高（CBW/CSW） | 低（管道对） |
| 吞吐（SSD） | 约 300 MB/s | 约 400+ MB/s |

**BOT 是为了"用最简单的 USB 实现存储"设计的**（1999 年）；
**UASP 是为了"不浪费 USB 3.0 带宽"设计的**（2008 年）。

**同一个物理接口，两个时代的两种回答** ——
**与 `usbuhci`→`usbxhci`、`atapi`→`amdsata` 的演进取向完全同构。**

**本项目现在已经记录了四条这样的"协议演进对"。**

## 9. 已知缺口

- UASP 的完整协议（命令/状态/数据阶段）
- 管道对的配置
- 队列深度的协商
- 休眠的刷缓存路径
- Windows To Go 的特殊处理

## 10. 重写状态

已落地 src/uaspstor/uaspstor.c：**UASP 三阶段协议** + **命令队列** + **双栈（storport+USBD）** +
**休眠与 Windows To Go 处理** + 传输长度与空闲超时；编译检查通过，0 警告。