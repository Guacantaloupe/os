# ndistapi.sys 逆向分析记录

目标文件：`C:\Windows\system32\DRIVERS\ndistapi.sys`（64 KB，**NDIS TAPI**）`.text` 9975 字节。

## 串表

```
\Device\NdisTapi
D:P(A;;GA;;;SY)(A;;GA;;;NS)      ← SY(LocalSystem) + NS(Network Service) 全权
IoCreateDeviceSecure             ← 动态解析（不是静态导入）
IoValidateDeviceIoControlAccess  ← 逐 IOCTL 校验调用者访问权限
SeConvertStringSecurityDescriptorToSecurityDescriptor
```

## 导入表

| 类别 | 导入 |
|---|---|
| **前瞻列表** | `ExFreeToNPagedLookasideList`、`ExDeleteNPagedLookasideList`（每请求上下文对象池） |
| **自旋锁** | `KeInitializeSpinLock`、`KeReleaseSpinLock`、**`KeAcquireSpinLockRaiseToDpc`** |
| **SEH** | `__C_specific_handler` |
| 设备 | `IoDeleteDevice`（+ `IoCreateDeviceSecure` 动态解析） |
| 其他 | `ObfDereferenceObject`、`RtlInitUnicodeString` |

## 结构判断

**NDIS TAPI 服务设备**：把 TAPI（电话 API）请求转成 NDIS WAN 操作。

1. 设备 `\Device\NdisTapi`，权限**仅 LocalSystem 与 Network Service**（`GA;;;SY` + `GA;;;NS`）——
   TAPI 服务以 NetworkService 身份运行，这个 SDDL 与它的运行账户严丝合缝；
2. **`IoValidateDeviceIoControlAccess`**：每个 IOCTL 都额外校验调用者对该控制码的访问权
   （比只靠设备 DACL 更细，属于"两级校验"）；
3. **NPaged 前瞻列表**：每请求的上下文对象高频分配释放，用 lookaside 而非每次 ExAllocatePool；
4. `KeAcquireSpinLockRaiseToDpc` + SEH：链路状态链表在 DIRQL 下维护，临界段用 SEH 兜底；
5. SD 由 SDDL 文本经 `SeConvertStringSecurityDescriptorToSecurityDescriptor` 转换后交给
   `IoCreateDeviceSecure`（本项目第 3 种 SD 施加方式：先构/后补/文本转换）。

## 已知缺口

- TAPI IOCTL 命令集与参数结构（lineCreate/lineOpen/lineMakeCall 等映射）
- lookaside 对象的结构
- 与 ndiswan.sys / wanarp.sys 的协作
- SEH 保护的具体临界段
- 链路状态机的状态集

## 重写状态

已落地 `src/ndistapi/ndistapi.c`：控制设备（观测 SDDL，动态 `IoCreateDeviceSecure`）+ IOCTL 访问校验 +
NPaged lookaside 上下文池 + 自旋锁保护的链表；编译检查通过，0 警告。