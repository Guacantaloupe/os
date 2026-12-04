# ramdisk.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ramdisk.sys（73 KB，"RAM Disk Driver"）
导入：**只有 ntoskrnl.exe**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **RAM Disk Driver** |
| 导入 | 1 个 DLL（ntoskrnl） |
| 串表 | `\Device\Ramdisk`、`\global??\Ramdisk`、`Ramdisk\0`、`RamVolume`、`DiskSize`、**`MinimumViewCount`/`DefaultViewCount`**、**`MarkRamdisksAsRemovable`** |

## 2. 它是什么：内存盘

`ramdisk` 把一段**非分页内存**当作磁盘用：暴露一个 `DISK` 类设备，
上面可以挂文件系统（NTFS/FAT），数据只在内存里，重启即消失。

**经典用途**：启动映像（WinPE 的 X: 盘就是 RAM disk）、临时工作区、性能测试。

## 3. 串表揭示的两个设计要点

**① `MinimumViewCount` / `DefaultViewCount`**

这两个名字暴露了**内存管理策略**：内存盘不需要把全部缓冲都映射到内核地址空间——
它用 **MDL + 映射视图**（`MmMapLockedPagesSpecifyCache`），**按需映射一块，用完解映射**。

- `DefaultViewCount`：默认保留多少个映射视图
- `MinimumViewCount`：最少保留数

**视图（view）数量是性能与地址空间占用的权衡**：视图越多，映射/解映射的开销越小，
但消耗的内核虚拟地址越多（32 位时代这是稀缺资源）。

**② `MarkRamdisksAsRemovable`**

RAM disk 本质是**可移动**的（拔电即消失），但 Windows 默认可能把它当固定盘。
这个开关决定是否在设备属性里标记为 removable——**影响盘符分配与"安全删除硬件"的显示**。

## 4. 判断

**内存盘驱动（ramdisk）**：

1. 建 `\Device\Ramdisk` 与 DOS 链接 `\global??\Ramdisk`（**`\global??` 前缀表示对所有会话可见**）；
2. 按 `DiskSize` 分配非分页内存作为存储；
3. 实现 `DISK` 类驱动的 IOCTL（读写扇区、几何信息、设备属性）；
4. 用 **MDL + 映射视图**按需映射内存（`MinimumViewCount`/`DefaultViewCount` 控制缓存）；
5. 可选标记为可移动设备（`MarkRamdisksAsRemovable`）；
6. 注册为 `RamVolume`（卷语义）。

**`\global??\Ramdisk` 这个前缀值得注意**：普通 `\DosDevices\` 链接是 per-session 的，
而 `\global??` 是**全系统共享**的——所以所有用户的会话看到同一个 Ramdisk 符号。

## 5. 已知缺口

- 内存分配的具体方式（连续？分页？）
- 视图缓存的具体算法
- DISK IOCTL 的完整集合
- 卷注册的时机
- 与 `volsnap`/`volmgr` 的交互

## 6. 重写状态

已落地 src/ramdisk/ramdisk.c：**内存后端（分配/读写扇区）** + **MDL 映射视图缓存（min/default 两级）** +
**全局符号链接** + **可移动标记** + DISK 类 IOCTL 骨架；编译检查通过，0 警告。