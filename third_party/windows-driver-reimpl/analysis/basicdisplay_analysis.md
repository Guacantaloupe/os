# basicdisplay.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\basicdisplay.sys（104 KB，"Microsoft Basic Display Driver"）
导入：ntoskrnl / **HAL** / **ext-ms-win-ntos-ksr-l1-1-5.dll** / **watchdog.sys**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Basic Display Driver** |
| 导入 | 4 DLL：ntoskrnl + HAL + **ext-ms-win-ntos-ksr-l1-1-5** + **watchdog** |
| 串表 | `GraphicsDrivers\BasicDisplay`、**`ForcedVesaMode`**、**`BdaDefaultResolutionOverride`**、`\Callback\SoftRestart`、`BdaDisableAcpi` + `HardwareInformation.*` |

## 2. 与 basicrender 的分工

上一轮 `basicrender` 是 **WARP 的内核入口（渲染）**；
`basicdisplay` 是**显示**：

| 驱动 | 负责 |
|---|---|
| **`basicdisplay`** | **把帧缓冲显示到屏幕上**（VESA/VGA 兼容模式） |
| `basicrender` | 用 CPU 渲染出像素 |

**两者合起来才是"没有 GPU 驱动时的完整图形栈"**：`basicrender` 算像素，
`basicdisplay` 把像素写进**线性帧缓冲**（VESA LFB）显示出来。

## 3. 串表揭示的关键设计

| 串 | 含义 |
|---|---|
| **`ForcedVesaMode`** | **强制 VESA 模式**——绕过 ACPI，直接用 VESA BIOS 设定模式 |
| **`BdaDefaultResolutionOverride`** | 默认分辨率覆盖（Bda = Basic Display Adapter） |
| **`BdaDisableAcpi`** | **禁用 ACPI 方式**——退回传统 VESA |
| `\Callback\SoftRestart` | **软重启回调**（`ExCreateCallback`）：驱动崩溃后能自我恢复 |
| `HardwareInformation.DacType`/`AdapterString`/`BiosString`/`MemorySize` | 伪造的硬件信息（让上层以为有真实显卡） |

**`ext-ms-win-ntos-ksr-l1-1-5`** 这个导入名很特别：**`ext-ms-win-` 前缀是 API Set**
（Windows 的 API 转发机制），`ksr` = **Ke**rnel **S**oft **R**estart。
说明 `basicdisplay` 用了**内核软重启 API Set**——与 `\Callback\SoftRestart` 呼应。

## 4. `HardwareInformation.*` 的意义

这四个串是**"撒谎"的证据**：`basicdisplay` 报告假的 DAC 类型、适配器字符串、BIOS 字符串、显存大小。

**为什么**：很多程序和驱动会检查这些字段。若为空或异常，它们可能拒绝运行。
所以基础显示驱动**提供一组看似合理的假值**，让系统"看起来"有真实显卡。

**这与 `swenum`（给设备一个可枚举的名字）、`tsusbhub`（伪装集线器）是同一思路**：
**接口要求的字段必须存在，哪怕内容是编的**。

## 5. 判断

**基础显示驱动（basicdisplay）**：

1. 作为 WDDM 的**显示适配器**（KMD），但**不做渲染**（渲染交给 `basicrender`）；
2. 用 **VESA 线性帧缓冲**把像素显示出来（`ForcedVesaMode` 可强制指定模式）；
3. **首选 ACPI 方式设定模式**，失败则退回 VESA（`BdaDisableAcpi` 可强制退回）；
4. 报告**伪造的硬件信息**（DAC/适配器/BIOS/显存）；
5. 通过 **`watchdog.sys`** 监控自身健康（显示驱动挂起会让整个桌面不可见）；
6. 注册**软重启回调**，崩溃后可恢复而不必重启整机。

## 6. 为什么需要 watchdog

显示驱动**与其他驱动不同**：它挂起时用户**看不到任何东西**（连蓝屏都画不出来）。
所以 `basicdisplay` 导入 `watchdog.sys` ——**它必须能自我检测并复位**，
而普通驱动挂了只需重载。

同理：`TdrDelay` 在本项目 `basicrender` 出现过，这里用 `watchdog` 是**显示侧的对偶**。

## 7. 已知缺口

- VESA 模式的设置路径
- 帧缓冲映射与刷新
- watchdog 的超时与复位
- 伪造硬件信息的具体值
- 与 `dxgkrnl` 的 KMD 接口

## 8. 重写状态

已落地 src/basicdisplay/basicdisplay.c：**VESA 帧缓冲模型（模式/分辨率/色深）** +
**ACPI 优先/VESA 退回** + **强制模式覆盖** + **伪造硬件信息** + **watchdog 健康检查** + 软重启回调；
编译检查通过，0 警告。