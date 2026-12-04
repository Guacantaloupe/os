# scfilter.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\scfilter.sys（"Microsoft Smart Card Reader Filter Driver"）
导入：ntoskrnl / **WDFLDR（KMDF）**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Smart Card Reader Filter Driver** |
| 导入 | 2 DLL：ntoskrnl + **WDFLDR**（KMDF） |
| 串表 | 一条 GUID 路径、SDDL、`Sc_Filter_%02d`、**`SCFILTER\CID_`** |

## 2. 它是什么：智能卡"卡片追踪"

**智能卡读卡器**（USB CCID 设备）可以有**多个插槽**，也可以**没有卡**。上层
（`scardsvr` 智能卡服务、`WudfUsbccid` 用户态驱动）需要知道**哪张卡插在哪个读卡器**。

`scfilter` 是读卡器栈上的**过滤驱动**，它做**卡的存在性检测与追踪**：
周期性地向读卡器发"卡状态"请求，卡插入/拔出时**创建/删除一个 PDO**。
**这就是为什么系统里会有"智能卡"设备节点** —— `scfilter` 为每张检测到的卡建了 PDO。

## 3. 串表解读

| 串 | 含义 |
|---|---|
| **`SCFILTER\CID_`** | **卡片标识设备的硬件 ID 前缀**：每个检测到的卡成为一个 `SCFILTER\CID_xxx` 设备 |
| `Sc_Filter_%02d` | 设备实例命名（按序号两位补零） |
| `{892EDE5E-BE49-443c-A0B3-005D74F2D69C}\ScFilter` | 设备接口 GUID（供上层枚举） |
| **SDDL `D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;LS)`** | SYSTEM / Administrators / **LocalService** 三类主体全部 `GA`（完全控制） |

**`LS`（LocalService）拿完全控制**说明智能卡服务以 LocalService 运行，且**需要完全控制权**——
因为它要读写卡、管理会话。这与 `vmgid`（`LS` 只有读写执行）形成对比：**智能卡服务权限更高**。

## 4. 判断

**智能卡读卡器过滤驱动（scfilter）**：

1. 作为 KMDF 过滤驱动挂在 CCID 读卡器设备之上；
2. 周期性查询**卡状态**（present/absent/negotiable/mute）；
3. 卡插入时**创建 PDO**（硬件 ID `SCFILTER\CID_...`），拔出时**删除**；
4. 通过设备接口 GUID 暴露给智能卡服务；
5. 设备命名 `Sc_Filter_%02d`（每读卡器一个）；
6. ACL 允许 LocalService 完全控制（服务需要）。

**注意与 `usbccid` 的分工**：`usbccid`（工作单里那个 UMDF 驱动）处理 **CCID 协议**；
`scfilter` 处理**卡的存在性**（在 CCID 之上、卡语义层）。

## 5. 已知缺口

- 卡状态的查询命令与周期
- PDO 硬件 ID 的完整构成（CID 后的内容）
- 多插槽读卡器的处理
- 与 WudfUsbccid 的接口
- 设备接口的定义

## 6. 重写状态

已落地 src/scfilter/scfilter.c：**卡片状态机（absent/present/negotiable/mute）** + **PDO 创建/删除（SCFILTER\CID_ 硬件 ID）** +
**设备命名 Sc_Filter_%02d** + **含 LocalService 全控的 ACL** + 设备接口 GUID；编译检查通过，0 警告。