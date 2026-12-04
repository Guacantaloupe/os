# msgpioclx.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\msgpioclx.sys（231 KB，"GPIO Class Extension Driver"）
导入：ntoskrnl / **HAL** / **WDFLDR** / WppRecorder。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **GPIO Class Extension Driver** |
| 导入 | 4 DLL：ntoskrnl + HAL + **WDFLDR** + WppRecorder |
| 串表 | `\Device\GPIO_%d`、**`\Device\RESOURCE_HUB`**、**`ForceEmergencyWorker`**、`CheckEnabledInterrupts`、**`DebounceModelOverride`**、**`InterruptStormMitigationOverride`** |

## 2. 它就是 `GpioClx`

**`msgpioclx` = Microsoft GPIO Class Extension**，即本项目在 `iaLPSS2i_GPIO2`（第 185 格）
里说的 **"GpioClx"**：

```
用户态/其他驱动
     ↑
GpioClx（本驱动）      ← 类扩展：引脚状态机、中断映射、去抖
     ↑
厂商迷你驱动（iaLPSS2i_GPIO2 等）  ← 只实现寄存器读写
     ↑
硬件
```

**第 185 格的判断在这里得到印证**：那个驱动的串表为空，因为**语义全在本驱动**。

## 3. `\Device\RESOURCE_HUB` —— 与 acpiex 的连接

第 156 格 `acpiex` 建的正是 `\Device\RESOURCE_HUB`，且它的 ACL **首次给 `UD`（用户态驱动）权限**。

**现在闭环了**：GPIO 类扩展**通过 RESOURCE_HUB 申请 ACPI 资源**，
而 `acpiex` 给 `UD` 开权限**正是为了让这类用户态/类扩展组件拿到引脚资源**。

**这是项目内两条独立线索的合流。**

## 4. 串表里三个"Override"揭示了 GPIO 的三个经典难题

| 串 | 难题 |
|---|---|
| **`DebounceModelOverride`** | **去抖**：机械/电气抖动使一次按键产生多个边沿。硬件去抖与软件去抖各有模型，需要覆盖开关 |
| **`InterruptStormMitigationOverride`** | **中断风暴**：某个引脚持续触发会淹没系统。需要缓解机制（限流/降级） |
| `ForceEmergencyWorker` | **紧急工作项**：中断上下文不能做重活，需要转工作项；极端情况下强制走紧急路径 |
| `CheckEnabledInterrupts` | 检查已启用的中断（防止泄漏或状态不一致） |

**"中断风暴缓解"是 GPIO 类扩展最重要的健壮性机制**：
一个故障设备（或恶意配置）可以拉低一条中断线不放，导致系统完全不可用。
**类扩展必须在框架层挡住它**，而不是指望每个厂商迷你驱动都实现。

## 5. 判断

**GPIO 类扩展（msgpioclx）**：

1. 为厂商迷你驱动提供**框架**：引脚状态机、方向/电平管理；
2. 从 **`\Device\RESOURCE_HUB` 申请 ACPI 资源**；
3. **中断映射**：把 GPIO 引脚中断转成 Windows 中断（对应 ACPI 的 `GpioInt`）；
4. **去抖**（可选硬件模型或软件模型，可覆盖）；
5. **中断风暴缓解**：限制单个引脚的触发速率；
6. 中断上下文中的重活**转到工作项**（`ForceEmergencyWorker` 是极端路径）；
7. 每控制器一个设备（`\Device\GPIO_%d`）。

## 6. 已知缺口

- 迷你驱动回调集的定义
- 去抖模型的具体算法
- 风暴缓解的阈值
- 与中断控制器的接口
- RESOURCE_HUB 申请的具体报文

## 7. 重写状态

已落地 src/msgpioclx/msgpioclx.c：**引脚状态机** + **中断映射与风暴缓解（速率限制）** +
**去抖（硬件/软件模型切换）** + **工作项转移** + **RESOURCE_HUB 资源申请**；编译检查通过，0 警告。