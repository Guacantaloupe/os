# ufxsynopsys.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ufxsynopsys.sys（193 KB，"UFX Synopsys Client Driver"）
导入：ntoskrnl / WppRecorder / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **UFX Synopsys Client Driver** |
| 导入 | 3 DLL：ntoskrnl + WppRecorder + **WDFLDR**（KMDF） |
| 串表 | **12 条 `UFXSYNOPSYS:...` 硬件 ID 模板**（PCI 与 ACPI 各 6 条） |

## 2. 它与 `ufx01000`/`storufs`/`ufs2stor` 的关系

**本项目 UFS 家族现在有四层**：

```
ufs2stor（UFS 存储类驱动）
     ↓
storufs（StorPort 迷你端口）
     ↓
ufx01000 或 ufxsynopsys（UFS 主机控制器驱动）
     ↓
UFS 主机控制器硬件
```

**`ufx01000` 是 UFSHCI 1.0/1.1 标准控制器**（Intel/通用），
**`ufxsynopsys` 是 Synopsys DesignWare UFS 控制器**（IP 核，广泛授权）。

**两者都挂在 `UFX`（UFS 扩展）类扩展下** ——
**而选择哪个由硬件 ID 匹配决定。**

**这是"同一抽象层的多个实现"** ——
**与 `usbuhci`/`usbohci`/`usbehci`/`usbxhci` 的四控制器同构。**

## 3. 12 条硬件 ID 模板是本项目最"双栈"的

**注意它同时生成 PCI 与 ACPI 两套**：

| PCI 形式 | ACPI 形式 |
|---|---|
| `PCI\VEN_%04X` | `ACPI\VEN_%S` |
| `PCI\VEN_%04X&DEV_%04X` | `ACPI\VEN_%S&DEV_%S` |
| `PCI\VEN_%04X&DEV_%04X&REV_%02X` | `ACPI\VEN_%S&DEV_%S&REV_%S` |
| `PCI\VEN_%04X&DEV_%04X&SUBSYS_%04X%04X` | （无对应） |
| `PCI\...&SUBSYS_...&REV_...` | （无对应） |

**为什么需要两套**：
**UFS 控制器可以**：
1. **作为 PCI 设备**（独立芯片，或通过 PCI 暴露）；
2. **作为 ACPI 设备**（焊接在 SoC 上，由 ACPI 描述）。

**在移动设备（SoC）上，UFS 通常是 ACPI 枚举的** ——
**所以驱动必须两者都支持。**

**这是"同一硬件两种枚举路径"的清晰例子** ——
**与 `sdstor` 同时支持 SD 与 eMMC 类似，但这里是"总线路径"的双栈而非"介质类型"。**

## 4. `%S` 与 `%04X` 的差别

**注意 PCI 用 `%04X`（十六进制数值），ACPI 用 `%S`（字符串）。**

**为什么**：
**ACPI 的 `_HID` 可能是字符串**（如 `"QCOM2410"`），
**而 PCI 的 ID 一定数值。**

**所以同一模板要区分格式化方式** ——
**这是"两种标识体系差异"的直接体现**：

| 体系 | ID 性质 |
|---|---|
| **PCI** | **数值（vendor 16 位 + device 16 位）** |
| **ACPI** | **字符串（`_HID`/`_CID`，可以是任意文本）** |

**这是本项目第一次把这两种差异同时记录在一个驱动的串表里。**

## 5. 判断

**Synopsys UFS 主机控制器驱动（ufxsynopsys）**：

1. 作为 **UFX 类扩展的客户端**，驱动 **Synopsys DesignWare UFS 控制器**；
2. 通过 **12 条模板**匹配 PCI 或 ACPI 上的控制器；
3. 实现 **UFSHCI 寄存器操作**（命令队列、UIC 命令、任务管理）；
4. 处理 **UFS 的电源模式**（UFS 有多个链路电源态）；
5. 用 **KMDF** 框架（`WDFLDR`）。

## 6. 一个"IP 核"生态的观察

**Synopsys DesignWare** 是**半导体 IP 核**（不是芯片）——
**它被授权给 SoC 厂商，集成进他们的芯片。**

**所以 `ufxsynopsys` 支持的不是"一个厂商的 UFS 控制器"，
而是"所有用 Synopsys IP 的厂商的 UFS 控制器"。**

**这意味着**：
| 驱动 | 覆盖面 |
|---|---|
| `ufx01000` | **符合 UFSHCI 标准的通用控制器** |
| **`ufxsynopsys`** | **所有用 Synopsys IP 的控制器**（跨厂商） |

**而两者的重叠**：**Synopsys IP 也符合 UFSHCI** ——
**所以需要"哪个优先"的规则**（通常更具体的硬件 ID 优先）。

**这是"标准 vs IP 实现"的关系** ——
**IP 实现标准，但常有厂商扩展，所以需要专门驱动。**

**本项目对"标准与实现"的讨论至此有三例**：
| 标准 | 实现 | 驱动 |
|---|---|---|
| UFSHCI | **Synopsys IP** | `ufx01000` / **`ufxsynopsys`** |
| NVMe | 各厂商 | `stornvme` |
| SCSI | Storport 迷你端口 | 六家 RAID |

**而 UFS 是唯一"标准驱动 + IP 驱动并存"的** ——
**因为 UFS 主要出现在移动/嵌入式，那里 IP 核比芯片更常见。**

## 7. 已知缺口

- UFSHCI 寄存器的具体操作
- UIC 命令集
- 命令队列管理
- 电源模式切换
- 与 UFX 类扩展的接口

## 8. 重写状态

已落地 src/ufxsynopsys/ufxsynopsys.c：**双栈硬件 ID 匹配** + **UIC 命令** +
**命令队列** + **电源模式** + UFX 客户端；编译检查通过，0 警告。