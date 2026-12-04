# acpi.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\acpi.sys（863 KB，"ACPI Driver for NT" 10.0.26100.9818）
.text VirtualSize 460199 字节（本项目最大）。无 Class=（由 ACPIE× 服务加载，不是类 INF）。

## 1. 形态

- FileDescription：ACPI Driver for NT
- 导入：300 个 / 5 个 DLL —— ntoskrnl(276) + HAL(12) + WMILIB(2) + WppRecorder(4) + ext-ms-win-ntos-ksr(6)

## 2. 导入表 -> 八个机制族

1. 资源仲裁：RtlAddRange / RtlFindRange / RtlIsRangeAvailable / RtlInvertRangeList /
   RtlDeleteRange / RtlCopyRangeList / RtlIoEncodeMemIoResource + \Control\Arbiters
2. 依赖解析：IoReserveDependency / IoResolveDependency / IoSetDependency / IoTestDependency / IoDuplicateDependency
3. 热添加处理器：KeStartDynamicProcessor / KeRegisterProcessorChangeCallback / KeProcessorGroupAffinity /
   KeSetSystemGroupAffinityThread / KeQuerySystemCpuPartitionAffinity
4. 热节流：PoCreateThermalRequest / PoGetThermalRequestSupport / PoSetThermalPassiveCooling / PoSetThermalActiveCooling
5. WMI 三件套：IoWMIOpenBlock / IoWMIQueryAllData / IoWMIExecuteMethod（ACPIMOFResource）
6. 内核调试器控制：KdEnableDebugger / KdDisableDebugger / DbgCommandString / DbgPrompt / DbgSetDebugFilterState
7. 崩溃与诊断：KeRegisterBugCheckReasonCallback / KeAddTriageDumpDataBlock、IoAllocateErrorLogEntry、
   DbgkWerCaptureLiveKernelDump
8. 其它关键：PoShutdownBugCheck、KeReportCacheIncoherentDevice、KeInitializeTimer2/KeSetTimer2（新定时器 API）、
   IoRegisterBootDriverReinitialization、ZwLoadDriver、MmLockPagableDataSection（可分页段）

HAL 12 个：HalGetMessageRoutingInfo、HalSetBusDataByOffset、HalGetBusDataByOffset、
HalGetMemoryCachingRequirements、HalConvertDeviceIdtToIrql、KeFlushWriteBuffer、KdComPortInUse
—— 直接与芯片组/中断路由打交道。

## 3. 串表

```
\Device\RESOURCE_HUB        \DosDevices\ACPI_ROOT_OBJECT
\Callback\AcpiSimulator     \Callback\PowerState
\Registry\Machine\System\CurrentControlSet\Services\ACPI
\Registry\Machine\System\CurrentControlSet\Control\Arbiters
\Registry\Machine\Hardware\Description\System\MultiFunctionAdapter
ACPI\VEN_%S&DEV_%S&SUBSYS_%S&REV_%04X              ACPI 硬件 ID 模板
ACPI\VEN_%S&CLS_%04I64X&SUBCLS_%04I64X&PI_%02I64X  ACPI 6.0 类 ID 模板
ACPIMOFResource            PCIEXPRESSPOLICY=FORCEDISABLE
SBOSCEVALPOLICY=FORCEDISABLE    AcpiFirmwareWatchDog
```

## 4. 判断

ACPI 驱动是 PnP 的**根枚举器与资源仲裁者**：

1. 解析 ACPI 命名空间（DSDT/SSDT），按 _HID/_CID/_UID 生成 ACPI 硬件 ID（两种模板：传统 VEN/DEV 与 ACPI 6.0 的 CLS/SUBCLS/PI 类 ID）；
2. 为枚举出的设备分配资源：通过 \Control\Arbiters 配置仲裁器，用 Rtl*Range 区间运算求可用窗口；
3. 用 Io*Dependency 表达设备间依赖（如"显卡需要先有 PCI 根"）；
4. 建 \Device\RESOURCE_HUB 作为资源分配中枢，\DosDevices\ACPI_ROOT_OBJECT 为根设备符号链接；
5. 热添加 CPU（KeStartDynamicProcessor）与热节流（Po*Thermal*）；
6. 通过 \Callback\AcpiSimulator 支持 ACPI 模拟（测试用），\Callback\PowerState 订阅电源；
7. 崩溃前 PoShutdownBugCheck 记录关机原因；可诊断性靠 bugcheck 回调 + triage dump；
8. 部分代码放在可分页段（MmLockPagableDataSection），因为 ACPI 方法执行多在 PASSIVE_LEVEL。

## 5. 已知缺口

- AML 解释器（方法执行）的实现
- 资源仲裁算法（窗口切分与优先级）
- _OSI 字符串处理
- 热节流参数映射
- ACPI 6.0 类 ID 的具体位域
- .text 之外的 PAGE 段代码

## 6. 重写状态

已落地 src/acpi/acpi.c：命名空间节点表 + 两种硬件 ID 模板生成 + 资源区间运算（add/find/invert）+
仲裁器配置读取 + 依赖表 + RESOURCE_HUB 设备 + 热节流/热添加骨架 + WMI 注册；
编译检查通过，0 警告。骨架级（460 KB 只取主干，AML 解释器整块记为缺口）。