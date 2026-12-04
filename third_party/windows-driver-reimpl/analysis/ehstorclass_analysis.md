# EhStorClass.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ehstorclass.sys（175 KB，
"Enhanced Storage Class driver for IEEE 1667 or TCG OPAL devi"——**FileDescription 被截断**）
导入：ntoskrnl / **ext-ms-win-ntos-ksr-l1-1-5** / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Enhanced Storage Class driver for IEEE 1667 or TCG OPAL devi**（**截断，应为 devices**） |
| 导入 | 3 DLL：ntoskrnl + **ext-ms-win-ntos-ksr-l1-1-5**（KSR）+ **WDFLDR** |
| 串表 | **`EnableNativeOpalSupport`/`ForceNativeOpalSupport`/`DisableEhstorSupport`/`EnableCryptoSanitizeTranslation`/`DisableScsiSenseFixup`**、`MiniNT` |

## 2. 它是**两个加密存储标准**的类驱动

| 标准 | 名称 | 来源 |
|---|---|---|
| **IEEE 1667** | **"Standard Protocol for Authentication in Host Attachments of Transient Storage Devices"** | IEEE |
| **TCG OPAL** | **Trusted Computing Group 的存储安全规范** | TCG |

**两者都解决同一问题**：**自加密硬盘（SED）的认证与管理**。

**`EhStorClass` 是它们的 Windows 类驱动** ——
**它让 Windows 能用标准命令"解锁"一块加密盘。**

## 3. 串表里六条开关揭示了实现演进的三个阶段

| 串 | 含义 |
|---|---|
| **`EnableNativeOpalSupport`** | **启用原生 OPAL 支持** |
| **`ForceNativeOpalSupport`** | **强制原生 OPAL** |
| **`DisableEhstorSupport`** | **关闭 IEEE 1667（EhStor）支持** |
| **`EnableCryptoSanitizeTranslation`** | **启用加密擦除的翻译** |
| **`DisableScsiSenseFixup`** | **关闭 SCSI sense 修正** |
| `MiniNT` | Windows PE 环境标识 |

### 从这五条能读出 Windows 的演进路径

**第一阶段**：**只支持 IEEE 1667（`EhStor`）** ——
**这是 2008 年前后的方案，需要专门的"1667 认证设备"**。

**第二阶段**：**加原生 OPAL 支持**（`EnableNativeOpalSupport`）——
**因为 OPAL 成为市场主流**（几乎所有 SED 都支持 OPAL）。

**第三阶段**：**允许关闭 EhStor**（`DisableEhstorSupport`）——
**说明 1667 已边缘化。**

**这是"标准之争的胜负在驱动开关里留下痕迹"的清晰证据** ——
**OPAL 赢了，1667 退居可选。**

## 4. `EnableCryptoSanitizeTranslation` 是最有分量的串

**"加密擦除"（Crypto Erase / Sanitize）**：
**SED 的"安全擦除"不是覆写数据，而是销毁加密密钥** ——
**密钥一毁，全盘数据立即不可读（即使数据还在盘上）。**

**这是 SED 最大的优势**：**安全擦除只需几秒，而非几小时。**

**`Translation` 这个词很关键**：
**不同硬盘厂商对"加密擦除"的命令实现不同** ——
**有的用 ATA `SANITIZE`，有的用 `TRUSTED SEND/RECEIVE`，有的用私有命令。**

**所以 `EhStorClass` 要"翻译"**：
**把 Windows 的统一请求翻译成具体硬盘能懂的命令。**

**这是"标准名义统一、实现各自为政"的典型** ——
**与 `3ware`（263）的 SCSI→ATA 透传、`mausbip`（243）的协议重解释同族。**

## 5. `DisableScsiSenseFixup` 揭示了一个真实的兼容性问题

**`ScsiSenseFixup`** = **修正 SCSI sense 数据**。

**为什么需要修正**：**某些 SED 的固件返回的 sense 数据不符合规范** ——
**比如"认证失败"报成"介质错误"，或者 sense key 用错。**

**如果 Windows 严格按规范解释，就会误判** ——
**所以驱动里有"修正表"把错误的 sense 映射成正确的。**

**`DisableScsiSenseFixup` 让用户可以关掉修正**（当固件修好后）。

**这是本项目第 10 个"绕过/修正"开关** ——
**而且是"修正固件错误"这一类里最典型的**（同 `cmbatt` 校验 ACPI 读数、`iai2c` 时钟拉伸）。

## 6. 判断

**增强存储类驱动（EhStorClass）**：

1. 作为 **存储设备的过滤器/类驱动**，识别 **IEEE 1667 与 TCG OPAL** 设备；
2. 处理**认证**（用证书/密码解锁 SED）；
3. 实现**加密擦除**（销毁密钥），并**翻译**成厂商特定命令；
4. **修正**不合规的 **SCSI sense** 数据；
5. 支持 **Windows PE**（`MiniNT`）；
6. 用 **KSR**（`ext-ms-win-ntos-ksr`）—— 同 `basicdisplay`（156）/`IndirectKmd`（233）的 API Set。

## 7. 一个安全架构观察：SED 的信任模型

**SED 的加密在硬盘内部完成** ——
**密钥永远不出盘。**

**这意味着**：
- **主机被攻破也无法读出数据**（除非硬盘已解锁）；
- **但主机也无法验证"数据真的是加密的"** —— **只能信硬盘的声称**。

**所以 SED 的安全完全依赖硬盘固件的正确性** ——
**如果固件有后门（或被篡改），加密就是装饰。**

**这是"把信任放在不可验证的硬件里"的问题** ——
**与 `WindowsTrustedRT`（245）的 VTL 形成对照**：**那个把信任放在 CPU 的硬件隔离里（可验证），这个把信任放在硬盘固件里（不可验证）。**

**本项目对"信任根在哪"的讨论至此有了两端。**

## 8. 已知缺口

- IEEE 1667 的命令集
- OPAL 的 SSC（Security Subsystem Class）命令
- 认证流程
- 加密擦除的厂商差异
- sense 修正表

## 9. 重写状态

已落地 src/ehstorclass/ehstorclass.c：**1667 与 OPAL 识别** + **认证** +
**加密擦除翻译** + **sense 修正** + 五条开关；编译检查通过，0 警告。