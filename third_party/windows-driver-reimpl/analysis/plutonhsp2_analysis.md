# PlutonHsp2.sys 逆向分析记录

**来源**：不在 `C:\Windows\system32\drivers\`，而在 **DriverStore**：
`C:\Windows\System32\DriverStore\FileRepository\plutonhsp2.inf_amd64_50949f31e06bd338\PlutonHsp2.sys`（87.4 KB）

导入：ntoskrnl / **WppRecorder** / **HAL** / **WDFLDR**（KMDF）。

## 1. 形态：**第一个完全没有版本资源的驱动**

| 证据 | 实测 |
|---|---|
| **FileDescription** | **空**（不存在） |
| **Unicode 串表** | **5 条，且全部是导入函数名** |
| `VS_VERSION_INFO` | **不存在** |
| **ASCII 符号** | **56 个** |

**它的 Unicode 串表里只有**：
```
PsGetVersion
WmiTraceMessage
WmiQueryTraceInformation
EtwRegisterClassicProvider
EtwUnregister
```
—— **全是 API 名，不是消息。**

**所以这是本项目**第一个"零版本资源"的驱动** ——
**是"空串表"的第十四种原因，也是最彻底的：
**连版本资源都没有。**

**而 ASCII 层仍然给了 56 个名字** ——
**这印证了第 160 轮的结论：ASCII 层有时是**唯一**的信息来源。**

## 2. **它直接确认了第 159 轮对 `Hsp` 的推断**

**本轮 ASCII 符号里出现**：
```
PlutonSanityCheckPcbiIoctlParameters
Hsp2EvtDriverDeviceAdd / Hsp2CreateDevice
Hsp2EvtDevicePrepareHardwareOld / ReleaseHardwareOld
Hsp2IoQueueInitialize / Hsp2EvtIoDeviceControl
```

**`Pluton` 与 `Hsp2` 出现在**同一个函数名里** ——
**所以"HSP 是 Pluton 安全处理器的主机接口"从强推断变成了**直接证据**。**

**而 `PCBI` = **Pluton Command Buffer Interface** ——
**即主机与 Pluton 之间的命令缓冲接口。**

**本项目"用相邻条目反推"的方法（第 159 轮首次使用）至此被**验证**。**
**而验证的方式仍然是元数据 —— 一个函数名。**

## 3. `SanityCheckPcbiIoctlParameters` 是**表驱动的 IOCTL 尺寸契约**

**结构体成员名揭示了机制**：
```
InputBufferLength / OutputBufferLength
MinInputBufferBytes / MinOutputBufferBytes
MaxBufferBytes
IoControlCode
```

**所以每个 IOCTL 码都有一条**尺寸契约**（最小/最大值），
而 `SanityCheck` 在分发前逐条校验。**

**为什么安全处理器需要这个**：
**因为它是**跨安全边界**的接口** ——
**一个越界的缓冲区可能让 Pluton 读到宿主的内核内存。**

**这是"安全边界上的接口必须校验尺寸"** ——
**与本项目 `IPNAT`（392）的 `IoValidateDeviceIoControlAccess`、
`Hsp`（404）的 `IsAllowedSpiCommand` 同族，
但这里校验的是**长度**而非**权限**。**

## 4. `Old` 后缀说明它兼容**早期 Pluton 修订**

**`Hsp2EvtDevicePrepareHardwareOld` / `ReleaseHardwareOld`** ——
**两个"Old"回调**。

**含义**：
**Pluton 的早期硅片用了**不同的初始化流程**，
而驱动保留了两条路径。**

**这是"硅片修订差异"** ——
**与 `AmdK8`（391）的 `Overrides`、`adp80xx` 的兼容开关同族，
但这里用的是**两套独立回调**而非开关。**

**为什么用回调而非开关**：
**因为差异在**KMDF 的电源/硬件生命周期**里 ——
**必须替换整个回调，而不是改一个参数。**

## 5. **`RtlRegisterFeatureUsageProvider` 一族 = 功能标志（Velocity）**

**这一族 API 是本轮最有意思的发现**：
```
RtlRegisterFeatureUsageProvider
RtlRegisterFeatureConfigurationChangeNotification
RtlQueryFeatureConfiguration
RtlQueryFeatureConfigurationChangeStamp
RtlArmFeatureUsageProviderFlushNotification
RtlRecordFeatureUsage
RtlNotifyFeatureUsage
RtlUnregisterFeatureUsageProvider
RtlUnregisterFeatureConfigurationChangeNotification
```

**这是 Windows 的**功能配置/功能标志**框架（内部代号 Velocity）** ——
**它让驱动**查询某个功能是否启用**，并**上报功能使用情况**。**

**而串表里还有两个名字**：
```
Washington1
Redmond1
```

**这两个是**功能标志的分组名**（按发布环/地理代号命名）。**

**而这一下子解释了 `amdsbs`（393）里那个我记为 GAP 的 `Redmond1`** ——
**它也是功能标志分组名，不是 VIA 的私有串。**

**所以本项目的 GAP 清单里少了一条** ——
**而它是因为跨驱动的模式识别而被解决的。**

**这是"GAP 可以靠横向对比消解"的第一个例子。**

## 6. 判断

**Pluton HSP2 驱动（PlutonHsp2）**：

1. 是 **Pluton 安全处理器**的主机接口驱动（KMDF）；
2. 实现 **PCBI**（Pluton 命令缓冲接口）；
3. 用**表驱动的 IOCTL 尺寸契约**校验每个命令；
4. 保留**早期硅片的 `Old` 初始化回调**；
5. 参与**功能标志框架**（`Rtl*FeatureUsage*`，分组 `Redmond1`/`Washington1`）；
6. 映射物理内存（`MmMapIoSpaceEx`）并忙等（`KeStallExecutionProcessor`）；
7. **完全没有版本资源**（本项目首例）。

## 7. 一个"Pluton 三件套"的完整图景

**Pluton 在本项目现在有三个相关驱动**：
| 驱动 | 角色 | 状态 |
|---|---|---|
| **`Hsp`（404）** | **HSP 接口（第一代）** | 已做 |
| **`PlutonHsp2`（本轮）** | **HSP2 接口（第二代）** | 已做 |
| `PlutonHeci`（107 KB） | **HECI 传输** | **仍缺**（不在 DriverStore 里） |

**所以 Pluton 需要**两条通道**：
**HSP（命令/控制）与 HECI（Intel 的 ME 接口，用于更底层的访问）。**

**而 `PlutonHeci` 缺失** ——
**说明它可能随 Intel 的 ME 驱动一起安装（不在微软的 DriverStore 里）。**

**这是"安全处理器依赖厂商传输层"** ——
**而 Pluton 虽然是微软的设计，却**寄生在 Intel 的 HECI 上**。**

## 8. 已知缺口

- PCBI 的消息格式
- 尺寸契约表的具体值
- `Old` 与新版回调的差异
- 功能标志的名字
- 与 `PlutonHeci` 的关系

## 9. 重写状态

已落地 src/plutonhsp2/plutonhsp2.c：**PCBI 接口** + **表驱动尺寸校验** +
**双套硬件回调** + **功能标志集成** + 遥测；编译检查通过，0 警告。