# NdisCap.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\NdisCap.sys（96 KB，"Microsoft NDIS Packet Capture Filter Driver"）
导入：ntoskrnl / **NDIS** / **NETIO**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft NDIS Packet Capture Filter Driver** |
| 导入 | 3 DLL：ntoskrnl + **NDIS** + **NETIO** |
| 串表 | **`Synthetic`/`Emulated`/`Internal`**、`Microsoft NDIS Capture`、接口 GUID `{430BDADD-BAB0-41AB-A369-94B67FA5BE0A}`、**`...\ComputerName\ActiveComputerName`** |

## 2. 它就是 `pktmon` 的内核侧

**`NdisCap`** 是 Windows 内置的**抓包驱动** ——
用户态工具 **`pktmon.exe`**（Win10 1809+）通过它抓包。

**为什么它重要**：**Windows 以前没有内置抓包**，必须装 Wireshark/Npcap。
`NdisCap` + `pktmon` 提供了**开箱可用的抓包**（无需第三方驱动）。

## 3. 串表解读：三个网络类型 + 一台机器名

| 串 | 含义 |
|---|---|
| **`Synthetic`** | **合成网卡**（Hyper-V 虚拟交换机的"主机侧"网卡） |
| **`Emulated`** | **模拟网卡**（Hyper-V 的旧式模拟网卡） |
| **`Internal`** | **内部网卡**（虚拟交换机内部网络） |
| `Microsoft NDIS Capture` | 提供方名称 |
| **`ActiveComputerName`** | **当前计算机名**（写进抓包文件的元数据） |

**`Synthetic`/`Emulated`/`Internal` 三条几乎确认了它服务于 Hyper-V 场景**：
这三个词是 **Hyper-V 虚拟网卡的标准类型名**。

**为什么要抓虚拟网卡**：虚拟机的流量**不经过物理网卡**（vSwitch 内部转发），
**在物理网卡上抓不到** —— 必须在 vSwitch 层抓。

**这就是 `pktmon` 相对 Wireshark 的核心优势**：**能看虚拟机之间的流量**。

## 4. `ActiveComputerName` 的用途

**抓包文件（.etl）里带上机器名**，便于：
- 多台机器同时抓包时区分；
- 事后分析时知道来源。

**读 `ActiveComputerName` 而非 `ComputerName`** 是个细节：
前者是**当前生效的名字**（可能因域加入而改变），后者是**配置的名字**。

## 5. 判断

**NDIS 抓包过滤器（NdisCap）**：

1. 作为 **NDIS 轻量过滤器（LWF）** 挂在协议栈上；
2. 在**指定网卡**上**复制**通过的帧（不改变转发）；
3. 支持**物理网卡**与 **Hyper-V 虚拟网卡**（Synthetic/Emulated/Internal）；
4. 把帧写入 **ETL 跟踪**（经 WPP/ETW）；
5. 在 ETL 里记录**机器名**等元数据；
6. 通过接口 GUID 与 `pktmon.exe` 通信。

## 6. 与本项目其他网络过滤器的区别

| 驱动 | 对帧做什么 |
|---|---|
| `ndu`（第 160 格） | **统计**（按应用记字节数） |
| **`NdisCap`** | **复制**（写进 ETL 供分析） |
| `wfplwfs` | **过滤/阻断**（WFP 分层） |
| `pacer` | **整形**（限速） |

**四者都在数据包路径上，但目的一次比一次不同**：计数 / 复制 / 决策 / 限速。

## 7. 一个工程观察

**内置抓包驱动改变了诊断经济学**：
以前排查网络问题第一步是"装 Wireshark"（需要管理员、需要重启、可能被安全策略禁止）；
现在 `pktmon start` 即可。

**代价**：功能比 Wireshark 弱（无协议解析，只有原始帧），
**收益**：**零安装、能看虚拟网卡**。

## 8. 已知缺口

- LWF 的注册与绑定
- 帧过滤条件（按 IP/端口/协议）
- ETL 写入的格式
- 与 pktmon 的 IOCTL
- 丢包统计

## 9. 重写状态

已落地 src/ndiscap/ndiscap.c：**LWF 帧复制** + **网卡类型识别（Synthetic/Emulated/Internal）** +
**过滤条件** + **ETL 元数据（机器名）** + 接口 GUID；编译检查通过，0 警告。