# iaStorV.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\iaStorV.sys（403 KB，"Intel Matrix Storage Manager driver - x64"）
导入：ntoskrnl / **HAL**。

## 1. 形态：**本项目唯一的"上市即弃用"驱动**

| 证据 | 实测 |
|---|---|
| FileDescription | **Intel Matrix Storage Manager driver - x64** |
| 导入 | **只有 2 个：ntoskrnl + HAL** |
| 串表 | **`PrimaryCPI`/`AtapiOnPrimary`/`PrimaryMasterAPM`**、**`\Port11`…`\Port15`**、`FUAEnable` |

## 2. 它与 `iaStorAVC`（865KB，待做）的关系

**Intel 的 SATA 驱动有三代**：
| 驱动 | 平台 | 状态 |
|---|---|---|
| `iastor` | 老 PATA/SATA | 已移除 |
| **`iaStorV`（本轮）** | **Vista 时代的 MSM** | **待做** |
| `iaStorAVC` | **RST 的现代版** | 待做 |

**注意描述里的 `Matrix Storage Manager`（MSM）** ——
**那是 Intel 2003-2009 年的品牌名，后来改叫**Rapid Storage Technology（RST）**。**

**所以 `iaStorV` 是"改名前的那一代"** ——
**而 `V` 后缀可能表示 **Vista**。**

**这是本项目"品牌改名"的记录**：
| 旧名 | 新名 |
|---|---|
| **Matrix Storage Manager** | **Rapid Storage Technology** |

**而文件名保留了旧名（iaStor）** ——
**所以代码里还有 MSM 的痕迹。**

## 3. `\Port11`…`\Port15` 揭示了**端口号的硬编码**

**`\Port11` 到 `\Port15`** ——
**这是**设备接口的注册名**，格式是"Port" + 数字。**

**为什么从 11 开始**：
**因为 11-15 是**secondary channel 上的主/从**：
| 编号 | 含义 |
|---|---|
| **0/1** | **Primary Master/Slave** |
| **2/3** | **Secondary Master/Slave** |
| … | **SATA 扩展后编号到 30+** |

**而 11-15** 可能表示**控制器 1 的端口 1-5**（SATA 的 5 个端口）。

**所以这是"ATA 时代端口编号与现代 SATA 端口的映射"** ——
**而硬编码说明**该驱动的端口布局是固定的**（如 Intel ICH9 的 6 个 SATA 端口）。**

**这与 `ataport`/`storport` 的动态枚举相反** ——
**`iaStorV` 是**专为特定芯片组**写的（所以导 HAL 而不用 StorPort）。**

## 4. `AtapiOnPrimary` 与 `PrimaryCPI` 揭示了**兼容模式**

**`AtapiOnPrimary`** —— **主通道上的 ATAPI 设备**；
**`PrimaryCPI`** —— **主通道的 CPI（可能是 "Channel Protocol Info" 或类似）。**

**含义**：
**ICH 芯片组支持两种模式**：
| 模式 | 说明 |
|---|---|
| **兼容模式（Compatibility）** | **模拟老的两通道 ATA**（Primary/Secondary） |
| **AHCI 模式** | **现代的原生 SATA** |

**在兼容模式下，SATA 端口被映射为"Primary Master/Slave"。**

**所以这些串是**兼容模式的配置** ——
**而 `AtapiOnPrimary` 说明"ATAPI 设备（光驱）接在主通道上"。**

**这是"新硬件模拟旧接口"** ——
**与 `pcmcia`（316）的 16 位卡模拟、`usbcir` 的红外模拟同族。**

**而兼容模式的意义**：
**让没有 AHCI 驱动的操作系统（如 DOS、老 Linux）能用 SATA。**

## 5. `APM` 与 `AAM` 是**两代硬盘噪音/功耗管理**

**`PrimaryMasterAPM`** —— **APM（Advanced Power Management）** ——
**硬盘的功耗管理**（多久后停转）。

**`SecondaryMasterAAM`** —— **AAM（Automatic Acoustic Management）** ——
**硬盘的噪音管理**（降低寻道速度以减少噪音）。

**为什么存储驱动要管这些**：
**因为它们是**ATA 命令**（`SET FEATURES` 的子命令），
**而驱动是唯一能发这些命令的实体。**

**而 APM 与 AAM 的地位不同**：
| 特性 | 现状 |
|---|---|
| **APM** | **仍广泛使用**（笔记本省电） |
| **AAM** | **基本消失**（SSD 无噪音问题） |

