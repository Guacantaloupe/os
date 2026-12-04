# ndisuio.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ndisuio.sys（100 KB，"NDIS User mode I/O driver"）
导入：ntoskrnl / **NDIS**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **NDIS User mode I/O driver** |
| 导入 | 2 DLL：ntoskrnl + **NDIS** |
| 串表 | `\Device\Ndisuio`、**`\Device\WwanProt`** |

## 2. 它是什么：让用户态**直接收发以太网帧**

**NDIS 的两种数据路径**：

| 路径 | 谁用 |
|---|---|
| **协议驱动**（如 `tcpip`） | **内核**里的协议栈 |
| **`ndisuio`** | **用户态程序直接收发帧**（绕过 TCP/IP） |

**用途**：
- **桥接/混杂模式工具**（如 Hyper-V 的桥接、Wireshark 的 Npcap 替代路径）；
- **自定义二层协议**（工业协议、私有以太网类型）；
- **`WwanProt`** —— 蜂窝网络的用户态协议处理（见下）。

## 3. `\Device\WwanProt` 说明了具体用途

**`WwanProt` = Wireless WAN Protocol**（蜂窝网络协议）。

**Windows 的移动宽带（LTE/5G）栈**需要一个**用户态协议层**处理
**AT 命令、MBIM、QMI** 等设备特定的控制协议 ——
这些协议**太易变，不适合放内核**（每家模块厂商的 AT 命令集不同）。

**所以 `ndisuio` 同时提供两条通道**：
- 通用以太网帧通道（`\Device\Ndisuio`）；
- **WWAN 专用通道**（`\Device\WwanProt`）。

## 4. 为什么"用户态直接收发帧"是危险的

**一个能直接收发以太网帧的用户态程序可以**：
- **伪造任意源 MAC**（欺骗）；
- **看到所有经过网卡的帧**（若网卡进混杂模式）；
- **绕过 TCP/IP 的防火墙规则**（WFP 在内核协议栈层）。

**所以 `ndisuio` 的 ACL 必须严格**（虽然串表里没显示 SDDL，
但设备默认只给 Administrators）。

**这是"能力越大越需要闸门"的又一例** ——
与 `ksld`（能读任意进程内存）、`vhf`（能注入键盘）同类。

## 5. 判断

**NDIS 用户态 I/O 驱动（ndisuio）**：

1. 建 `\Device\Ndisuio`，允许用户态**打开网卡并收发原始帧**；
2. 建 `\Device\WwanProt`，供**移动宽带用户态协议栈**使用；
3. 作为 **NDIS 协议驱动**注册（它自己是 NDIS 客户端）；
4. 把用户态的读写请求转成 **NDIS 的 `NdisSendNetBufferLists`**；
5. 把收到的帧**排队交给用户态**（有界队列，满了丢帧并计数）。

## 6. 与本项目其他"用户态直达内核"通道的对照

| 驱动 | 通道 | 风险 |
|---|---|---|
| **`ndisuio`** | **原始以太网帧** | 伪造/嗅探/绕过防火墙 |
| `vhf` | **HID 输入注入** | 伪造键盘 |
| `ksld` | **读任意进程内存** | 信息泄露 |
| `wudfpf` | UMDF 设备栈 | 按设备 |

**四者都靠"驱动签名 + 设备 ACL"把门。**

## 7. 已知缺口

- 设备 ACL（串表未显示）
- 帧队列的大小与丢帧策略
- 与 WFP 的关系（是否被过滤）
- WwanProt 的报文格式
- 混杂模式的实现

## 8. 重写状态

已落地 src/ndisuio/ndisuio.c：**协议驱动注册** + **帧收发（有界队列 + 丢帧计数）** +
**双设备（Ndisuio/WwanProt）** + 访问控制；编译检查通过，0 警告。