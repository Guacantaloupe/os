# storufs.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\storufs.sys（163 KB，"MS UFS Storport Miniport Driver"）
导入：ntoskrnl / **storport.sys**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **MS UFS Storport Miniport Driver** |
| 导入 | 2 DLL：ntoskrnl + **storport** |
| 串表 | **本项目唯一带完整英文诊断信息的驱动**（见下） |

## 2. 串表里全是**诊断消息**——这是本项目第一次

```
Adapter power active routine cancel F-state timer failed.
Adapter power active routine idle with no timeout with more than one F-state.
Successfully disabled featureflag with UFS_FEATURE_DISABLE_ICE for 8380 QC hardware.
Reset bus failed.
Reset bus doesn't do anything for dump mode.
Reset bus start adapter failed.
Reset bus crypto engine enable failed.
FeatureFlags / IceSupported / storStatus
```

**这些不是配置项，而是写进二进制的日志文本。**

**为什么这个驱动特别**：绝大多数内核驱动只在 DEBUG 构建里留消息，
而 `storufs` 保留了**面向授权诊断（WER/ETW）的可读消息**——
因为 **UFS 是移动/嵌入式平台的关键存储**，现场问题需要可读的线索。

## 3. 串表揭示的技术要点

**① `UFS_FEATURE_DISABLE_ICE` + `8380 QC hardware`**
**ICE = Inline Crypto Engine**（UFS 的内联加密引擎）。
`8380` 是高通的 **Snapdragon 8380**（移动平台）。`QC` = Qualcomm。

**所以有一份"按硬件型号禁用某特性"的补丁表**：
特定 SoC 上的 ICE 有缺陷（或非标准），驱动**通过 FeatureFlags 关掉它**。

**这与本项目 `cnghwassist` 的"按 CPU 勘误屏蔽"是同一模式**，但这里是**按 SoC 型号**。

**② `Reset bus start adapter failed.` / `Reset bus crypto engine enable failed.`**
**UFS 复位时要先启动适配器、再启用加密引擎** —— 顺序固定。

**③ `Reset bus doesn't do anything for dump mode.`**
**在崩溃转储模式下复位总线是无效的** —— 因为转储路径**不能重走完整初始化**
（与本项目 `dumpata`/`hvcrash` 的"转储路径必须自包含"完全一致）。

**④ `F-state`（两次出现）**
**UFS 的 F-state 是链路电源状态**（类似 PCIe 的 L-state）。
`Adapter power active routine cancel F-state timer failed` 说明**有空闲计时器**用于进入低功耗链路状态。

## 4. 判断

**UFS 迷你端口（storufs）**：

1. 作为 **StorPort 迷你端口**驱动 **UFS（Universal Flash Storage）** 控制器；
2. 管理 **UFS 链路状态**（F-state 空闲计时器、功耗）；
3. 初始化时**按 SoC 型号套用 FeatureFlags**（如禁用有问题的 ICE）；
4. **启动顺序**：适配器 → 加密引擎（顺序固定，错则失败）；
5. 支持**崩溃转储模式**（该模式下复位总线无效）；
6. 提供**可读诊断消息**供 WER/ETW 使用。

## 5. UFS 与 SD/eMMC 的关系

| 技术 | 定位 |
|---|---|
| SD | 可移除卡 |
| eMMC | 焊接的闪存（SD 的嵌入式变体） |
| **UFS** | **eMMC 的继任者**：全双工、命令队列、更高带宽 |

**UFS 用 SCSI 命令集**（类似 ATAPI 之于 ATA），所以它是 StorPort 迷你端口，
而 eMMC/SD 走各自的类驱动。

## 6. 已知缺口

- UFS 命令（UPIU）结构
- F-state 的进入/退出条件
- FeatureFlags 的完整位定义
- ICE 的配置
- 转储模式的特殊路径

## 7. 重写状态

已落地 src/storufs/storufs.c：**UFS 控制器模型** + **F-state 空闲计时器** + **FeatureFlags（按 SoC 屏蔽）** +
**启动顺序（适配器→加密引擎）** + **转储模式** + 诊断消息；编译检查通过，0 警告。