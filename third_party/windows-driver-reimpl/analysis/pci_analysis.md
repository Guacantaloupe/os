# pci.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\pci.sys（603 KB，"NT Plug and Play PCI Enumerator" 10.0.26100.6899）
.text 212519 字节（另有 PAGE 段 233505、INIT 10057）。INF：pci.inf -> Class = System。

## 1. 形态

- FileDescription：NT Plug and Play PCI Enumerator
- 导入：**295 个 / 6 个 DLL** —— ntoskrnl(274) + HAL(6) + **PSHED(2)** + WppRecorder(7) +
  **ext-ms-win-ntos-ksr-l1-1-5(6)**
- 段布局特殊：.text 212519 + PAGE 233505（可分页代码，ACPI 方法类操作）+ INIT 10057

## 2. 导入表 -> 十族

1. **配置空间访问**：HalGetBusDataByOffset / HalSetBusDataByOffset / HalTranslateBusAddress / MmMapIoSpaceEx
2. **资源仲裁**（与 acpi.sys 同一套）：RtlAddRange / RtlFindRange / RtlIsRangeAvailable / RtlInvertRangeList /
   RtlGetFirstRange / RtlGetNextRange / RtlIoEncodeMemIoResource / RtlCmEncodeMemIoResource
3. **WHEA 错误处理**：WheaAddErrorSource / WheaConfigureErrorSource / WheaReportHwError / WheaGetErrorSource /
   WheaRemoveErrorSource / WheaLogInternalEvent / WheaInitializeRecordHeader + **PSHED 的
   PshedRetrieveErrorInfo / PshedGetErrorSourceInfo**（平台专用硬件错误驱动接口）
4. **VSL 安全 PCI**：VslGetSecurePciEnabled / VslQuerySecureDevice /
   VslGetSecurePciDeviceBootConfiguration / VslGetSecurePciDeviceAlternateFunctionNumberForVtl0Dma
   （虚拟安全级别下 PCI 设备的 DMA 限制——**设备直通的安全边界**）
5. **KSR 持久内存**（ext-ms-win-ntos-ksr）：KsrPersistMemory / KsrClaimPersistedMemory /
   KsrEnumeratePersistedMemory / KsrGetFirmwareInformation / KsrMdlToMemoryRuns
   → **崩溃前把设备状态持久化到固件可读区域**
6. **EM 能耗模型**：EmProviderRegister / EmProviderDeregister / EmClientRuleEvaluate / EmClientQueryRuleState
7. **Power Framework**：PoFxRegisterDevice / PoFxRegisterDripsWatchdogCallback / PoFxAddDeviceRelation /
   PoFxAddComponentRelation / PoFxRegisterCrashdumpDevice / PoFxPowerOnCrashdumpDevice / PoDirectedDripsSetDeviceFlags
8. **中断**：IoConnectInterruptEx / IoDisconnectInterruptEx / HalGetMessageRoutingInfo /
   HalGetInterruptTargetInformation（**MSI 消息路由**）
9. **热添加/重置**：IoRequestDeviceRemovalForReset / IoDriverProxyCreateHotSwappableWorkerThread /
   IoInvalidateDeviceRelations / IoReserveDependency / IoResolveDependency
10. **调试与诊断**：KdRegisterPowerHandler / KdPowerTransitionEx / KdAcquireDebuggerLock /
    HeadlessDispatch / KeBugCheckEx / VfFailDeviceNode

## 3. 串表（配置策略）

```
PCI(%.2X%.2X)  PCIROOT(%X)  PCI Memory (b=%x)
ReservedResources  AllocationOrder  BiosConfig  IoNotRequired
Interrupt Management\Affinity Policy
DevicePriority  DevicePolicy  GroupPolicy  AssignmentSetOverride
```

这些是**PCI 资源分配的调参面**：分配顺序、BIOS 配置保留、优先级、组策略覆盖。

## 4. 判断

PCI 枚举器是**总线层根枚举器**：

1. 扫描总线/设备/功能（BDF），通过 HAL 读配置空间（`HalGetBusDataByOffset`）；
2. 按 `PCI(%.2X%.2X)` / `PCIROOT(%X)` 生成设备实例路径；
3. 分配 BAR 与中断：区间运算 + MSI 路由 + `Interrupt Management\Affinity Policy`；
4. 用 WHEA + PSHED 报告硬件错误（AER）；
5. **VSL 安全 PCI** 限制 VTL0 设备可 DMA 到的范围（设备直通安全）；
6. 崩溃时用 **KSR** 把设备状态持久化，供固件/下次启动读取；
7. EM 提供能耗模型数据；PoFx 管理组件级电源与 DRIPS。

## 5. 已知缺口

- 配置空间读写的事务层细节（ECAM vs CF8/CFC）
- BAR 分配的精确算法（与 ACPI 仲裁器协作）
- AER 错误的解析与上报策略
- VSL 安全 PCI 的 DMA 重映射表
- KSR 持久化记录格式
- EM 规则定义

## 6. 重写状态

已落地 src/pci/pci.c：BDF 扫描 + 配置空间访问抽象 + 区间运算（与 acpi 同源）+ MSI 亲和策略 +
WHEA 错误源注册 + VSL 安全查询 + KSR 持久化 + EM 注册骨架；编译检查通过，0 警告。
骨架级（212 KB 只取主干）。