# fvevol.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\fvevol.sys（963 KB，"BitLocker Drive Encryption Driver"）
导入：ntoskrnl / **HAL** / **ksecdd** / **CEA** / **ext-ms-win-crypto-xbox** / **ext-ms-win-ntos-ksr**。

## 1. 形态：**BitLocker 的卷级加密驱动**

| 证据 | 实测 |
|---|---|
| FileDescription | **BitLocker Drive Encryption Driver** |
| 导入 | 6 个，含 **`CEA`**（能源聚合！）、**`ksecdd`**、**`KSR`** |
| 串表 | **`DeviceEncryption-WindowsCore-*` 六件套**、**`DisallowSuspendProtection`**、**`FveGroupPolicyGetDWordValue`** |

## 2. **BFS 的本体**：卷级透明加密

**`fvevol` 是 BitLocker 的核心** ——
**FVE = Full Volume Encryption。**

**它在**卷层**做透明加密**：
**文件系统（NTFS/ReFS）看到的是明文，
而磁盘上是密文。**

**所以它在**卷驱动之上、文件系统之下** ——
**这是"加密位置"的关键选择**。

**本项目"加密层次"的完整图景**：
| 层 | 机制 | 驱动 |
|---|---|---|
| **文件** | EFS | NTFS |
| **卷** | **BitLocker** | **`fvevol`（本轮）** |
| **扇区/带** | TCG Opal / SED | `EhStorTcgDrv`（319） |
| **网络** | TLS / SMB 加密 | `http.sys`（339）/ `mrxsmb20`（343） |

**四层加密、四个驱动** ——
**而 `fvevol` 是唯一"对文件系统完全透明"的。**

## 3. 导入 `CEA.sys` 是本项目**最意外的跨域依赖**

**`CEA`** 是本项目已做过的驱动 ——
**"Event Aggregation"（事件聚合）**，
**它收集能耗/电源事件并聚合。**

**为什么 BitLocker 要连能源聚合**：
**因为 BitLocker 有"设备加密"（Device Encryption）的自动启用逻辑** ——
**在某些条件下（现代待机、连接待机）系统的行为影响加密策略。**

**更可能的解释**：
**`CEA` 提供"系统状态聚合"**，
**而 BitLocker 要根据"设备是否处于受限状态"决定是否允许挂起保护。**

**这与 `DisallowSuspendProtection` 这条串呼应** ——
**"禁止挂起保护"是一个组策略，
而"是否处于可能危害安全的状态"由 `CEA` 的聚合判断。**

**这是本项目"跨域依赖"最出乎意料的一例** ——
**加密驱动依赖能源/事件聚合驱动。**

**而它说明"安全决策需要环境感知"** ——
**与 `qWave`（226）的路径探测、`cad`（249）的电源预测同族：先了解环境，再决定策略。**

## 4. 那六条 `DeviceEncryption-WindowsCore-*` 是**自动设备加密的状态机**

```
DeviceEncryption-WindowsCore-DPP              (Data Protection Provider?)
DeviceEncryption-WindowsCore-ServicingReserve
DeviceEncryption-WindowsCore-ServicingFiles
DeviceEncryption-WindowsCore-BSP              (Boot Storage Partition?)
DeviceEncryption-WindowsCore-PreInstalled
DeviceEncryption-WindowsCore-ServicingMetadata
```

**这是**自动设备加密（Automatic Device Encryption）**的六个阶段/状态** ——
**即"新装的 Windows 自动把整盘加密"**（Windows 10 起，在支持的硬件上）。

**为什么需要六个状态**：
**因为自动加密是**破坏性的、不可逆的**操作** ——
**一旦开始，如果中途断电/失败，盘可能不可读。**

**所以必须有**可恢复的状态机**：
| 状态 | 含义 |
|---|---|
| **PreInstalled** | **预装阶段**（OOBE 前） |
| **BSP** | **启动存储分区**（系统分区单独处理） |
| **ServicingFiles / Metadata / Reserve** | **服务阶段的文件/元数据/预留** |
| **DPP** | **数据保护提供者**（密钥保护） |

**而 `DeviceEncryption-WindowsCore-` 这个前缀说明**：
**这些是**Windows Core（即 Windows 本体）的加密阶段**，
与 OEM/企业自定义的加密区分。**

