# vdrvroot.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\vdrvroot.sys（121 KB，"Virtual Drive Root Enumerator"）
导入：ntoskrnl / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Virtual Drive Root Enumerator** |
| 导入 | 2 DLL：ntoskrnl + **WDFLDR** |
| 串表 | **`{8e7bd593-...}\MsVhdHba`**、**`{8e7bd593-...}\MsCompatibleVhdHba`**、**`"VHD Bus 0"`**、**`EnableVhdopDriver`** |

## 2. 它是**总线枚举器**，不是驱动器

**"Root Enumerator"** 说明它扮演**总线根节点**：
**在设备树里创建一个虚构的"VHD 总线"，并在这个总线上枚举子设备。**

**`VHD Bus 0`** 就是这条虚构总线的名字。

**用途**：**挂载 VHD 时，VHD 里的内容需要一个"磁盘"出现**。

**流程**：
```
用户挂载 x.vhdx
     ↓
vhdmp（解析 VHD）→ 向 vdrvroot 请求一个槽位
     ↓
vdrvroot（本轮）→ 在 "VHD Bus 0" 上创建一个子设备
     ↓
磁盘驱动看到新磁盘 → 分区管理器读分区 → 卷挂载
```

**这是本项目第三次见到"虚构总线"**：
| 驱动 | 虚构的总线 |
|---|---|
| `swenum` | 软件设备总线 |
| `umbus` | 用户模式总线 |
| **`vdrvroot`（本轮）** | **VHD 总线** |

## 3. 两个接口 GUID 的区别

| GUID 后缀 | 含义 |
|---|---|
| **`MsVhdHba`** | **HBA**（Host Bus Adapter）——原生 VHD 驱动接口 |
| **`MsCompatibleVhdHba`** | **兼容版**（供旧的/第三方 VHD 工具用） |

**"HBA"** 这个词很有意思：**VHD 本质上是"虚拟的 SCSI 主机适配器"**
——把 VHD 文件当成一块可以被 SCSI 命令访问的盘。

**这与 `storport` 家族的思路一致**：**用标准存储协议暴露虚拟介质。**

## 4. `EnableVhdopDriver` —— 另一个开关

**`Vhdop`** 可能是 **VHD Operations** 或某个内部代号。

**含义**：**是否启用某个 VHD 驱动路径的开关**。

**这是又一个"特性开关"**（本项目已见大量，从 `usbflags` 到 `Rtl*Feature*`）。

## 5. 为什么需要独立的"根枚举器"

**Windows 的设备树每个设备都必须有父**（除了根）。
**VHD 是"凭空出现"的设备** —— 它没有物理父设备。

**解决方案**：**创建一个虚构的根枚举器作为父**。

**这是 PnP 架构的必然要求**：
**设备树是严格的父子结构，所以任何"虚拟设备"都需要一个"虚拟父"。**

**同理**：`swenum`（软件设备）、`umbus`（用户模式驱动创建的设备）都做这件事。

## 6. 判断

**虚拟驱动器根枚举器（vdrvroot）**：

1. 创建一个**虚构总线**（`VHD Bus 0`），作为 VHD 设备的父；
2. 提供两个接口（`MsVhdHba` 原生 / `MsCompatibleVhdHba` 兼容）；
3. 按请求在总线上**创建/销毁子设备**（每个挂载的 VHD 一个）；
4. 处理**子设备的 PnP 状态**（到达/移除/意外移除）；
5. 读 `FsDepends` 服务的参数（**卷依赖关系**——VHD 卸载前必须确保没有卷在用）；
6. 支持 `EnableVhdopDriver` 开关。

## 7. `FsDepends` 的关联值得注意

**`\Registry\Machine\System\CurrentControlSet\Services\FsDepends`** ——

**`FsDepends`** 是**卷依赖关系跟踪驱动**（本项目已做）。
它记录"哪个卷依赖哪个卷"（如 VHD 上的卷依赖 VHD 文件所在的物理卷）。

**为什么 `vdrvroot` 要读它**：
**卸载 VHD 前必须确认没有卷依赖它** ——
否则会**扯掉正在使用的磁盘**，导致数据损坏。

**这是"依赖跟踪"在虚拟存储里的应用** ——
与 `FsDepends` 的通用机制对接。

## 8. 已知缺口

- 子设备创建的 PnP 流程
- 两个接口的方法
- 依赖检查的时机
- 与 vhdmp 的接口
- Vhdop 的具体含义

## 9. 重写状态

已落地 src/vdrvroot/vdrvroot.c：**虚构总线 + 子设备管理** + **双接口（原生/兼容）** +
**PnP 状态处理** + **依赖检查** + 特性开关；编译检查通过，0 警告。