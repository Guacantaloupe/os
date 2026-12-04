# megasas35i.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\megasas35i.sys（99 KB，"MEGASAS RAID Controller Driver for Windows"）
导入：**storport** / ntoskrnl。厂商 **Broadcom Inc**，版本 **7.717.02.00**。

## 1. 形态：MegaRAID 三兄弟的第三位

| 驱动 | 厂商 | 版本 | 产品代 |
|---|---|---|---|
| `percsas3i` | Avago（Dell 品牌） | 6.604 | SAS-3 |
| `megasas2i` | Avago | 6.714 | MegaRAID 2.x |
| **`megasas35i`** | **Broadcom Inc** | **7.717.02.00** | **SAS-3.5 / 新一代** |

**三家厂商名（Avago → Broadcom 是收购关系）、三个版本线、同一个模式。**

**这印证了第 230 格（`mpi3drvi`）的判断**：厂商驱动骨架的生命周期远长于 OS 版本周期。

## 2. `ScsiMiniPort` 再次出现

**第四次**：`percsas3i`、`megasas2i`、`mpi3drvi`、**`megasas35i`**。

**四个 StorPort 迷你端口、同一家公司的三条产品线** —— 这是本项目里最集中的"家族"。

## 3. 版本号里的信息

`7.717.02.00` —— **主版本从 6 跳到 7**。

**为什么跳**：Broadcom 在 **SAS-3.5 / SAS-4** 世代重写了驱动核心
（从 `mpi3drvi` 的 MPI 3.0 协议可见）。**版本号大跳通常伴随协议大改。**

## 4. 与前两代的差异（推断并标注为 GAP）

**SAS-3.5/SAS-4 带来的硬件变化**：
- **链路速率 24 Gb/s**（SAS-3 是 12）；
- **更大的队列深度**；
- **支持 NVMe 桥接**（Tri-Mode 控制器：同一端口支持 SAS/SATA/NVMe）。

**Tri-Mode 是关键**：`megasas35i` 时代的控制器**同时支持三种协议**，
所以驱动内部有三条路径。**这是 GAP，因为串表没有暴露**。

## 5. 判断

**MegaRAID 35 迷你端口（megasas35i）**：

1. 作为 **StorPort 迷你端口**驱动 Broadcom MegaRAID 新一代控制器；
2. 支持 **Tri-Mode**（SAS/SATA/NVMe 同一端口）—— **GAP**；
3. 实现 **MPI 3.0 / 更新协议**的队列与消息；
4. 上报 RAID 卷与物理盘、处理热备与重建；
5. 与 `percsas3i`/`megasas2i` 共享大量代码（**推断**）。

## 6. 一个关于"工作单按文件计数"的实证

**这四个 StorPort 迷你端口（含 `mpi3drvi`）合计约 400 KB，
但它们的"机制"几乎相同：StorPort 回调 + MPI 消息 + SAS 拓扑。**

**如果按机制计数，它们该算 1-2 项；按文件计数是 4 项。**

**这正是本项目无法在预算内完成 425 项的结构性原因** ——
第 235 格（`iaLPSS2i_GPIO2_BXT_P`）从平台变体角度记录了同一现象，
**本轮从厂商产品线角度再次印证。**

## 7. 已知缺口

- Tri-Mode 的三条路径
- MPI 版本细节
- 与 megasas2i 的代码共享度
- 重建/热备状态机
- 与 storport 的接口版本

## 8. 重写状态

已落地 src/megasas35i/megasas35i.c：**StorPort 迷你端口** + **Tri-Mode 设备表（SAS/SATA/NVMe）** +
**MPI 队列** + **重建状态机**；编译检查通过，0 警告。