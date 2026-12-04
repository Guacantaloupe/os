# storahci.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\storahci.sys（247 KB，"MS AHCI Storport Miniport Driver"）
导入：**只有 storport + ntoskrnl**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **MS AHCI Storport Miniport Driver** |
| 导入 | **2 DLL：storport + ntoskrnl** |
| 串表 | **一整套失败诊断串**：`Device Start Fail:DET is 4`、`Device Start Fail:DET Timeout`、`UnsolicitedINT\|ResetNotWork`、`PortDriverReset\|TotalReset`、`SurpriseRemove\|PowerSetting` |

## 2. 它在 ATA 栈里的位置：**AHCI 的现代实现**

**本项目已完成的 ATA 谱系**：
```
atapi / ataport / pciidex（老的 ATA/ATAPI 栈）
     ↓
amdsata（AMD 的 AHCI 实现）
     ↓
storahci（本轮：微软的通用 AHCI 实现）★
```

**`storahci` 是 Windows 从 Vista 起的默认 AHCI 驱动** ——
**它取代了老的 `atapi.sys` + `pciidex.sys` 组合。**

**而 `amdsata` 是 AMD 的版本（前几代 AMD 芯片组的 AHCI 支持）。**

**所以 `storahci` 是本项目中最"普遍"的存储驱动** ——
**几乎每台 SATA 机器都在用它。**

## 3. `DET` 是什么：**Device Error Tracking**

**串表里两次出现 `DET`**：
```
Device Start Fail:DET is 4
Device Start Fail:DET Timeout
```

**`DET` = Device Error Tracking**（设备错误跟踪）——
**AHCI 规范里定义的错误跟踪机制。**

**AHCI 有 PxSERR（端口错误寄存器）**，其中包含多个错误位：
- **`DET` 字段**（Device Error Tracking）—— 记录与设备的通信状态；
- **`DET` = 4** 表示**设备存在但通信失败**（具体值：0=无设备、1=有设备但未通信、3=有设备且已通信、4=设备离线/失败）。

**所以 `Device Start Fail:DET is 4` 的含义是**：
**"设备启动失败，因为 DET 显示设备通信已断。"**

**这是"用硬件寄存器值作为诊断依据"的典型** ——
**而"超时"是 DET 一直不变成 3 的情况。**

**这说明 `storahci` 在设备启动时**：
1. **复位端口**；
2. **轮询 `PxSSTS` 与 `PxSERR` 的 `DET` 字段**；
3. **等待 DET 变成 3（已通信）**；
4. **超时或 DET=4 就报错。**

**这是 AHCI 规范规定的启动序列** ——
**而 `storahci` 把每一步的失败都记成语串。**

## 4. `UnsolicitedINT|ResetNotWork` 与 `PortDriverReset|TotalReset`

**`UnsolicitedINT`（非请求中断）** ——
**设备在没有命令时产生了中断。**

**为什么这很重要**：
**AHCI 的"非请求中断"通常意味着**：
- **设备（SATA 盘）异常**；
- 或者**热插拔事件**。

**而 `ResetNotWork`** —— **复位无法解决问题。**

**这两条串的组合**：**"遇到了非请求中断，而且复位也救不回来"** ——
**这已经是"这块盘没救了"的判断。**

**`PortDriverReset|TotalReset`** 揭示了两级复位：
| 复位级别 | 范围 |
|---|---|
| **PortDriverReset** | **单个端口**（只复位出问题的盘） |
| **TotalReset** | **整个控制器**（所有盘都复位） |

**为什么先尝试端口复位**：
**因为端口复位影响面小** ——
**整控制器复位会让所有盘短暂离线。**

**所以 `storahci` 的复位策略是**：
**端口复位 → 失败 → 控制器复位。**

**这是"逐步升级（escalation）"策略** ——
**与 `storqosflt` 的按需升级、`wtd` 的分层检测同族。**

