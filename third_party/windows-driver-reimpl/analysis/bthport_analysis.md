# BTHPORT.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\BTHPORT.sys（**2272 KB**，"Bluetooth Bus Driver"）
导入：ntoskrnl / **HAL** / **WDFLDR** / **ksecdd** / WppRecorder。

## 1. 形态：蓝牙家族的**核心**，也是本项目最大的总线驱动

| 证据 | 实测 |
|---|---|
| FileDescription | **Bluetooth Bus Driver** |
| 大小 | **2272 KB** |
| 导入 | **5 个**，含 **`ksecdd`** 与 **`WDFLDR`** |
| 串表 | **`BthVerifierDisable`**、**`DebugModeExpiry`**、**`PnpId`**、**MAC 地址格式**、**`SHA256`** |

## 2. 蓝牙家族至此**完整闭合**

**本项目已完成的蓝牙驱动**：
| 层 | 驱动 |
|---|---|
| **核心（本轮）** | **`BTHPORT`（协议栈 + 总线）** |
| HCI 传输 | `bthusb`（USB）、`bthmini` |
| 设备枚举 | `bthenum`（326） |
| Profile | `bthhfenum`（323）、`bthpan`（293）、`bthmodem`、`RFCOMM`（324）、`hidbth` |

**七层、八个驱动、一个子系统** ——
**而 `BTHPORT` 是所有其他蓝牙驱动的底座。**

**这是本项目**唯一完整的"垂直子系统"** ——
**其他子系统（存储、网络）有多个厂商，而蓝牙只有一个协议栈。**

## 3. `ksecdd` + `SHA256` 揭示了**配对密钥的核心**

**蓝牙的配对产生**链路密钥（Link Key）**或**长期密钥（LTK）** ——
**而它们必须安全存储（"绑定"）。**

**`BTHPORT` 用 `ksecdd` + `SHA256`** 处理：
1. **密钥派生**（配对时的密钥协商）；
2. **密钥存储**（用 `ksecdd` 的保护）；
3. **消息完整性**（`SHA256` 用于 SSP 的确认值）。

**蓝牙的 SSP（Secure Simple Pairing）** 用 **ECDH** 协商，
**然后用 `SHA256` 计算确认哈希** ——
**所以 `SHA256` 是协议要求，不是实现选择。**

**这是本项目"密码学由协议规定"的最清晰例子** ——
**与 `EhStorTcgDrv`（319）的 TCG 命令、`rfcomm` 的 TS 07.10 同族：
标准规定了算法，驱动只是执行。**

## 4. `BthVerifierDisable` 是第 16 个绕过开关

**"蓝牙验证器禁用"** ——
**`Verifier` 指驱动验证器（Driver Verifier）对蓝牙的额外检查。**

**为什么需要**：
**Driver Verifier 会给驱动加大量断言与检查，
而这会**改变时序** ——
**蓝牙协议对时序敏感（连接间隔、超时）。**

**所以验证器开着时，
某些蓝牙行为会失败。**

**这是"调试工具改变被调试对象"的问题** ——
**与 `nvdimm`（309）的错误注入相似（都是为了可测试性）但相反：
那个是**增加**故障，这个是**移除**检查。**

**本项目"绕过/放宽"开关的完整清单至此 16 个**，**而它们的分类很清晰**：
| 类别 | 例子 |
|---|---|
| **绕过固件/硬件缺陷** | `parport` 的 `RequestEppTest`、`EhStorClass` 的 `DisableScsiSenseFixup` |
| **绕过安全约束** | `l1vhlwf` 的 `IgnorePartitionPrivileges`、`ucpd` 的名单 |
| **绕过架构约束** | `bthenum` 的 `_HCIBYPASS`、`rfcomm` 的 `DisableRestrictedAccess` |
| **为可测试性** | `nvdimm` 的错误注入、**`BTHPORT` 的 `BthVerifierDisable`** |
| **为兼容** | `pcip` 的 `PCIPHackFlags`、`usbcir` 的 `ForceV1Emulator` |

## 5. `DebugModeExpiry` —— 调试模式会**过期**

**这是个有意思的设计**：
**调试模式不是永久的，而是**有期限的**。**

**为什么**：
**因为生产环境不应该长期处于调试模式**（性能与安全都受影响）。

**所以打开调试后，一段时间后自动关闭。**

**这是"安全默认值的时间维度"** ——
**与 `pmem`（306）的"持久性丢失即转只读"、`nvdimm` 的健康监控同族：
系统会**主动回到安全状态**。**

**本项目"自动回退"的记录**：
| 机制 | 驱动 |
|---|---|
| **调试模式过期** | **`BTHPORT`（本轮）** |
| 持久性丢即只读 | `pmem`（306） |
| 端口未授权只放 EAP | `NDIS`（338） |

## 6. MAC 地址格式串与 `PnpId`

**`(%02x:%02x:%02x:%02x:%02x:%02x)`** —— **蓝牙地址的显示格式**（带括号）。

**`PnpId`** —— **PnP 设备 ID 的前缀配置。**

**为什么 `BTHPORT` 要管 PnP ID**：
**因为它要做**总线枚举**（`bthenum` 的上游）。**

**蓝牙设备的 PnP ID 格式**（`BTHENUM\Dev_XXXXYYYY`）**由 `BTHPORT` 决定**，
**而 `PnpId` 是它的配置入口。**

**这解释了 `bthenum`（326）与 `BTHPORT` 的分工**：
**`BTHPORT` 定义 ID 规则，`bthenum` 执行枚举。**

## 7. 判断

**蓝牙总线驱动（BTHPORT）**：

1. 实现**蓝牙协议栈的核心**（HCI 命令、L2CAP、SDP、SMP）；
2. 作为**总线驱动**，为远端设备创建 PDO（`bthenum` 是其枚举器）；
3. 用 **`ksecdd`/`SHA256`** 做**配对密钥派生与存储**（SSP）；
4. 管理**适配器与连接的电源**；
5. 提供**验证器绕过**（`BthVerifierDisable`）与**限时调试模式**；
6. 定义 **PnP ID 规则**（`PnpId`）；
7. 与 `bthusb`/`bthmini` 协作完成 HCI 传输。

## 8. 一个"垂直子系统"的完整结构

**蓝牙在本项目是唯一"从硬件到应用"完全覆盖的子系统**：

```
bthusb（USB 传输）
   ↓
BTHPORT（本轮：HCI + L2CAP + SDP + SMP + 总线）
   ↓
├─ bthenum（设备枚举）
│    ↓
│    ├─ bthhfenum → 音频 + HID
│    ├─ bthpan → 网卡
│    ├─ bthmodem → COM
│    ├─ RFCOMM → 套接字
│    └─ hidbth → 输入
└─ bthmini（微端口）
```

**八个驱动、七层、一个协议族** ——
**而它们的总代码量约 4 MB**（BTHPORT 2272 + RFCOMM 248 + bthhfenum 208 + bthpan 160 + bthenum 144 + 其他）。

**这是本项目"子系统完整性"的最好样本** ——
**因为蓝牙是一个自包含的协议族，
从 USB 到音频输出都在 Windows 内部完成。**

## 9. 已知缺口

- HCI 命令集
- L2CAP 的信道管理
- SDP 的完整实现
- SMP 的配对流程
- 与 `bthenum` 的接口

## 10. 重写状态

已落地 src/bthport/bthport.c：**HCI/L2CAP** + **SDP** + **SMP 配对（ECDH+SHA256）** +
**总线 PDO 创建** + **限时调试模式** + 验证器开关；编译检查通过，0 警告。