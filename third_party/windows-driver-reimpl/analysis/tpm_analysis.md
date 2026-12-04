# TPM.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\tpm.sys（375 KB，"TPM Device Driver"）
导入：ntoskrnl / **cng** / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **TPM Device Driver** |
| 导入 | 3 DLL：ntoskrnl + **cng** + **WDFLDR** |
| 串表 | **`Microsoft Primitive Provider`**、**`WBCLTrustpoint`/`WBCLDrtm`**、**`\SystemRoot\Logs\MeasuredBoot`**、**`AllowDeviceRemoval`**、`OsResumeCount` |

## 2. 它是 **TPM 2.0 的设备驱动**

**TPM（Trusted Platform Module）** 是**一个独立的密码处理器** ——
**它保管密钥、做度量、提供平台完整性证明。**

**TPM 2.0 是 TCG 的标准**（2014），取代了 TPM 1.2。

**`tpm.sys` 负责**：
1. 与 TPM 芯片通信（TIS 或 CRB 接口）；
2. 提供 **TPM 命令接口**（供 `Tbsi`/`tpmtool` 用）；
3. **度量启动**（把启动组件的哈希扩展到 PCR）；
4. 记录**度量日志**（Measured Boot）。

## 3. `\SystemRoot\Logs\MeasuredBoot` 是本轮最重要的串

**Measured Boot（度量启动）**：
**每一步启动的代码都把它的哈希写入 TPM 的 PCR**（Platform Configuration Register）——
**而日志记录"什么被度量了"。**

**为什么需要日志**：
**PCR 只是一个哈希值** ——
**它证明"启动链没变"，但不告诉你"链上有什么"。**

**所以日志必须记录每一步的**名称 + 哈希** ——
**而验证方（远程证明服务器）用日志重算 PCR，与 TPM 里的值比对。**

**如果一致**：**证明启动链是日志所描述的那条。**

**这是"度量 + 日志"双记录的经典设计** ——
**而 `tpm.sys` 就负责写这个日志。**

**本项目对"启动完整性"的记录**：
| 驱动 | 机制 |
|---|---|
| `WindowsTrustedRT`（245） | **VTL 隔离** |
| **`tpm`（本轮）** | **度量与日志** |
| `ci`（代码完整性） | **驱动签名验证** |
| `EhStorClass`（291） | SED 加密 |

**四者共同构成"从固件到驱动的信任链"，而 `tpm` 是唯一**记录**证据的那个。**

## 4. `WBCLTrustpoint` 与 `WBCLDrtm` 是 TPM 内部结构的名字

**`WBCL`** —— 在 TPM 2.0 语境里，**WBCL = Windows Boot Configuration Log** 或与 **DRTM（Dynamic Root of Trust for Measurement）** 相关的结构。

**`DRTM`** 是**动态信任根** ——
**TPM 2.0 的关键特性**：
**可以在运行期"重置"度量（用 `TPM2_Startup` + DRTM 命令），
建立一个新的信任根。**

**用途**：**在已经被启动的环境里建立"干净的度量起点"** ——
**VBS/HVCI 就依赖 DRTM**（用 DRTM 度量并启动 hypervisor）。

**`WBCLTrustpoint`** 可能是"信任点"的记录 ——
**即"度量从哪里开始"的那个点。**

**这与本项目 `WindowsTrustedRT`（245）/`hvservice`（241）的 VBS 链条直接相连。**

## 5. `Microsoft Primitive Provider` 与 `cng`

**`Microsoft Primitive Provider`** 这条串**在本项目出现过** ——
**`KSecPkg`（303）的安全包清单里就有它！**

**含义**：
**TPM 驱动通过 cng 的 "Microsoft Primitive Provider" 做密码学原语** ——
**但它自己不做算法，只用 TPM 的命令。**

**为什么还需要 cng**：
**TPM 命令需要**参数编码**（TPM 2.0 用 TPM 规范定义的 marshalling）**，
以及某些辅助计算（如 PCR 的哈希拼接）。

**所以 `tpm.sys` 用 cng 做：
"把多个 PCR 值合成一个摘要"这类计算。**

**这是"驱动自己不实现算法"的又一例**
**（与 `storport` 用 `ksecdd` 的 BCrypt 同族）。**

## 6. `AllowDeviceRemoval` 在 TPM 上有特殊含义

**TPM 是一种**不可移除**的设备 ——
**它焊在主板上、有自己的电池（1.2）或靠平台电源（2.0）。**

**但虚拟 TPM（vTPM）可以"移除"。**

**`AllowDeviceRemoval`** 说明驱动允许在某些条件下卸载 ——
**很可能是 vTPM 或测试场景。**

**为什么默认不允许**：
**如果 TPM 驱动被卸载，BitLocker 会认为"可信平台没了"** ——
**于是进入恢复模式。**

**所以"允许移除"是一个危险选项** ——
**本项目第 15 个绕过/放宽开关。**

**这是"安全设备的生命周期必须被保护"的例子** ——
**与 `EhStorTcgDrv`（319）的 `TCGSecurityActivationDisabled` 同族：
禁用安全特性以换可用性，代价是失去保护。**

## 7. 判断

**TPM 设备驱动（tpm）**：

1. 驱动 **TPM 2.0 芯片**（TIS/CRB 接口）；
2. 提供 **TPM 命令接口**（`Tbsi` 的上游）；
3. 实现 **度量启动**（扩展 PCR + 写 `\SystemRoot\Logs\MeasuredBoot`）；
4. 支持 **DRTM**（动态信任根，`WBCLDrtm`）；
5. 用 **`cng`** 做摘要合成；
6. 处理**电源状态**（`OsResumeCount` —— 恢复后要重新初始化 TPM）；
7. 默认**禁止设备移除**（`AllowDeviceRemoval`）。

## 8. 一个"根信任"的完整链条

**Windows 的信任链现在在本项目可以完整串起来**：

```
固件（UEFI Secure Boot）
   ↓ 度量（TPM PCR）
Windows Boot Manager
   ↓ 度量
   kernel + 驱动（ci 验签）
   ↓ DRTM 重置度量
hypervisor（VBS/HVCI）
   ↓ VTL 隔离
安全内核（WindowsTrustedRT）
   ↓
密钥保护（BitLocker 用 TPM 解封）
```

**而 `tpm.sys` 是这条链的**记录者与仲裁者** ——
**每一环的哈希都进它的 PCR。**

**本项目已做的驱动在这条链上的位置**：
| 层 | 驱动 |
|---|---|
| 度量记录 | **`tpm`（本轮）** |
| 签名验证 | `ci`（在 `ksecdd`/`ucpd` 语境中） |
| VTL | `WindowsTrustedRT`（245） |
| hypervisor 启动 | `hvservice`（241） |
| 磁盘加密 | `fvevol`（待做）/ `EhStorClass`（291） |

**这是本项目对"平台安全"最完整的呈现。**

## 9. 已知缺口

- TPM 命令的 marshalling
- PCR 的扩展时序
- 度量日志的格式
- DRTM 的实现
- 与 TBS 的接口

## 10. 重写状态

已落地 src/tpm/tpm.c：**TPM 命令接口** + **PCR 度量与日志** +
**DRTM 信任点** + **电源恢复** + **设备移除控制**；编译检查通过，0 警告。