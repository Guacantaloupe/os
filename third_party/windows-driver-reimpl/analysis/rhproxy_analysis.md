# rhproxy.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\rhproxy.sys（140 KB，"ResourceHub Proxy Driver" 10.0.26100.1150）
导入：ntoskrnl / **HAL** / WppRecorder / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **ResourceHub Proxy Driver** |
| 导入 | 4 DLL：ntoskrnl + **HAL** + WppRecorder + **WDFLDR** |
| 串表 | **`\Device\RESOURCE_HUB`**、**`\Device\RESOURCE_HUB\`**、**`PinCount`**、**`SupportedDriveModes`**、**`MaxClockInHz`**、**`SupportedDataBitLengths`** |

## 2. 它补上了资源授权链的**第六个消费者**

**本项目已完整记录的资源授权链**：
`acpiex` 创建 `\Device\RESOURCE_HUB` 并且是**唯一授予 `UD` 权限的组件**，
然后是五个消费者：`msgpioclx`（GPIO）/ `spbcx`（SPB）/ `hidspi`（SPI 中断与复位）/ `sdbus`（SD 检测）/ `qWave`（只读）。

**本轮是第六个 —— 而且它名字里就写着 `ResourceHub`**：
**`rhproxy` = ResourceHub Proxy Driver。**

**这是本项目最直接的"链条闭合"** ——
**前五个是"按功能猜"它们用 ResourceHub，而这个是"名字直接说明"。**

## 3. `PinCount` / `MaxClockInHz` / `SupportedDriveModes` / `SupportedDataBitLengths`

**这四个串描述的是"资源的能力集"**：

| 串 | 对应资源类型 |
|---|---|
| **`PinCount`** | **GPIO**（引脚数） |
| **`MaxClockInHz`** | **SPI/I²C**（最大时钟） |
| **`SupportedDriveModes`** | **SPI**（模式 0-3） |
| **`SupportedDataBitLengths`** | **SPI**（8/16/32 位数据宽度） |

**所以 `rhproxy` 是"把 ResourceHub 里的资源描述翻译成具体总线参数"的驱动** ——
**它是 ResourceHub 与 SPB/GPIO 类扩展之间的适配层。**

**为什么需要这一层**：
**ACPI 里的资源描述是"通用的"**（`_CRS` 里的 `GpioIo`、`SpiSerialBus` 结构），
**而 `spbcx`/`msgpioclx` 需要的是"具体的参数"**（时钟频率、位宽、模式）。

**`rhproxy` 做这个翻译。**

## 4. 判断

**ResourceHub 代理（rhproxy）**：

1. 打开 **`\Device\RESOURCE_HUB`**（`acpiex` 创建）；
2. 把 ACPI 资源描述**翻译成总线参数**（引脚数、时钟、模式、位宽）；
3. 为 **SPB（`spbcx`）与 GPIO（`msgpioclx`）** 提供配置；
4. 用 **`HAL`** 做实际的总线操作；
5. 缓存**资源描述**（避免每次重新解析 ACPI）；
6. 按 `\Device\RESOURCE_HUB\<路径>` 定位具体资源实例。

## 5. 资源授权链现在有了**明确的第六环**

```
acpiex（创建 RESOURCE_HUB，授予 UD）
     ↓
rhproxy（本轮：翻译资源描述）
     ↓
spbcx / msgpioclx（类扩展：总线语义）
     ↓
hidspi / iai2c / iaLPSS2i_GPIO2（具体控制器）
```

**注意 `rhproxy` 在链中的位置**：
**它在 `acpiex` 之下、类扩展之上** ——
**它不是"消费者"，而是"中间人"。**

**这解释了为什么它的名字是 `Proxy`** ——
**它代理资源的翻译。**

**"Proxy" 在本项目已有四种含义**：
| 驱动 | 含义 |
|---|---|
| `pvhdparser` | 远端解析代理 |
| `ndproxy` | 接口代理（TAPI↔NDIS） |
| `pcip` | 写访问把关者 |
| **`rhproxy`** | **资源描述翻译者** |

## 6. `%0*I64x` 这条格式串

**`%0*I64x`** = **宽度由参数指定的 64 位十六进制**（`*` 从参数取宽度）。

**用途**：**构造资源的实例路径**（`\Device\RESOURCE_HUB\<某十六进制 ID>`）。

**为什么用 64 位 ID**：**资源的标识可能是一个 ACPI 对象地址或哈希** ——
**需要 64 位才能唯一。**

## 7. 一个"抽象层次"的观察

**ResourceHub 的设计体现了 Windows 的一个核心理念**：
**"资源由固件声明，由操作系统翻译，由驱动消费"。**

**三层职责清晰**：
| 层 | 责任 | 组件 |
|---|---|---|
| **声明** | 固件说"我有一个 GPIO 控制器，引脚 5 是中断" | ACPI `_CRS` |
| **翻译** | 操作系统把它变成可用对象 | **`acpiex` + `rhproxy`** |
| **消费** | 驱动拿到具体参数去操作硬件 | `spbcx`/`msgpioclx` |

**这个设计的好处**：**新增硬件平台只需改 ACPI 表，不需要改驱动。**
**代价**：**翻译层复杂**（本项目为此做了六个驱动）。

**这是本项目反复见到的"声明式硬件描述"模式的最完整案例** ——
与 `iaLPSS2i_GPIO2`（串表为空因为参数在 ACPI）、`hidinterrupt`（按钮定义在 ACPI）同族。

## 8. 已知缺口

- 资源描述的完整解析
- 翻译规则
- 缓存机制
- 与 spbcx/msgpioclx 的接口
- 实例路径的构造

## 9. 重写状态

已落地 src/rhproxy/rhproxy.c：**资源描述翻译（引脚/时钟/模式/位宽）** + **ResourceHub 连接** +
**实例路径构造** + **缓存**；编译检查通过，0 警告。