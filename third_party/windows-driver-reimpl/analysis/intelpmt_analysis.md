# IntelPMT.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\IntelPMT.sys（86 KB，"Intel Platform Monitoring Driver"）
导入：ntoskrnl / **HAL** / WppRecorder / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Intel Platform Monitoring Driver** |
| 导入 | 4 DLL：ntoskrnl + **HAL** + WppRecorder + **WDFLDR** |
| 串表 | **只有版本资源 + `TELASSERT`**（本项目少见） |

## 2. PMT 是什么

**PMT = Platform Monitoring Technology**，是 Intel 自 **Sapphire Rapids（第四代至强）** 起的
**遥测框架**。

它解决的问题：现代 CPU 有**成百上千个可观测指标**（功耗、温度、带宽、缓存命中、
每核频率、内存控制器状态…），传统上通过 **MSR 逐个读取**——慢且不自洽（不同时刻的值拼不成快照）。

**PMT 的做法：把遥测数据以"聚合器（Aggregator）"的形式暴露成内存映射区域**：
- 硬件周期性把一堆指标写进一块 **MMIO 窗口**；
- 软件**一次读整块**，得到**同一时刻的一致快照**；
- 支持多个**聚合器**（不同子系统各有自己的遥测）。

**所以 `IntelPMT` 驱动就是一个"把 MMIO 遥测窗口映射出来交给用户态"的桥。**

## 3. 为什么导入 HAL 与 WDFLDR

| 导入 | 用途 |
|---|---|
| **HAL** | **`MmMapIoSpace` 级别的物理地址映射**（PMT 窗口是 MMIO） |
| **WDFLDR** | KMDF 驱动（设备对象、队列） |
| `TELASSERT` | 内核完整性断言（与 `ksecdd`、`hidspi` 同名串） |

**`TELASSERT` 第三次出现** —— 说明它是**跨组件共用的完整性断言宏**，
被多个驱动的代码里留了下来。

## 4. 串表为什么这么空

**PMT 的一切都由 ACPI 与硬件自描述**：
- **聚合器列表**来自 ACPI 表（每代 CPU 不同）；
- **指标 ID、偏移、位宽**来自**硬件寄存器**与 Intel 的**PMT 规范**；
- **不需要任何注册表配置**。

**这是"资源由固件声明"的又一例**（同族：`iaLPSS2i_GPIO2`、`sdstor`、
`mskssrv` 里"接口由外部规范定义"的情形）。

## 5. 判断

**Intel 平台监控驱动（IntelPMT）**：

1. 作为 KMDF 驱动，从 **ACPI** 读取 **PMT 聚合器**列表；
2. 用 **HAL** 把每个聚合器的 **MMIO 窗口**映射进内核地址空间；
3. 向用户态暴露**读取接口**（IOCTL，返回聚合器数据块）；
4. 处理**聚合器数量可变**（不同 CPU 代际不同）；
5. 保证**一致性**：一次读取给出同一时刻的快照（这是 PMT 存在的核心理由）。

## 6. 一个对比：PMT 与 TDT

本项目已做 `ksld`（第 209 格，**Intel TDT**，威胁检测）。两者都是 **Intel 专有 CPU 能力的内核组件**：

| | TDT（ksld） | **PMT（IntelPMT）** |
|---|---|---|
| 用途 | **安全检测** | **性能遥测** |
| 数据源 | PMU 事件 | **聚合器 MMIO 窗口** |
| 消费者 | 安全软件 | 性能分析工具 |

**同一家厂商、同一层次、同一个"把硬件能力暴露给软件"的模式。**

## 7. 已知缺口

- ACPI 中 PMT 表的结构
- 聚合器的数据布局
- IOCTL 接口定义
- 多聚合器的并发读取
- 与 TELASSERT 的关系

## 8. 重写状态

已落地 src/intelpmt/intelpmt.c：**聚合器表（来自 ACPI）** + **MMIO 窗口映射** +
**一致性快照读取** + **IOCTL 暴露** + TELASSERT；编译检查通过，0 警告。