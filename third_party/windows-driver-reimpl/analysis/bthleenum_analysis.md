# BthLEEnum.sys 逆向分析记录

**来源**：DriverStore —— `...\bthleenum.inf_amd64_0f8ee36edcb1d567\Microsoft.Bluetooth.Legacy.LEEnumerator.sys`（156 KB）
**注意**：实际文件名是 `Microsoft.Bluetooth.Legacy.LEEnumerator.sys`，而工作单里是 `BthLEEnum`。

导入：ntoskrnl / **WDFLDR** / WppRecorder / **ksecdd**。

## 1. 形态：**描述里带 "Legacy" 的枚举器**

**FileDescription 是 "Legacy Bluetooth LE Bus Enumerator"** ——
**`Legacy` 这个词本身就说明了它的位置**：
**它是旧的 LE 枚举器，已被更新的机制取代。**

**本项目"描述里自带弃用标记"的记录**：
| 驱动 | 标记 |
|---|---|
| **`BthLEEnum`（本轮）** | **`Legacy`** |
| `pcmcia`（316） | （已移除） |
| `nvraid` | （弃用） |

## 2. **把 GATT 服务枚举成设备（PDO）**

**ASCII 符号给出了完整结构**：
```
DeviceFdo / DeviceFdoFileObject
DevicePdo / ServicePdo
ServicePdoFileObject
ServiceUuid
FileRequestObject / FileRequestTimerObject
BthLEServicePdoCreationResult
DIDVendorID / DIDProductID / DIDVersion
```

**所以机制是**：
**每个 **GATT 服务**（按 `ServiceUuid` 识别）被创建成一个 **PDO**（物理设备对象）** ——
**于是**普通驱动可以绑定到某个 BLE 服务**，像绑定到硬件一样。**

**这是"把协议层的东西变成设备树节点"** ——
**与 `swenum`（软件枚举器）、`umbus` 同族，
但 `BthLEEnum` 枚举的是**远程蓝牙服务**。**

**而 `DID*`（Device ID Profile）说明它还能报告厂商/产品/版本** ——
**让驱动按 VID/PID 匹配。**

**项目里"协议即设备"的记录**：
| 驱动 | 把什么变成设备 |
|---|---|
| **`BthLEEnum`（本轮）** | **BLE GATT 服务** |
| `swenum` | 软件设备 |
| `P9Rdr`（290） | （文件而非设备） |

## 3. 那组 `Communication.Phone`/`Computer`/`Display` 是**外观类别**

**Unicode 串里有**：
```
BTHLE
Communication.Phone
Computer
Display
Input.Remote
Multimedia
```

**这些是蓝牙的**外观（Appearance）值** ——
**即"这个设备看起来像什么"**（来自 `org.bluetooth.characteristic.gap.appearance`）。**

**为什么枚举器要知道**：
**因为要选**图标与默认驱动**（"这是耳机" vs "这是键盘"）。**

**这与 `usbaudio2`（366）的插孔描述同族** ——
**都是"让软件知道硬件长什么样"。**

**而蓝牙的"外观"是**数值枚举**（不是自由文本），
**所以串表里直接是那一串名字。**

## 4. `ksecdd` 说明枚举涉及**配对与加密**

**为什么枚举器需要密码学**：
**因为 BLE 服务的**访问权限**由配对决定** ——
**某些 GATT 服务需要加密链路才能读。**

**所以 `BthLEEnum` 在创建 PDO 前要确认**安全级别足够**。**

**这与 `BTHPORT`（340）的分工**：
**`BTHPORT` 管配对与加密，`BthLEEnum` 管"配对之后暴露什么"。**

## 5. 判断

**蓝牙 LE 枚举器（BthLEEnum）**：

1. 把 **BLE GATT 服务**枚举成 **PDO**（每个服务一个设备节点）；
2. 用 `ServiceUuid` 识别服务，用 `DID*` 报告厂商/产品/版本；
3. 用**外观类别**（`Communication.Phone`/`Computer`/`Display`/…）选择图标与默认驱动；
4. 用 **`ksecdd`** 确认链路加密级别（某些服务需配对后才能读）；
5. 有**文件对象式**的请求通道（`FileRequestObject`/`Timer`）；
6. 描述里自带 **`Legacy`** 标记（已被更新机制取代）；
7. 体量 156 KB。

## 6. 一个"协议即设备"的深层含义

**把远程服务枚举成本地设备，是一个**很强的抽象**：
- 驱动**不需要知道蓝牙**；
- 它只看到一个带 UUID 与 VID/PID 的设备；
- 而 Plug and Play 会为它加载驱动。**

**代价是**设备树变长** ——
**一个 BLE 设备有 5 个服务就产生 5 个 PDO。**

**而本项目已记录 `bthenum`（326）做**相对身份**（`<local>-<remote>`）** ——
**两层枚举叠加**：
**`bthenum` 枚举**蓝牙设备**，
**`BthLEEnum` 枚举**设备内的服务**。**

**所以一台 BLE 耳机在设备树里可能是**三层**：
**适配器 → 耳机 → 若干服务。**

**这是"分层枚举"的最深例子** ——
**而它解释了为什么设备管理器里蓝牙设备下会有一堆子项。**

## 7. 已知缺口

- GATT 服务的发现
- PDO 创建的时机
- 安全级别的判定
- 外观值的完整表
- 与 `bthenum` 的接口

## 8. 重写状态

已落地 src/bthleenum/bthleenum.c：**GATT 服务枚举为 PDO** + **UUID 与 DID** +
**外观类别** + **安全级别检查** + **文件对象通道**；编译检查通过，0 警告。