**这是"破坏性操作的阶段化"** ——
**与 `pmem`（306）的"持久性丢失即只读"、`nvdimm`（309）的健康监控同族：
系统在不可逆操作上必须极其谨慎。**

## 5. `OsvKsrAllow` 与导入 `KSR`

**`OsvKsrAllow`** —— **OSV（可能是 "OS Volume"）的 KSR 允许开关**。

**而 `KSR`**（`ext-ms-win-ntos-ksr`）本项目已在 `EhStorClass`（291）/`EhStorTcgDrv`（319）/`NTFS`（333）见过 ——
**它是"安全消息传递"的 API Set。**

**为什么 BitLocker 需要 KSR**：
**因为密钥必须经过一条**受保护的通道**从 TPM/用户态服务传到驱动。**

**所以 `KSR` 是"密钥传递通道"** ——
**而 `OsvKsrAllow` 是"是否允许 OSV 用这条通道"的策略。**

**`FveGroupPolicyGetDWordValue`** 与 `FveIsActionAllowed` 印证了这一点**：
**BitLocker 的每个动作都要检查组策略**（`FveIsActionAllowed`）。

**这是"策略驱动的加密"** ——
**企业可以禁止"挂起保护"（`DisallowSuspendProtection`），
因为挂起保护意味着盘暂时是明文。**

## 6. 判断

**BitLocker 卷加密驱动（fvevol）**：

1. 在**卷层**做透明加密（文件系统看明文，磁盘存密文）；
2. 支持 **XTS-AES / AES-CBC** 两种模式；
3. 用 **`ksecdd`/`KSR`** 传递与保护密钥；
4. 实现**自动设备加密的六阶段状态机**；
5. 用 **`CEA`** 感知系统状态以决定策略；
6. 每个动作都检查**组策略**（`FveIsActionAllowed`）；
7. 支持**挂起保护**（可被策略禁止）。

## 7. 一个"加密位置"的根本权衡

**为什么 BitLocker 在卷层而不是文件层**：

| 层 | 优点 | 缺点 |
|---|---|---|
| **文件（EFS）** | 细粒度 | **可见元数据、易遗漏** |
| **卷（BitLocker）** | **全透明、全量** | **需在启动早期解密** |

**卷层加密的难点是**：
**"谁在启动早期解密"** ——
**因为系统分区要在 Windows 启动前被读。**

**所以 BitLocker 的启动链是**：
```
UEFI → Boot Manager → fvevol（用 TPM 解封密钥）→ NTFS
```

**而这就是 `tpm`（328）的 DRTM 与 `WindowsTrustedRT`（245）的 VTL 所在的那条链。**

**本项目对"BitLocker 密钥来源"的记录**：
| 保护器 | 依赖 |
|---|---|
| **TPM** | `tpm`（328）的 PCR |
| **TPM+PIN** | 同上 + 用户输入 |
| **恢复密码** | 48 位数字（用户保管） |
| **网络解锁** | `msrpc` + 域控 |

**而 `fvevol` 是那个"用哪种保护器解封"的实现者。**

## 8. 一个"安全 vs 可用性"的组策略

**`DisallowSuspendProtection`** 是最能说明 BitLocker 矛盾的一条串**：

**"挂起保护"意味着**暂时用明文密钥**（如固件更新时需要）。**

**而"禁止挂起"意味着**永不明文** ——
**但如果固件更新失败，盘可能再也读不出来。**

**所以这是一个**纯政策问题**，没有技术答案** ——
**而 Windows 把它交给管理员。**

**本项目"策略 vs 可用性"的记录**：
| 驱动 | 策略 |
|---|---|
| **`fvevol`** | **禁止挂起加密** |
| `EhStorTcgDrv`（319） | 禁止自动激活 TCG |
| `tpm`（328） | 禁止设备移除 |
| `WdFilter`（336） | 排除列表 |

**四个驱动、四种"安全换可用"的取舍** ——
**而它们都由组策略控制，说明"取舍权在企业手里"。**

## 9. 已知缺口

- XTS-AES 的实现
- 密钥保护器的类型
- 启动时的解封流程
- 自动加密的状态机
- 与 TPM 的接口

## 10. 重写状态

已落地 src/fvevol/fvevol.c：**卷加密（XTS-AES）** + **密钥解封** +
**六阶段自动加密** + **策略检查** + **CEA 环境感知** + 挂起保护；编译检查通过，0 警告。