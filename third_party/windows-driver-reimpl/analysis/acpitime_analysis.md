# acpitime.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\acpitime.sys`（56 KB，PE32+ x86-64，10.0.26100.1150，~30 个函数）
身份：**ACPI Wake Alarm 驱动**（"ACPI Wake Alarm"）——实现 ACPI 规范唤醒闹钟控制方法集（_GCP/_GRT/_SRT/_STV/_STP/_TIV/_TIP/_GWS/_CWS），向用户态暴露 RTC 读写、双路唤醒定时器布防/查询、能力查询；并通过 ACPI 通知回调维护 `PoSetFixedWakeSource` 唤醒源掩码。
框架：真 KMDF（FxStub 样板同前），契约可 WDM 直译（方法论第 17 条）。

## 结构

- FxStub：0x12e4 FxStubDriverEntry（绑定 → 0x14a4 BindClasses → 0x162c InitTypes → **0xa03c 真实 DriverEntry**）；0x11a8 UnbindClass；0x1470 Unload 包装
- `0xa03c`：WdfDriverCreate(EvtDriverDeviceAdd=**0x8330**)；全局 [0x5370]=0
- 0x1020 = 有界拷贝助手（KMDF 字符串/缓冲复制）；0x10e0/0x1790/0x16f8/0x171c = CRT；0x17d0/0x1800/0x1830 = CFG/间接调用蹦床；0x1880+ = memcpy/memset
- **ACPI 方法求值统一走总线 IOCTL 0x32c004**（WdfIoTargetSendIoctlSynchronously [+0x5d0]）：信封 {'AeiB'/'AeiI'/'AeiC', 方法名(4字节), 参数…} → 响应 {'AeoB', 状态/版本, 载荷}（与 vmgencounter 同一总线求值通道，0x32c004 = ACPI 评估方法 IOCTL）

## 设备创建（EvtDriverDeviceAdd 0x8330）

1. WDF_PNPPOWER_EVENT_CALLBACKS：PrepareHardware=**0x85b0**、ReleaseHardware=**0x8740**
2. **WDM IRP 预处理**：IRP_MJ_PNP/IRP_MN_QUERY_CAPABILITIES → 回调 **0x8190**（拷栈下传 + 完成例程 0x8010 嗅探能力字节 → 全局 [0x5370]）
3. WdfDeviceCreate → [+0x178] 电源能力配置 {0x14,5,1,1,0}（原始值记录，语义 GAP）
4. WdfIoQueueCreate（并行，EvtIoDeviceControl=**0x90e0**）
5. WdfDeviceCreateDeviceInterface(**{97f99bf6-4497-4f18-bb22-4b9fb2fbef9c}**，0x4188 实测)

## PrepareHardware（0x85b0）

1. [+0x418] 七参注册（GUID **{b091a08a-ba97-11d0-bd14-00aa00b7b32a}**，0x4198 实测）→ 取得通知注册函数（devExt+0x48）与上下文
2. 经 devExt+0x48 注册 **WaAcpiNotifyCallback(0x8040)**（DbgPrint 格式串 "WaAcpiNotifyCallback(%p, %#08lx)" 坐实名称）；失败则经 devExt+0x18/+0x08 注销
3. **_GCP 查询**（0x87d4）→ devExt+0x5c 能力位；**方法不存在（0xC0000034）时取默认 0xff**
4. 若 (caps & 0x10) 且 [0x5370]==6：执行与通知回调相同的布防逻辑（见下）

## WaAcpiNotifyCallback（0x8040，notifyCode==2 时）

1. _GWS(0)、_GWS(1)（0x8910：'AeiI' 信封 {index}，输出状态 dword）查询两路定时器唤醒状态；bit1 = 已触发
2. 有触发（ebx 记 bit3/bit4）→ _CWS(0)、_CWS(1) 清除（0x8208：输出 dword==0 为成功）
3. 无触发 → 对 devExt+0x58（布防掩码）中已布防的路，用 0x9370（_TIV/_TIP 查询，-1=未布防）核实后计入 ebx
4. **PoSetFixedWakeSource(ebx)**（bit3=定时器0，bit4=定时器1）

## 用户态 IOCTL（EvtIoDeviceControl 0x90e0）

