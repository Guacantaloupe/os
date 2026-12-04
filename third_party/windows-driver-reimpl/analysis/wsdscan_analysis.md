# WSDScan.sys 逆向分析记录

目标文件：`C:\Windows\system32\DriverStore\FileRepository\sti.inf_amd64_312bafb486f400d1\WSDScan.sys`（60 KB，PE32+ x86-64，10.0.26100.9974，~75 个函数，纯 ntoskrnl 导入）
身份：**WSD（Web Services for Devices）扫描设备功能驱动**（"Web Service Based Scan Device Driver"）——与 WSDPrint.sys 同族的引用计数 IRP 重定向器 + 完整 PNP 状态机 + 精细电源状态机 + WPP/ETW 跟踪提供方。

## 分发注册（DriverEntry 0xb078，INIT 节）

- GS cookie 初始化（0xb044，fastfail 6）
- 保存注册表路径到全局 UNICODE_STRING（'WsDS' 池标签 0x53447357，长度+2，失败 0xC000009A）
- 0x9ec0：MmGetSystemRoutineAddress 动态解析 5 个跟踪 API（见下）
- 0x9e30：WPP 注册块初始化（见"跟踪基础设施"）
- 分发表：CREATE=0x9300、CLOSE=0x9280、READ/WRITE=0x93a0（共享）、DEVICE_CONTROL=0x1840（.text 非分页）、PNP=0x94b0、POWER=0xa5e0、SYSTEM_CONTROL=0x9cd0、AddDevice=0x9010（DriverExtension+8）、Unload=0x9d70

## AddDevice（0x9010，PAGE，带 SEH）

1. IoCreateDevice(ext=0x190, name=NULL, type=**0x22 FILE_DEVICE_SCANNER**, characteristics=0x100 FILE_DEVICE_SECURE_OPEN, exclusive=FALSE)
2. 扩展初始化：签名 **'WsSF'** (0x46537357)@+0x00；FDO@+0x08；PDO@+0x10；LowerDevice@+0x18；State=0@+0x20；SavedState=0@+0x24；接口名 US@+0x28；Accepting=0@+0x38；IRP 队列@+0x40（自链）；自旋锁@+0x50；事件1@+0x58（refs→0 置位）；事件2@+0x70（refs→1 置位）；References=1@+0x88；+0x8c=0；SystemPowerState=1(PowerSystemWorking)@+0x90；DevicePowerState=4(D3)@+0x94
3. FDO Flags：bts 0xd（DO_POWER_PAGABLE）+ or 0x4（DO_BUFFERED_IO）
4. PoSetPowerState(FDO, DevicePowerState, PowerDeviceD3)——初始报告 D3
5. IoAttachDeviceToDeviceStack(FDO, PDO)，失败→IoDeleteDevice+0xC000000E
6. IoRegisterDeviceInterface(PDO, **GUID_DEVINTERFACE_STI {6bdd1fc6-810f-11d0-bec7-08002be2092f}**（.rdata 0x55e8 实测）, NULL, &ext->0x28)，失败→IoDetachDevice+IoDeleteDevice+RtlFreeUnicodeString
7. 清 DO_DEVICE_INITIALIZING

## 核心机制

### 引用计数（ext+0x88，初值 1）
- 获取 0x1c2c：lock xadd +1；1→2 时 KeClearEvent(ext+0x70)
- 释放 0x1be4：lock xadd −1；→1 置位 ext+0x70（空闲）；→0 置位 ext+0x58（排干）
- QUERY_STOP/QUERY_REMOVE 等 ext+0x70；REMOVE 双重释放后等 ext+0x58

### IRP 队列（READ/WRITE 共享入口 0x93a0）
- ext+0x38(Accepting)==0 → 入队 0x1e3c：栈 Control|=SL_PENDING_RETURNED；锁内 xchg 装取消例程 0x1770；处理取消竞态（已取消则直接 CANCELLED 完成）；经 **IRP+0xa8**（Tail.Overlaid.Thread/AuxiliaryBuffer 复用为 LIST_ENTRY）尾插 ext+0x40；返回 PENDING
- Accepting!=0 → READ/WRITE 立即完成 SUCCESS/0 字节；DEVICE_CONTROL → 0xC0000010；state==6 → 0xC000000E；其他 major → 0xC0000001
- 取消例程 0x1770：放取消锁→锁内摘链→IoStatus=0xC0000120→完成
- 排空引擎 0x1c68：循环摘头→清取消例程→已取消的挂到局部链表末尾统一 CANCELLED；未取消的：Accepting==2 → 0xC000000E 完成，否则调 0x93a0 实际处理；遇 PENDING 停止

