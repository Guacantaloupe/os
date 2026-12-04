# vwififlt.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\vwififlt.sys（120 KB，"Virtual WiFi Filter Driver"）
导入：ntoskrnl / **NDIS**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Virtual WiFi Filter Driver** |
| 导入 | 2 DLL：ntoskrnl + **NDIS** |
| 串表 | **`{5d624f94-8850-40c3-a3fa-a4fd2080baf3}\vwifimp_wfd`**、**`{5cbf81bf-5055-47cd-9055-a76b2b4e3698}`**、**`SerialNo`/`GlobalSerialNo`/`GlobalSerialNoEx`** |

## 2. "虚拟 WiFi"的两层含义

**`vwififlt`（filter）+ `vwifimp`（miniport）** 是**一对驱动**：

| 驱动 | 角色 |
|---|---|
| **`vwififlt`（本轮）** | **过滤器**：把一块物理无线网卡的帧**复制/分发**给多个虚拟网卡 |
| **`vwifimp`** | **迷你端口**：创建**虚拟无线网卡**，每块看起来是独立的 Wi-Fi 适配器 |

**这使一块物理网卡能同时**：
- **作为客户端连 AP**；
- **作为热点（SoftAP）** 给别的设备；
- **两者同时**（Windows 的"移动热点"就是客户端+AP 并发）。

**这是本项目第二次见到"一物理设备对多逻辑设备"**（第一次：`HidSpi` 相关的情形）。

## 3. `wfd` 的含义

**`vwifimp_wfd`** —— **`WFD` = Wi-Fi Direct**。

**Wi-Fi Direct 让两台设备直接连**（不经 AP）—— 打印机、投屏、文件传输用它。

**所以 `vwififlt` 不只服务 SoftAP，还服务 Wi-Fi Direct**。

**Wi-Fi Direct 在 Windows 上的架构**：
```
Wi-Fi Direct 应用
     ↓
Wi-Fi Direct 虚拟适配器（vwifimp 创建）
     ↓
vwififlt（过滤器：把帧路由到正确的虚拟适配器）
     ↓
物理无线网卡
```

## 4. `SerialNo` / `GlobalSerialNo` 是做什么的

**Wi-Fi 虚拟适配器需要唯一标识**。

- **`SerialNo`** —— 每个虚拟适配器的序号；
- **`GlobalSerialNo`/`GlobalSerialNoEx`** —— **全局序号**（跨所有虚拟适配器）。

**为什么需要"全局"**：**Wi-Fi Direct 的组可以跨物理网卡** ——
一台笔记本有两块无线网卡时，组的标识必须全局唯一。

**这与 `TsUsbFlt` 的 `MaxNumInterfaceGuidRecycle` 是同一类问题**：
**有界资源需要编号与回收**。

## 5. 判断

**虚拟 WiFi 过滤器（vwififlt）**：

1. 作为 **NDIS 轻量过滤器**挂在物理无线网卡上；
2. 把收到的帧**分发**给对应的虚拟适配器（客户端 / SoftAP / Wi-Fi Direct）；
3. 把发自虚拟适配器的帧**合并**到下层的物理网卡；
4. 维护**虚拟适配器 ↔ 物理网卡**的映射（`SerialNo`/`GlobalSerialNo`）；
5. 支持 **`wfd`（Wi-Fi Direct）** 通道；
6. 处理**信道约束**（客户端与 AP 必须在同一信道）。

## 6. 一个物理约束：客户端与热点必须同信道

**这是 SoftAP 最难的约束**：
**Wi-Fi 网卡在同一时刻只能工作在一个信道上**。

**所以**：
- 如果客户端连在**信道 6** 的 AP 上，热点也必须**用信道 6**；
- 如果客户端漫游到**信道 11**，**热点必须跟着换信道** —— 已连接的设备会**断线**。

**这就是为什么 Windows 的移动热点有时会"踢掉"连接的设备** ——
**不是 bug，是射频约束**。

**`vwififlt` 必须处理这个约束**：当物理网卡切换信道时，
通知所有虚拟适配器（它们可能必须重建连接）。

## 7. 与本项目其他"一物理多逻辑"的对照

| 场景 | 驱动 | 逻辑实体 |
|---|---|---|
| **一块无线网卡** | **`vwififlt`/`vwifimp`** | **多个虚拟适配器** |
| 一块 SSD | `spaceport` | 多个存储空间 |
| 一个 USB 控制器 | `usbxhci` | 多个根端口设备 |
| 一个 GPIO 控制器 | `msgpioclx` | 多条引脚 |

**共同的难题都是"资源是共享的，但每个逻辑实体都认为自己独占"。**

## 8. 已知缺口

- 帧分发的具体规则
- 信道切换的通知机制
- Wi-Fi Direct 的组管理
- 虚拟适配器的创建与销毁
- 与 `vwifimp` 的接口

## 9. 重写状态

已落地 src/vwififlt/vwififlt.c：**帧分发与合并** + **虚拟适配器映射（全局序号）** +
**信道约束通知** + **Wi-Fi Direct 通道**；编译检查通过，0 警告。