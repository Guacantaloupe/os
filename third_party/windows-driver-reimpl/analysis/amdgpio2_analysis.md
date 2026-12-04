# amdgpio2.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\amdgpio2.sys`（18 KB，PE32+ x86-64，"AMD GPIO Controller Driver" 2.2.0.71，PE 时间戳 2019-02-07）
身份：**GpioClx（GPIO 框架）客户端控制器驱动**——识别三种 AMD GPIO 控制器 HWID、映射寄存器、向 GPIO 框架注册标准客户端回调集。
特征：无 CFG（`DllCharacteristics=0x160`，**没有** GUARD_CF，故无 `__guard_dispatch_icall` 蹦床，全是直接调用）；**调试打印原样留在镜像里**（DbgPrintEx + 0x2f40-0x37a0 的格式串在 .text 尾部），这让回调清单几乎自解释。

## 导入表（全部 5 项 + WDFLDR）

```
ntoskrnl.exe: MmMapIoSpace, MmUnmapIoSpace, DbgPrintEx, RtlCopyUnicodeString, wcsncmp
WDFLDR.SYS  : WdfVersionBind/BindClass/Unbind/UnbindClass
```

**没有 GPIO 类扩展的导入**——`KmdfLibrary`/`GPIOClx` 两条 UTF-16 串证明走的是 KMDF **类扩展绑定**（`WdfVersionBindClass`），不是 `GPIO_CLX_RegisterClient` 导出。

## GpioClx 注册块（DriverEntry 0x9000，0xd8 字节）

| 偏移 | 值 | 说明 |
|---|---|---|
| +0x00 | 0xd8 (Size) | 0x00d80003 立即数 |
| +0x02 | 3 (Version) | 同上 |
| +0x08 | 0x420 | Flags |
| +0x18 | 0x1abc | 中断使能核心（引用 "AMDGpioEnableInterrupt" 串） |
| +0x28 | 0x270c | StartController |
| +0x30 | 0x27a0 | StopController（未在串表出现） |
| +0x38 | 0x1f08 | 保留/无串 |
| +0x40 | 0x2048 | QueryControllerInformation（无串，见下） |
| +0x48 | 0x15d8 | EnableInterrupt |
| +0x50 | 0x13cc | DisableInterrupt |
| +0x58 | 0x27fc | UnmaskInterrupt |
| +0x60 | 0x1970 | MaskInterrupts |
| +0x68 | 0x1c98 | QueryActiveInterrupts |
| +0x70 | 0x1000 | ClearActiveInterrupts |
| +0x78 | 0x11d8 | ConnectIoPins |
| +0x80 | 0x14cc | DisconnectIoPins |
| +0x88 | 0x2084 | ReadGpioPins |
| +0x90 | 0x28d4 | WriteGpioPins |
| +0x98 | 0x23fc | SaveBankHardwareContext |
| +0xa0 | 0x2324 | RestoreBankHardwareContext |
| +0xa8..0xb7 | 0 | 空槽 |
| +0xb8 | 0x21b4 | ReconfigureInterrupt |
| +0xc0 | 0x1f2c | QueryEnabledInterrupts |

（0x20 空槽、+0x0c..0x17 空；0xa8 起的 0x10 字节为空。）

DriverEntry 另建 0x20 字节 `WDF_DRIVER_CONFIG{Size=0x20, EvtDriverDeviceAdd=0x8000, EvtDriverUnload=0x8064}` 调 WdfDriverCreate（WDF 槽 0x3a0）。

## HWID 识别（GetGeneration 0x17b0 —— 注意：不是 PrepareHardware）

1. WdfDeviceAllocAndQueryProperty（WDF 槽 0x290）取硬件 ID，缓冲 **0x200** 字节
2. 多字符串逐项遍历（按双字节 NUL 长度扫描，0x1862-0x18d8）
3. 比较器 0x2ac8 的三个模板（宽串在 .text 0x2fc0/0x3030/0x3080）：
   - `*GPIO0010`（长 9）→ 世代标记 **1**，打印 "HWID GPIO0010 is found"
   - `*AMD0030`（长 8）→ 世代标记 **2**
   - `*AMDI0030`（长 9）→ 世代标记 **3**
