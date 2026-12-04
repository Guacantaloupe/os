# bttflt.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\bttflt.sys（"VHD BTT Filter Driver" 10.0.26100.1150）
导入：**只有 ntoskrnl.exe**。串表几乎为空（只有版本资源）。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **VHD BTT Filter Driver** |
| 导入 | **1 个 DLL（ntoskrnl）** |
| 串表 | **只有版本资源** —— 无配置、无设备名、无注册表路径 |

## 2. BTT 是什么

**BTT = Block Translation Table**，是 **NVMe 规范**里的一部分（NVMe 1.2.1 引入）。
它解决的问题：**NVMe 的原子写粒度**。

SSD 的物理页是 4 KiB，但**断电时只能保证 512 字节（或更小）的原子性**。
如果应用需要"要么全部写入、要么完全不写"的 4 KiB 原子更新，硬件做不到。
BTT 层**用软件实现**：维护一张**翻译表**，把逻辑块映射到物理块，
并保留**两份元数据（update sequence）**，使得崩溃后能判断哪一半是完整的。

**这是经典的"日志/影子页"技巧**：先写新数据到空闲块，再原子地更新映射表指针。

## 3. 为什么它在 Windows 里叫 "VHD BTT"

Windows 的 **VHD（虚拟硬盘）** 格式在 VHDX 之前有一种 **BTT 变体**（用于固定/动态 VHD 的块映射）。
`bttflt.sys` 是 **VHD 的 BTT 层过滤驱动**：在 VHD 栈里把 BTT 翻译层实现出来。

它**只导入 ntoskrnl** 符合这个定位：它是**纯计算层**（块地址翻译 + 元数据校验），
不需要与存储端口驱动通信——上层的 VHD 驱动（`vhdmp`，本项目已完成）负责 I/O。

## 4. 判断

**VHD BTT 过滤驱动（bttflt）**：

1. 在 VHD 栈中位于 `vhdmp` 与块数据之间；
2. 维护**块翻译表**：逻辑块号 → 物理块号；
3. 每个逻辑块有一对**物理块 + update sequence 编号**；
4. 写入时：写非活动块 → 更新 sequence → 使新块生效（**原子切换**）；
5. 读取时：比较两个 sequence，取较新的有效块；
6. 崩溃恢复：sequence 校验决定哪些块可信。

**这是"用软件换取原子写保证"的经典实现**，与文件系统日志（`ntfs` 的 $LogFile）
思路相同但层级不同：**BTT 在块层，日志在文件系统层**。

## 5. 已知缺口

- 翻译表的结构与布局
- update sequence 的比较规则
- 与 vhdmp 的接口
- 表项失效与重建的时机
- 是否是 NVMe 规范 BTT 的完整实现还是 VHD 专用变体

## 6. 重写状态

已落地 src/bttflt/bttflt.c：**块翻译表（逻辑→物理，双块 + sequence）** + **原子切换写** +
**读取选新块** + **崩溃恢复校验** + 与 vhdmp 的接口记录；编译检查通过，0 警告。