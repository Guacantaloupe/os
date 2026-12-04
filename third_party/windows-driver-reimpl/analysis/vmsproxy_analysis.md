# vmsproxy.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\vmsproxy.sys（79 KB，"VMSWITCH Proxy Driver"）
导入：ntoskrnl / WppRecorder。串表：`\Device\VmSwitch` + DOS 链接 + SDDL + 两条安全 API。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **VMSWITCH Proxy Driver** |
| 导入 | 2 DLL：ntoskrnl + WppRecorder（**无其他驱动**） |
| 串表 | **`\Device\VmSwitch`**、**SDDL `D:P(A;;GA;;;SY)(A;;GA;;;BA)`**、`IoValidateDeviceIoControlAccess`、`SeConvertStringSecurityDescriptorToSecurityDescriptor` |

## 2. 它是什么：Hyper-V 虚拟交换机的**控制面代理**

**`VMSWITCH`** 指 Hyper-V 的**虚拟交换机**（`vmswitch.sys`，本项目已完成）。
`vmswitch` 是**数据面**：真正在虚拟网卡之间转发以太网帧。

**`vmsproxy` 是控制面**：用户态（`vmms.exe`，Hyper-V 管理服务）通过它**配置**交换机——
创建 vSwitch、加/删端口、设置 VLAN、配置策略。

**所以它只导入 ntoskrnl**：它**不做转发、不碰网卡**，只是**把 IOCTL 转给 `vmswitch`**。

## 3. 串表的关键：安全控制很明确

**SDDL `D:P(A;;GA;;;SY)(A;;GA;;;BA)`** —— 只有 **SYSTEM 与 Administrators**。

**这是合理的**：能改虚拟交换机配置就等于**能改整个虚拟网络的拓扑与策略**——
若普通用户可改，就能把受保护虚拟机的流量引到自己这里。

**同时还用了两个安全 API**：
- `SeConvertStringSecurityDescriptorToSecurityDescriptor`（由 SDDL 构造 ACL）
- **`IoValidateDeviceIoControlAccess`**（每 IOCTL 权限校验）

**这与 `nsiproxy` 的双层保护结构相同**，但这里**连读都不给 Everyone**——
因为虚拟交换机配置本身就是敏感信息（泄露拓扑）。

## 4. 判断

**VMSWITCH 代理（vmsproxy）**：

1. 建 `\Device\VmSwitch` + DOS 链接，ACL 只给 SYSTEM/Administrators；
2. 接收用户态管理服务的 IOCTL；
3. **转给 `vmswitch.sys`** 执行真正的配置操作；
4. 每个 IOCTL 再做权限校验（`IoValidateDeviceIoControlAccess`）；
5. 上报操作结果与状态。

**它与 `vmswitch` 的关系是"控制面/数据面分离"**：
- 数据面：内核内高速转发（不经用户态）；
- 控制面：低频配置，允许经用户态服务。

**这是网络设备的标准架构**（与 NDIS 的 OID 请求、WFP 的 BFE 服务同理）。

## 5. 与本项目其他"代理"的对照

| 驱动 | 代理什么 | 权限 |
|---|---|---|
| `nsiproxy` | 网络配置查询 | **Everyone + AC 可读**，写只给单一服务 |
| **`vmsproxy`** | **虚拟交换机配置** | **只给 SY/BA** |
| `wudfpf` | 内核 ↔ UMDF 宿主 | 按设备 |
| `msrpc` | 内核 ↔ 用户态 RPC | — |

**权限宽窄的差异正是它们敏感度的差异**：
查网络配置人人需要，改虚拟交换机只有管理员该做。

## 6. 已知缺口

- IOCTL 的具体集合
- 与 `vmswitch` 的接口
- 配置的持久化
- 多交换机实例的命名
- 与 `vmms.exe` 的协议

## 7. 重写状态

已落地 src/vmsproxy/vmsproxy.c：**设备创建（SDDL）** + **IOCTL 权限校验（双层）** +
**配置转发骨架（到 vmswitch）** + **配置模型（交换机/端口/VLAN/策略）**；编译检查通过，0 警告。