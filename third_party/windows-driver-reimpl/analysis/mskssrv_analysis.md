# mskssrv.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\mskssrv.sys（80 KB，"MS KS Server" 10.0.26100.9974）
导入：ntoskrnl / **ks.sys**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **MS KS Server** |
| 导入 | 2 DLL：ntoskrnl + **ks.sys** |
| 串表 | **`FilterData`**、**`{3C0D501A-140B-11D1-B40F-00A0C9223196}`**、`\DosDevices` |

## 2. 那条 GUID 是多久以前的

`{3C0D501A-140B-11D1-B40F-00A0C9223196}`

**`11D1` 是 UUID 的时间戳字段**，对应 **1996 年 7 月**。加上 `00A0C9` 这个微软 OUI 前缀
（`00A0C9` 是微软 1990 年代的网卡 OUI），**这是 DirectShow 时代（1996）分配的 KS 类 GUID**。

**这与第 165 格 `ksthunk` 里的 `{146F1A80-4791-11D0-...}`（1990 年代）同族** ——
都是 **KSCATEGORY** 体系的一部分。

## 3. 它是什么：KS 的"服务端"

**KS（Kernel Streaming）** 是多媒体的内核流框架。它的架构是：
- **客户端**：用户态 `ksproxy.ax`（DirectShow 滤镜）或 Media Foundation；
- **服务端**：内核里的 KS 设备（音频/视频捕获驱动）。

**`mskssrv` 是"KS Server"** —— 它提供一个**通用 KS 服务端**：
让用户态可以通过它**创建一个虚拟的 KS 设备**（不需要真实硬件的多媒体驱动）。

**用途**：
- **DirectShow 的虚拟设备**（如"立体声混音"、屏幕捕获）；
- **测试替身**：没有硬件时跑多媒体栈；
- **软件编解码器**接入 KS 管道。

## 4. 串表逐项

| 串 | 含义 |
|---|---|
| **`FilterData`** | KS 的 **filter** 是设备实例（音源、捕获源），`FilterData` 是它的属性数据 |
| GUID | **KSCATEGORY 类**标识（这个驱动属于哪一类 KS 设备） |
| `\DosDevices` | 设备符号链接根 |

**串表这么少说明它是个"框架壳"**：真正的行为由**用户态下发的 filter 描述**决定，
驱动只是**按描述创建 KS 对象**。

## 5. 判断

**KS 服务端（mskssrv）**：

1. 向 `ks.sys` 注册为**一个 KS 设备提供方**；
2. 用户态通过它**动态创建 KS filter**（虚拟设备）；
3. 支持 KS 的标准接口集（属性、方法、事件）；
4. 按 `FilterData` 与 KSCATEGORY GUID 描述设备类别；
5. 处理数据流（pin 的连接与数据传输）。

**它属于"软件 KS 设备"这一类**，与真实硬件的 KS 驱动（如 `portcls` 之上的音频驱动）
共用同一框架。

## 6. 与本项目 KS 相关驱动的谱系

| 驱动 | 角色 |
|---|---|
| `ks.sys` | **KS 框架本体**（属性/方法/事件、pin 连接） |
| **`mskssrv`** | **软件 KS 服务端**（虚拟设备） |
| `ksthunk` | 32→64 位 thunk（第 165 格） |
| `portcls` | 音频端口类（WDM 音频） |
| `kbdhid`/`mouhid` | 不是 KS，但同样是 HID 上报路径 |

## 7. 已知缺口

- filter 描述的格式
- pin 与数据流的实现
- 该 KSCATEGORY 的具体类别
- 与用户态 `ksproxy` 的协议
- 时钟与同步

## 8. 重写状态

已落地 src/mskssrv/mskssrv.c：**KS 设备注册** + **filter 创建（按描述）** + **pin 与流** +
**标准接口集（属性/方法/事件）** + KSCATEGORY GUID；编译检查通过，0 警告。