## 5. `ThrottleCount` 与 `SurpriseRemove|PowerSetting`

**`ThrottleCount`** —— **限流计数**。

**含义**：**AHCI 在错误多时会"降速"**（限制命令下发速率）——
**因为快速重试会加剧问题。**

**这是"退避（backoff）"机制** ——
**与 `rasl2tp` 的重传预算、`tcpip` 的拥塞控制同族。**

**`SurpriseRemove|PowerSetting`** ——
**两种 PnP 事件的组合**：
| 事件 | 含义 |
|---|---|
| **SurpriseRemove** | **设备被意外拔出**（用户没点"安全删除"） |
| **PowerSetting** | **电源策略变化** |

**为什么放在一条串里**：
**因为两者的处理路径相似** ——
**都可能导致端口状态需要重新检查。**

## 6. 判断

**微软 AHCI Storport 迷你端口（storahci）**：

1. 作为 **Storport 迷你端口**，驱动 **AHCI 控制器**；
2. 实现 **AHCI 规范**（端口、命令列表、FIS、PRDT）；
3. 支持 **SATA 的全部特性**：NCQ、热插拔、链路电源管理；
4. 处理 **`DET` 错误跟踪**（设备启动与失败判断）；
5. **两级复位**（端口 → 控制器）；
6. **限流**（`ThrottleCount`）应对错误风暴；
7. 处理 **SurpriseRemove** 与电源变化。

## 7. 一个"标准驱动"的历史意义

**`storahci` 的重要性在于它是"微软终于自己写 AHCI 驱动"的标志**：

**Vista 之前**：
**AHCI 支持由各芯片组厂商提供**（Intel 的 `iastor`、AMD 的 `amdsata`、NVIDIA 的 `nvstor`…）——
**结果**：**装系统时要"加载驱动"，否则看不到硬盘。**

**Vista 起**：
**`storahci` 内置** ——
**任何符合 AHCI 标准的控制器都能直接用。**

**这是"标准化带来可用性"的典型胜利** ——
**与 `stornvme`（NVMe 的同类故事）完全平行。**

**本项目现在有两对"微软内置 vs 厂商专用"**：
| 标准 | 微软内置 | 厂商专用 |
|---|---|---|
| **AHCI** | **`storahci`** | `amdsata` / `nvstor` |
| **NVMe** | **`stornvme`** | （厂商很少提供） |

**而 `nvstor`（163KB）还在待做列表里** ——
**它是 `storahci` 的 NVIDIA 对应物。**

## 8. 一个"AHCI 的局限"

**AHCI 是 2004 年的规范，它有一个根本限制**：
**一个端口一条命令队列（深度 32）。**

**这意味着**：
**同一块盘的 I/O 只能排队（虽然有 NCQ 重排）。**

**而 NVMe 支持**每队列 64K 深度、最多 64K 队列** ——
**这是 NVMe 能跑满 PCIe 带宽而 SATA 不能的根本原因。**

**所以 `storahci` 与 `stornvme` 的差别不只是接口，
而是"队列深度"这个决定性能上限的参数。**

**本项目已记录 `fse`（304）的"流定向"与 `storport` 的"队列"** ——
**现在可以把三者串起来**：
| 层 | 队列 |
|---|---|
| **NVMe** | 64K 队列 × 64K 深度 |
| **AHCI** | 1 队列 × 32 深度 |
| **SCSI（Storport）** | 软件队列，深度可配 |

**这才是"存储性能"的真面目** ——
**不在接口协议，而在队列深度。**

## 9. 已知缺口

- AHCI 寄存器的完整操作
- NCQ 的实现
- FIS 的构造
- 热插拔处理
- 链路电源管理

## 10. 重写状态

已落地 src/storahci/storahci.c：**AHCI 端口复位与 DET 检查** + **两级复位升级** +
**限流退避** + **非请求中断处理** + **PnP 事件**；编译检查通过，0 警告。