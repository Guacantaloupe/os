# usbohci.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\usbohci.sys`（68 KB，**"OHCI USB Miniport Driver"**）
`.text` 25399 字节。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"OHCI USB Miniport Driver"** |
| 导入特点 | **只导入一个 `USBPORT.SYS` 函数**：`USBPORT_RegisterUSBPortDriver` |

## 2. 导入表 → 机制（极简且决定性）

| DLL | 导入 | 使能了什么 |
|---|---|---|
| **USBPORT.SYS** | **`USBPORT_RegisterUSBPortDriver`** | 向 USB 端口类驱动**注册自己为迷你端口**——枚举、URB、电源、队列全部由 USBPORT 拥有 |
| HAL.dll | `KeStallExecutionProcessor` | OHCI 寄存器读写之间的**微秒级短延时**（控制器/PHY 稳定） |
| ntoskrnl | `ExAllocatePool2` / `ExFreePoolWithTag` | 迷你端口上下文分配 |
| ntoskrnl | `RtlGetVersion` | 版本分支（OHCI 在新旧系统的时序/配额差异） |

这份导入表之所以"干净"，正因为 USBPORT 是**端口类驱动**：迷你端口只提供硬件抽象（寄存器操作与中断处理），
其余全部归类驱动。这与 usbxhci/usbehci 同构。

## 3. 判断

OHCI（Open Host Controller Interface，USB 1.1）迷你端口：
1. `DriverEntry` 填充一个 **USBPORT_DRIVER_OBJECT** 结构（厂商/设备 ID 列表、回调集），
   调用 `USBPORT_RegisterUSBPortDriver` 注册；
2. 回调集里实现"复位端口 / 读写寄存器 / 处理中断 / 启动端口"等硬件动作；
3. 寄存器操作之间用 `KeStallExecutionProcessor` 做短延时；
4. `RtlGetVersion` 处理跨版本差异。

## 4. 已知缺口

- `USBPORT_DRIVER_OBJECT` 的确切字段布局与回调集（本地重建，未逐字段核对）
- OHCI 寄存器偏移（HcControl/HcCommand/HcInterruptStatus 等）
- 端口复位时序与 SOF 调度
- 与 USBPORT 的连接握手细节
- 版本分支的具体阈值

## 5. 重写状态

已落地 `src/usbohci/usbohci.c`：本地重建 USBPORT 注册块 + `KeStallExecutionProcessor` 时序辅助 +
版本分支 + 回调桩；编译检查通过，0 警告。