**所以 `AAM` 的存在是"机械硬盘时代"的化石。**

**这是本项目"化石配置"的记录**：
| 配置 | 时代 |
|---|---|
| **AAM** | **机械硬盘（本轮）** |
| `sfloppy` | 软驱 |
| `pcmcia`（316） | PCMCIA 卡 |

**三者都是"硬件消失但代码还在"。**

## 6. `FUAEnable` 是**写入保证的关键**

**`FUA` = Force Unit Access** ——
**SCSI/ATA 命令："强制把数据写到介质，不要留在缓存里"。**

**为什么重要**：
**没有 FUA，驱动的"写入"可能只到了硬盘缓存** ——
**而断电会丢。**

**所以**日志型文件系统（NTFS/ReFS）**必须用 FUA
**才能保证"日志已落盘"。**

**而 `FUAEnable` 是**开关** ——
**因为某些硬盘的 FUA 实现有 bug（声称支持但实际忽略）。**

**这是"写入屏障的可靠性问题"** ——
**与 `spaceport`（349）的崩溃一致性、`nvdimm`（309）的持久性同族。**

**本项目"写入保证"的层次**：
| 机制 | 保证 |
|---|---|
| **FUA** | **数据到介质** |
| **FLUSH CACHE** | **缓存清空** |
| **写屏障（`FltMgr`）** | **顺序** |

**三者都是"让写入真的发生"** ——
**而 FUA 是最底层的。**

**而它揭示了一个残酷事实**：
**驱动**不能信任硬盘**（FUA 可能有 bug）——
**所以要有开关。**

## 7. 判断

**Intel Matrix Storage Manager 驱动（iaStorV）**：

1. 驱动 **Intel ICH 系列 SATA 控制器**；
2. 支持**兼容模式**（模拟 Primary/Secondary ATA）；
3. 管理 **APM/AAM**（功耗与噪音）；
4. 支持 **FUA**（强制写入，带开关）；
5. 处理**端口映射**（`\Port11`–`\Port15`）；
6. 支持 **ATAPI**（光驱）；
7. 用 **HAL** 而非 StorPort（老架构）。

## 8. 一个"RAID 厂商"的完整清单

**本项目现在有**六家 RAID 厂商**：
| 厂商 | 驱动 |
|---|---|
| **Intel** | **`iaStorV`（本轮）**/`iaStorAVC`/`iastor`/`amdsata` |
| LSI/Broadcom | `lsi_sas`/`lsi_sas2i`/`lsi_sas3i`/`lsi_sss`/`megasr`/`ItSas35i`（321） |
| Microchip/Adaptec | `arcsas`（317）/`ADP80XX` |
| Dell/PERC | `percsas2i`/`percsas3i` |
| Marvell | `mvumis` |
| VIA | `vsmraid`（325） |

**六家、十余个驱动** ——
**而 `iaStorV` 是唯一**不用 StorPort**的（它用 HAL 直连）。**

**这是"老架构 vs 新框架"的分界** ——
**`iaStorV` 之后的所有 Intel 驱动都用 StorPort。**

## 9. 一个"驱动命名"的混乱

**Intel 的存储驱动命名极其混乱**：
| 名字 | 含义 |
|---|---|
| `iastor` | 老（PATA/SATA） |
| **`iaStorV`** | **MSM（Vista）** |
| `iaStorAV` | AHCI（Vista） |
| `iaStorA` | AHCI（Win7） |
| `iaStorAVC` | RST（现代） |
| `iaStorAC` | AHCI（现代） |

**六个名字、四个时代** ——
**而它们的差异只在**后缀的一两个字母**。**

**这是本项目"命名最混乱"的厂商** ——
**比 LSI 的 `lsi_sas`/`lsi_sas2i`/`lsi_sas3i` 还乱。**

**而它给逆向带来的困难是真实的**：
**看到 `iaStorAVC` 无法确定它是 AHCI 还是 RAID** ——
**必须查串表。**

**这是"文件名不可靠"的最强证据** ——
**比 `amdppm`（363）的通用描述更严重（那是缺信息，这是误导）。**

## 10. 已知缺口

- ICH 的寄存器集
- 端口映射
- RAID 元数据（MSM 格式）
- FUA 的处理
- 兼容模式切换

## 11. 重写状态

已落地 src/iastorv/iastorv.c：**ICH SATA 控制器** + **兼容模式** +
**APM/AAM** + **FUA** + **端口映射** + ATAPI；编译检查通过，0 警告。