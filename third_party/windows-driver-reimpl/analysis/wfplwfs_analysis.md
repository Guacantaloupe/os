# wfplwfs.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\wfplwfs.sys（"WFP NDIS 6.30 Lightweight Filter Driver"）
服务 Group = **PNP_TDI**。导入 DLL：ntoskrnl / **NDIS** / **NETIO** / **fwpkclnt** / **msrpc**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **WFP NDIS 6.30 Lightweight Filter Driver** |
| 服务 Group | PNP_TDI |
| 导入 DLL | 5 个：ntoskrnl + NDIS + NETIO + **fwpkclnt** + **msrpc** |
| 串表 | `\Device\WFPL2`、`\Device\WFPL2DPConfig`、`NetCfgInstanceId`、接口 GUID `{e7c3b2f0-f3c5-48df-af2b-10fed6d72e7a}`、**`Classify Drop`**、`Insufficient Resources`、`vms_vsmp` |

## 2. 判断：WFP 在 NDIS 里的"落点"

WFP（Windows 过滤平台）是**分层**的：策略由用户态 BFE 管理，实际**执行**分散在内核各处的
**callout** 与**过滤层**。`wfplwfs` 就是其中的 **NDIS 轻量过滤器（LWF）** ——
它挂在每个网卡的上沿，在**数据包路径上**执行 WFP 的许可/阻止决策。

`Classify Drop` 这个串是直接证据：**分类（classify）结果为丢弃**。

## 3. 导入表 -> 机制

1. **LWF 身份**：NDIS 的轻量过滤器模型（`\Device\WFPL2` 是其控制设备，`L2` = Layer 2）
2. **WFP 客户端**：fwpkclnt + NETIO → 向 BFE 注册 callout/过滤层
3. **安全（严格）**：`SeAccessCheckFromStateEx`（**用捕获的访问状态**做检查，不是当前线程）、
   `PsReferencePrimaryToken` + `ObOpenObjectByPointer` + `ZwQueryInformationToken` + `RtlCopySid`、
   **`RtlValidRelativeSecurityDescriptor`**（校验用户态传来的相对 SD 是否合法）
   → 用户态配置接口必须验证描述符，否则是提权面
4. **唤醒计数**：**`PsChargeProcessWakeCounter`/`PsReleaseProcessWakeCounter`**
   → 把**网络活动记到发起进程的唤醒计数**上（功耗归因：哪个进程在唤醒 CPU）
5. **WNF 状态**：`ExSubscribeWnfStateChange`/`ExQueryWnfStateData`/`ExUnsubscribeWnfStateChange`
   → 订阅系统状态变化（网络位置、节能模式等）
6. **用户缓冲**：`MmProbeAndLockPages`/`IoAllocateMdl`/`MmUserProbeAddress`/`ProbeForWrite`/
   `ExRaiseDatatypeMisalignment` → 用户态配置结构严格校验
7. **RPC**：**msrpc** 导入 → 与用户态服务（BFE）之间走 RPC 而不是仅 IOCTL
8. **标识**：`ExUuidCreate` + `NetCfgInstanceId`（网卡实例 GUID，LWF 必须与适配器一一对应）
9. **诊断**：`RtlCaptureStackBackTrace`（**丢弃时抓栈**）、ETW/WMI、`ZwPowerInformation`

## 4. 串表里的环境适配

```
\Registry\Machine\SYSTEM\CurrentControlSet\Control\Class\{4D36E972-...}   ← 网络适配器类键
vms_vsmp                     ← Hyper-V 虚拟交换机相关
\Registry\Machine\System\CurrentControlSet\Control\MiniNT                ← WinPE/MiniNT 环境
```

→ 它在**虚拟交换机**与 **MiniNT（WinPE）** 环境下有不同行为分支。

## 5. 已知缺口

- callout 注册表与各个 WFP 层的挂钩点
- 分类决策的输入（五元组/进程/用户上下文）
- `Classify Drop` 的具体判定组合
- RPC 接口定义
- vms_vsmp / MiniNT 分支的差异

## 6. 重写状态

已落地 src/wfplwfs/wfplwfs.c：LWF 骨架 + **分类/丢弃决策路径** + **安全描述符校验 + SeAccessCheckFromStateEx** +
**进程唤醒计数归因** + WNF 订阅 + 用户缓冲锁页 + NetCfgInstanceId 绑定 + 栈回溯诊断；
编译检查通过，0 警告。