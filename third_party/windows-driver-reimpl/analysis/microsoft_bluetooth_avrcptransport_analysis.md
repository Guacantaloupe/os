# Microsoft.Bluetooth.AvrcpTransport.sys 逆向分析记录

**来源**：DriverStore —— `...\microsoft_bluetooth_avrcptransport.inf_amd64_b139b7c221ab9dc0\Microsoft.Bluetooth.AvrcpTransport.sys`（124 KB）
**注意**：文件名带点（`Microsoft.Bluetooth.AvrcpTransport`），而工作单里是下划线写法。

导入：ntoskrnl / **WDFLDR** / WppRecorder / **btampm**（蓝牙音频管理）。

## 1. 形态：**蓝牙音频的"遥控"半边**

**`AVRCP`（Audio/Video Remote Control Profile）** ——
**即"用耳机上的按钮控制播放"。**

**它与 `BthA2dp`（386）是**一对**：
| 配置文件 | 传什么 |
|---|---|
| **A2DP** | **音频流**（单向，耳机听） |
| **AVRCP** | **控制**（双向，耳机按钮 → 主机） |

**所以本项目现在蓝牙音频的两半都在** ——
**而 AVRCP 是**控制通道**，A2DP 是**数据通道**。**

**这是"媒体播放的两个平面"** ——
**与 SMB 的控制/数据分离（`mrxsmb` vs `rdma`）同族。**

## 2. ASCII 符号揭示它是**文件对象式的接口**

```
AvrcpTransportDevice
AvrcpTransportDeviceService
AvrcpTransportDeviceReadQueue
FILE_OBJECT_CONTEXT
CONTROL_BRB_WORKITEM_CONTEXT
```

**所以它把 AVRCP 暴露成一个**可读的文件对象** ——
**用户态用 `ReadFile` 读"按键事件流"。**

**而 `BRB`（Bluetooth Request Block）** 是蓝牙的请求块 ——
**`CONTROL_BRB_WORKITEM_CONTEXT` 说明控制请求走工作项。**

**这是"把协议事件变成字节流"** ——
**与 `hidbth`（HID over Bluetooth）把报告变成读流同族。**

**而 `%02.2x%02.2x%02.2x%02.2x%02.2x%02.2x`** 是**MAC 地址格式** ——
**说明它要按设备地址区分实例**（一副耳机一个实例）。

## 3. 桶式计数器的**第九次**出现

**ASCII 里再次出现 `AssertWithArgs`/`assertVersion`/`timestamp`/`imageSize`/`imageName`/`totalHits`/`originatingBinary`。**

**九处、九个驱动** ——
**而本轮这一处与 `wini3ctarget`（411）相邻，两轮内出现两次**，
**进一步证明它是**无差别引入**的通用设施。**

**加上 `TELASSERT`（本项目第八次）** ——
**一个 124 KB 的驱动里同时有**两套**微软内部诊断设施。**

## 4. 判断

**蓝牙 AVRCP 传输（MsBtAvrcpTransport）**：

1. 实现 **AVRCP**（蓝牙遥控配置文件）；
2. 把按键事件暴露为**可读文件对象**（`ReadFile`）；
3. 用 **`btampm`** 与蓝牙音频栈协作；
4. 按**设备 MAC 地址**区分实例；
5. 有**桶式计数器**（第九次）与 **`TELASSERT`**（第八次）；
6. 用 **KMDF**；
7. 体量 124 KB。

## 5. 一个"蓝牙音频两平面"的完整图景

```
A2DP（386）──── 音频流 ────▶ 耳机
AVRCP（本轮）◀─── 按键 ──── 耳机
```

**两条 L2CAP 通道、两个驱动、一个用户体验。**

**而用户看到的是"一个音频设备"** ——
**因为 `bthenum`（326）把它们归到同一个容器**（同 `Acx01000` 385 的 `ContainerID`）。

## 6. 已知缺口

- AVRCP 的命令集
- 事件流的格式
- 与 `btampm` 的接口
- 绝对音量（AVRCP 1.4+）

## 7. 重写状态

已落地 src/microsoft_bluetooth_avrcptransport/…c：**AVRCP 事件流** + **文件对象接口** +
**MAC 实例化** + 桶式计数器；编译检查通过，0 警告。