队列状态检查（[+0x8c0]，为真→0xC0000010）→ 按需取输入/输出缓冲 → 分派；未知码 → 0xC0000010；长度不符 → 0xC0000004。

| IOCTL | 方法 | 输入 | 输出 | Information |
|---|---|---|---|---|
| 0x294210 | _GRT 读 RTC | — | 0x10 时间（caps&8==0 时 +0x08 字强制 0x1f4） | 0x10 |
| 0x294214 | _SRT 写 RTC | 0x10 时间（需 caps&4） | — | 0 |
| 0x294218 | 读全局 | — | [0x5370] dword | 4 |
| 0x29421c | 能力结构 | — | 0x14（见下） | 0x14 |
| 0x298200 | _STV 布防 | {index,value} 8 字节 | — | 0 |
| 0x298204 | _STP 布防 | {index,value} 8 字节 | — | 0 |
| 0x29c208 | _TIV 查询 | {index}（出 8 字节） | {index, 状态} | 8 |
| 0x29c20c | _TIP 查询 | {index}（出 8 字节） | {index, 状态} | 8 |

- _STV/_STP/_TIV/_TIP 需 (caps & 0x1f3)!=0，否则 0xC00000BB；首参数（定时器索引）仅允许 0/1，否则 0xC000000D
- _STV/_STP 成功后更新 devExt+0x58 布防掩码：value != -1 → 置位（路0=0x08，路1=0x10）；value == -1 → 清除
- 0x8e58 信封：'AeiC'+方法名+{索引[,值]}+0x40000 标志 dword；_TIV/_TIP 输出 {索引, 结果}
- 能力结构（0x8a40，0x14 字节）：+0x00..+0x06 = caps 位 0/1/5/7/6/8/4 的布尔展开；+0x08 = [0x5370]；+0x0c = bit2?1:0；+0x10 = bit2 ? (~bit3)&1 : 2

## 其他

- [0x5370]：PNP QUERY_CAPABILITIES 预处理完成例程（0x8010）从总线 DEVICE_CAPABILITIES+0x2c 嗅探的 dword（与 6 比较门控布防；语义 GAP——EjectionType/Removable 区域）
- ReleaseHardware（0x8740）：注销通知回调（devExt+0x50/+0x48 函数指针）
- 0x8010 同时处理 PendingReturned 标记

## 重写策略（KMDF → WDM 直译）

- AddDevice：建 FDO + 注册接口 + _GCP 查询 + （caps&0x10 && g_State==6）布防；通知注册通道 GAP（同 gencounter 处理：逻辑完整实现为函数，触发源留空）
- PNP：QUERY_CAPABILITIES 下传+完成例程嗅探；其余下传
- POWER：PoStartNext+跳栈+PoCallDriver
- IOCTL：按上表；总线求值经 IoBuildDeviceIoControlRequest(0x32c004) 同步下发

## 已知缺口（诚实记录）

- 通知注册机制（[+0x418] 七参调用、devExt+0x48/+0x50/+0x18/+0x08 函数指针来源）——ACPI 总线私有通道，GAP
- [0x5370] 的精确语义（DEVICE_CAPABILITIES+0x2c）与 ==6 门控含义
- [+0x178] 电源能力配置 {0x14,5,1,1,0} 字段语义
- 信封精确帧格式（0x40000 标志、_GRT 尾部 {1,8} 等按观察记录）
- WDF 偏移→API 名称为语义推断；FxStub/CRT 按惯例剔除

## 符号地址表（PDB 实证，第 61 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`c0001010 |
| memcpy_s | 00000001`c0001020 |
| invalid_parameter | 00000001`c00010c0 |
| guard_check_icall_nop | 00000001`c00010c0 |
| _cpu_features_init | 00000001`c00010e0 |
| FxStubDriverUnloadCommon | 00000001`c00011a8 |
| FxDriverEntry | 00000001`c00012b0 |
| FxDriverEntryWorker | 00000001`c00012e4 |
| FxStubDriverUnload | 00000001`c0001470 |
| FxStubBindClasses | 00000001`c00014a4 |
| FxStubInitTypes | 00000001`c000162c |
| _GSHandlerCheck | 00000001`c00016f8 |
| _GSHandlerCheckCommon | 00000001`c000171c |
| _security_check_cookie | 00000001`c0001790 |
