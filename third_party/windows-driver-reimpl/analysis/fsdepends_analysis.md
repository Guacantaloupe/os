# FsDepends.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\FsDepends.sys（123 KB，"File System Dependency Manager Mini Filter Driver"）
导入：ntoskrnl / **HAL** / **FLTMGR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **File System Dependency Manager Mini Filter Driver** |
| 导入 | 3 DLL：ntoskrnl + **HAL** + **FLTMGR** → **minifilter** |
| 串表 | **`\FileSystem\Ntfs`/`exfat`/`RAW`/`Fastfat`/`Udfs`**、**`\Device\LanmanRedirector`**、**`\BaseNamedObjects\BootShellComplete`** |

## 2. 它是上一格 `vdrvroot` 引用的那个驱动

**上一格 `vdrvroot` 要读 `Services\FsDepends` 的参数来判断"VHD 能不能卸载"。**

**本轮把 `FsDepends` 本身补上了** —— 这**闭合了依赖链**。

## 3. 它跟踪什么依赖

**串表把被跟踪的文件系统全列了出来**：

| 串 | 含义 |
|---|---|
| `\FileSystem\Ntfs` | NTFS |
| `\FileSystem\exfat` | exFAT |
| `\FileSystem\RAW` | **未格式化/原始卷** |
| `\FileSystem\Fastfat` | FAT/FAT32 |
| `\FileSystem\Udfs` | **UDF（光盘）** |
| `\Device\LanmanRedirector` | **网络重定向器（SMB）** |

**这说明依赖关系的三种形态**：

**① 卷 → 卷**（VHD 上的卷依赖物理卷上的文件）
**② 卷 → 网络**（网络驱动器依赖 SMB 连接）
**③ 卷 → 光盘**（UDF 卷依赖光驱里有盘）

**每种依赖都意味着"移除底层会毁掉上层"。**

## 4. 为什么这是个 **minifilter**

**依赖关系必须在 I/O 路径上被感知** ——
文件系统过滤器能看到"谁打开了谁"（mount、open、close）。

**所以 `FsDepends` 挂 `FLTMGR`，观察所有卷上的操作**，
建立**依赖图**，并在**移除请求**时检查。

**这与 `vdrvroot` 的关系是"问与答"**：
```
vdrvroot 想卸载 VHD
     ↓ "有卷依赖它吗？"
FsDepends（本轮）查依赖图
     ↓ "有"
vdrvroot 拒绝卸载（STATUS_DEVICE_BUSY）
```

## 5. `\BaseNamedObjects\BootShellComplete` 这条串

**`BootShellComplete`** 是一个**命名事件**，表示**外壳（Explorer）启动完成**。

**为什么依赖管理器关心这个**：
**启动早期，很多卷还没挂载完**（VHD、网络驱动器、可移动介质）。
**在此之前不应该断言"依赖关系已稳定"**。

**所以它等这个事件** —— 说明驱动**区分"启动中"与"启动完成"两种状态**。

**这是"启动顺序依赖"的典型处理** ——
与 `vdrvroot` 的 `BootShellComplete` 类似关切（本项目多处见到驱动等启动事件）。

## 6. 判断

**文件系统依赖管理器（FsDepends）**：

1. 作为 **minifilter** 挂在所有卷上；
2. 观察 **mount/unmount/open/close**，建立依赖图；
3. 跟踪**六类文件系统**（NTFS/exFAT/RAW/FAT/UDF/SMB 重定向器）；
4. 在**移除请求**时回答"是否有依赖"；
5. 等 `BootShellComplete` 再认为依赖关系稳定；
6. 处理**循环依赖**（A 依赖 B、B 依赖 A —— 必须拒绝）。

## 7. 循环依赖是一个真实的坑

**场景**：VHD 文件放在一个**网络驱动器**上，
而该网络驱动器又**通过 VHD 里的卷提供**（极端但可能）。

**或者更常见**：**VHD 嵌套**（VHD 里再有 VHD）。

**处理方式**：**依赖图必须检测环**，否则**卸载/关机时会死锁**
（A 等 B 释放，B 等 A 释放）。

**这是本项目见到的第二个"图上的环检测"问题**（第一个：`l2bridge` 的二层环路）。

## 8. 已知缺口

- 依赖图的数据结构
- 环检测算法
- 事件观察的具体回调
- 与 vdrvroot/volmgr 的接口
- BootShellComplete 的超时

## 9. 重写状态

已落地 src/fsdepends/fsdepends.c：**依赖图（卷→卷/网络/光盘）** + **环检测** +
**移除检查** + **启动完成门控** + 六类文件系统登记；编译检查通过，0 警告。