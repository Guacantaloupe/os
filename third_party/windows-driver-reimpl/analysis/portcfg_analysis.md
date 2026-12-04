# portcfg.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\portcfg.sys`（60 KB，" Port Configuration Driver"）`.text` 7466 字节。

## 串表给出的契约

```
PortName / PortSubClass / PortSubClassOther / DosDeviceName / FirmwareIdentified   ← 设备属性名
%ws%u            ← 端口名 + 序号的格式化
 (%ws)           ← 括号里的描述后缀
\REGISTRY\MACHINE\HARDWARE\DeviceMap\PARALLEL PORTS
\REGISTRY\MACHINE\SYSTEM\CurrentControlSet\Control\COM Name Arbiter
```

## 导入表（21 项）

| 类别 | 导入 |
|---|---|
| **设备属性** | **`IoGetDevicePropertyData`**、**`IoSetDevicePropertyData`**、`IoGetDeviceInterfacePropertyData`、`IoGetDeviceProperty` |
| 注册表 | `ZwCreateEvent`、`ZwNotifyChangeKey`、`ZwWaitForSingleObject`、`ZwEnumerateValueKey`、`ZwClose` |
| 字符串/解析 | `wcsstr`、`wcstoul`、`_wcsupr`、`RtlAnsiCharToUnicodeChar`、`RtlStringFromGUID`、`RtlInitUnicodeString`、`RtlCopyUnicodeString`、`RtlFreeUnicodeString` |
| 其他 | `NtQuerySystemInformation`、`ExAllocatePool2`/`FreePoolWithTag`、`DbgPrintFx` |

## 结构判断

**端口命名与分配驱动**：
1. 读设备属性 `PortName` / `PortSubClass` / `DosDeviceName` / `FirmwareIdentified`；
2. 用 `%ws%u` 组合出规范端口名（如 `COM3`、`LPT1`），必要时加 ` (%ws)` 描述后缀；
3. **`IoSetDevicePropertyData` 把分配结果写回设备属性**（这是它的核心副作用）；
4. 监控 **COM Name Arbiter** 与 **PARALLEL PORTS** 两个注册表位置（`ZwNotifyChangeKey` + 事件 + 等待），
   在别人占用/释放端口名时重新仲裁；
5. `_wcsupr`/`wcstoul` 用于大小写归一与序号解析，`RtlStringFromGUID` 用于接口/实例标识。

## 已知缺口

- 仲裁算法（COM 号分配顺序、保留号段）
- `ZwEnumerateValueKey` 遍历的是哪个键、值格式如何
- `NtQuerySystemInformation` 的类别
- `PortSubClass`/`PortSubClassOther` 的取值语义（ISA/PCI/ACPI 分类）
- 端口名写入的时机（AddDevice vs 属性变更回调）

## 重写状态

已落地 `src/portcfg/portcfg.c`：设备属性读取（IoGetDeviceProperty）+ 端口名格式化（`%ws%u` 语义）+
COM Name Arbiter/并行端口映射读取 + 变更通知骨架；编译检查通过，0 警告。
## 符号地址表（PDB 实证，第 63 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`c0001010 |
| vsnwprintf | 00000001`c0001020 |
| vsnwprintf_l | 00000001`c0001040 |
| flsbuf | 00000001`c0001138 |
| woutput_l | 00000001`c0001148 |
| write_char | 00000001`c0001a54 |
| write_multi_char | 00000001`c0001aa8 |
| write_string | 00000001`c0001b00 |
| guard_check_icall_nop | 00000001`c0001b80 |
| invalid_parameter | 00000001`c0001b80 |
| get_printf_count_output | 00000001`c0001b8c |
| fputwc_nolock | 00000001`c0001bac |
| mbtowc | 00000001`c0001bf8 |
| _GSHandlerCheck | 00000001`c0001c4c |
| _GSHandlerCheckCommon | 00000001`c0001c70 |
| flswbuf | 00000001`c0001cd8 |

## 第 79 轮：版本资源串交叉核对

本轮对全部 71 个已完成驱动批量读取 `VS_VERSION_INFO` 的 `FileDescription`，与 STATUS 中的形态判定逐条比对。
三个驱动需要按资源串修正表述：

| 驱动 | 资源串实测 | 对原判的影响 |
|---|---|---|
| amdxata | **Storage Filter Driver** | 原判"AMD SATA 电源过滤"方向正确，但应明确它是**存储过滤驱动**（挂在下层端口驱动之上），不是自建栈的端口驱动 |
| sisraid4 | **SiS AHCI Stor-Miniport** | 原判"RAID5/6 迷你端口"漏掉 **AHCI** 这一关键属性——它按 AHCI 寄存器模型编程，而非纯私有 RAID 命令集 |
| portcfg | **Port Device Class Configuration Filter Driver** | 原判"端口命名/仲裁驱动"不完整：它是**端口设备类的配置过滤驱动**，仲裁只是其副作用之一 |

方法论：**导入表能推断"机制"，但不能单独确定"形态"**——同一套 IRP/自旋锁代码既可能属于类驱动、过滤驱动或迷你端口。
必须与三样东西交叉验证：① 版本资源串 `FileDescription`；② INF 的 `Class`/`ClassGuid`；③ 注册表值名。
第 78 轮的 sermouse 与第 79 轮这三个驱动，都是靠资源串纠正的。