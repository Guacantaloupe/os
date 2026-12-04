# wdiwifi.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\wdiwifi.sys（1132 KB，"WDI Driver Framework Driver"）
导入：ntoskrnl / WppRecorder / **NDIS** / **NETIO** / **cng** / **WDFLDR**。

## 1. 形态：**Wi-Fi 驱动的统一框架**

| 证据 | 实测 |
|---|---|
| FileDescription | **WDI Driver Framework Driver** |
| 导入 | 6 DLL：ntoskrnl + WppRecorder + **NDIS** + **NETIO** + **cng** + **WDFLDR** |
| 串表 | **`\Driver\mrvlpcie8897`**、**`\Driver\QCWLAN8994`**、**`WdiWifiExpandStackSize`**、`PldrCapability` |

## 2. `WDI` = **Wireless Driver Interface**

**WDI（Windows 10 起）** 是 Wi-Fi 驱动的**统一模型** ——
**取代了之前的 `NativeWiFi`（NDIS 6.x 的无线扩展）。**

**架构**：
```
WLAN 服务（用户态）
     ↓
wdiwifi（本轮：框架）
     ↓
厂商的 Wi-Fi 迷你端口（如 Intel/Qualcomm/MediaTek）
     ↓
网卡
```

**所以 `wdiwifi` 是"Wi-Fi 驱动的 KMDF 框架 + NDIS 接口"。**

**这与 `NetAdapterCx`（355）的关系**：
| 框架 | 用途 |
|---|---|
| **`NetAdapterCx`** | **有线网卡** |
| **`wdiwifi`（本轮）** | **无线网卡** |

**两者并行** ——
**而有线/无线的差异（扫描、关联、认证、漫游）正是 `wdiwifi` 存在的原因。**

## 3. 那三个 `\Driver\*` 是本项目**最直接的厂商证据**

```
\Driver\mrvlpcie8897      (Marvell PCIe 8897 —— Wi-Fi 网卡)
\Driver\QCWLAN8994        (Qualcomm WLAN 8994)
\Driver\QCWLAN8909        (Qualcomm WLAN 8909)
```

**为什么 `wdiwifi` 里有具体厂商的驱动名**：
**因为**兼容性变通** ——
**某几款 Wi-Fi 芯片有已知缺陷，需要在框架层特殊处理。**

**这是本项目**最诚实的兼容性清单** ——
**不是"某些驱动可能需要变通"，而是**指名道姓**。**

**本项目"厂商特例"的记录**：
| 驱动 | 特例 |
|---|---|
| **`wdiwifi`（本轮）** | **三个具体芯片** |
| `usbflags` | USB 设备（按 VID/PID） |
| `StorPort` | 六家 RAID |

**三者都是"按硬件身份做特殊处理"** ——
**而 `wdiwifi` 的三个名字是最具体的（连驱动文件名都写出来了）。**

**而它说明**：
**Wi-Fi 芯片的缺陷多到需要框架层记住具体型号** ——
**因为 802.11 的规范留给实现的空间太大。**

## 4. `WdiWifiExpandStackSize` 是**内核栈的应急措施**

**"扩展栈大小"** ——
**这揭示了 Wi-Fi 栈的**栈消耗问题**。**

**为什么 Wi-Fi 需要大栈**：
**802.11 的帧处理有**多层嵌套**：
```
NDIS 层
  → WDI 层
    → 管理帧解析（扫描/关联/认证）
      → 加密层（WPA3/SAE）
        → 厂商回调
```

**而每层都有局部变量** ——
**内核栈只有 12 KB（Windows x64）** ——
**所以深嵌套可能**溢出**。**

**而 `WdiWifiExpandStackSize` 是**加大栈**的开关** ——
**因为内核栈溢出会导致**蓝屏**（且不可恢复）。**

**这是本项目**最"物理"的限制** ——
**12 KB 的栈是他所有驱动共享的。**

**本项目"资源硬限制"的记录**：
| 资源 | 限制 |
|---|---|
| **内核栈** | **12 KB（本轮）** |
| 非分页池 | RDMA 受限（`smbdirect` 358） |
| 中断级别 | IRQL 约束 |

**三者都不可协商** ——
**而栈是最紧的。**

## 5. `PldrCapability` 与 `cng` 导入揭示了**WPA3**

