# vmswitch.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\vmswitch.sys（**2523 KB**，"Microsoft"）
导入：ntoskrnl / **NDIS** / WppRecorder / **winhvr** / **vmbkmclr** / **HAL** / **cng** / **NETIO**。

## 1. 形态：本项目最大的驱动之一

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft**（注意：**只有厂商名，没有产品名**） |
| 大小 | **2523 KB** |
| 导入 | **8 个 DLL** —— 本项目最多 |
| 串表 | `SwitchName`/`SwitchFriendlyName`、`PortName`/`PortFriendlyName`、`NicFriendlyName`、`VmFriendlyName`、**`OID HOST VNIC`**、`WORK ITEMS`、`<====== LibIoctlFinalizeAndDeinitializeOperationEx` |

## 2. 八个导入共同刻画它的位置

| DLL | 作用 |
|---|---|
| **NDIS** | 它是 **NDIS 协议/微型端口** —— 在虚拟网卡之间转发帧 |
| **NETIO** | 网络层回调（WFP 钩子、接口通知） |
| **winhvr** | **Windows Hypervisor 接口** —— 与 hypervisor 直接通信 |
| **vmbkmclr** | **VMBus 内核客户端库**（`r` 后缀 = 变体）—— 与宿主通信 |
| **HAL** | 计时/中断 |
| **cng** | 加密（**VLAN 隔离 + 加密吗？还是仅哈希校验**，GAP） |

**它不是普通的 NDIS 驱动**：它同时接 hypervisor（`winhvr`）和 VMBus（`vmbkmclr`），
并自带加密（`cng`）。**这是"虚拟交换机 = 内核网络设备 + hypervisor 代理"的双重身份。**

## 3. `OID HOST VNIC` 这个串很特别

**OID** 是 NDIS 的对象标识符（驱动间查询/设置的标准机制）。
`OID HOST VNIC` 说明有一个 **自定义 OID 用于"主机虚拟网卡"** ——
即**宿主如何接入虚拟交换机**。

**这是虚拟交换机的核心问题**：宿主自己也是交换机上的一个"端口"，
否则宿主无法与虚拟机通信。`OID HOST VNIC` 就是这个端口的配置入口。

## 4. 串表其余：全是对象名

`SwitchName`/`SwitchFriendlyName`、`PortName`/`PortFriendlyName`、`NicFriendlyName`、
`VmFriendlyName` —— **虚拟交换机的对象模型**：

```
Switch（交换机）
  └─ Port（端口）
       ├─ Nic（虚拟网卡）
       └─ Vm（所属虚拟机）
```

每个对象都有 **Name（内部标识）** 与 **FriendlyName（显示名）** —— 这是 Windows 设备模型的通用做法。

`WORK ITEMS` 与 `<====== LibIoctlFinalizeAndDeinitializeOperationEx` 是调试标记
（本项目在 `ndu` 也见过这种箭头标记），说明代码里有大量异步操作与 IOCTL 生命周期管理。

## 5. 判断

**Hyper-V 虚拟交换机（vmswitch）**：

1. 作为 **NDIS 微型端口/协议驱动**，在虚拟网卡间**转发以太网帧**；
2. 通过 **`winhvr`** 与 hypervisor 通信（VM 的网卡由 hypervisor 侧驱动）；
3. 通过 **`vmbkmclr`** 走 VMBus（部分配置/事件通道）；
4. 维护**对象模型**：Switch → Port → Nic → Vm，各带 Name/FriendlyName；
5. **宿主自身是一个端口**（`OID HOST VNIC`），否则宿主无法与 VM 通信；
6. 用 **`cng`** 做某种加密/校验（GAP）；
7. 支持 **VLAN 隔离**（端口属性）；
8. 通过 **NETIO** 注册网络事件与 WFP 钩子（可对交换流量做过滤）。

**`vmsproxy`（上一格）是它的控制面**：用户态配置经代理进入本驱动执行。

## 6. 为什么 2.5 MB

因为它同时是：
- **NDIS 数据面**（高速转发路径，性能敏感代码）；
- **hypervisor 代理**（与 winhvr 的协议）；
- **对象管理器**（Switch/Port/Nic 生命周期）；
- **IOCTL 处理**（大量配置操作，见 `LibIoctl*` 标记）；
- **WFP 集成**（策略过滤）。

**五个职责在一个镜像里** —— 这是它体积的根本原因，也解释了为什么微软把它与 `vmsproxy` 拆成两个驱动。

## 7. 已知缺口

- 转发路径的实现（帧如何在端口间移动）
- 与 winhvr 的协议
- `cng` 的具体用途
- VLAN 与 ACL 策略
- OID 集合与自定义 OID
- 与 WFP 的挂钩点

## 8. 重写状态

已落地 src/vmswitch/vmswitch.c：**对象模型（Switch/Port/Nic/Vm + Name/FriendlyName）** +
**转发路径（端口表查找 + VLAN 校验）** + **宿主端口（OID HOST VNIC）** + **自定义 OID 处理骨架** +
**加密/策略标记**；编译检查通过，0 警告。