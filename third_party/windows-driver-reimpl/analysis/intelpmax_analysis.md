# intelpmax.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\intelpmax.sys`（64 KB）`.text` 10551 字节。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Intel Power Limit Driver"** |
| INF `Class` | **System** |
| 串表 | 除 WMI/ETW 外几乎为空（`Unknown` 等占位）——说明配置不来自串 |

## 2. 导入表 → 机制

| 导入 | 使能了什么 |
|---|---|
| **`MmMapIoSpaceEx`** | **映射 MMIO**：直接读写功耗限制寄存器（不是 MSR 路径） |
| **`IoGetDeviceObjectPointer`** | 打开另一个设备对象（按名字拿到处理器/电源设备） |
| **`_stricmp`** + **`RtlxAnsiStringToUnicodeSize`** | **按 ANSI 名字匹配**目标设备（大小写不敏感），再算 Unicode 长度 |
| **`ZwPowerInformation`** | 查询电源信息（与 acpipagr 同一路径，本驱动第 2 次用 Zw 层） |
| `IoWMIRegistrationControl` | WMI 暴露功耗限制状态 |
| `MmGetSystemRoutineAddress` | 动态解析（可能是 `MmUnmapIoSpace` 或版本相关入口） |

## 3. 判断

**Intel 功耗限制（RAPL 类）驱动**：
1. 用 `IoGetDeviceObjectPointer` 按名字（`_stricmp` 比较）找到目标设备；
2. `MmMapIoSpaceEx` 把功耗限制寄存器块映射进内核空间；
3. 读/写功耗上限（PL1/PL2 与时间窗），越界时钳制；
4. `ZwPowerInformation` 与电源管理器交换信息；
5. WMI 把状态暴露给管理面。

**为什么是 MMIO 而不是 MSR**：RAPL 既可经 MSR（0x610/0x638）也可经 MMIO（PCU 邮箱）。导入里只有 `MmMapIoSpaceEx`、没有 `__readmsr`，直接坐实它走 MMIO。

## 4. 已知缺口

- 寄存器偏移与位域（PL1/PL2/时间窗）
- 目标设备的匹配名（`_stricmp` 的比较对象）
- 钳制策略与默认上限
- WMI 类与属性
- 与 intelppm / powercfg 的协作

## 5. 重写状态

已落地 `src/intelpmax/intelpmax.c`：MMIO 映射 + 名字匹配 + 功耗限制读/写 + `ZwPowerInformation` + WMI 骨架；
编译检查通过，0 警告。