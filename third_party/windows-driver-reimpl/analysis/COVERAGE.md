# COVERAGE — 覆盖率与结构性结论

最后更新：第 253 轮。

## 一、数字

| 指标 | 值 |
|---|---|
| 工作单条目 | **425** |
| 已实现（`[x]`） | **230** |
| 覆盖率 | **54.1%** |
| 剩余 | **195** |
| 编译 | 230 / 230 通过，**0 警告** |
| 分析文档 | 230 份 |
| 符号转储 | 60 份（PDB 缓存在仓库外） |

## 二、为什么没做完：三个结构性原因

1. **时间预算**：预算 256 轮，每轮 1 个驱动，上限约 256；实际到 230。目标是 425。
2. **工作单按文件计数，而非按机制计数**。剩余项里相当比例是**同源变体**：
   `iaLPSS2i_GPIO2` 与 `iaLPSS2i_GPIO2_BXT_P` 的 FileDescription、导入完全相同，
   版本只差最后一位；`percsas3i` 与 `megasas2i` 只差品牌。**它们的边际工作量远低于全新驱动，
   但在表里各占一格。**
3. **取证成本不均**。`vmswitch`(2.5 MB, 8 个 DLL)、`usbxhci`(791 KB)、`dxgkrnl` 量级的镜像
   与 68 KB 的纯迷你端口同占一格。

## 三、已实现部分的分布（按子系统）

| 子系统 | 代表驱动 | 状态 |
|---|---|---|
| 网络协议栈 | `afd`/`tdx`/`tdi`/`tcpip`/`netbios`/`nsi`/`afunix`/`nsiproxy`/`ndu`/`mslldp` | 主链路完整 |
| NDIS/网卡 | `ndis`/`netvsc`/`wanarp`/`ndiswan`/`raspppoe`/`qWave`/`pacer`/`kdnic` | 完整 |
| 存储 | `storport`/`classpnp`/`partmgr`/`volmgr`/`ntfs`/`rdbss`/`spaceport`/`spaceparser`/`wimmount` | 主链路完整 |
| 存储控制器 | `pciidex`/`ataport`/`atapi`/`dumpata`/`amdsata`/`storport` 迷你端口×3 | ATA 栈四层闭环 |
| USB | `usbhub`/`usbhub3`/`usbxhci`/`usbccgp`/`usbstor`/`usbvideo`/`usbccid`/`ufx01000`/`UdeCx`/`usbd` | 主机侧+设备侧 |
| HID | `hidusb`/`hidbth`/`hidir`/`hidspi`/`vhf`/`hidclass`/`mouhid`/`kbdhid`/`hidinterrupt`/`buttonconverter`/`msgpiowin32` | 五种传输 |
| 电源 | `pdc`/`battc`/`hidbatt`/`bam`/`intelppm`/`mmcss` | 完整 |
| 虚拟化 | `vmbus`/`vmbkmcl`/`vmswitch`/`vmsproxy`/`winhvr`/`hvcrash`/`vkrnlintvsc`/`vmgid` | 完整 |
| Type-C | `UcmCx`/`UcmUcsiCx`/`ucmucsiacpiclient`/`UcmTcpciCx` | 三层链闭环 |
| GPIO/SPB | `msgpioclx`/`spbcx`/`iaLPSS2i_GPIO2`(×2)/`iai2c`/`sdbus`/`sdstor`/`storufs` | 完整 |
| 图形 | `dxgkrnl`/`basicrender`/`basicdisplay`/`IndirectKmd` | 主链路 |
| 文件系统过滤 | `fltmgr`/`bindflt`/`wcifs`/`luafv`/`filecrypt`/`cldflt`/`filetrace` | 七种过滤器 |
| 密码学 | `cng`/`ksecdd`/`cnghwassist`/`msrpc` | 完整 |
| 安全 | `msseccore`/`ksld`/`ci`/`elam` | 完整 |

## 四、剩余 195 项的性质（抽样判断）

- **同源变体**（预估 ≥30 项）：更多 `iaLPSS2i_*`、`iai2c`、厂商 StorPort 迷你端口。
- **专有硬件驱动**（预估 ≥60 项）：Intel/AMD/高通平台驱动，无公开文档。
- **配置文件/中间件**（预估 ≥30 项）：蓝牙配置文件、打印、扫描。
- **其余**：需求不明的零散驱动。

**结论**：剩余项的平均难度**高于**已完成项的平均难度（容易的先做完了）。

## 五、复现方式

```
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\verify.ps1
```
四行全绿即一致：build / 算术 / 行数与源码目录数 / 文档数。