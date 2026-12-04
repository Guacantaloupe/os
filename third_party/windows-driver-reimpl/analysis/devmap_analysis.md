# devmap.sys 逆向分析记录

目标文件：`C:\Windows\system32\DriverStore\FileRepository\devmap.inf_amd64_ee0c210553d0d6ed\devmap.sys`
（52 KB，**Device Mapper Driver** 10.0.26100.9818，KMDF）`.text` 6135 字节。

## 串表

```
\DosDevices\devmap
D:P(A;;GA;;;HO)         ← HO = Hyper-V Administrators（S-1-5-83-1）
%s_%04x%02x%02x         ← 实例名合成格式（总线/设备/功能）
```

## 导入表

| 类别 | 导入 |
|---|---|
| **Wil 特性全套** | `RtlRegisterFeatureUsageProvider`、`RtlArmFeatureUsageProviderFlushNotification`、`RtlRecordFeatureUsage`、`RtlQueryFeatureConfiguration`、`RtlQueryFeatureConfigurationChangeStamp`、`RtlRegister/UnregisterFeatureConfigurationChangeNotification` |
| **MDL** | **`MmBuildMdlForNonPagedPool`**（为非分页池缓冲区建 MDL，供共享/映射） |
| **SEH** | **`__C_specific_handler`** |
| 设备属性 | `IoGetDeviceProperty` |
| 其他 | `DbgPrintEx`、`KmdfLibrary`（KMDF） |

## 结构判断

**Hyper-V 的设备映射驱动**：把宿主机的设备实例以"映射"形式暴露给虚拟机/管理面。

1. 控制设备 `\DosDevices\devmap`，权限**仅 Hyper-V Administrators**（`GA;;;HO`）——比 hvsocketcontrol
   的 `S-1-5-83-0`（Virtual Machines 组）更严格，收窄到管理员组；
2. 实例名按 **`%s_%04x%02x%02x`** 合成（设备类名 + 总线/设备/功能三元组），与 `IoGetDeviceProperty` 取到的信息拼装；
3. `MmBuildMdlForNonPagedPool` + SEH：把非分页缓冲区锁成 MDL 供映射/共享，临界段用 SEH 保护；
4. Wil 七件套：特性开关 + 使用量上报（与 acpidev/msisadrv 同一框架，本项目第 20 条方法论第 3 次命中）。

## 已知缺口

- 映射方向（宿主→VM 还是 VM→宿主）与共享内存布局
- `%s_%04x%02x%02x` 各字段来源（是否来自 `IoGetDeviceProperty` 的 BusNumber/Address）
- SEH 保护的具体临界段
- Wil feature id 与描述符表内容（运行时填充）
- 与 vmbus/hvsocket 的协同协议

## 重写状态

已落地 `src/devmap/devmap.c`：控制设备 + 符号链接 + 观测 SDDL（动态 IoCreateDeviceSecure）+ 实例名合成 +
MDL 构建 + Wil 提供方骨架；编译检查通过，0 警告。