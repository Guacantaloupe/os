# bcmfn2.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\bcmfn2.sys`（**9.5 KB，workorder 中最小**）
身份：**BCM Function 2 Device Driver**（Broadcom），版本 6.3.9600（Win7 DDK 构建），KMDF。
`.text` 仅 **2651 字节**，此前状态 `[~]`（仅分析），本轮补完。

## 导入表（10 项，模式极清晰）

```
IoAllocateIrp, IoFreeIrp, IoBuildSynchronousFsdRequest,
IofCallDriver, IofCompleteRequest,
KeInitializeEvent, KeWaitForSingleObject,
IoGetAttachedDeviceReference, ObfDereferenceObject,
RtlCopyUnicodeString, __C_specific_handler
```

这是一套**完整的"同步下发 IRP"原语**：
建 IRP → 取下层设备引用 → 下发 → 在事件上等待 → 释放引用与 IRP。
`__C_specific_handler` 说明有 SEH（`__try/__except`）包裹，典型的"等待期间处理取消/异常"。

## 结构判断

**功能代理型驱动**：为 Broadcom "Function 2" 设备（复合设备的第二个功能，常见为 NFC/传感器/辅助接口）
向上提供一个设备对象，向下把请求**同步转发**给真正的功能驱动。
`RtlCopyUnicodeString` 用于把设备名/实例名复制给请求方。

## 已知缺口

- 转发的具体 IOCTL / 目的（功能 2 的硬件语义）
- 设备接口 GUID 与 INF 匹配项
- SEH 保护的具体临界段
- 是否需要"等待超时"处理

## 重写状态

已落地 `src/bcmfn2/bcmfn2.c`：AddDevice 附加 + 同步 IRP 下发（分配/下发/事件等待/释放）+ 名字传递；
编译检查通过，0 警告。修正了本项目早期的一处错误做法：同步下发不能用
`IoBuildSynchronousFsdRequest` 走非 read/write 主功能号，改用 `IoAllocateIrp` + 完成例程。