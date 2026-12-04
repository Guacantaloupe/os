# usb-platformdetection.sys 逆向分析记录

目标文件：`C:\Windows\system32\DriverStore\FileRepository\usb-platformdetection.inf_amd64_3478d5437afe438b\usb-platformdetection.sys`
（64 KB）`.text` **13175 字节**（本项目代码量中上档）。

## 串表

```
MaximumTransferSize        ← 传输上限（USB 平台探测的缓冲区约束）
WmiTraceMessage / WmiQueryTraceInformation / EtwRegisterClassicProvider / EtwUnregister
PsGetVersion
```

## 导入表

| 类别 | 导入 |
|---|---|
| **系统工作线程** | **`PsCreateSystemThread`** |
| **运行保护（rundown）** | **`ExInitializeRundownProtection`** + **`ExWaitForRundownProtectionRelease`** |
| **多对象等待** | **`KeWaitForMultipleObjects`**（停止事件 + 定时器 + 多个唤醒源） |
| 同步 | `KeInitializeSpinLock`、`KeReleaseSpinLock`、`KeSetEvent`、`KeInitializeTimer` |
| 对象 | `ObfDereferenceObject` |
| Wil | `RtlQueryFeatureConfigurationChangeStamp` |
| 其他 | `RtlInitUnicodeString`、经典 ETW 四件套 |

## 结构判断

**USB 平台探测驱动**：起一个**系统线程**周期性探测 USB 平台状态（控制器/端口能力），
用 **rundown protection** 做"卸载时等待线程退出"的标准解（比手写引用计数更规范），
`KeWaitForMultipleObjects` 说明线程同时等待停止事件、定时器以及若干唤醒源。

1. `PsCreateSystemThread` 起工作线程；
2. 线程循环 `KeWaitForMultipleObjects(停止事件, 定时器, …)`；
3. 探测结果用自旋锁保护的共享状态发布；
4. 卸载路径 `ExWaitForRundownProtectionRelease` 保证线程不再触碰已释放内存；
5. `MaximumTransferSize` 约束单次探测的传输大小；
6. Wil 变更戳用于运行时开关；经典 ETW 做诊断。

## 已知缺口

- 探测的具体 USB 平台对象与判定条件（XHCI 端口能力 vs 平台 ACPI）
- `MaximumTransferSize` 的来源（注册表 vs 硬编码）
- 线程轮询周期
- 唤醒源的数量与语义
- 与 USB 栈（usbhub/usbxhci）的交互方式

## 重写状态

已落地 `src/usb-platformdetection/usb-platformdetection.c`：系统线程 + rundown 保护 + 多对象等待循环 +
自旋锁保护状态 + 定时器与停止事件；编译检查通过，0 警告。