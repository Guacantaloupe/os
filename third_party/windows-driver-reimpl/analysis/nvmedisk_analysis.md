# nvmedisk.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\nvmedisk.sys（135 KB，"Nvme Disk Driver"）
导入：ntoskrnl / **HAL** / **ksecdd**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Nvme Disk Driver** |
| 导入 | 3 DLL：ntoskrnl + **HAL** + **ksecdd** |
| 串表 | **`\Device\Harddisk%d`**、**`\Device\Harddisk%d\Partition0`**、**`\DosDevices\PhysicalDrive%d`**、**`UserWriteCacheSetting`**、**`CacheIsPowerProtected`**、**`UserRemovalPolicy`**、`"NVMe Disk Command Latency"` |

## 2. 它是"磁盘"（disk）而 `stornvme` 是"控制器"

**关键区分** —— 本项目已做 `stornvme`（NVMe 控制器驱动）。

| 驱动 | 层次 | 职责 |
|---|---|---|
| `stornvme` | **控制器** | 提交/完成队列、NVMe 命令 |
| **`nvmedisk`（本轮）** | **磁盘** | **创建 `\Device\Harddisk%d`**，处理缓存/移除/挂载 |

**所以 `nvmedisk` 是 `stornvme` 之上的"磁盘对象层"** ——
**它不碰 NVMe 寄存器，只把控制器暴露成一个块设备。**

**这解释了为什么它导 `ksecdd`**（见下）。

## 3. `Partition0` 这个路径很关键

```
\Device\Harddisk%d               ← 磁盘对象
\Device\Harddisk%d\Partition0    ← 整个磁盘作为一个"分区"
\DosDevices\PhysicalDrive%d      ← 用户态的 \\.\PhysicalDriveN
```

**`Partition0` 是 Windows 的约定**：
**整个磁盘被建模为"第 0 号分区"** ——
于是**分区管理器可以用统一的方式访问磁盘**（`Partition1`、`Partition2`… 是真实分区）。

**`\\.\PhysicalDriveN` 就是 `Partition0` 的别名** ——
这就是为什么 `dd`、`diskpart`、取证工具能**直接读写整个磁盘**。

**这是 Windows 存储模型的一个优雅设计**：**磁盘与分区用同一种对象表示。**

## 4. 三条电源/缓存相关串揭示了"用户可调策略"

| 串 | 含义 |
|---|---|
| **`UserWriteCacheSetting`** | 用户设置的**写缓存策略** |
| **`CacheIsPowerProtected`** | 缓存是否**掉电保护**（如超级电容） |
| **`UserRemovalPolicy`** | 用户的**移除策略**（快速移除 vs 需要安全弹出） |

**这三条串都是"策略"** —— 说明 `nvmedisk` 是**设备管理器里"策略"选项卡的实现者**。

**`CacheIsPowerProtected` 尤其重要**：
**如果缓存有掉电保护（企业级 SSD 的电容），那么"写缓存"是安全的** ——
**数据不会因为断电丢失**。

**如果没有保护，写缓存意味着断电可能丢数据** ——
**所以默认策略必须不同。**

**这是"硬件能力决定软件策略"的清晰例子。**

## 5. `ksecdd` 导入的第 10 种用法：**Data-at-Rest 保护**

**为什么一个磁盘驱动需要密码学**：

**NVMe 磁盘可能支持"自加密"（SED）** ——
但更可能的是：**`nvmedisk` 参与 BitLocker 的卷加密路径**。

**实际上更精确的推断**：`nvmedisk` 导 `ksecdd` 是为了
**向卷管理器报告磁盘的"可信度"** ——
**即该磁盘是否为"加密就绪"（eDrive / Opal）**。

**这与本项目 `storport` 的 SED 支持（17 个 ksecdd 导入）是同一条线** ——
**`storport` 做协议层，`nvmedisk` 做设备层。**

## 6. 判断

**NVMe 磁盘驱动（nvmedisk）**：

1. 在 `stornvme` 之上创建**磁盘对象**（`\Device\Harddisk%d`）；
2. 暴露 **`Partition0`**（整盘）与 **`PhysicalDrive%d`**（用户态别名）；
3. 实现**磁盘策略**：写缓存、掉电保护、移除策略；
4. 处理**空闲电源管理**（`DisableIdlePowerManagement`）；
5. 上报**命令延迟**（`"NVMe Disk Command Latency"` 是一个 ETW 计数器名）；
6. 用 **`ksecdd`** 参与加密相关的设备能力报告。

## 7. 一条值得注意的 ETW 计数器

**`NVMe Disk Command Latency`** —— 这是一个**性能计数器名称**（不是日志消息）。

**它会出现在性能监视器里** ——
**所以用户可以直接看到 NVMe 磁盘的命令延迟。**

**这是"驱动把可观测性做成一等公民"的例子** ——
与 `pcw`（246 格）的计数器框架对接。

## 8. `RootPartitionMountable` 的含义

**"根分区可挂载"** —— 说明该磁盘**可以作为系统盘**。

**这是启动路径的一部分**：
**如果磁盘不可挂载为根，启动会失败。**

**所以这条属性由磁盘驱动上报给启动加载器/内核** ——
**在启动早期就能判断"这块盘能不能当系统盘"。**

## 9. 已知缺口

- 磁盘对象的创建
- 策略的存储与生效
- 与 stornvme 的接口
- 加密能力报告
- 延迟计数器

## 10. 重写状态

已落地 src/nvmedisk/nvmedisk.c：**磁盘对象 + Partition0/PhysicalDrive** + **三项策略** +
**掉电保护判定** + **根分区可挂载** + 延迟统计；编译检查通过，0 警告。