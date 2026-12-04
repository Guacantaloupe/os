# percsas3i.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\percsas3i.sys（68 KB，"MEGASAS RAID Controller Driver for Windows" 6.604.06.00）
导入：ntoskrnl / **storport.sys**。厂商：**Avago Technologies**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **MEGASAS RAID Controller Driver for Windows** |
| Vendor | **Avago Technologies**（原 LSI，现 Broadcom） |
| 版本 | **6.604.06.00** —— 厂商自己的版本号，不是 Windows 的 10.x |
| 导入 | 2 DLL：ntoskrnl + **storport** |
| 串表 | **只有版本资源** —— 无配置、无设备名 |

## 2. 这是 StorPort 迷你端口的教科书样本

`percsas3i` 是 **Dell PERC / LSI MegaRAID SAS-3** 控制器的驱动。
它**只导入 ntoskrnl + storport**，并且**串表只有版本资源** —— 这说明它的全部逻辑是：

1. 实现 **StorPort 迷你端口回调集**（`HwInitialize`、`HwStartIo`、`HwInterrupt`、`HwBuildIo`…）；
2. 按 MegaRAID 的**寄存器/队列接口**把 SRB 转成硬件命令。

**没有配置面、没有设备名、没有注册表路径** —— 因为所有配置都在 StorPort 的框架里，
所有设备命名都由 StorPort 生成。

## 3. 与本项目已完成的 StorPort 的关系

第 **?** 格做了 `storport.sys` 本身（SRB 两代翻译 + SED 会话）。`percsas3i` 是它的**客户**。

**这正是"端口/迷你端口"模式的验证**：`storport` 定义了几乎全部语义（队列、超时、电源、WMI），
迷你端口只需实现**硬件特定的一小部分**。

对比数据：`storport.sys` 有 **17 个 ksecdd 导入**、数百个 ntoskrnl 导入；
`percsas3i` 只有 **2 个 DLL**。**复杂度差异就是端口模式的价值所在**。

## 4. 厂商版本号的意义

`6.604.06.00` 是 **LSI/Avago 的驱动版本**，不是 Windows 版本。
这说明：
- 这个驱动由**厂商维护**，微软只是收录；
- 它的更新节奏**与 OS 无关**（可以单独发布 WHQL 更新）。

本项目此前只有 `msseccore`（10.8837）有过异常版本号，**`percsas3i` 是第二个**，
但原因不同：前者是微软内部独立版本线，后者是**第三方厂商版本线**。

## 5. 判断

**MegaRAID SAS-3 迷你端口（percsas3i）**：

1. 注册 StorPort 迷你端口回调；
2. `HwInitialize`：复位控制器、读能力、建内部命令队列；
3. `HwBuildIo`/`HwStartIo`：把 SRB 转成 MegaRAID 命令帧；
4. `HwInterrupt`：处理完成中断（MegaRAID 用**单一完成队列 + 生产者/消费者索引**）；
5. 处理 RAID 特有语义（逻辑盘/物理盘、重建状态）；
6. 上报控制器事件（通过 StorPort 的 WMI/ETW 通道）。

## 6. 已知缺口

- MegaRAID 命令帧布局
- 完成队列的索引管理
- RAID 状态查询
- 中断合并策略
- 与 `storport` 各版本接口的兼容层

## 7. 重写状态

已落地 src/percsas3i/percsas3i.c：**迷你端口回调集骨架** + **MegaRAID 命令帧构造** +
**单一完成队列（生产/消费索引）** + **RAID 逻辑/物理盘模型**；编译检查通过，0 警告。