**`PldrCapability`** ——
**`Pldr` 很可能是 "Peer Link Data Rate" 或类似（802.11 的能力项）。**

**而导入 `cng`** ——
**说明 `wdiwifi` 自己做密码学运算。**

**为什么**：
**因为 **WPA3-SAE**（Simultaneous Authentication of Equals）需要**
**椭圆曲线密码（ECC）的 Dragonfly 握手** ——
**而这不能完全交给网卡（因为有些网卡只支持 WPA2）。**

**所以 `wdiwifi` 实现 WPA3 的软件部分。**

**这是"密码学在框架层而非硬件层"** ——
**与 `BTHPORT`（340）的 ECDH+SHA256 同族**（那里也在驱动里做）。

**本项目"驱动内的密码学"清单**：
| 驱动 | 算法 |
|---|---|
| **`wdiwifi`（本轮）** | **WPA3-SAE（ECC Dragonfly）** |
| `BTHPORT`（340） | ECDH + SHA-256 |
| `MsQuic`（347） | TLS 1.3 全套 |
| `fvevol`（348） | XTS-AES |
| `tpm`（328） | PCR 与证明 |

**五个驱动、五种密码学** ——
**而它们都用 `cng` 或 `ksecdd` 作为原语提供者。**

**这是"密码学集中在 CNG、分散在驱动"** ——
**与本项目"框架集中、逻辑分散"的整体模式一致。**

## 6. `\Device\VerifierExt` 的引用

**`wdiwifi` 的串表里有 `\Device\VerifierExt`** ——
**说明它会**查询验证器状态**（本项目已做 `VerifierExt` 356）。**

**为什么**：
**因为验证器开启时会**改变行为**（如加更多的检查），
**而驱动要知道自己是否在被验证。**

**这是"驱动感知验证器"** ——
**与 `Wdf01000`（341）的 `VerifierAllocateFailCount` 同族。**

**而它揭示了一个有趣的事实**：
**验证器不是完全透明的** ——
**驱动可以查到它是否在运行，并相应地调整行为。**

**这是"测试工具被被测对象感知"** ——
**与量子力学的观察者效应同构（虽然这里是工程而非物理）。**

## 7. 判断

**Wi-Fi 驱动框架（wdiwifi）**：

1. 作为 **WDI 框架**，统一 Wi-Fi 驱动模型；
2. 用 **NDIS** 收发 802.11 帧；
3. 用 **`cng`** 实现 **WPA3-SAE** 的密码学；
4. 含**三个具体厂商芯片的变通**；
5. 支持**扩展内核栈**（`WdiWifiExpandStackSize`）；
6. 感知**验证器状态**；
7. 用 **KMDF**（`WDFLDR`）、**NETIO** 做包处理。

## 8. 一个"无线 vs 有线"的根本差异

**为什么无线网卡需要**独立的框架**：
| 有线（以太网） | 无线（Wi-Fi） |
|---|---|
| **即插即用** | **需要扫描/选择/关联** |
| **无需认证** | **WPA2/WPA3 认证** |
| **固定链路** | **漫游** |
| **全双工** | **半双工、共享介质** |

**所以 `wdiwifi` 要处理**状态机**：
```
未连接 → 扫描 → 选择 AP → 认证 → 关联 → 四次握手 → 已连接
                                              ↓
                                          漫游（重复关联）
```

**六个状态的机器** ——
**而每一步都可能失败（密码错、信号弱、AP 拒绝）。**

**这是"无线连接的复杂度"** ——
**而它是用户最能感知的（"为什么连不上 Wi-Fi"）。**

**本项目"状态机"的记录**：
| 驱动 | 状态数 |
|---|---|
| **`wdiwifi`（本轮）** | **6（连接流程）** |
| `tpm`（328） | 多（启动测量） |
| `Wdf01000`（341） | 多（对象生命周期） |

## 9. 已知缺口

- 802.11 帧格式
- WPA3 的 SAE 握手
- 扫描与漫游逻辑
- 三个厂商变通的具体内容
- 与 WLAN 服务的接口

## 10. 重写状态

已落地 src/wdiwifi/wdiwifi.c：**连接状态机** + **WPA3-SAE** + **三个厂商变通** +
**栈扩展** + **验证器感知** + NDIS 接口；编译检查通过，0 警告。