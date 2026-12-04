# NetAdapterCx.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\NetAdapterCx.sys（391 KB，"Network Adapter Class Extension for WDF"）
导入：ntoskrnl / **WDFLDR** / **NDIS** / WppRecorder / **NETIO**。

## 1. 形态：**NDIS 的 KMDF 包装层**

| 证据 | 实测 |
|---|---|
| FileDescription | **Network Adapter Class Extension for WDF** |
| 导入 | 5 DLL：ntoskrnl + **WDFLDR** + **NDIS** + WppRecorder + **NETIO** |
| 串表 | **`ms_fragment_*`/`ms_packet_*` 一整套元数据键**、`NxAdapter::InitializePowerManagement` |

## 2. 它是 **KMDF 类扩展**，让网卡驱动写得更少

**本项目已记录多个 KMDF 类扩展**：
`SerCx`/`SerCx2`（308）、`spbcx`、`msgpioclx`、`UcmCx`、`UdeCx`、`HidSpiCx`。

**而 `NetAdapterCx` 是"网络适配器"的类扩展** ——
**它的价值在于**取代"直接写 NDIS 迷你端口"**。**

**对比**：
| 方式 | 驱动要写的代码 |
|---|---|
| **传统 NDIS 迷你端口** | **注册、OID 处理、队列、电源、统计**（几百行样板） |
| **NetAdapterCx 客户端** | **只写收发与硬件访问** |

**而 `NetAdapterCx` 内部**就是 NDIS** ——
**所以它是"KMDF 风格的 NDIS 封装"。**

**这是"框架套框架"** ——
**KMDF（`Wdf01000` 341）在上面，NDIS（`NDIS` 338）在下面。**

## 3. 那套 `ms_fragment_*` / `ms_packet_*` 是**网络数据包的元数据模型**

**`NetAdapterCx` 最核心的创新是**重新设计了数据包模型**：**

| 类型 | 含义 |
|---|---|
| **`NET_PACKET`** | **一个网络包**（不再是 `NET_BUFFER_LIST`） |
| **`NET_FRAGMENT`** | **包的一个片段**（缓冲） |
| **`NET_RING`** | **环形容器**（包或片段） |

**而那些 `ms_*` 键是**元数据字段名**：

| 键 | 含义 |
|---|---|
| **`ms_fragment_virtualaddress`** | 片段的虚拟地址 |
| **`ms_fragment_logicaladdress`** | 物理/逻辑地址（DMA 用） |
| **`ms_fragment_mdl`** | MDL（内存描述符链） |
| **`ms_fragment_netmemory`** | NetMemory 对象 |
| **`ms_packet_hash`** | **包的 RSS 哈希** |
| **`ms_packet_ieee8021q`** | **VLAN 标签** |
| **`ms_packet_wifiexemptionaction`** | **Wi-Fi 豁免动作** |

**为什么需要"元数据字段"机制**：
**因为不同驱动需要不同的附加信息（哈希、VLAN、时间戳、校验和）。**

**传统 NDIS 用**固定的 `NET_BUFFER_LIST` 控制块** ——
**要加字段就得改 ABI。**

**而 `NetAdapterCx` 用**可扩展的元数据表** ——
**驱动注册需要的字段，框架按名分配偏移。**

**这是"可扩展的结构"设计** ——
**与 `FltMgr`（335）的上下文、`storport` 的 SRB 扩展同族，
但 `NetAdapterCx` 做得更彻底（按名注册）。**

**这是本项目"结构演进"的最现代方案** ——
**而它解决了 NDIS 长期以来的 ABI 僵化问题。**

## 4. `*NumRssQueues` 与 RSS

**`*NumRssQueues`** —— **RSS 队列数**（`*` 前缀表示它是可查询的注册表值）。

**RSS（Receive Side Scaling）** 本项目在 `fse`（304）见过。

**而 `NetAdapterCx` 把 RSS 变成了**框架管理的** ——
**驱动只需声明队列数，框架处理分发。**

**这与 `stornvme`（327）的"每 CPU 队列"同族：
用并行队列消除争用。**

**而 `NetAdapterCx` 的 NET_RING 模型**天生适合 RSS** ——
**每个 CPU 一个环，无锁收发。**

## 5. `NxAdapter::InitializePowerManagement` 的 C++ 名字

**注意这条串的格式**：
```
NxAdapter::InitializePowerManagement
```

**`::` 是 **C++ 作用域解析符** ——
**所以 `NetAdapterCx` 是**用 C++ 写的**。**

**而这是本项目**第一次确认某个驱动用 C++**（其他都是 C 或不可判断）。**

**为什么 KMDF 类扩展用 C++**：
**因为 KMDF 的对象模型（`WDFOBJECT` 的继承与引用计数）
天然适合 C++ 的类与 RAII。**

**而 `WUDFRd`（352）的源码路径里有 `object.hpp`** ——
**也印证了 WDF 家族用 C++。**

**这是"语言选择反映框架设计"的例子** ——
**KMDF 的早期版本就允许 C++ 客户端，
而类扩展本身用 C++ 实现。**

## 6. 判断

**网络适配器类扩展（NetAdapterCx）**：

1. 作为 **KMDF 类扩展**，简化网卡驱动开发；
2. 内部封装 **NDIS**（所以它是 NDIS 客户端 + KMDF 类扩展）；
3. 提供 **NET_PACKET/NET_FRAGMENT/NET_RING** 新数据包模型；
4. 用**可扩展元数据表**（`ms_packet_*`/`ms_fragment_*`）；
5. 框架管理 **RSS**（`*NumRssQueues`）；
6. 框架管理**电源**（`InitializePowerManagement`）；
7. **用 C++ 实现**（`::` 作用域符为证）。

## 7. 一个"框架演进"的完整阶梯

**网卡驱动的写法在本项目呈现三代**：

| 代 | 方式 | 例子 |
|---|---|---|
| **第一代** | **直接写 NDIS 迷你端口** | `netvsc`、`kdnic`、`bthpan`（293） |
| **第二代** | **NDIS 中间/过滤驱动** | `NdisImPlatform`（296）、`l2bridge` |
| **第三代** | **NetAdapterCx 客户端** | **（未来）** |

**而 `NetAdapterCx` 的价值是"第三代更少代码"** ——
**因为第一代的样板（OID、队列、电源）都由框架承担。**

**这与 `SerCx2`（308）的故事完全平行**：
**`SerCx` 1.0 给框架、驱动填逻辑；
`SerCx2` 给逻辑、驱动只填硬件原语。**

**所以 Windows 的类扩展策略是一致的**：
**把样板代码从驱动搬到框架，一代比一代搬得多。**

**这是"渐进式抽象"的工程策略** ——
**而不是"推倒重来"。**

**本项目"三代并存"的记录至此有：
网卡（NDIS 迷你端口 → 中间驱动 → NetAdapterCx）、
串口（`serial.sys` → `SerCx` → `SerCx2`）、
存储（`ataport` → `storport` → `spaceport`）。**

**三个领域、同一模式** ——
**这是本项目关于"框架演化"最系统的观察。**

## 8. 已知缺口

- NET_RING 的实现
- 元数据表的分配
- RSS 的队列管理
- 与 NDIS 的接口
- 电源状态机

## 9. 重写状态

已落地 src/netadaptercx/netadaptercx.c：**NET_PACKET/FRAGMENT/RING 模型** +
**可扩展元数据表** + **RSS 队列** + **电源管理** + NDIS 桥接；编译检查通过，0 警告。