4. 全部不匹配 → `0xC0000001`（0x1836 立即数）

**符号修正**：0x2ac8 的公开符号是 `amdgpio2!wcsncmp` —— 这是 CRT `wcsncmp` 的本地副本，**不是通配匹配器**。
所以三个模板是 Windows 的**供应商无关兼容 ID 字面量**（`*GPIO0010` 这类 `*` 前缀是 ID 本身的一部分，如 `*PNP0C09`），
比较是 `wcsncmp(template, candidate, len)` 的**等长全字符串比较**（len 恰为不含 NUL 的长度），没有通配语义。
第 3 轮曾据"`*` 前缀 + 长度 9/8/9"推断为后缀通配，属误判，已在重写代码中改正。

## 寄存器模型（ReadGpioPins 0x2084，逐指令实测）

- **每引脚一个 dword 寄存器**；**每个 bank 间隔 0x100 字节**（`shl $6` 后按 dword 缩放：`base + (bank<<6)*4`）
- **bit 16 = 引脚输入电平**（`bt $0x10,%ebx`）
- 每 bank 引脚数表（0x20b0-0x20da 的 switch）：`{0x3f, 0x40, 0x38, 0x20}`
- 越界 bank → 计数 0（不报错）
- 循环里每次读都打印 `READ_REGISTER_LONG(0x%lx + 0x%lx) = 0x%x`

ReadGpioPins 伪码：
```
count = table[BankId];  *out = 0;
for (i = 0; i < count; i++)
    if (read(bank*0x100 + i*4) & (1<<16)) *out |= 1ull << i;
log("Read out Bank %d, PinValues: 0x%I64X", BankId, *out);
return 0;
```

## QueryControllerInformation（0x2048）

```
if (version == NULL || info == NULL) return 0xC00000BB;
if (*version != 0)                   return 0xC00000BB;
info->[0x00] = 0x00280001;
info->[0x08] |= 1;
info->[0x10] = 10000;
info->[0x18] = 60000000;
info->[0x20] = 0;
return 0;
```

## 回调 ↔ 函数 ↔ 调试串对照（**已用微软公开 PDB 符号逐项核对**）

| 回调（PDB 真名） | 地址 | 关键调试串 |
|---|---|---|
| AMDGpioClearActiveInterrupts | 0x1000 | "BankID %d ClearActiveMask 0x%I64X" |
| AMDGpioConnectIoPins | 0x11d8 | "configure BankID %d PinNumber %d as input/output" |
| AMDGpioDisableInterrupt | 0x13cc | `AMDGpioDisableInterrupt` |
| AMDGpioDisconnectIoPins | 0x14cc | "configure ... as default" |
| AMDGpioEnableInterrupt | 0x15d8 | "Enable Interrupt with IntMode(%s)"（LevelSensitive/Latched） |
| **AMDGpioGetGeneration** | **0x17b0** | "HWID GPIO0010/AMD0030/AMDI0030 is found" |
| AMDGpioMaskInterrupts | 0x1970 | "BankID %d PinMask 0x%I64X" |
| **AMDGpioPrepareController** | **0x1abc** | `AMDGpioEnableInterrupt` 串（中断连接核心） |
| AMDGpioQueryActiveInterrupts | 0x1c98 | "PinNumber #%d is active while EnabledMask is 0x%I64X" |
| **AMDGpioQueryControllerBasicInformation** | **0x1f08** | （无串） |
| AMDGpioQueryEnabledInterrupts | 0x1f2c | "BankID %d EnabledMask is 0x%I64X" |
| **AMDGpioQuerySetControllerInformation** | **0x2048** | （无串，固定块 0x00280001/10000/60000000） |
| AMDGpioReadGpioPins | 0x2084 | "Read Bank %d" / "Read out Bank %d, PinValues: 0x%I64X" |
| AMDGpioReconfigureInterrupt | 0x21b4 | `AMDGpioReconfigureInterrupt` |
| **AMDGpioReleaseController** | **0x22e8** | （无串） |
| AMDGpioRestoreBankHardwareContext | 0x2324 | "Restore GPIO register context of BankID %d and enter F%d" |
| AMDGpioSaveBankHardwareContext | 0x23fc | "Save GPIO register context of BankID %d and enter F%d" |
| **AMDGpioSetDebounceTimeout** | **0x2434** | （无串） |
| **AMDGpioSetDebounceTimeoutForGpio0** | **0x252c** | （无串） |
| AMDGpioStartController | 0x270c | "It will %s restore GPIO register context" |
| **AMDGpioStopController** | **0x27a0** | （无串） |
| AMDGpioUnmaskInterrupt | 0x27fc | "BankID %d PinNumber %d" |
| AMDGpioWriteGpioPins | 0x28d4 | "BankID %d GEvent (%d) set to high/low" |
| AMDGpioEvtDeviceAdd / EvtDriverUnload | 0x8000 / 0x8064 | — |
| DriverEntry | 0x9000 | — |

