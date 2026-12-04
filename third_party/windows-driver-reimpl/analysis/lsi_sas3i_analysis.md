# LSI_SAS2i.sys / LSI_SAS3i.sys 逆向分析记录

目标文件（两份）：
- C:\Windows\system32\drivers\LSI_SAS2i.sys（122 KB）
- C:\Windows\system32\drivers\LSI_SAS3i.sys（135 KB）

导入：**都只有 storport**（无 ntoskrnl 显式依赖）。

## 1. 两份驱动记录的是一次**公司改名**

| 项 | **`LSI_SAS2i`（本轮）** | **`LSI_SAS3i`（本轮）** |
|---|---|---|
| 厂商串 | **LSI Corporation** | **Avago Technologies** |
| 描述 | LSI SAS Gen2 Driver (StorPort) | **Avago** SAS Gen3 Driver (StorPort) |
| 版本 | 2.00.79.82 | 2.51.27.80 |
| 体量 | 122 KB | 135 KB |

**两者属于**同一条产品线**（SAS HBA 驱动），
**而厂商名从 LSI 变成 Avago。**

**这就是 **Avago 在 2014 年收购 LSI** 的痕迹** ——
**而 Avago 又在 2016 年收购 Broadcom 并沿用了 Broadcom 的名字。**

**所以这条产品线有**三个名字**：
**LSI Corporation → Avago Technologies → Broadcom。**

**而本项目现在有前两个** ——
**第三代（Broadcom）可能在更新的驱动里（如 `ItSas35i` 321）。**

**这是本项目"公司改名链"最完整的一例** ——
**比 `adp80xx`（376）的 Adaptec→PMC-Sierra 更长（两次收购、三个名字）。**

## 2. 两份驱动都有**两个版本资源块**

**注意串表里的两条版本**：
```
LSI_SAS2i-2.00.79.82 (NT4)     ← 厂商的
Windows (R) Win 7 DDK driver    ← DDK 的
10.0.10011.16384                ← DDK 的版本
```

**所以二进制里有**两个 `VS_VERSION_INFO`** ——
**一个是 LSI/Avago 的，一个是 **Win7 DDK 的残留**。**

**为什么会有两个**：
**因为用 Win7 DDK 构建时，链接器把 DDK 自带的资源也嵌入了** ——
**而厂商没有清理它。**

**这是本项目"版本资源重复"的第一例** ——
**而它是"构建环境的指纹"**：
**看到 `Windows (R) Win 7 DDK driver` + `10.0.10011.16384`，
就知道**这个驱动是用 Win7 DDK 编译的**。**

**而 DDK 版本 `10.0.10011.16384` 对应 **Windows 10 早期预览版（2015）** ——
**所以"Win7 DDK 名字 + 10.0 版本号"是**同一套 DDK 的**命名遗留**：
**资源里的字符串没改，而版本号跟了 OS。**

**这是"DDK 资源的滞后"** ——
**与 `VSTXRAID`（390）的版权年滞后同族。**

## 3. `(NT4)` 后缀是**遗留的目标平台标记**

**版本串 `LSI_SAS2i-2.00.79.82 (NT4)`** 里的 **`(NT4)`** ——
**`NT4` = Windows NT 4.0**（1996）。**

**而驱动是 2010 年代的** ——
**所以 `(NT4)` **不可能**是真的目标平台。**

**它更可能是**构建配置的名字**（如"NT4-style"的版本字符串格式）。**

**为什么会有**：
**因为 LSI 的构建脚本从 NT4 时代就有了，
而版本字符串的模板没改过。**

**这是"构建脚本比代码活得更久"** ——
**与 `PART3`（393）的构建分支、`NT.150223-1854`（376）的时间戳同族。**

**本项目"构建遗留"的记录**：
| 遗留 | 驱动 |
|---|---|
| **`(NT4)` 后缀** | **本轮** |
| `Win 7 DDK driver` | **本轮** |
| `PART3`/`PART_L3` | `amdsbs`（393）/`nvstor` |
| 内部时间戳 | `adp80xx`（376） |

**四类、四种遗留** ——
**而本轮一份文件里占了两种。**

## 4. 判断

**LSI/Avago SAS HBA 驱动（两份）**：

1. 都是 **StorPort 迷你端口**，驱动 LSI/Avago SAS HBA；
2. 支持 **SAS Gen2（6Gbps）** 与 **Gen3（12Gbps）**；
3. 都带**两个版本资源块**（厂商 + Win7 DDK 残留）；
4. 都有 **`(NT4)` 后缀**（遗留的模板）；
5. 厂商名从 **LSI Corporation** 变为 **Avago Technologies**；
6. 串数各 9–10 条（沉默的 StorPort 家族）；
7. `lsi_sas3i` 另有 `ScsiMiniPort` 串（迷你端口注册名）。

## 5. 一个"公司改名"的技术影响

**改名的实际影响**：
| 方面 | 影响 |
|---|---|
| **版本资源** | **厂商名变了** |
| **文件名** | **`LSI_SAS3i` 保留了 LSI**（尽管厂商是 Avago） |
| **INF** | 可能同时匹配两个名字 |
| **签名** | 证书变了 |

**注意文件名仍叫 `LSI_SAS3i`** ——
**所以"文件名是历史，厂商串是现实"。**

**这与 `iaStorV`（370）的"文件名保留 MSM 时代的词干"同族** ——
**而 `lsi_sas3i` 更极端：连厂商都换了而文件名没换。**

**这是"文件名是最稳定的标识"** ——
**因为改文件名会破坏 INF 与配置。**

**而厂商名可以改（只影响显示）** ——
**所以"改名换的是标记，不是身份"。**

## 6. 一个"三代厂商名"的完整链条

**LSI → Avago → Broadcom 的时间线**：
| 年 | 事件 | 名字 |
|---|---|---|
| 1980s-2014 | LSI Logic / LSI Corporation | **LSI** |
| **2014** | **Avago 收购 LSI** | **Avago** |
| 2016 | Avago 收购 Broadcom 并改名 | **Broadcom** |

**而本项目的驱动分布**：
| 名字 | 驱动 |
|---|---|
| **LSI** | **`LSI_SAS2i`（本轮）**/`megasr`（372）/`lsi_sas`/`lsi_sss` |
| **Avago** | **`LSI_SAS3i`（本轮）** |
| **Broadcom** | `ItSas35i`（321）？ |

**所以三代的样本都在本项目** ——
**而 `ItSas35i` 很可能就是改名后的那一代。**

**这是"同一产品线的三个时代"** ——
**而它们的差异只在版本资源与固件接口。**

## 7. 已知缺口

- SAS Gen2/Gen3 的寄存器集
- 扩展器拓扑
- 与 storport 的 SRB 接口
- 固件的下载协议
- 两个版本资源块的完整内容

## 8. 重写状态

已落地 src/lsi_sas2i/lsi_sas2i.c 与 src/lsi_sas3i/lsi_sas3i.c：
**StorPort 迷你端口** + **SAS 拓扑** + **双版本资源说明** + 固件接口；编译检查通过，0 警告。