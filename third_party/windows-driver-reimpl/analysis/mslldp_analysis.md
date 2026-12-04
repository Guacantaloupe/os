# mslldp.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\mslldp.sys（"Microsoft Link-Layer Discovery Protocol Driver"）
服务 Group = **NDIS**。导入 DLL：ntoskrnl / **NDIS** / NETIO / **WDFLDR**（KMDF）。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Link-Layer Discovery Protocol Driver** |
| 服务 Group | NDIS |
| 导入 | 4 个：ntoskrnl + NDIS + NETIO + **WDFLDR**（KMDF 模式） |
| 串表 | `\Device\LLDPCTRL`、`\DosDevices\LLDPCTRL`、**SDDL `D:P(A;;GA;;;SY)(A;;GA;;;BA)`**、`Mslldp\Parameters\Agents\%s-%u`、`ComputerName`、**`MsgTxHold`/`MsgTxInterval`** |

## 2. LLDP 是什么

**LLDP（IEEE 802.1AB，Link-Layer Discovery Protocol）** 是链路层邻居发现协议：
每台设备周期性**广播**自己的身份（机名、端口、VLAN、管理地址），也接收邻居的公告，
于是交换机与主机能画出**物理拓扑**。

它与本项目已完成的 **LLTD**（`lltdio`/`rspndr`）是**两个不同协议**：
- **LLDP** 是 IEEE 标准，面向交换机/网管，工作在**单跳广播**；
- **LLTD** 是微软的"网络地图"协议，面向用户，支持多跳。

## 3. 串表解读

| 串 | 含义 |
|---|---|
| `\Device\LLDPCTRL` / `\DosDevices\LLDPCTRL` | 控制设备（用户态配置代理） |
| **SDDL `D:P(A;;GA;;;SY)(A;;GA;;;BA)`** | 只有 **SYSTEM 与 Administrators**——LLDP 能泄露网络拓扑，必须收紧 |
| **`Mslldp\Parameters\Agents\%s-%u`** | **每适配器一个代理**（`Agents\<适配器名>-<索引>`） |
| **`ComputerName`** | 公告里要带主机名（从本键取） |
| **`MsgTxHold` / `MsgTxInterval`** | **LLDP 标准的两个定时参数**：发送间隔（默认 30 s）与 TTL 倍数（默认 4） |

`MsgTxHold`/`MsgTxInterval` 是 IEEE 802.1AB 的标准 MIB 变量名——驱动直接用协议术语命名注册表值。

## 4. 判断

**LLDP 协议驱动（mslldp）**：

1. 作为 NDIS 协议驱动，在每个适配器上跑一个**代理**（`Agents\%s-%u`）；
2. 按 `MsgTxInterval` 周期发送 **LLDPDU**（TLV 序列：Chassis ID / Port ID / TTL / 系统名 / 管理地址…）；
3. 接收邻居的 LLDPDU 并缓存（拓扑信息）；
4. `MsgTxHold` 决定公告的存活时间（TTL = interval × hold）；
5. 通过 `\Device\LLDPCTRL` 让管理员配置/查询；
6. 容器/多实例支持（`%s-%u` 的后缀）；
7. 用 KMDF 提供设备与队列模型。

## 5. 已知缺口

- LLDPDU 的 TLV 构造与解析
- 邻居表的存储与老化
- 每适配器代理的生命周期
- 与交换机侧 MIB 的对应
- KMDF 队列的接口定义

## 6. 重写状态

已落地 src/mslldp/mslldp.c：**每适配器代理表** + **LLDPDU TLV 构造（Chassis/Port/TTL/SystemName/管理地址）** +
**`MsgTxInterval`/`MsgTxHold` 定时参数与 TTL 计算** + **邻居缓存** + **SDDL 收紧的控制设备** + 主机名读取；
编译检查通过，0 警告。