另有 CRT/框架符号：`wcsncmp`(0x2ac8 本地副本)、`memset`(0x2e40)、`__security_check_cookie`(0x2aa0)、
`FxStub*`/`WdfVersion*`、`WdfDriverGlobals`(0x5100)、`WdfFunctions_01015`(0x5108)、**`GPIOClx_BIND_INFO`(0x5050)**、
**`GpioClxExportedInterfaces`(0x5340)** —— 后两个直接证实"通过 GPIOClx 类扩展导出接口表注册"的路径
（0x9192 处 `call *0x5340` 即 `GpioClxExportedInterfaces`，第 3 轮记为"地址可疑"的位置至此定案）。

## 第 3 轮 → 第 4 轮（PDB）修正清单

| 项 | 第 3 轮结论 | PDB 核对后 |
|---|---|---|
| 0x17b0 | PrepareHardware | **AMDGpioGetGeneration**（HWID→世代，资源映射另在 StartController 路径） |
| 0x1abc | 中断使能核心 | **AMDGpioPrepareController** |
| 0x2048 | QueryControllerInformation | **AMDGpioQuerySetControllerInformation** |
| 0x1f08 | 保留槽 | **AMDGpioQueryControllerBasicInformation** |
| 0x2ac8 | 通配匹配器 | **wcsncmp**（本地副本）→ HWID 是等长全串比较 |
| 0x5340 | 地址可疑的未知指针 | **GpioClxExportedInterfaces** |
| — | 未识别 | 新增 **ReleaseController(0x22e8)**、**SetDebounceTimeout(0x2434)**、**SetDebounceTimeoutForGpio0(0x252c)**、**StopController(0x27a0)** |

## 已知缺口

- **类扩展绑定本身**不可复现（`WdfVersionBindClass("GPIOClx")` 的运行时表）；重写里以显式解析的函数指针占位
- 除 bit16（输入电平）外的**寄存器位语义**（中断使能/屏蔽/挂起/清除位、bank 上下文寄存器区间）未复原；相关回调保持同样的入参/返回/打印契约，位操作标 GAP
- ConnectIoPins/DisconnectIoPins 的引脚功能/配置解码（PinConfig/PinFunction 参数块）未复原
- 0x1abc（中断使能核心）与 0x22e8、0x2aa0/0x2ad0/0x2b00 等小函数未逐一取证
- 0x2ac8 通配比较器的精确语义（仅从调用形态与 `*` 前缀推断为后缀匹配）

## 重写状态

已落地 `src/amdgpio2/amdgpio2.c`（编译检查通过，0 警告）。GpioClx 结构按观测偏移在本地声明（DDK 头里没有 gpio.h），并带 `sizeof==0xd8` 编译期断言。
