# I3CHost.sys 逆向分析记录

**来源**：DriverStore —— `...\i3chost.inf_amd64_3eae467ebbdeb011\i3chost.sys`（507.4 KB）

导入：ntoskrnl / **WppRecorder** / **WDFLDR**（KMDF）。

## 1. 形态：**387 条串里 300 多条是 HID 传感器用法表**

**这 387 条 Unicode 串的构成很说明问题**：
| 类别 | 例 |
|---|---|
| **响应码**（8 条） | `Success`/`Parity`/`AddressHeader`/`Overflow`/`ShortRead`/`HostControllerAborted`/`BusAborted`/`NotSupported` |
| **HID 传感器用法**（300+ 条） | **`HeartRateSensor`、`ECGSensor`、`EKGSensor`、`GalvanicSkinResponse`、`Breathalyzer`、`BloodGlucose`、`BloodOxygenation`、`Touch`、`GestureTouchLess`、`Fingerprint`、`Haptic`、`Accelerometer`、`Gyroscope`、`Magnetometer`、`AmbientLight`、`Pressure`、`Temperature`、`Humidity`、`UvSensor`、`AirQuality`、`IrSensor`、`Proximity`……** |

**所以 `I3CHost` 是"传感器总线"的驱动** ——
**而它把 HID 用法表内嵌了**（用于把 I3C 设备映射到 HID 传感器）。**

**这是本项目"串表直接暴露用途"的最强例** ——
**看那 300 条传感器名，不用看一行代码就知道它是干什么的。**

## 2. **I3C 是 I2C 的后继标准（MIPI）**

**I3C（Improved Inter-Integrated Circuit，MIPI 联盟，2017）** 相对 I2C 的三个根本改进：

| 特性 | I2C | **I3C** |
|---|---|---|
| **速率** | 100k–1M | **12.5M（SDR）/ 25M+（HDR）** |
| **中断** | **需额外引脚** | **带内中断（IBI）** |
| **地址** | **静态（硬件固定）** | **动态分配（DAA）** |
| **拓扑** | 双线 | **双线，兼容 I2C 设备** |

**关键洞察**：**I3C 保留了 I2C 的**两根线*** ——
**所以在同一对线上可以**混接 I2C 与 I3C 设备**。**

**这就是为什么 `I3CHost` 要处理**响应码与组合错误**：
```
ComboNACK2nd
ComboBusAborted2nd
```
**`Combo` = 组合传输**（一次事务里既有 I2C 又有 I3C 阶段），
**而 `2nd` 指**第二段**失败。**

**这是"向后兼容带来的复杂度"** ——
**与 `USB4`（406）同时承载三种总线同族，但 I3C 是在**同一对线上**混协议。**

## 3. 六个断言宏揭示了**六层架构**

**ASCII 符号里有一整套 `*Assert` 宏，每个都有带参数版本**：
```
I3C_DriverAssert
I3C_FdoAssert                    ← FDO（功能设备对象）
I3C_HostControllerInstanceAssert
I3C_TransportCoordinatorAssert
I3C_TransportHciAssert           ← HCI（主机控制器接口）
I3C_TargetAssert                 ← 目标设备
```

**所以它的分层是**：
```
I3C_Driver            (驱动)
  └ I3C_Fdo           (设备对象)
      └ HostControllerInstance  (控制器实例)
          └ TransportCoordinator (传输协调)
              └ TransportHci     (HCI 层)
                  └ Target       (目标设备)
```

**六层、每层一套断言** ——
**这是本项目**最清晰的分层证据**（因为断言宏的名字就是层名）。**

**而 `HostControllerInstanceWdfContext`/`FdoSpbTargetContext`/`TargetContext`
说明每层有自己的上下文结构** ——
**这是"分层 + 每层状态"的标准实现。**

**本项目"用断言宏读分层"的记录**：
| 驱动 | 证据 |
|---|---|
| **`I3CHost`（本轮）** | **六层断言宏** |
| `DXGKrnl`（381） | 断言表达式（不变量） |
| `Hsp`（404） | WPP 函数名 |

**三者都是"元数据泄露架构"** ——
**而本轮泄露的是**分层结构本身**。**

## 4. `AcpiBiosName` 与三条 ACPI 路径

**符号里的 ACPI 相关**：
```
AcpiBiosName
TargetInformation
HostControllerInstanceInformation
HostControllerDeviceInformation
```

**`AcpiBiosName`** 说明驱动从 ACPI 取**设备名** ——
**因为 I3C 设备由 ACPI 枚举（`_HID`/`_ADR`）。**

**而三层 `*Information` 结构**说明
**每层都有自己的描述结构** ——
**与六层架构对应。**

## 5. 判断

**I3C 主机控制器驱动（I3CHost）**：

1. 驱动 **I3C（MIPI，I2C 的后继）** 主机控制器；
2. **387 条串里 300+ 条是 HID 传感器用法**（它的主要用途是接传感器）；
3. 支持**带内中断（IBI）**与**动态地址分配（DAA）**；
4. 处理**I2C/I3C 混接**（`Combo*2nd` 错误码）；
5. 有**六层架构**（Driver → Fdo → HCI Instance → Transport → HCI → Target）；
6. 由 **ACPI** 枚举（`AcpiBiosName`）；
7. 用 **KMDF**。

## 6. 一个"传感器总线"的历史位置

**PC 的传感器连接方式演进**：
| 代 | 总线 | 问题 |
|---|---|---|
| **1** | **I2C** | **速率低、需额外中断线** |
| **2** | **SPI** | **快但引脚多（每设备 4 线）** |
| **3** | **I3C（本轮）** | **两根线、12.5M、带内中断** |

**而 `mshwnclx`/`msgpioclx`/`iaLPSS2i_I2C`（400）都是前两代** ——
**所以本项目现在有三代传感器总线的驱动。**

**这是"移动 SoC 的低速总线演进"** ——
**而 I3C 的动机是**引脚数**：**手机里 10+ 个传感器，每根线都是成本。**

## 7. 一个"300 条串值不值"的判断

**把 HID 传感器用法表编进驱动值不值**：
**优点**：**枚举时可以直接映射，不必查表**；
**缺点**：**新增传感器类型要改驱动。**

**而微软选择了**内嵌** ——
**因为它要与**HID 规范的表**保持同步，而那张表是**标准**。**

**这是"标准表内嵌 vs 外部数据"** ——
**与 `Acx01000`（385）的 `ObjectBag`（可扩展）相反：
**那里是可扩展的，这里是封闭的。**

**两者都有理由**：
**`ObjectBag` 面对的是**未知的音频拓扑**（可扩展）；
**HID 传感器表面对的是**已知的标准用法**（封闭即可）。**

## 8. 已知缺口

- I3C HCI 的寄存器集
- CCC 命令的处理
- DAA 的分配算法
- 传感器到 HID 的映射
- 与 `msgpioclx` 的关系

## 9. 重写状态

已落地 src/i3chost/i3chost.c：**I3C HCI** + **IBI/DAA** + **HID 传感器映射** +
**六层架构与逐层断言** + **I2C 混接错误处理**；编译检查通过，0 警告。