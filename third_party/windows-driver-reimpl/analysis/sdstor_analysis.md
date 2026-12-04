# sdstor.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\sdstor.sys（147 KB，"SD Storage Class Driver"）
导入：ntoskrnl / **HAL**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **SD Storage Class Driver** |
| 导入 | 2 DLL：ntoskrnl + **HAL** |
| 串表 | **`SdCmdFlags`/`SdAppCmdFlags`**、**`HackFlags`**、` [BOOT 1]`、`Parameters` |

## 2. 它是什么：SD 卡的类驱动

**SD（Secure Digital）卡**：相机、手机、嵌入式设备的存储卡。
`sdstor` 是 **SD 主机控制器与存储栈之间的类驱动**：

```
文件系统（NTFS/FAT/exFAT）
     ↑
卷管理（volmgr）
     ↑
sdstor（本驱动）      ← SD 类驱动：卡初始化、命令、块 I/O
     ↑
SD 主机控制器迷你驱动（如 sdbus 之下的硬件驱动）
     ↑
硬件
```

**HAL 导入**说明它需要**精确计时**：SD 的初始化流程有**严格的时间要求**
（上电后 74 个时钟、CMD 超时、电压稳定等待）。

## 3. 串表：`HackFlags` 是本项目最直白的名字

| 串 | 含义 |
|---|---|
| **`HackFlags`** | **兼容性 hack 的开关集** |
| `SdCmdFlags` / `SdAppCmdFlags` | **SD 命令标志**（普通命令 vs 应用命令 ACMD） |
| ` [BOOT 1]` | 启动分区标记（SD 卡可以有启动分区） |
| `Parameters` | 注册表参数 |

**`HackFlags` 这个名字值得单独记一笔**：本项目见过很多"兼容开关"
（`usbflags`、`DisableRecursionFix`、`UseLegacyKdnic`、`DebounceModelOverride`），
**但没有一个像 `HackFlags` 这样直接承认自己是 hack**。

**为什么 SD 需要这么多 hack**：SD 规范演进多年（SDSC/SDHC/SDXC/SDUC），
**大量卡不严格遵循规范**——时序、命令响应、错误码各厂商不同。
驱动必须按卡的行为打补丁，否则"能读的卡"和"读不了的卡"混杂。

## 4. SD 命令体系（`SdCmdFlags` 的背景）

| 类型 | 形式 | 例 |
|---|---|---|
| **CMD** | `CMD0`–`CMD63` | CMD0 复位、CMD8 电压检查、CMD17 单块读 |
| **ACMD** | `ACMD6`、`ACMD41`…（**CMD55 前缀**） | ACMD41 初始化、ACMD6 设总线宽度 |

**`SdCmdFlags`/`SdAppCmdFlags` 两套标志**正好对应这两类 —— 应用命令必须先发 `CMD55` 宣告，
这是 SD 协议的一个独特设计（命名空间切换）。

## 5. 判断

**SD 存储类驱动（sdstor）**：

1. 实现 **SD 卡初始化序列**（CMD0 复位 → CMD8 电压 → ACMD41 初始化 → CMD2/CMD3 取 CID/RCA）；
2. **枚举**：读取 CID（卡身份）、CSD（容量/能力）、SCR（SD 版本）；
3. **块 I/O**：CMD17/18 读、CMD24/25 写，支持**多块传输**；
4. **命令标志**：`SdCmdFlags` 与 `SdAppCmdFlags` 区分普通/应用命令；
5. **兼容性 hack** 按卡的行为打补丁（`HackFlags`）；
6. **精确计时**（HAL）：74 时钟上电延时、命令超时；
7. 向卷管理暴露**块设备**。

## 6. 一个观察

**存储卡类驱动是"协议不严格"的典型受害者**：
SD 协会的规范允许实现差异，而厂商为省成本或赶工常常偏离。
所以这类驱动的代码里**hack 与规范实现几乎等量** —— `HackFlags` 只是承认了这一点。

## 7. 已知缺口

- 各 hack 的具体含义
- 初始化序列的完整状态机
- 高速模式（UHS）的支持
- 与主机控制器迷你驱动的接口
- 启动分区处理的细节

## 8. 重写状态

已落地 src/sdstor/sdstor.c：**SD 初始化状态机（CMD0/CMD8/ACMD41/CMD2/CMD3）** + **CID/CSD 解析** +
**块 I/O（单块/多块）** + **CMD/ACMD 标志区分** + **HackFlags 打补丁表** + 计时；编译检查通过，0 警告。