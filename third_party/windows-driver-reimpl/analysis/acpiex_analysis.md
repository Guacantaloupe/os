# acpiex.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\acpiex.sys（"ACPIEx Driver"，183 KB）
导入：ntoskrnl / WppRecorder / **WDFLDR（KMDF）**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **ACPIEx Driver** |
| 导入 | 3 个：ntoskrnl + WppRecorder + **WDFLDR**（KMDF） |
| 串表 | **`\Device\RESOURCE_HUB`** + 一条**很特别的 SDDL** |

## 2. 它与 `acpi.sys` 的分工

本项目第 **112** 格已完成 `acpi.sys`（"ACPI Driver for NT"，300 个导入，**AML 解释器**在它里面）。
`acpiex` 是**上层包装**：它在 `acpi.sys` 之上提供 ACPI 的**PnP 设备树与资源中枢**，
自身**不做 AML 解析**。

证据：它的导入只有 3 个 DLL，**没有任何 HAL 导入**（而 `acpi.sys` 有 12 个 HAL 导入，
包括 `HalGetMessageRoutingInfo`/`HalConvertDeviceIdtToIrql` —— 那些是真正碰硬件的中断路由函数）。
**从导入集就能判定层级**。

## 3. 串表：`\Device\RESOURCE_HUB` 与一条不同的 SDDL

```
\Device\RESOURCE_HUB     \DosDevices\RESOURCE_HUB
D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;UD)
RS:DEFAULT
%s\%s\%s      %s%08x%08x
```

**注意 `\Device\RESOURCE_HUB` 这个设备名与 `acpi.sys` 里的一模一样**——两者都涉及它，
说明 `acpiex` 在自己的命名空间里建了同名设备（或接管了资源中枢的角色）。这是**同一名字两个驱动**的现象，值得记录。

**SDDL 里出现了 `UD`**：
```
D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;UD)
```
`UD` = **User Mode Drivers**（`S-1-5-84-...`，UMDF 宿主进程的身份）。
**这是一个给用户态驱动开权限的内核设备**——很罕见：ACPI 资源中枢允许 UMDF 驱动查询/分配资源。

这与本项目已见的其他 SDDL 形成对比：多数驱动只给 `SY`/`BA`，少数给 `LS`/`NS`，
**只有这里给 `UD`**。

`RS:DEFAULT` 是资源集（Resource Set）的默认描述符前缀。

## 4. 判断

**ACPI 扩展驱动（acpiex）**：

1. 作为 KMDF 驱动，在 `acpi.sys` 之上把 ACPI 命名空间节点变成**标准 PnP 设备树**；
2. 建 `\Device\RESOURCE_HUB`（资源中枢），供**内核组件与用户态驱动**申请硬件资源；
3. **ACL 允许 `UD`（User Mode Drivers）**——这是它最重要的设计特征：
   UMDF 驱动可以经此获得 ACPI 资源（例如 GPIO/I2C 控制器分配给用户态驱动）；
4. 生成设备实例路径（`%s\%s\%s` 与 `%s%08x%08x` 两种格式）；
5. 不做 AML —— 解析在 `acpi.sys`。

## 5. 已知缺口

- 设备实例路径两种格式各自的使用场景
- RESOURCE_HUB 的 IOCTL 集合
- 为什么需要给 UMDF 开放权限（哪些资源类型）
- 与 acpi.sys 同名设备的共存方式
- RS:DEFAULT 描述的默认资源集内容

## 6. 重写状态

已落地 src/acpiex/acpiex.c：**设备实例路径构造（两种格式）** + **RESOURCE_HUB 设备 + 含 UD 的 ACL 记录** +
**资源申请表** + KMDF 注册记录（`wdf.h` 缺失，记 GAP）；编译检查通过，0 警告。