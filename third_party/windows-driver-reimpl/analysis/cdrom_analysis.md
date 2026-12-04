# cdrom.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\cdrom.sys（228 KB，"SCSI CD-ROM Driver"）
.text 75831 字节。INF：cdrom.inf（DriverStore 包 cdrom.inf_amd64_f1f146cac87b3e40）。

## 1. 形态

- FileDescription：SCSI CD-ROM Driver
- 导入 DLL：4 个 —— ntoskrnl / HAL / WppRecorder / **WDFLDR.SYS**
- 串表含 **KmdfLibrary** → 这是一个 **KMDF** 驱动（本项目里少数派；绝大多数是 WDM）

## 2. 串表 -> 机制（这份串表几乎就是功能清单）

| 串 | 含义 |
|---|---|
| **ZeroPowerODDSetPower** / "Zero Power ODD power on start." / "Zero Power ODD power on stop." | **ODD（光驱）零功耗**：可进零瓦待机，上下电各有日志 |
| **DefaultDvdRegion** | DVD 区域码默认值（区域码只能改 5 次，驱动缓存当前值） |
| **NoTypeOneGetConfig** | 跳过 Type-1（音频 CD）设备配置查询——某些老驱动会挂 |
| **NonMmcVendorSpecificProfile** | 非 MMC（多媒体命令）设备的厂商私有 profile |
| MediaChangeNotification / **AlwaysEnableMCN** / **AlwaysDisableMCN** / AutoRunAlwaysDisable | 媒介变更通知可被策略强制开/关（与 classpnp 同一套值） |
| **TimeOutValue** | 命令超时 |
| **RestorePerfAtCount** | 计数达阈值后恢复性能设置 |
| **UserRemovalPolicy** | 用户弹出策略（"安全删除"） |
| **WriteCacheEnableOverride** | 写缓存启用覆盖（光驱通常关闭写缓存） |
| ETW provider：**Microsoft-Windows-CDROM/Operational** | 操作事件通道 |
| **Classpnp** | 依赖 classpnp（它是 classpnp 的迷你端口） |

## 3. 判断

SCSI 光驱迷你端口（KMDF，基于 classpnp）：

1. 作为 classpnp 的下层迷你端口，处理 CD/DVD 特有命令；
2. **零功耗 ODD**：光驱可进入 0 瓦状态，`ZeroPowerODDSetPower` 是上下电入口，
   启动/停止各有事件日志（因为光驱重新上电需要数秒，用户能感知）；
3. 维护 DVD 区域码（`DefaultDvdRegion`）并缓存；
4. 对不合规设备打补丁：`NoTypeOneGetConfig`（跳过音频 CD 的 GET CONFIGURATION）、
   `NonMmcVendorSpecificProfile`（非 MMC 设备的 profile 处理）；
5. MCN 三开关与 classpnp 共享同一组策略值；
6. 写缓存默认关闭，`WriteCacheEnableOverride` 可覆盖；
7. 通过 KMDF 提供的电源与队列模型，把事件写进 Operational 通道。

## 4. 已知缺口

- 零功耗 ODD 的状态机与上下电时序
- 区域码缓存的存储位置
- 各类不合规设备的判定条件（NoTypeOneGetConfig 等）
- TOC/轨道读取的实现
- KMDF 队列与 classpnp SRB 之间的桥接

## 5. 重写状态

已落地 src/cdrom/cdrom.c：光驱设备上下文 + **零功耗 ODD 上下电状态机（含日志拆法）** + DVD 区域码缓存 +
**三个设备兼容性补丁开关** + 写缓存覆盖 + 用户弹出策略 + 性能恢复计数；
KMDF 注册（WdfDriverCreate 等）因 DDK 无 wdf.h 记为 GAP，不作为伪代码编译。编译检查通过，0 警告。