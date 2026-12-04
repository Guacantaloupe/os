# storport.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\storport.sys（2.50 MB，"Microsoft Storage Port Driver" 10.0.26100.9974）
.text VirtualSize **1381891 字节（约 1.32 MiB）** —— **本项目最大的代码段**。
无自有 INF（inbox；17 个 SCSIAdapter 类迷你端口包依赖它）。

## 1. 形态

- FileDescription：Microsoft Storage Port Driver
- 导入：**372 个 / 4 个 DLL** —— ntoskrnl(352) + HAL(2) + **ksecdd(17)** + KSR(1)

## 2. 导入表 -> 机制（十族）

1. **SRB 抽象**：串表 "Translate SCSI_REQUEST_BLOCK" / "Translate STORAGE_REQUEST_BLOCK result"
   → 把旧 SCSI_REQUEST_BLOCK 与新 STORAGE_REQUEST_BLOCK **双向翻译**（兼容两代迷你端口）
2. **取消安全队列 + 中断锁**：IoCsqInitialize/InsertIrp/RemoveNextIrp、
   KeAcquire/ReleaseInterruptSpinLock、IoConnectInterruptEx/IoDisconnectInterruptEx、IoGetAffinityInterrupt
3. **WHEA（设备驱动侧）**：WheaAddErrorSourceDeviceDriverV1 / WheaReportHwErrorDeviceDriverEx /
   WheaReportFatalHwErrorDeviceDriverEx / WheaRemoveErrorSourceDeviceDriver / WheaErrorSourceGetState
   → **存储设备自己上报硬件错误**（不只 pci.sys 那条路）
4. **ksecdd 全套 17 个**：BCryptOpenAlgorithmProvider/CreateHash/HashData/FinishHash/DestroyHash/GetProperty/
   SetProperty/**GenerateKeyPair/FinalizeKeyPair/ImportKeyPair/ExportKey/DeriveKey/SecretAgreement**/
   DestroySecret/DestroyKey/**GenRandom**
   → 不只是哈希，包含**非对称密钥生成、密钥导入导出、ECDH 密钥协商、随机数** ——
   典型用途：**BitLocker / eDrive / 加密硬盘的会话密钥协商**
5. **PCW 性能计数器**：PcwRegister / PcwAddInstance / PcwUnregister（存储性能统计）
6. **Power Framework（组件级）**：PoFxRegisterDevice / ActivateComponent / IdleComponent /
   **IssueComponentPerfStateChange** / **SetComponentResidency** / **SetComponentLatency** /
   **RegisterComponentPerfStates** / CompleteDirectedPowerDown / RegisterCrashdumpDevice
7. **NUMA 亲和**：KeQueryNodeActiveAffinity2 / SetSystemGroupAffinityThread / IoQueueWorkItemToNode /
   MmAllocateContiguousNodeMemory（每节点分配连续内存）
8. **DMA**：IoGetDmaAdapter、MmGetPhysicalAddress、MmMapIoSpaceEx、MmMapLockedPagesSpecifyCache、
   MmProtectMdlSystemAddress、KeGetRecommendedSharedDataAlignment
9. **设备转储**：串表 DeviceDumpMaxSize / DeviceDumpLevel / DeviceDumpVendorGPLogAddress
   → 迷你端口崩溃时**从设备抓取厂商日志**写入转储
10. **其它**：KseRegisterShim/KseUnregisterShim（兼容层）、EmClientQueryRuleState、
    IoGetAdapterCryptoEngineExtension（**加密引擎扩展**）、ZwQueryLicenseValue、
    RtlInterlockedSet/ClearBitRun、SList、AVL/普通通用表、Etw/Pcw/WMI

## 3. 串表

```
PowerCycleCount        Storport
Translate SCSI_REQUEST_BLOCK        Translate STORAGE_REQUEST_BLOCK result
RaidpAdapterDpcRoutine              DeviceDumpVendorGPLogAddress
\Registry\Machine\System\CurrentControlSet\Control\Storage\StorageTelemetry
DeviceDumpMaxSize      DeviceDumpLevel
kDiskPeripheral        TapePeripheral        PrinterPeripheral
```

`kDiskPeripheral/TapePeripheral/PrinterPeripheral` 是**外设类型分类**（磁盘/磁带/打印机），
不同类走不同的 SRB 路径。`StorageTelemetry` 键是遥测配置。

## 4. 判断

存储端口驱动（storport）是**存储栈的中枢**：

1. 接收文件系统/类驱动的 SRB，翻译成迷你端口认识的形式，再下发到 HBA；
2. 管理队列、超时、复位、错误上报（WHEA 设备侧）；
3. **组件级电源与性能态**（PoFx 的 latency/residency/perf-state），NVMe 类设备按需升降；
4. NUMA 感知：按节点分配连续内存、把工作项排到节点上；
5. **加密引擎扩展 + ksecdd 非对称密钥** → 支持自加密硬盘（SED/eDrive）的密钥协商；
6. PCW 计数器 + 遥测 + 设备转储（厂商日志进 dump）；
7. KseShim 兼容层处理旧迷你端口的已知缺陷。

## 5. 已知缺口

- SRB 两代结构的字段级翻译表
- 队列深度与超时的动态调整算法
- PoFx 组件划分（每队列一个组件？）
- SED 密钥协商流程
- 设备转储的采集协议
- 遥测项定义

## 6. 重写状态

已落地 src/storport/storport.c：SRB 两代结构 + 翻译骨架 + 取消安全队列 + 每节点工作项 +
**PoFx 组件注册/性能态** + ksecdd 密钥协商路径 + PCW 计数器注册 + 设备转储参数 + 外设类型分类；
编译检查通过，0 警告。**骨架级**（2.5 MB 文件、1.32 MiB 代码只取主干）。