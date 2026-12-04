# vpci.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\vpci.sys`（**"Virtual PCI Bus"**）
`.text` 尺寸未取到（objdump 对该 PE 的节表读取失败，属工具限制，已如实记录）。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Virtual PCI Bus"** |
| 导入 DLL | ntoskrnl / HAL / **winhv.sys** / **vmbkmcl.sys** / WDFLDR / WppRecorder |
| 串表 | `\Device\VPCIVSC`、`\DosDevices\Global\VPCIVSC`、**`\Callback\PowerState`**、**`Interrupt Management\MessageSignaledInterruptProperties\Range`**、**`Interrupt Management\Affinity Policy`**、GUID `e5b3b5ac-9725-4f78-963f-03dfb1d828c7` |

## 2. 串表 → 机制（信息量极大）

| 串 | 含义 |
|---|---|
| **`Interrupt Management\MessageSignaledInterruptProperties\Range`** | **MSI 中断范围**（设备注册表键下的标准 MSI 配置）——虚拟 PCI 总线要给虚拟设备**分配 MSI 中断** |
| **`Interrupt Management\Affinity Policy`** | MSI 的**处理器亲和性策略** |
| `\Callback\PowerState` | 通过**电源状态回调对象**订阅系统电源变化 |
| `\DosDevices\Global\VPCIVSC` | **全局**（跨会话）设备链接——所有会话可见 |
| GUID `e5b3b5ac-...` | 设备接口/提供方标识 |

## 3. 判断

**虚拟 PCI 总线驱动**（Hyper-V 的 VPCI，给虚拟机暴露合成 PCI 设备）：

1. 通过 **`winhv.sys`**（hypervisor 原语）与 **`vmbkmcl.sys`**（VMBus 通道）与宿主通信；
2. 在虚拟机内**枚举虚拟 PCI 设备**（配 BDF：总线/设备/功能）；
3. 为每个虚拟设备**分配 MSI 中断**——这正是 `MessageSignaledInterruptProperties\Range` 与 `Affinity Policy` 的用途：
   写注册表键告诉 PnP 栈"这个设备支持哪些 MSI、绑哪些 CPU"；
4. 用 `\Callback\PowerState` 订阅系统电源状态（休眠时保存虚拟设备状态）；
5. `\DosDevices\Global\VPCIVSC` 让所有会话都能访问这个控制设备。

## 4. 已知缺口

- 虚拟 PCI 配置空间的读写路径（ECAM/MMIO 映射）
- MSI 范围的具体分配算法
- 与 `vmbus` 的 offer 协议对接
- `.text` 尺寸（工具未取到）
- 设备接口 GUID `e5b3b5ac-...` 的用途

## 5. 重写状态

已落地 `src/vpci/vpci.c`：虚拟 PCI 总线 FDO + 全局 DOS 链接 + **MSI 范围与亲和性策略写入** +
电源状态回调订阅 + winhv/vmbkmcl 通道桩；编译检查通过，0 警告。
## 第 122 轮补录：额外串与一次**导入表冲突**

代理报告给出了更多串，与我自己读到的完全一致并有所扩展：

```
IoNotRequired
%wZ\VEN_%04X&DEV_%04X&SUBSYS_%08X&REV_%02X     ← 虚拟设备的 PCI 硬件 ID 模板
%wZ\CC_%02X%02X%02X&DT_%01X                    ← 兼容 ID 模板
PCIP\Generic
Virtual PCI Bus Slot %u Serial %u               ← 槽位/序列号
VMBUS(%wZ#%wZ)#VPCI(%.2X%.2X)                   ← 通道实例名
DevicePolicy / StartingMessage / EndingMessage / MessageNumberLimit
VirtualizedDevices / PreferredPdoResetMechanism
Network/Display/Storage Controller / PCI Device
```

**PCI 硬件 ID 模板**（`VEN_/DEV_/SUBSYS_/REV_`）直接证明它是**虚拟 PCI 设备枚举器**，
按 BDF 生成标准的 PCI 设备 ID；`CC_/DT_` 是兼容 ID；`MessageNumberLimit` 是 MSI 消息数上限。

### 导入表冲突（需记录）

| 来源 | 导入 DLL |
|---|---|
| **我在主会话实测**（`objdump -p` 直接输出） | ntoskrnl.exe / HAL.dll / WppRecorder.sys / **winhv.sys** / **vmbkmcl.sys** / WDFLDR.SYS |
| 代理报告 | msvcrt.dll / ntdll.dll / api-ms-win-* / DEVOBJ.dll（20 个，**无 ntoskrnl**） |

两者矛盾。串表一致（说明读的是同一个文件的字符串），但导入表不可能同时成立。
判断：**主会话的实测更可信**——`winhv.sys` + `vmbkmcl.sys` + `WDFLDR` 与"Hyper-V 虚拟 PCI 总线"完全自洽，
而 `msvcrt` + `DEVOBJ.dll` 是**用户态**画像，与 `\Device\VPCIVSC`、`IoCreateDevice` 类驱动形态不符。
代理那次很可能把 objdump 输出重定向成了 UTF-16（它自己也报告了这一点）并读错了文件。

**教训**：代理报告与主会话实测冲突时，以**主会话直接执行的命令输出**为准；
代理的"重定向 → 再读"两步法有读错文件的风险。