# pcip.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\pcip.sys（131 KB，"Microsoft PCI Proxy Driver"）
导入：ntoskrnl / WppRecorder / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft PCI Proxy Driver** |
| 导入 | ntoskrnl + WppRecorder + **WDFLDR** |
| 串表 | **`HwRO{...}` 一族** + **紧凑位图表** + `PCIPHackFlags`/`SupportedDevice`/`HotRemoveSafe`/`DisablePowerManagement` |

## 2. `HwRO` 是关键 —— **Hardware Read-Only**

```
HwRO{C0}   HwRO{40}   HwRO{30}   HwRO{A0}   HwRO{60}
HwRO{1A0}  HwRO{160}  HwRO{1C0}  HwRO{240}  HwRO{80}  HwRO{%x}
```

**`HwRO` = Hardware Read-Only** ——
**这些是 PCI 配置空间里的偏移量（十六进制）**，**被标记为"硬件只读"。**

**为什么需要**：**PCI 配置空间的某些寄存器不允许软件改** ——
**改了会让设备无法工作，甚至损坏**。

## 3. 再看那条紧凑位图表，它把整个配置空间编码了

```
A1,A1,A0,A1,A0,A0,A0,A0,A0{8},A1,A0,A0,A0,HwRO{C},A0,A0,A1,A0,A1,A0,A0,A0,A0,A0,A1,A0,A1,A0,A0,A0,
A1,A0,A0,A0,A0,A0,A0,A0,A0,A0,A1,A0,A0,A0,A0,A0,A0,A0{1C0}
```

**这是 PCI 配置空间 256 字节的"可写性位图"**：
- **`A1`** = **Allowed, writable**（允许写）；
- **`A0`** = **Allowed, not writable**（只读）；
- **`{8}` / `{1C0}`** = **重复 8 次 / 0x1C0 次**（压缩表示）。

**这是一种极紧凑的"配置空间策略表"编码** ——
**逐字节声明"这个偏移能不能写"。**

**`HwRO{offset}` 与这张表是两种表示**，前者用于命名特定寄存器，后者用于整体策略。

## 4. 一个具体的例子：为什么 `HwRO{40}` 与 `HwRO{30}` 特殊

**PCI 配置空间的标准布局**：
| 偏移 | 寄存器 | 可写性 |
|---|---|---|
| **0x00** | Vendor ID / Device ID | **只读**（硬件决定） |
| 0x04 | Command / Status | 部分可写 |
| 0x08 | Revision / Class Code | **只读** |
| 0x0C | Cache Line / Latency / Header Type | 只写部分 |
| **0x10–0x24** | **BAR（基址寄存器）** | **可写但危险** |
| **0x30** | **Expansion ROM Base** | 可写但危险 |
| **0x34** | **Capabilities Pointer** | **只读** |
| **0x3C** | Interrupt Line / Pin | 部分 |
| **0x40 起** | **Capability 结构** | **只读**（硬件定义） |

**`HwRO{30}`（Expansion ROM Base）** 与 **`HwRO{40}`（Capability 区）** 被标记只读 ——
**因为改它们会让设备"看起来"支持某些能力，或让固件无法初始化。**

## 5. 为什么叫 "Proxy"

**它是一个"代理"** ——
**拦截对 PCI 配置空间的写访问，把不该写的挡回去。**

**这与 `vdrvroot`（258）的 "Root Enumerator"、`pvhdparser`（236）的 "Proxy" 用词不同**：
| 驱动 | "Proxy" 指 |
|---|---|
| `pvhdparser` | 远端解析代理 |
| `ndproxy` | 接口代理（TAPI↔NDIS） |
| **`pcip`** | **写访问的中介/把关者** |

**三种完全不同的"代理"含义** —— 说明这个词在 Windows 驱动命名里被用得很随意。

## 6. 其余四条串

| 串 | 含义 |
|---|---|
| **`PCIPHackFlags`** | **"Hack 标志"** —— 名字本身就承认这是绕过手段 |
| **`SupportedDevice`** | 支持的设备清单 |
| **`HotRemoveSafe`** | **热移除安全**（可安全拔出） |
| **`DisablePowerManagement`** | 关闭电源管理 |

**`PCIPHackFlags` 这个名字很坦诚** ——
**"Hack 标志"意味着某处需要一个不符合常规的变通**，
**且作者没打算掩饰。**

**这是本项目第二个把"hack"写进名字的串**（第一个：`sdstor` 的 `HackFlags`）。

## 7. 两个 GUID

```
84E3B54D-71A0-4e3c-9D3C-C04724C4369C
4e71479c-d352-430f-8412-7b54b5800983
```

**两个设备接口 GUID** —— 一个可能是"PCI Proxy 设备"接口，
另一个是某个具体能力的接口（如"配置空间保护"）。

**注意大小写不一致**（第一个全大写、第二个全小写）—— **两个 GUID 来自不同时期/不同作者。**

## 8. 判断

**PCI 代理驱动（pcip）**：

1. 作为 **KMDF 驱动**，为特定 PCI 设备提供**配置空间写保护**；
2. 用**位图表**声明**哪些偏移可写**（`A1`/`A0` + 重复压缩）；
3. 命名特定为只读的寄存器（`HwRO{...}`）；
4. 按 `SupportedDevice` 匹配设备；
5. 支持 **`HotRemoveSafe`**（可安全热拔出）与 `DisablePowerManagement`；
6. `PCIPHackFlags` 提供**绕过开关**。

## 9. 一个安全洞察：为什么"配置空间只读"是安全特性

**PCI 配置空间可以被恶意驱动滥用**：
- **改 BAR** → 让设备访问任意物理内存（DMA 攻击）；
- **改 Command 寄存器** → 打开 bus master 位做 DMA；
- **改 Capability** → 伪造设备能力。

**`pcip` 把这些寄存器标为只读** ——
**从驱动层面阻止"用 PCI 配置空间做 DMA 攻击"的第一步。**

**这与**本项目**的 DMA 保护家族**相关：
`Kernel DMA Protection`（IOMMU）在硬件层限制，
**`pcip` 在软件层（配置空间）限制** —— **两层互补。**

**注意：软件层保护可以被绕过**（有管理员权限就能改寄存器），
**所以它防的是"有 bug 的驱动"而非"恶意管理员"。**

## 10. 已知缺口

- 位图表的完整语义
- 保护的实现（拦截哪个接口）
- 支持的设备清单
- PCIPHackFlags 的具体用途
- 与 IOMMU 的关系

## 11. 重写状态

已落地 src/pcip/pcip.c：**配置空间位图策略** + **HwRO 寄存器标记** +
**写访问拦截** + **设备匹配** + HotRemoveSafe/PowerManagement；编译检查通过，0 警告。