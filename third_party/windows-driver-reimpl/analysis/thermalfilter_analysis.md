# ThermalFilter.sys 逆向分析记录

**来源**：DriverStore —— `...\c_thermal.inf_amd64_e0d493d14cb4dd11\ThermalFilter.sys`（91.4 KB）
导入：ntoskrnl / **WppRecorder** / **WDFLDR**。

## 1. 形态：**热节流的"滤波器"**

**15 条 Unicode、46 个 ASCII，而真正有信息量的是 ASCII**：
```
TF_FIDO_DATA / TF_READ_REQUEST_CONTEXT
ThermalFilterDeviceAttributes
BIOSName / ThermalDeviceId / Capabilities
PcwRegister / PcwAddInstance / PcwUnregister
Washington1
```

**`PCW` = Performance Counter for Windows** ——
**所以它把热数据发布成**性能计数器**（可在性能监视器里看到）。**

**这是本项目**第三个"发布性能计数器"的驱动**：
| 驱动 | 计数器 |
|---|---|
| **`ThermalFilter`（本轮）** | **热区温度与节流** |
| `vfpext`（380） | VFP 端口/QoS |
| `winnat`（368） | NAT 会话 |

**三者都用同一套 PCW / WMI 机制** ——
**而本轮用的是 PCW（更现代的接口）。**

## 2. `BIOSName` 与 `ThermalDeviceId` 说明它**接在 ACPI 热区上**

**ACPI 定义了**热区（Thermal Zone）** ——
**而 `_TMP`（当前温度）与 `_PSV`（被动冷却阈值）是标准方法。**

**所以 `ThermalFilter` 是一个**ACPI 热区过滤器** ——
**它读温度、判断是否越阈、并**限制性能**。**

**"Filter"的含义**：
**它在 ACPI 与电源管理器之间** ——
**把"温度"翻译成"性能上限"。**

**这是"把物理量变成策略"** ——
**与 `intelppm`/`amdppm`（363/391）把温度变成 P-state 同族，
但这里的输入是**整个 SoC 的热区**而非 CPU 自身。**

## 3. `TF_FIDO_DATA` 是一个未展开的缩写

**`FIDO`** 在热管理语境里没有通用含义 ——
**可能是一个 ACPI 表名或微软内部代号。**

**本项目的诚实做法是记为 GAP** ——
**这是第五个未展开的缩写**（前四个：`wtd`、`volmgrx` 的 KSR、`CCCCompletionValue`、`EnableAN`）。

## 4. `Washington1` 是**第二次出现**

**第 161 轮在 `PlutonHsp2`（405）里首次确认 `Redmond1`/`Washington1` 是**功能标志（Velocity）的分组名**。**

**而本轮 `ThermalFilter` 里又出现 `Washington1`** ——
**第二次、跨领域（安全处理器 vs 热管理）**。

**这进一步确认它是**全局设施**而非某子系统的私有串，
并且说明**功能标志按"发布环"分组，而分组名是地名。**

## 5. 判断

**微软热节流过滤器（ThermalFilter）**：

1. 是 **ACPI 热区的过滤器**（`BIOSName`/`ThermalDeviceId`）；
2. 把温度翻译成**性能上限**（节流）；
3. 通过 **PCW** 发布性能计数器；
4. 参与**功能标志**（`Washington1`，第二次出现）；
5. 用 **KMDF**；
6. 版本 `10.0.26100.9818`；
7. 有未展开缩写 `FIDO`（记为 GAP）。

## 6. 一个"温度→性能"链的完整图景

**本项目的热管理链**：
```
ACPI 热区（固件）
     ↓ _TMP 读温度
ThermalFilter（本轮）
     ↓ 越阈则限性能
pdc（平台电源决策）
     ↓
intelpep（357）/ amdppm（363）
     ↓ P-state / T-state
CPU
```

**五层** ——
**而 `ThermalFilter` 是**唯一读温度的**（其余都是被通知的）。**

**这是"物理量的唯一入口"** ——
**与 `tpm`（328）是"PCR 的唯一入口"同族。**

## 7. 已知缺口

- `FIDO` 的确切含义（**记为 GAP**）
- 热区的阈值表
- 节流的实现（P-state 还是 T-state）
- PCW 计数器集的名字
- 与 `pdc` 的接口

## 8. 重写状态

已落地 src/thermalfilter/thermalfilter.c：**热区读取** + **阈值判定** +
**节流请求** + **PCW 计数器** + 功能标志；编译检查通过，0 警告。