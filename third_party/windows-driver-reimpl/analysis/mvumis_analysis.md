# mvumis.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\mvumis.sys`（63.4 KB）
身份（串表实测）：**Marvell Flash Controller Driver** 1.0.5.1016，内部原名叫 **`speedyst.sys`**，
厂商串 `Marvell Semiconductor, Inc.` / `Copyright (c) Marvell Semiconductor, Inc.`。
`.text` **19459 字节**（本项目已做驱动里代码量偏大的一档）。

## 框架与导入

**StorPort 迷你端口**（导入 `storport.sys`）。

ntoskrnl 侧导入（10 项）分三类：

| 类别 | 导入 |
|---|---|
| 注册表 | **`RtlCreateRegistryKey`** + **`RtlWriteRegistryValue`**（把适配器/IP 信息写进注册表） |
| 错误日志 | `IoAllocateErrorLogEntry` + `IoWriteErrorLogEntry` |
| 延迟完成 | **`KeInitializeDpc`** + **`KeInsertQueueDpc`**（SRB 延迟完成） |
| 日志 | `DbgPrintEx` + `vsprintf_s`（格式化日志） |
| 字符串/时间 | `RtlAppendUnicodeToString`、`RtlAppendUnicodeStringToString`、`ExSystemTimeToLocalTime` |

## 结构判断

与已完成的 stexstor / sisraid2 / sisraid4 / percsas2i 同族（StorPort 迷你端口），
差别在于**它把适配器信息写进注册表**（`speedyst.sys` 时代遗留的诊断习惯），
并用 **DPC 做延迟 SRB 完成**（而不是只靠硬件中断路径）。

## 已知缺口

- `HW_INITIALIZATION_DATA` 的具体回调集与 SRB 分派分支（19 KB 代码，本轮只取骨架）
- 注册表键路径与值（`RtlCreateRegistryKey` 的目标）
- 厂商/设备 ID 匹配表（`HW_FIND_ADAPTER` 的入口判断）
- DPC 延迟完成的触发条件

## 重写状态

已落地 `src/mvumis/mvumis.c`：StorPort 迷你端口骨架（HW_INITIALIZATION_DATA + HwFindAdapter/HwInitialize/
HwStartIo/HwResetBus + DPC 延迟完成 + 错误日志 + 注册表信息写入）；编译检查通过，0 警告。
## 符号地址表（PDB 实证，第 64 轮补录）

| 符号 | RVA |
|---|---|
| MV_PRINT | 00000000`00011000 |
| Tag_GetOne | 00000000`00011048 |
| sgdt_clear_eot | 00000000`00011094 |
| mu_initialize | 00000000`000110c0 |
| mu_hs_build_page | 00000000`000112bc |
| mu_hs_process_page | 00000000`000114a4 |
| mu_handshake | 00000000`000115dc |
| mu_check_handshake | 00000000`000119d0 |
| mu_send_getevent_reqest | 00000000`00011b28 |
| mu_get_inb_list_entry | 00000000`00011be4 |
| mu_receive_outb_list_entry | 00000000`00011d70 |
| mu_handle_drbl_int | 00000000`00011ee0 |
| mu_isr | 00000000`00011f68 |
| DriverEntry | 00000000`00012030 |
| mv_findadapter | 00000000`00012298 |
| read_configuration_space | 00000000`000124bc |