### DEVICE_CONTROL（0x1840，无 IOCTL 码检查）
任何 IOCTL 一律视为"取消本文件对象的挂起 IRP"：引用+1 → 锁内遍历队列，匹配 **栈+0x30 FileObject**（当前 IRP 栈 vs 队列 IRP 栈）→ 摘出挂局部链 → 全部 0xC0000120 完成 → 本 IOCTL 完成 SUCCESS → 引用−1。

### PNP（0x94b0）——状态机：0 初始 / 1 已启动 / 2 查询停止 / 3 停止 / 4 查询移除 / 5 意外移除 / 6 已移除
- state==6 → 0xC000000E（所有 minor）
- **START(0)**：0x9984 同步下传（拷栈+完成例程 0x1bb0+事件等待）→ 成功后 0x9a54：遍历翻译后资源列表（仅 WPP 日志，无行为）；PoSetPowerState(FDO, DevicePowerState, D0)；IoSetDeviceInterfaceState(TRUE)；写两个注册表值（0x1464：IoGetDevicePropertyData 取 PNPX 属性 {656a3bb3-ecc0-43fd-8477-4ae0404a96cd},0x1005 → 值 "CreateFileName"；pid 0x3000 → 值 "PNPX_FriendlyName"，写入设备硬件键）；0x19ec：开 \Registry\Machine\System\CurrentControlSet\Control\StillImage\ServerSettings 写 **ShutdownIfUnusedDelay(DWORD)=0**；state→1、Accepting=1、排空队列
- **QUERY_REMOVE(1)**：0x1760 stub 成功；Accepting=0；SavedState=state、state=4 → 汇合点 0x978e：释放引用、等 ext+0x70、置 SUCCESS 下传
- **REMOVE(2)**：Accepting=2；排空；IoSetDeviceInterfaceState(FALSE)；SavedState=state、state=6；双重释放引用；KeWaitForSingleObject(ext+0x58)；完成 SUCCESS；下传；IoDetachDevice；RtlFreeUnicodeString(ext+0x28)；IoDeleteDevice
- **CANCEL_REMOVE(3)**：state==4 → 同步下传 → state=SavedState、Accepting=1、排空
- **STOP(4)**：SavedState=state、state=3；置 SUCCESS 后下传（引用跨过下传后释放）
- **QUERY_STOP(5)**：stub 成功；Accepting=0；SavedState=state、state=2 → 同 QUERY_REMOVE 汇合：释放引用、等 ext+0x70、置 SUCCESS 下传
- **CANCEL_STOP(6)**：state==2 → 同步下传 → state=SavedState、Accepting=1、排空
- **QUERY_CAPABILITIES(9)**：栈+0x08 取 DEVICE_CAPABILITIES*，Version(+0x02)!=1 或 Size<0x40 → 0xC0000001；同步下传后把 0x40 字节能力拷到 **ext+0xe8**
- **QUERY_PNP_DEVICE_STATE(0x14=20)**：同步下传；若 ext+0x8c!=0 → IoStatus.Information|=2；SUCCESS
- **SURPRISE_REMOVAL(0x17=23)**：Accepting=2、排空、SavedState=state、state=5、禁接口、SUCCESS 后下传
- 其他 minor → 跳栈下传（CurrentLocation++、栈+0x48、IofCallDriver）

### POWER（0xa5e0）——栈字段：Type@+0x10（0=系统/1=设备）、State@+0x18（MinGW wdm.h 实测 SystemContext@+0x08 对齐所致）
- state==6 → PoStartNextPowerIrp+完成 0xC000000E；state==0 → PoStartNext+跳栈+PoCallDriver
- minor 0/1（含 WAIT_WAKE）→ 0xa788：PoStartNextPowerIrp+跳栈+PoCallDriver
- minor 2 SET_POWER：Type==系统 → 0xa8d8；Type==设备 → 0xa428
  - 0xa8d8（系统）：记录 State→ext+0x90；SL_PENDING_RETURNED+拷栈+完成例程 0x2330（成功→0x2494）+PoCallDriver → PENDING
  - 0xa428（设备）：若 ext+0x128 挂起 IRP 存在且其 minor==2 且新 State==D0 → 完成挂起 IRP（PoStartNext+完成+清除）；目标 State<当前 ext+0x94（升电）→ 拷栈+完成例程 0x21c0 下传；否则（降电）→ 0x2610 排队工作项（回调 0xa2f0）
