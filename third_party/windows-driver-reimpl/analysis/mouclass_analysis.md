# mouclass.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\mouclass.sys（103 KB，"Mouse Class Driver"）
.text 25591 字节。INF Class 不可得：DriverStore 里没有 mouclass.inf，本机也不存在该 INF——inbox 直接服务。

## 1. 形态

- FileDescription：Mouse Class Driver
- 导入 DLL：3 个 —— ntoskrnl(65) + WMILIB(2) + WppRecorder(4)，与 kbdclass 几乎完全相同（两者是键鼠类驱动的一对）
- 特有串：PointerClass、PointerDeviceBaseName、MouseDataQueueSize、MaximumPortsServiced、ConnectMultiplePorts

后两个串是鼠标类驱动特有的概念：一个类设备可以接多个端口（多端口多路复用）。

## 2. 机制

与 kbdclass 同构：设备命名（%wZ%d 与 %wZLegacy%d）、类接口注册、向下连接端口驱动取服务回调、
PnP 通知、环形缓冲队列（深度由 MouseDataQueueSize 决定）、SeSinglePrivilegeCheck、RtlVerifyVersionInfo、WMI 与 WPP。

## 3. 判断

经典 mouclass 是鼠标端口与鼠标设备的多路复用层：多个端口驱动（serials/PS2/HID）上报的报告统一进队列，
由一个类设备向上提供。PointerClass / PointerDeviceBaseName 用于指针类设备的基名注册。

## 4. 已知缺口

- 内部 connect IOCTL 号与回调签名
- MOUSE_INPUT_DATA 结构布局
- 多端口连接的上限与调度
- 队列满时的丢弃策略
- WMI 数据块定义

## 5. 重写状态

已落地 src/mouclass/mouclass.c：与 kbdclass 同一模板生成（标识符与队列值替换），
类单元表 + 环形队列 + 向下连接 + 接口注册；编译检查通过，0 警告。