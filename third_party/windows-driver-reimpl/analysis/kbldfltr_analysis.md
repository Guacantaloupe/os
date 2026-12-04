# kbldfltr.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\kbldfltr.sys`（61.9 KB，键盘布局过滤驱动，KMDF）
`.text` 7479 字节。

## 串表

```
\Device\KbldFltr          + \DosDevices\KbldFltr
D:P(A;;GA;;;SY)                                         ← 控制设备（仅 SYSTEM 全权）
D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGW;;;WD)(A;;GR;;;RC)  ← 第二对象（管理员/用户/受限）
KmdfLibrary
```

## 导入（7 项）

`RtlCopyUnicodeString`、`EtwRegister`/`EtwWrite`/`EtwUnregister`、`ExAllocatePool2`/`FreePoolWithTag`、`DbgPrintEx`。

**没有任何键盘/IO 类导入**——全部经 KMDF；这是典型的"控制设备 + ETW 诊断"薄驱动。

## 结构判断

1. DriverEntry 创建 `\Device\KbldFltr` 控制设备并建符号链接；
2. 两套 SDDL 分别施加于两个对象：控制设备仅 SYSTEM（`GA;;;SY`），另一对象放开给管理员/交互用户/受限容器；
3. ETW 提供方注册（`EtwRegister` + `EtwWrite`）用于布局切换诊断；
4. `.text` 7479 字节但导入极少 → 大量代码在 KMDF 类库与 ETW 宏展开（mcgen）里。

## 已知缺口

- 第二个 SDDL 施加的对象（设备接口？注册表键？）
- 布局切换的触发源（IOCTL？注册表通知？）
- ETW 事件 ID 与载荷
- 与 kbdclass/kbdlayout 的交互方式

## 重写状态

已落地 `src/kbldfltr/kbldfltr.c`：控制设备 + 符号链接 + 观测 SDDL（动态 IoCreateDeviceSecure）+ ETW 注册骨架；编译检查通过，0 警告。