- minor 3 QUERY_POWER → 0xa7dc：Type==系统 → 0xa8d8；设备 D0 → 0x23c8 直接成功；设备非 D0 → 工作项（回调 0xa2a0=排空+0x23c8）
- **0x23c8 FinishPowerIrp**：minor!=2 且状态成功 → 完成后 0xa788 继续下传；否则 PoStartNextPowerIrp+完成
- **0x2494**：读 State（关机/目标态 1-4），按 ext+0xe8 能力缓存校验（devExt+0x114 上限 + ext+0xf8 表 + ext+0xec 唤醒位，**校验细节 GAP**）→ 存原 IRP 到 ext+0x128 → PoRequestPowerIrp(PDO, minor, 计算态, 回调 0x2290, ext)；**0x2290 与旧式 REQUEST_POWER_COMPLETE 五参签名完全吻合**（r9=Context=ext ✓，栈第 5 参 IoStatusBlock 取状态 ✓）：完成 ext+0x128 存根（状态回传+PoStartNext+完成+清零）
- **0xa2f0 系统电源工作项**：更新 ext+0x94=新系统态；若变化：PoSetPowerState(FDO, DevicePowerState, 新态)；到 D0 → Accepting=1+排空；最后 0x23c8 完成原 IRP
- **0x2610 工作项排队**：0x28 字节上下文（'WsDS'）{设备, IRP, minor, 回调, workitem}；SL_PENDING_RETURNED；IoQueueWorkItem(0xaa60)；0xaa60 蹦床：调回调→IoFreeWorkItem→ExFreePool
- **0xa9f0 静默**：Accepting=0；引用−2；等 ext+0x70；引用+2

### WMI SYSTEM_CONTROL（0x9cd0）
state==6 → 0xC000000E；否则跳栈下传。驱动自身 WMI 走 IoWMIRegistrationControl 注册块（见下）。

## 跟踪基础设施（WPP/ETW，约占代码量 40%，全部可剔除）

- 0x9ec0 经 MmGetSystemRoutineAddress 解析：**PsGetVersion→0x60d0、WmiTraceMessage→0x60c8、WmiQueryTraceInformation→0x60e0、EtwRegisterClassicProvider→0x60c0、EtwUnregister→0x60e8**；PsGetVersion>=6 → state=4（ETW 经典提供方），否则 state=2（IoWMIRegistrationControl 注册块 0x140006100，回调 0xa010 应答 QueryAllData/枚举跟踪上下文）
- 所有间接调用经 **CFG 蹦床 0x28c0/0x2920**（`jmp [0x8138]` = __guard_dispatch_icall_fptr；DllCharacteristics GUARD_CF）；fothk 节仅 2 个真实 thunk
- 0x1020/0x1f84/0x1fe8/0x2034 = WPP 字符串选择器；0x118c-0x20b4 = 各级别日志助手；0x1f50 = ETW EnableCallback（写级别/关键字到控制块）
- 提供方 GUID {8a7bba18-7bad-3971-c24a-016ef840e579}（.rdata 0x5628）
- 重写策略：按方法论第 3/11 条整块剔除，不影响行为契约

## 已知缺口（诚实记录）

- 0x2494 的电源能力校验位操作（ext+0xec 位移、ext+0xf8 表项语义）只还原到"按能力验证目标态，非法→0xC0000001"，逐位语义 GAP
- 0x19ec 写 ShutdownIfUnusedDelay=0 的意图（每次 START 重置全局 WSD 关闭延迟）按观察记录，未找到条件分支
- WMI 回调 0xa010 的 QueryAllData 输出结构（0x30 头+GUID 匹配+0x20 条目，0x81000 魔数）为 WPP 内部协议，重写略
- ext+0x8c 字节标志在 QUERY_PNP_DEVICE_STATE 有测试（置位则 Information|=2，疑为 PNP 问题态上报），但全二进制未见写入点，来源 GAP
- CRT 噪音：memcpy/memset 六份 SSE 变体、__security_check_cookie、cpuid 特性初始化、GS 处理器，均按惯例剔除

## 符号地址表（PDB 实证，第 64 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`40001010 |
| PnPMinorFunctionString | 00000001`40001020 |
| WPP_SF_ | 00000001`4000118c |
| WPP_SF_D | 00000001`400011b8 |
| WPP_SF_DD | 00000001`40001200 |
| WPP_SF_Dd | 00000001`40001258 |
| WPP_SF_SD | 00000001`400012b0 |
| WPP_SF_SDD | 00000001`4000132c |
| WPP_SF_q | 00000001`400013b8 |
| WPP_SF_s | 00000001`40001400 |
| WSDScanAddDevPropToReg | 00000001`40001464 |
| WSDScanCanStopDevice | 00000001`40001760 |
| WSDScanCanRemoveDevice | 00000001`40001760 |
| WSDScanCancelQueued | 00000001`40001770 |
| WSDScanCleanup | 00000001`40001840 |
| WSDScanDisableWIAServiceAutoShutdown | 00000001`400019ec |
