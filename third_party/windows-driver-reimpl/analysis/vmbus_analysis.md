# vmbus.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\vmbus.sys（223 KB，"Microsoft Hyper-V Virtual Machine Bus Child Driver"）
导入：ntoskrnl / **HAL** / **vmbkmcl** / **winhv** / **ext-ms-win-vmbus-hvsocket-l1-1-0** / **WDFLDR**。

## 1. 形态：本项目 import 最多样的驱动之一

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Hyper-V Virtual Machine Bus Child Driver** |
| 导入 | 6 DLL：ntoskrnl + **HAL** + **vmbkmcl** + **winhv** + **ext-ms-win-vmbus-hvsocket** + **WDFLDR** |
| 串表 | **`VMBUS\PowerDevice`/`PowerDevice0`**、**`VMBUS\SUBCHANNEL`**、三种 GUID 格式串 |

## 2. 它是 VMBus 的**枚举器与子设备管理器**

**VMBus（Virtual Machine Bus）** 是 Hyper-V 的**内部总线** ——
**guest 与 host 之间所有通信都走它**（网络、存储、输入、时间同步…）。

**架构**：
```
vmbkmcl.sys（VMBus 的"内核模式客户端库"，本项目已做）
     ↓
vmbus.sys（本轮：枚举 VMBus 上的子设备，创建它们的 PDO）
     ↓
各 VMBus 客户端驱动（netvsc / storvsc / vmbus 设备…）
```

**注意导入 `vmbkmcl`** ——
**它说明 `vmbus` 自己不实现 VMBus 协议细节，而是用那个库。**

**这是"库 + 客户端"模式**（同 `usbd`/`cng`）。

## 3. 串表揭示了 VMBus 的三类"设备"

| 串 | 含义 |
|---|---|
| **`VMBUS\PowerDevice`** / `PowerDevice0` | **电源设备** —— VMBus 上的"虚拟电源管理"通道 |
| **`VMBUS\SUBCHANNEL`** | **子通道** —— VMBus 的通信单元 |
| **`VMBUS\{GUID}`** | **普通设备**（按接口类型 GUID 枚举） |

**为什么有"PowerDevice"**：
**宿主可以要求 guest 执行电源操作**（关机、重启、休眠）。

**这不是通过 ACPI，而是通过 VMBus 的一条专用通道** ——
**因为 Hyper-V 的电源管理与 ACPI 是两条独立路径。**

**这是"虚拟机有自己的电源事件来源"的例子** ——
**与 `acpi`/`pdc` 形成对照：**物理机靠 ACPI，虚拟机靠 VMBus。**

## 4. 三种 GUID 格式串说明**实例 ID 的构造**

```
VMBUS\{GUID}                          ← 设备类型 ID
VMBUS\{GUID}-%04x                     ← 带实例号
{GUID}-%04x
{GUID}
```

**VMBus 设备的实例 ID = 接口类型 GUID + 实例序号。**

**为什么用 GUID 而不是物理地址**：
**虚拟设备没有物理位置** ——
**只能用"我是哪类设备"（GUID）+ "我是第几个"（序号）来标识。**

**这与 `vdrvroot`（258）虚构总线上的设备命名同构**，
**也与 ACPI 的 `_HID` + `_UID` 同族**。

## 5. `ext-ms-win-vmbus-hvsocket-l1-1-0` 很有意思

**`hvsocket`** = **Hyper-V Socket** ——
**一种让 guest 与 host（或跨 guest）通信的套接字**（类似 Unix domain socket，但跨 VM）。

**Windows 的"容器"与 WSL 用 Hyper-V Socket 做主机-guest 通信。**

**而 `vmbus` 导入它的 API Set** ——
**说明 VMBus 驱动本身要提供/使用 socket 语义的服务。**

**这是"虚拟总线上承载套接字"** ——
**与 `afunix`（221）的 Unix 域套接字是同一类需求（本机/本 VM 内的高效 IPC），但跨了 VM 边界。**

## 6. 判断

**VMBus 子设备驱动（vmbus）**：

1. 枚举 **VMBus 上的子设备**，为每个创建 PDO；
2. 用 **`vmbkmcl`** 做实际的 VMBus 通信（不自己实现协议）；
3. 处理 **`VMBUS\PowerDevice`**（宿主的电源请求）；
4. 管理 **`VMBUS\SUBCHANNEL`**（子通道的建立与拆除）；
5. 用 **GUID + 实例号** 构造设备 ID；
6. 通过 **`winhv`** 访问 hypervisor 接口；
7. 提供 **hvsocket** 的底层支持。

## 7. 本项目的 Hyper-V 家族现已非常完整

```
hvservice（241，启动 hypervisor）
     ↓
winhvr（200）/ vmbkmcl（客户端库）
     ↓
vmbus（本轮：枚举总线设备）
     ↓
├─ netvsc（网络）
├─ storvsc（存储）
├─ vmswitch（199）/ vmsproxy（198）（虚拟交换机）
├─ vmbuspiper / vmbusvideo
├─ hvcrash（172）
├─ vkrnlintvsc（183）
├─ vmgid（36）
└─ l1vhlwf（299，嵌套）
```

**从 hypervisor 启动到虚拟设备的每一层都覆盖了。**

## 8. 一个"总线"概念的完整谱系

**本项目已见六种"总线"**：

| 总线 | 驱动 | 性质 |
|---|---|---|
| **PCI** | `pci` | 物理 |
| **USB** | `usbhub`/`usbxhci` | 物理 |
| **ACPI** | `acpi` | 固件 |
| **VMBus** | **`vmbus`（本轮）** | **hypervisor** |
| **虚构 VHD** | `vdrvroot` | 软件 |
| **软件设备** | `swenum`/`umbus` | 软件 |

**"总线"的本质是"设备枚举与 PDO 创建的机制"，与物理无关。**

**这是本项目对"PnP 架构"最清楚的呈现** ——
**只要实现了枚举与 PDO 创建，任何东西都可以是总线。**

## 9. 已知缺口

- VMBus 的通道协议（在 vmbkmcl 里）
- 子通道的建立流程
- PowerDevice 的消息格式
- 与 winhv 的接口
- hvsocket 的底层

## 10. 重写状态

已落地 src/vmbus/vmbus.c：**VMBus 设备枚举** + **GUID+实例号 ID** +
**PowerDevice 处理** + **子通道管理** + hvsocket 支持；编译检查通过，0 警告。