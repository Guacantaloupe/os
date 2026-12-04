# UcmUcsiAcpiClient.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ucmucsiacpiclient.sys（76 KB，"UCM-UCSI ACPI Client Driver" 10.0.26100.9818）
导入：ntoskrnl / WppRecorder / **WDFLDR（KMDF）**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **UCM-UCSI ACPI Client Driver** |
| 导入 | 3 DLL：ntoskrnl + WppRecorder + **WDFLDR** |
| 串表 | **唯一实质串：`UcmUcsiCx`** |

## 2. 拆解名字

| 片段 | 含义 |
|---|---|
| **UCM** | **USB Connector Manager**（USB 连接器管理器） |
| **UCSI** | **USB Type-C Connector System Software Interface** |
| **ACPI Client** | 通过 **ACPI** 与固件通信的客户端 |
| **Cx** | 类扩展（**C**lass e**x**tension） |

**所以它是 `UcmUcsiCx` 这个类扩展的客户端** —— `UcmUcsiCx.sys` 提供框架，
本驱动填**"如何与 ACPI 固件通信"**这一块。

## 3. UCSI 是什么

**UCSI（USB Type-C Connector System Software Interface）** 是 **Intel 主导的规范**：
它定义了一套**标准命令接口**，让操作系统通过**嵌入式控制器（EC）或 ACPI** 控制 USB Type-C 连接器。

**它解决什么问题**：Type-C 有 **CC 引脚**（配置通道），要协商：
- 插的是设备还是充电器？
- 插反了吗（Type-C 可正反插）？
- 支持哪种供电（USB PD 电压/电流）？
- 走 USB 2.0、USB 3.x 还是 DisplayPort？

**没有 UCSI 之前**，每个 OEM 用私有的 EC 命令，OS 完全不知道插了什么。
**UCSI 让这些变成标准命令**（`GET_CONNECTOR_STATUS`、`GET_CABLE_PROPERTY`、`SET_NOTIFICATION_ENABLE`…）。

## 4. 判断

**UCSI 的 ACPI 客户端（ucmucsiacpiclient）**：

1. 作为 `UcmUcsiCx` 类扩展的**客户端**；
2. 通过 **ACPI `_DSM`**（设备特定方法）向固件发送 **UCSI 命令**；
3. 实现必要的 UCSI 命令：
   - `PPM_RESET`（重置平台策略管理器）
   - `GET_CONNECTOR_CAPABILITY`
   - `GET_CONNECTOR_STATUS`（插入/拔出、朝向、供电角色）
   - `GET_CABLE_PROPERTY`（线缆能力）
   - `SET_NOTIFICATION_ENABLE`
4. 接收固件的**异步通知**（`_DSM` 的 notification 路径），上报给 UCM；
5. UCM 据此决定**给设备供多少电、走什么协议**。

## 5. `UcmUcsiCx` 这个串为什么是唯一的

因为**所有命令语义都由类扩展定义**，本驱动只需知道"怎么把命令发到 ACPI"。

**这与本项目已见的模式一致**：
- `hidbatt` 只导入 BATTC（类驱动）+ HIDPARSE；
- **`ucmucsiacpiclient` 只导入 `UcmUcsiCx`（类扩展）**；
- `percsas3i` 只导入 storport。

**类扩展/类驱动把语义拿走，客户端只留传输。**

## 6. 已知缺口

- `_DSM` 的参数格式（UCSI 命令帧）
- 通知路径的实现
- UCM 状态机
- 与 `UcmCx`/`UcmTcpciCx` 的分工
- 供电协商的实际决策位置

## 7. 重写状态

已落地 src/ucmucsiacpiclient/ucmucsiacpiclient.c：**UCSI 命令集（RESET/CAPABILITY/STATUS/CABLE/NOTIFY）** +
**`_DSM` 传输骨架** + **连接器状态模型（插入/朝向/供电角色/数据角色）** + **异步通知上报**；
编译检查通过，0 警告。