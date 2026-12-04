# usbuhci.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\usbuhci.sys（UHCI USB Miniport Driver 10.0.26100.9818）

## 1. 形态

- FileDescription：UHCI USB Miniport Driver
- 导入 DLL：3 个 —— ntoskrnl.exe、HAL.dll、USBPORT.SYS
- 串表：几乎为空（只有版本资源）——配置不来自串

与已完成的 usbohci 完全同构：两者都是 USBPORT 端口类的迷你端口，只是控制器代次不同
（UHCI = USB 1.1 通用主机控制器接口，OHCI = 开放主机控制器接口）。

## 2. 导入表 -> 机制

- USBPORT.SYS：端口类驱动的注册与服务入口。迷你端口只提供硬件抽象，
  枚举、URB、电源、队列全部由 USBPORT 拥有。
- HAL.dll：KeStallExecutionProcessor —— 控制器寄存器写后需要微秒级忙等稳定。
- ntoskrnl：迷你端口上下文分配与版本判断。

## 3. 判断

UHCI 迷你端口：DriverEntry 填充 USBPORT_DRIVER_OBJECT（厂商/设备 ID 列表、回调集），
调用 USBPORT_RegisterUSBPortDriver 注册；回调里实现端口复位、寄存器读写、中断处理、端口启动停止；
寄存器访问之间用 KeStallExecutionProcessor 做短延时。

## 4. 已知缺口

- USBPORT_DRIVER_OBJECT 的确切字段布局与回调集（本地重建，未逐字段核对）
- UHCI 寄存器偏移（USBCMD、USBSTS、FRNUM、FRBASEADD、SOFMOD、PORTSC1/2）
- 帧列表与传输描述符（TD/QH）调度
- 版本分支阈值
- .text 尺寸（objdump 对该 PE 的节表读取失败，未估）

## 5. 重写状态

已落地 src/usbuhci/usbuhci.c：本地重建 USBPORT 注册块 + 寄存器读写（写后延时）+ 端口复位/启动回调桩
+ 动态解析注册入口；编译检查通过，0 警告。