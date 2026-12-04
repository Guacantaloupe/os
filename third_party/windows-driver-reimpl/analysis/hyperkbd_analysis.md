# hyperkbd.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\hyperkbd.sys`（61.3 KB，Hyper-V 合成键盘）`.text` 7415 字节。

## 串表给出的契约

```
\Registry\Machine\System\CurrentControlSet\Services\kbdclass\Parameters\
    KeyboardDataQueueSize
\Registry\Machine\System\CurrentControlSet\Services\hyperkbd\Parameters\
    CrashOnCtrlScroll / Dump1Keys / Dump2Key
\hyperkbd\crashdump
```

## 导入表（16 项）

| 类别 | 导入 |
|---|---|
| 注册表 | `RtlQueryRegistryValues`（`RtlQueryRegistryValuesEx` 动态解析）、`ZwOpenKey`、`ZwQueryValueKey`、`ZwClose` |
| 崩溃 | **`KeBugCheckEx`** |
| 定时/延迟 | `KeInitializeTimer`、`KeSetTimer`、`KeInitializeDpc` |
| IRQL | `KfRaiseIrql`、`KeLowerIrql`（ISR 里抬到 DIRQL 处理） |
| 其他 | `KeInitializeEvent`、`KeWaitForSingleObject`、`RtlGetVersion`、`MmGetSystemRoutineAddress`、`ExAllocatePool2`/`FreePoolWithTag` |

## 结构判断

**Hyper-V 合成键盘驱动**，除常规键码上报外，实现两组特殊功能：

1. **Crash-on-Ctrl-Scroll**（`CrashOnCtrlScroll`）：按住右 Ctrl 连击两次 Scroll Lock 触发
   `KeBugCheckEx(0xE2 /*MANUALLY_INITIATED_CRASH*/)` —— 这是 Windows 的经典"手动崩溃"热键，
   在虚拟机里用于抓取崩溃转储。
2. **Dump 键**（`Dump1Keys`/`Dump2Key` + `\hyperkbd\crashdump`）：第二组转储触发键，
   用于在崩溃转储路径上强制生成 dump。
3. `KeyboardDataQueueSize` 从 **kbdclass** 的参数键读取，保持与类驱动一致的队列深度。
4. 定时器 + DPC 用于按键重复与超时判定；`KfRaiseIrql`/`KeLowerIrql` 表明 ISR 直接处理。

## 已知缺口

- 合成键盘的 VMBus 通道协议（消息格式、键码布局）—— 导入层面看不到，可能在 hvservice 侧
- `Dump1Keys`/`Dump2Key` 的具体键码组合
- 定时器的超时值（重复率/去抖）
- `RtlGetVersion` 的版本门用途

## 重写状态

已落地 `src/hyperkbd/hyperkbd.c`：注册表参数读取（4 个键值）+ Ctrl+Scroll 双击状态机 + `KeBugCheckEx` 触发 +
定时器/DPC 骨架 + IRQL 提升；编译检查通过，0 警告。
## 符号地址表（PDB 实证，第 62 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`c0001010 |
| HkEvtChannelProcessPacket | 00000001`c0001020 |
| HkEvtDeviceAdd | 00000001`c00010f0 |
| HkEvtDeviceD0Entry | 00000001`c0001410 |
| HkEvtDeviceD0Exit | 00000001`c0001460 |
| HkEvtDevicePrepareHardware | 00000001`c00014b0 |
| HkEvtDeviceReleaseHardware | 00000001`c0001600 |
| HkEvtFileCreate | 00000001`c0001670 |
| HkEvtInternalIoctl | 00000001`c00016a0 |
| HkInitMessage | 00000001`c0001a28 |
| HkProcessCrashDump | 00000001`c0001a38 |
| HkProcessEvent | 00000001`c0001ccc |
| HkTimerDpcRoutine | 00000001`c0001e80 |
| FxStubDriverUnloadCommon | 00000001`c0001ed8 |
