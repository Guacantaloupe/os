# umbus.sys 逆向分析记录

目标文件：`C:\Windows\system32\DriverStore\FileRepository\umbus.inf_amd64_914dd46b4b013b1b\umbus.sys`（88 KB，"User-Mode Bus Enumerator"）
`.text` **9386 字节**。服务 Group = **Extended Base**，Start=3（demand）。
**注意：本机 `system32\drivers\umbus.sys` 不存在**，只存在于 DriverStore —— 工作单路径陷阱的一例。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **User-Mode Bus Enumerator** |
| 导入 | **2 个 DLL / 20 个函数** —— ntoskrnl(15) + **WDFLDR(5)** |
| 模式 | **KMDF**（`WdfVersionBind`/`WdfLdrQueryInterface` 动态加载器模式） |
| 串表 | `UMB\UMBUS`、`Identity`、`NodeID`、`InterfaceGUIDs`、`RootBus`、`UMBROOT(0)` |

## 2. 它是什么：用户态总线（UMB）的枚举器

**UMB（User-Mode Bus）** 是 Windows 提供给用户态驱动框架（UMDF）的一种总线：
用户态程序可以**向内核报告"我有一条虚拟总线，上面挂着这些设备"**，内核再按需为这些设备加载驱动。

`umbus` 就是这个**枚举器**：它把用户态描述的"节点"变成真正的 **PDO（物理设备对象）**，
PnP 才能在上面加载驱动。

**串表直接给出概念模型**：
- `UMB\UMBUS` —— 硬件 ID 前缀
- `Identity` —— 节点身份信息
- **`NodeID`** —— 节点编号（总线上的一个设备）
- **`InterfaceGUIDs`** —— 节点暴露的设备接口 GUID 列表
- `RootBus` / **`UMBROOT(0)`** —— 根总线的实例 ID

## 3. 为什么只有 20 个导入

**KMDF 驱动通过 WDFLDR 绑定表调用 WDF API**，所以 ntoskrnl 直接导入很少（15 个），
真实调用（`WdfDeviceCreate`/`WdfPdoInitAllocate` 等）在运行时解析。
**导入少不代表取证不全**——这是 KMDF 的形态特征。

15 个 ntoskrnl 导入里值得注意的是：
`ExUuidCreate` + `RtlStringFromGUID`/`RtlGUIDFromString`（**生成并格式化节点 GUID**）、
`IoSetDevicePropertyData`（把 Identity 写成设备属性）、
**`IoReportTargetDeviceChangeAsynchronous`**（节点变化时**异步**通知 PnP，避免在枚举路径上阻塞）、
`RtlAnsiCharToUnicodeChar`（ANSI 名字转宽字符）、`IoWMIRegistrationControl`。

## 4. 判断

**用户态总线枚举器（umbus）**：

1. 作为 KMDF 的**总线驱动**，暴露 `RootBus`（实例 ID `UMBROOT(0)`）；
2. 用户态框架通过 KMDF 接口报告节点（NodeID + Identity + InterfaceGUIDs）；
3. 驱动为每个节点建 **PDO**，硬件 ID 为 `UMB\UMBUS` 加节点标识；
4. 用 `ExUuidCreate` 给节点生成 GUID，`IoSetDevicePropertyData` 把 Identity 写入设备属性；
5. 节点增删时 `IoReportTargetDeviceChangeAsynchronous` 通知 PnP **重新枚举**（异步，不阻塞）；
6. PnP 随后为这些 PDO 加载对应驱动——这就是"用户态定义设备、内核照单加载"的机制。

## 5. 已知缺口

- 节点描述的二进制格式（Identity 与 InterfaceGUIDs 的排布）
- PDO 硬件 ID / 兼容 ID 的完整构造
- 节点的生命周期（谁决定移除）
- KMDF 队列与 PDO 创建的对应
- 与 UMDF 宿主进程的通信协议

## 6. 重写状态

已落地 src/umbus/umbus.c：**总线上下文（RootBus/UMBROOT(0)）** + **节点表（NodeID + Identity + GUID）** +
**PDO 创建骨架 + 硬件 ID 构造** + **GUID 生成与设备属性写入** + **异步设备变化通知**；
KMDF 注册（`wdf.h` 不在头文件集内）记录为 GAP。编译检查通过，0 警告。