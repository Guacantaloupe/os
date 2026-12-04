# pacer.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\pacer.sys（219 KB，"QoS Packet Scheduler" 10.0.26100.9818）
.text 81975 字节。**服务名是 `Psched` 而不是 `pacer`**（`Services\pacer` 不存在），Group=**NDIS**，Start=1（boot）。

## 1. 形态

- FileDescription：**QoS Packet Scheduler**
- 导入：**5 DLL / 169 函数** —— ntoskrnl(92) + **NDIS(44)** + **NETIO(26)** + **fwpkclnt(6)** + HAL(1)

## 2. 导入表 -> 机制

1. **NDIS 轻量过滤器（44 个 `NdisF*`）**：`NdisFRegisterFilterDriver`、`NdisFSendNetBufferLists`、
   `NdisFIndicateReceiveNetBufferLists`、`NdisFReturnNetBufferLists`、`NdisFOidRequest`、
   `NdisFSetAttributes`、`NdisFNetPnPEvent`、`NdisFIndicateStatus`、`NdisFRestartFilter`
   —— 标准 LWF 生命周期
2. **NETIO 定时器轮（11 个）**：`RtlInitializeTimerWheel`、`RtlUpdateCurrentTimerWheelTick`、
   **`RtlGetNextExpiredTimerWheelEntry`**、`RtlIndicateTimerWheelEntryTimerStart`、
   `RtlSuspendTimerWheel`/`RtlResumeTimerWheel`、`RtlReturnTimerWheelEntry`、`RtlCleanupTimerWheel*`
   → **这是限速的核心**：不是用 `KeSetTimer`，而是用**定时器轮**（一个 tick 处理成千上万个到期项），
   大量并发流要各自按时隙发送，只有定时器轮能扛
3. **WFP callout（6 个 fwpkclnt）**：`FwpmEngineOpen0`、`FwpmFilterAdd0`/`DeleteByKey0`、
   **`FwpiCalloutRegisterAndAddWithoutDevice0`**、`FwpiCalloutUnregisterAndDeleteByKey0`
   → 不实现自己的过滤层，而是**把 callout 挂到 WFP 已有的层上**
4. **句柄工厂（NETIO）**：`HfCreateFactory`/`HfAllocateHandle32`/`HfFreeHandle32`/`HfDestroyFactory`
   → 给每个"流/管道"分配 32 位句柄（用户态引用它）
5. **统计**：**PCW**（`PcwRegister`/`PcwAddInstance`/`PcwUnregister`）+ ETW + WMI
6. **安全**：手工描述符（`RtlCreateSecurityDescriptor`/`RtlCreateAcl`/`RtlAddAccessAllowedAceEx`/
   `RtlLengthSid`/`RtlLengthRequiredSid`/**`RtlLengthSecurityDescriptor`**）+ `ObGetObjectSecurity`/
   `SeSetSecurityDescriptorInfo`/`ObSetSecurityObjectByPointer`
7. **接口枚举**：`NdisIfGetInterfaceIndexFromNetLuid`、**`GetUnicastIpAddressTable`**（FreeMibTable 配对）
8. 其它：`NmrRegisterProvider`（**它是网络提供方**，不只是客户端）、`RtlInvokeStartRoutines`/`StopRoutines`、
   `ZwNotifyChangeKey`（策略变更即时生效）、`IoIs32bitProcess`

## 3. 串表 —— 调度策略面

```
Traffic Control Global Interface        \Device\Psched    \DosDevices\Psched
Pacer Flow      Pacer Pipe              {6A5FEDA9-9BCE-4da1-94BF-E67D08946119}
ServiceTypeNetworkControl   ServiceTypeBestEffort   ...
MaxOutstandingSends         NonBestEffortLimit
DiffservByteMappingConforming / DiffservByteMappingNonConforming
UserPriorityMapping         DisableRecursionFix
\Registry\Machine\SOFTWARE\Policies\Microsoft\Windows\PSched
```

- **`ServiceType*`** 对应 Windows QoS 的服务类型（BestEffort/ControlledLoad/Guaranteed/NetworkControl…）；
- **`DiffservByteMapping*`**：把 DSCP 字节映射成内部优先级（**802.1p / IP TOS 的处理**）；
- **`NonBestEffortLimit`**：非尽力而为流量占比上限（防 QoS 流量饿死普通流量）；
- **`DisableRecursionFix`**：有个已知的递归缺陷需要修复开关 —— 说明这个驱动历史上踩过**重入**坑。

## 4. 判断

**QoS 包调度器（pacer）**：

1. 作为 NDIS LWF 挂在网卡上，**所有发送方向**的包都经过它；
2. 按 **QoS 服务类型**给包分类（best effort / controlled load / guaranteed / network control）；
3. **限速与整形**用 NETIO 定时器轮：每个流按令牌桶算出的时隙排队，到期批量发出；
4. `Pacer Flow`/`Pacer Pipe` 是它的两层对象（流 → 管道）；
5. DSCP/802.1p 标记按 `DiffservByteMapping*` 映射；
6. 通过 WFP callout 复用已有的网络层，而不是自己实现过滤；
7. `NonBestEffortLimit` 保证 QoS 流量不会占满链路；
8. 策略来自 `Policies\Microsoft\Windows\PSched`，`ZwNotifyChangeKey` 让改动即时生效；
9. PCW 暴露每流统计。

## 5. 已知缺口

- 令牌桶参数与承诺/峰值速率
- 定时器轮的 tick 与批处理预算
- ServiceType → DSCP 的具体映射表
- `DisableRecursionFix` 修的是什么重入
- Pacer Flow/Pipe 的对象布局

## 6. 重写状态

已落地 src/pacer/pacer.c：LWF 骨架 + **定时器轮驱动的时间轮调度器（含到期批量取出）** +
**QoS 服务类型分类 + DSCP 映射** + **令牌桶限速** + **NonBestEffortLimit 约束** + 句柄工厂 +
PCW 计数 + 策略读取；编译检查通过，0 警告。