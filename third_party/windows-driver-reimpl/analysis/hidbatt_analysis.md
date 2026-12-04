# hidbatt.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\hidbatt.sys（"Hid Battery Driver" 10.0.26100.9974）
导入 DLL：ntoskrnl / **BATTC.SYS** / **HIDPARSE.SYS**。串表几乎为空（只有版本资源）。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Hid Battery Driver** |
| 导入 | 3 个：ntoskrnl + **BATTC** + **HIDPARSE** |
| 串表 | **只有版本资源**——配置不从串来 |

## 2. 两个 DLL 定义了它的身份

**`HIDPARSE`**：与 `mouhid`/`kbdhid` 相同——用描述符解释器定位 HID 报告里的字段。
HID 电池规范（HID Usage Tables 里的 **Battery System** 页）定义了容量、剩余电量、
充电状态、设计容量等字段，设备用报告描述符声明它们在哪里。

**`BATTC`**：**电池类驱动**（battery class driver）。`hidbatt` 是它的**迷你驱动**：
向上实现 BATTC 要求的 **Battery Mini-Class 接口**（`BatteryMiniQueryTag`/`BatteryMiniQueryInformation`/
`BatteryMiniSetInformation`/`BatteryMiniQueryStatus`），向下通过 HID 读设备。

所以它没有任何自己的设备名或 IOCTL 面——**接口完全由 BATTC 定义**。

## 3. 判断

**HID 电池迷你驱动（hidbatt）**：

1. 作为 BATTC 的迷你驱动注册（Battery Mini-Class 回调集）；
2. 用 HIDPARSE 定位 HID 电池报告里的字段：
   - `RemainingCapacity`（剩余容量）
   - `FullChargeCapacity`（满容量）
   - `DesignCapacity`（设计容量）
   - `Voltage` / `Rate`（电压/放电率）
   - `Charging` / `Discharging` / `PowerState`（状态位）
3. 把 HID 报告的原始数值换算成 BATTC 期望的单位（mWh 或百分比）；
4. 响应 BATTC 的查询（`BatteryMiniQueryInformation`）与状态轮询（`BatteryMiniQueryStatus`）；
5. 支持阈值事件（低电量/临界）——通过读设备报告判断。

**这是"设备族 → 类驱动"的典型迷你驱动**：与 `usbhub`（USBPORT 的迷你端口）、
`ndiswan`（NDIS 迷你端口）、`storport` 迷你端口同一模式——**不定义接口，只实现接口**。

## 4. 一个有意思的结构性事实

本项目已见过三类"迷你驱动"：
- **端口类迷你端口**：USBPORT 迷你端口（usbuhci/usbohci）、StorPort 迷你端口（10 个存储控制器）、NDIS 迷你端口（netvsc）
- **类驱动迷你驱动**：BATTC 迷你驱动（本驱动）、HIDCLASS 迷你驱动（hidbth 蓝牙 HID）
- **命名空间/提供方**：MUP 提供方（dfsc）、NMR 提供方（txd/hvsocket）

`hidbatt` 属于第二类：**接口由类驱动定义，它只填实现**。

## 5. 已知缺口

- Battery System 页各字段的 HID usage 编号
- 单位换算（设备报告的是 mWh、mAh 还是百分比）
- 阈值事件的判定
- 多电池（每设备多个 battery）的表示
- Battery Mini-Class 版本差异

## 6. 重写状态

已落地 src/hidbatt/hidbatt.c：**Battery Mini-Class 回调集骨架** + **HID 电池字段表（容量/电压/状态位）** +
**报告解析与单位换算** + **充电状态判定** + 阈值检查；编译检查通过，0 警告。