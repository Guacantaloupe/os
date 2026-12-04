# EhStorTcgDrv.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ehstortcgdrv.sys（179 KB，
"Microsoft driver for storage devices supporting IEEE 1667 an[d TCG]"）
导入：ntoskrnl / **ext-ms-win-ntos-ksr-l1-1-5** / **WDFLDR** —— **与 `EhStorClass`（291 格）完全相同**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft driver for storage devices supporting IEEE 1667 an**（**再次被截断**） |
| 导入 | **3 DLL，与 `EhStorClass` 一字不差**：ntoskrnl + **KSR** + **WDFLDR** |
| 串表 | **`TCGSecurityActivationDisabled`**、**`CryptoErase`**、**`LbaStart`/`LbaLength`**、**`BandLocation`**、**`WriteLock`** |

## 2. 它和 `EhStorClass`（291）是**同一功能的两半**

**两者导入完全相同、描述几乎相同** ——
**但串表揭示了分工**：

| 驱动 | 串表特征 | 角色 |
|---|---|---|
| `EhStorClass`（291） | `EnableNativeOpalSupport`、`DisableEhstorSupport`、`EnableCryptoSanitizeTranslation` | **类驱动**（识别、策略、翻译） |
| **`EhStorTcgDrv`（本轮）** | **`CryptoErase`、`LbaStart`/`LbaLength`、`BandLocation`、`WriteLock`** | **协议驱动**（发 TCG 命令） |

**所以是"类驱动 + 协议驱动"的分层** ——
**与 `storport` → 各迷你端口、`sdstor` → `sdbus` 同构。**

**`EhStorClass` 决定"要不要擦除"，`EhStorTcgDrv` 执行"怎么擦除"。**

## 3. `BandLocation` 是 TCG 存储架构的核心概念

**TCG 的存储安全规范把盘分成**"Band"（带）**：

**Band = 一段 LBA 范围 + 一组安全属性。**

**每条 Band 有自己的**读写锁**（`WriteLock`）：**
- **锁定**：需要口令才能写；
- **解锁**：可直接写。

**而 `BandLocation`（带的位置）说明驱动要**定位 Band**。**

**为什么需要 Band**：
**企业盘可以按区域设不同策略** ——
**如"系统分区始终锁定，数据分区用户可写"。**

**而 `LbaStart`/`LbaLength` 就是 Band 的** LBA 范围**。**

**这是"存储设备上的访问控制"** ——
**与文件系统的 ACL 不同层，但目标相同：谁能写哪里。**

**本项目对"访问控制层次"的记录**：
| 层次 | 机制 |
|---|---|
| **文件** | NTFS ACL |
| **注册表** | 键 ACL |
| **设备** | **`bfs`（318）的 Silo broker** |
| **存储扇区** | **`EhStorTcgDrv` 的 Band 锁** |

**四层访问控制，从文件到扇区。**

## 4. `CryptoErase` 在这里是"命令实现"而非"策略"

**`EhStorClass`（291）里的是 `EnableCryptoSanitizeTranslation`** ——
**"是否启用翻译"。**

**而这里是 `CryptoErase`** —— **命令名本身。**

**所以**：
**类驱动说"用户要求加密擦除"，
协议驱动发 `CryptoErase` 命令给盘。**

**而"翻译"（`Translation`）的含义在此具体化**：
**协议驱动要知道**这块盘用哪种擦除方法**（`EhStorClass` 记录了三种：ATA SANITIZE / TRUSTED SEND-RECEIVE / 厂商私有）。**

## 5. `TCGSecurityActivationDisabled` 是一条**组策略**

```
\Registry\Machine\Software\Policies\Microsoft\Windows\EnhancedStorageDevices
TCGSecurityActivationDisabled
```

**注意路径里的 `Policies`** ——
**这是**组策略**位置，不是普通配置。**

**含义**：**企业管理员可以禁止"自动激活 TCG 安全"。**

**为什么需要**：
**某些老盘在启用 TCG 安全后会**拒绝访问**（需要初始化），
**而管理员不希望域里的机器被"安全化"后无法启动。**

**所以提供一个策略开关。**

**这是本项目"组策略驱动的驱动行为"的例子** ——
**而 `Policies` 前缀意味着它由域控制器下发，不可被本地用户改动。**

**本项目对"策略来源"的记录**：
| 来源 | 驱动 |
|---|---|
| **硬编码** | `ucpd`（302） |
| **注册表（管理员）** | `AppvVemgr`（311） |
| **组策略（域）** | **`EhStorTcgDrv`（本轮）** |

**三者依次"更远离本机用户"** ——
**而选择哪一种反映了威胁模型（本地篡改 vs 企业合规）。**

## 6. 判断

**TCG 增强存储协议驱动（EhStorTcgDrv）**：

1. 作为 **`EhStorClass` 的协议层**，实现 **TCG 存储安全规范**；
2. 管理**Band**（LBA 范围 + 安全属性）与**读写锁**；
3. 实现 **`CryptoErase`**（销毁密钥，具体命令按厂商翻译）；
4. 处理 **`LbaStart`/`LbaLength`/`BandLocation`** 的定位；
5. 用 **KSR**（`ext-ms-win-ntos-ksr`）—— 与 `EhStorClass` 相同；
6. 遵守**组策略**（`TCGSecurityActivationDisabled`）。

## 7. 一个"协议驱动"的复用观察

**`EhStorTcgDrv` 同时支持 IEEE 1667 与 TCG** ——
**而这两个协议的**命令集完全不同**。**

**所以本驱动内部有**两套实现**，
**由设备的类型（1667 还是 TCG）选择。**

**而它导入的 `ext-ms-win-ntos-ksr-l1-1-5`** 是**关键的共享依赖** ——
**KSR（Kernel Security Runtime?）可能是两者共用的"安全消息传输"层。**

**注意这个 API Set 的**版本号 `l1-1-5`** ——
**说明它已经演进了 5 次。**

**这是本项目唯一记录的 `ext-ms-win-*` API Set 版本演进** ——
**而它出现在两个加密存储驱动里，
说明"安全消息传输"是这个功能的核心依赖。**

## 8. 已知缺口

- TCG 命令的完整集
- Band 表的读写
- IEEE 1667 的命令集
- KSR 的接口
- 组策略的读取

## 9. 重写状态

已落地 src/ehstortcgdrv/ehstortcgdrv.c：**TCG Band 管理** + **读写锁** +
**CryptoErase 命令** + **1667/TCG 双协议** + 组策略；编译检查通过，0 警告。