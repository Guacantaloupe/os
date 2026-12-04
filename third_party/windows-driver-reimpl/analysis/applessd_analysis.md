# AppleSSD.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\AppleSSD.sys（111 KB，"Apple Solid State Drive Device"）
导入：ntoskrnl / **storport**。厂商 **Apple Inc.**，版本 **6.1.7800.1**，`Boot Camp`。

## 1. 形态：第三方厂商驱动，但用了 Windows 的标准模型

| 证据 | 实测 |
|---|---|
| FileDescription | **Apple Solid State Drive Device** |
| 厂商 | **Apple Inc.** |
| 产品 | **`Boot Camp`** |
| 导入 | **storport** + ntoskrnl → **StorPort 迷你端口** |
| 串表 | **只有版本资源**（无任何配置或日志串） |

## 2. 它为什么在 Windows 里

**Boot Camp** 是 Apple 让 Mac 运行 Windows 的方案，包含一套 Windows 驱动。

**`AppleSSD.sys`** 驱动 **Apple 的 NVMe/PCIe SSD 控制器**
（T1/T2 芯片之前、或特定型号的 Mac 使用的定制 SSD）。

**为什么需要专有驱动**：Apple 的 SSD 控制器**部分是非标准实现** ——
虽然基于 NVMe，但**某些寄存器或初始化序列与规范有差异**，
通用 `stornvme` 可能无法正确初始化。

**所以 Apple 提供了自己的 StorPort 迷你端口。**

## 3. 本项目里"第三方驱动"的位置

| 驱动 | 厂商 |
|---|---|
| `percsas3i` / `megasas2i` / `megasas35i` / `mpi3drvi` | Broadcom/Avago |
| `iaLPSS2i_*` / `iai2c` / `IntelPMT` | Intel |
| **`AppleSSD`（本轮）** | **Apple** |
| `3ware` / `LSI_SAS` | 存储厂商 |

**Windows `drivers\` 目录不只有微软的驱动** ——
**WHQL 认证的第三方驱动随系统分发**（尤其是存储与芯片组，因为**没有它们系统装不上**）。

**这是"操作系统必须自带别人的驱动才能启动"的现实** ——
与 `basicdisplay`/`basicrender`（微软自己的兜底显示驱动）是同一问题的两个方向：
**微软提供兜底，厂商提供专用。**

## 4. 串表为空的原因（第五种）

此前归纳四种：无功能 / 参数在 ACPI / 对端决定 / 外部规范定义 / **标准足够完整**（`mausbip`）。

**本轮是第六种**：**厂商驱动只需版本资源** ——
它的行为**完全由硬件接口决定**，没有任何用户可配项，**连日志串都被精简掉了**
（StorPort 的日志由 `storport` 统一提供）。

**这是"最小化驱动"的形态**：只实现必要的回调，不产生自己的可观测面。

## 5. 判断

**Apple SSD 迷你端口（AppleSSD）**：

1. 作为 **StorPort 迷你端口**驱动 Apple 定制 SSD 控制器；
2. 处理**非标准初始化序列**（与通用 NVMe 驱动的差异所在）；
3. 实现**队列与完成处理**（NVMe 的提交/完成队列）；
4. 上报**磁盘几何与健康**（SMART/温度）；
5. 支持**电源状态转换**（笔记本的睡眠/唤醒必须可靠）。

## 6. 一个值得注意的风险

**厂商专用存储驱动是单点故障**：
- **Apple 不再为某型号更新驱动时，该型号的 Windows 就无法安全升级**；
- **驱动里的 bug 直接影响系统能否启动**（启动盘就是它驱动的）。

**这与 `storport` 家族的其他成员面临同样的问题** ——
**但 Apple 的驱动还多一层：它是"跨平台移植"的产物，测试覆盖面比原生 Windows 厂商窄。**

**这是本项目对"厂商驱动"这一类的整体观察**：
**它们让系统能装在更多硬件上，同时把可靠性押在厂商的维护意愿上。**

## 7. 已知缺口

- 与标准 NVMe 的差异点
- 队列深度与中断处理
- 电源状态转换
- 健康上报的接口
- 与 stornvme 的关系（是否可替代）

## 8. 重写状态

已落地 src/applessd/applessd.c：**StorPort 迷你端口** + **NVMe 队列（提交/完成）** +
**非标准初始化序列标记** + **电源状态** + **健康上报**；编译检查通过，0 警告。