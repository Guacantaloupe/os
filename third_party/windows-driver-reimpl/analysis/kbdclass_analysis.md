# kbdclass.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\kbdclass.sys（103 KB，"Keyboard Class Driver" 10.0.26100.9818）
.text 27511 字节。INF Class = Keyboard（keyboard.inf / c_keyboard.inf，无 kbdclass.inf 包）。

## 1. 形态

- FileDescription：Keyboard Class Driver
- 导入 DLL：3 个 —— ntoskrnl(64) + WMILIB(2) + WppRecorder(4)
- 串表：\Device\%wZ%d、\Device\%wZLegacy%d、环形缓冲溢出消息、固件配置相关两条

## 2. 导入表 -> 机制

- 设备命名：%wZ%d 与 %wZLegacy%d —— 每单元一个设备，另有一个 Legacy 名兼容老客户端
- 类接口：IoRegisterDeviceInterface / IoSetDeviceInterfaceState —— 用户态打开接口而不是裸设备
- 向下连接：IoBuildDeviceIoControlRequest、IoGetDeviceObjectPointer、IoAttachDeviceToDeviceStack —— 通过内部 connect IOCTL 取端口驱动的服务回调
- PnP 通知：IoRegisterPlugPlayNotification / IoUnregisterPlugPlayNotification —— 端口驱动动态到达与移除
- 队列：IoAllocateWorkItem / IoQueueWorkItem、ExAllocatePool2 —— 报告排队，用户态按自己节奏读
- 权限：SeSinglePrivilegeCheck —— 部分类 IOCTL 需要特权
- 版本门：RtlVerifyVersionInfo + VerSetConditionMask
- WMI 与追踪：WmiSystemControl / WmiCompleteRequest、WppAutoLog*、Etw
- 电源：PoStartNextPowerIrp / PoCallDriver / PoRequestPowerIrp / PoSetPowerState、ZwPowerInformation
- 日志：IoAllocateErrorLogEntry / IoWriteErrorLogEntry —— 环形缓冲溢出等事件

## 3. 判断

键盘类驱动（键盘栈的类层，位于端口/迷你端口之上）：

1. 为每个键盘单元建设备名与 Legacy 变体；
2. 通过内部 connect IOCTL 与端口驱动绑定，取得服务回调；
3. 报告进环形缓冲队列，队列深度由注册表 KeyboardDataQueueSize 决定；
4. 溢出时记错误日志（串表里就是那条 ring buffer overflowed 消息）；
5. SeSinglePrivilegeCheck 保护特权类请求，RtlVerifyVersionInfo 做版本分支；
6. WMI 暴露设备信息，WPP 做追踪。

## 4. 已知缺口

- 内部 connect IOCTL 号与回调签名
- KEYBOARD_INPUT_DATA 结构布局
- 队列满时的具体丢弃策略
- 需要特权的 IOCTL 清单
- WMI 数据块定义

## 5. 重写状态

已落地 src/kbdclass/kbdclass.c：类单元表 + 环形队列（含溢出计数）+ 向下连接 + 接口注册 + WMI/日志骨架；编译检查通过，0 警告。