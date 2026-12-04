# vwifibus.sys 逆向分析记录

目标文件：`C:\Windows\system32\DriverStore\FileRepository\netvwifibus.inf_amd64_ab4e111fe8221178\vwifibus.sys`
（64 KB，**Virtual WiFi Bus**）`.text` 12394 字节。

## 导入表（节选）

| 类别 | 导入 |
|---|---|
| **注册表枚举** | **`IoOpenDeviceRegistryKey`** + **`ZwQueryValueKey`** + `ZwClose`（虚拟 WiFi 设备清单来自设备注册表键） |
| 同步 | `KeInitializeSpinLock`（子设备链表） |
| 字符串 | `RtlInitUnicodeString`、`RtlCopyUnicodeString`、**`RtlAnsiCharToUnicodeChar`**（注册表里存的是 ANSI 单字符/短串，需要转 Unicode） |
| 其他 | `ExAllocatePool2`、`DbgPrintEx`、WMI/ETW、`PsGetVersion` |

## 结构判断

**虚拟 WiFi 总线驱动**：为一个物理无线网卡创建"虚拟 WiFi"子设备（SoftAP / Wi-Fi Direct 场景）。

1. 从设备注册表键**读取虚拟接口清单**（`IoOpenDeviceRegistryKey` + `ZwQueryValueKey`）；
2. 每个条目生成一个子 PDO，加入自旋锁保护的子设备链表；
3. `RtlAnsiCharToUnicodeChar` 说明注册表值里有 **ANSI 编码的短标识**（如接口角色字符 `'S'`/`'V'`），
   逐字符转成 Unicode 用于命名；
4. 响应 `IRP_MN_QUERY_DEVICE_RELATIONS(BusRelations)` 把子设备交给 PnP 管理器；
5. WMI/ETW 做诊断。

## 已知缺口

- 注册表值的具体名字与格式（清单项的字段）
- 子 PDO 的硬件 ID 构成（`VWIFIBUS\...`）
- 虚拟接口数量上限
- 与 wlan/ndis 侧的协作（NdisIfRegisterInterface?）
- ANSI 字符的具体用途（角色标识 vs 设备类型）

## 重写状态

已落地 `src/vwifibus/vwifibus.c`：注册表读清单 + 自旋锁保护子设备链表 + `QUERY_DEVICE_RELATIONS`
组包 + ANSI→Unicode 名字转换骨架；编译检查通过，0 警告。