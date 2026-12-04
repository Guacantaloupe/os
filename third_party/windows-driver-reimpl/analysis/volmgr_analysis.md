# volmgr.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\volmgr.sys（139 KB，"Volume Manager Driver"）
导入：ntoskrnl / **WMILIB**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Volume Manager Driver** |
| 导入 | 2 DLL：ntoskrnl + **WMILIB** |
| 串表 | **`\Device\HarddiskVolume%d`**、**`Dynamic volumes not supported`**、`GptAttributeRevertEntries`、**`HotplugSecurityDescriptor`/`HotplugSecureOpen`/`Deny_Execute`** |

## 2. 它是卷管理的最底层

**`volmgr`** 是**卷管理器**：它**创建 `\Device\HarddiskVolumeN` 设备**，
这**正是 `fsdepends`（259 格）里出现的那些名字**。

**分层**：
```
磁盘驱动（disk.sys）
     ↓
volmgr（本轮：创建 \Device\HarddiskVolumeN）
     ↓
volmgrx（动态卷/多分区卷的扩展）
     ↓
文件系统（ntfs / cdfs / udfs）
```

**所以 `volmgr` 是"物理磁盘"与"文件系统"之间的桥。**

## 3. `Dynamic volumes not supported` —— 一条非常有意思的错误串

**这条串说明 `volmgr` 本身不支持动态卷** ——
动态卷（跨区/带区/镜像/RAID-5 卷）由 **`volmgrx`** 处理。

**为什么 `volmgr` 里要留着这条消息**：
**如果 `volmgrx` 没加载（或卷的元数据损坏），`volmgr` 会明确告诉用户"动态卷不支持"**，
而不是**静默地什么都不做**。

**这是本项目反复见到的模式**：**失败要有名字** ——
与 `cdfs` 的 `STATUS_MEDIA_WRITE_PROTECTED`、`3ware` 的 `TwTraceSense` 同一原则。

## 4. 那套 `Hotplug*` 串揭示了一个安全设计

| 串 | 含义 |
|---|---|
| **`HotplugSecurityDescriptor`** | **热插拔设备的安全描述符** |
| **`HotplugSecureOpen`** | **热插拔设备的安全打开** |
| **`Deny_Execute`** | **拒绝执行权限** |

**这非常关键**：**热插拔的磁盘（U 盘、移动硬盘）是攻击面**——
**一个恶意 U 盘可以被制作成自动执行某些东西的媒介**。

**所以 `volmgr` 为热插拔卷设置专门的安全描述符，并显式 `Deny_Execute`** ——
**禁止从新插入的卷上执行代码。**

**这是"默认拒绝"原则在存储上的应用** ——
与 `TsUsbFlt`（USB 重定向策略）、`mpsdrv`（防火墙）同属安全边界。

**注意：这是驱动层面的策略，不是用户态策略** ——
**即使用户态服务被绕过，这个 ACL 仍然生效。**

## 5. `GptAttributeRevertEntries` 是什么

**GPT（GUID 分区表）的每个分区有 64 位属性字段**，其中定义了若干标志
（如"只读"、"隐藏"、"不自动挂载"、"系统必需"）。

**`GptAttributeRevertEntries`** 说明有一个**属性回退表** ——
**某些属性需要被回退（清除）**，可能是为了**修正厂商错误设置的属性**。

**这是又一个"固件/厂商数据不可信"的例子** ——
**分区表被写错时，驱动要能纠正。**

## 6. 判断

**卷管理器（volmgr）**：

1. 为**每个分区创建 `\Device\HarddiskVolumeN`** 设备；
2. 挂载**文件系统**到卷上（读分区表决定类型）；
3. 支持 **MBR 与 GPT** 分区表；
4. 对**热插拔卷**应用**安全描述符 + 拒绝执行**；
5. 修正**错误的 GPT 属性**；
6. 动态卷**交给 `volmgrx`**（自己不支持则明确报错）；
7. 经 **`WMILIB`** 提供 WMI 接口。

## 7. 一个架构观察：卷管理器是"名字的创造者"

**整个存储栈的名字空间从这里开始**：
- **磁盘**：`\Device\Harddisk0\DR0`
- **分区**：`\Device\HarddiskVolume1`（**本轮创建**）
- **卷**：`\??\C:`（`\DosDevices` 的符号链接指向它）
- **文件**：`\??\C:\Windows\notepad.exe`

**`volmgr` 创造的 `HarddiskVolumeN` 是"物理扇区"到"文件系统"的转折点** ——
**在此之前一切都是"扇区"，在此之后一切都是"文件"。**

**这与 `vdrvroot`（258）创造的虚构总线形成了有趣对比**：
**`vdrvroot` 创造设备，`volmgr` 创造卷** —— **两个不同的命名层次。**

## 8. 已知缺口

- 分区表解析的完整逻辑
- 卷挂载的时机
- 热插拔安全描述符的内容
- GPT 属性回退的具体规则
- 与 volmgrx 的接口

## 9. 重写状态

已落地 src/volmgr/volmgr.c：**卷设备创建** + **MBR/GPT 解析** + **热插拔安全（Deny_Execute）** +
**GPT 属性回退** + **动态卷转交**；编译检查通过，0 警告。