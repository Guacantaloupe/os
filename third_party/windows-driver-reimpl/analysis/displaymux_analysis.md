# DisplayMux.sys 逆向分析记录

目标文件：`C:\Windows\system32\DriverStore\FileRepository\displaymux.inf_amd64_da65a70f0c3ce0f3\DisplayMux.sys`（56 KB，PE32+ x86-64，10.0.26100.1150，~45 个函数）
身份：**Display Mux 驱动**（"Display Mux Driver"）——显示输出多路复用器控制：通过 ACPI 方法 **DMQU**（查询）/**DMCF**（配置）读取/切换两个显示位置（position 1/2），向 OS 显示栈暴露状态/切换/属性接口；带 watchdog 日志（WdLogNewEntry5/WdLogSingleEntry，剔除）。
框架：真 KMDF + watchdog.sys；契约可 WDM 直译。

## 结构

- FxStub（0x2d54 → **0xa03c 真实 DriverEntry**）；0x2c18 UnbindClass；0x1210 设备清理（0x1188 上下文析构：删 WDF 对象、释放 unicode 串与两个位置串）
- `0xa03c`：WdLogNewEntry5(0x4a)；**ZwQuerySystemInformation(0x67, buf, 8)**：buf 第二 dword 的 bit1 → 全局 [0x6144]（电源能力标志，疑现代待机，GAP）；WdfDriverCreate(EvtDriverDeviceAdd=**0x9150**)

## 设备创建（EvtDriverDeviceAdd 0x9150）

1. PNP 电源回调：PrepareHardware=**0x9010**、ReleaseHardware=**0x90b0**（释放两个位置串）
2. WdfDeviceCreate（EvtCleanupCallback=0x1210）；上下文 **FdoContext**(0x30)：{+0x00 PositionCount, +0x04 Ready(1)/错误码, +0x10 Pos1Name, +0x18 Pos2Name, +0x20 MuxName(UNICODE_STRING), +0x30 句柄}
3. [+0xe8] 配置 {0x1c, 2, [0x6144]?1:0, 2, 同, 2, 2}（依赖电源能力标志，GAP）
4. **WdfDeviceCreateDeviceInterface({93c33929-3180-46d3-8aab-008c84ad1e6e}**（0x5180 实测）)
5. [+0x9a0]/[+0x278]：句柄创建 + 第二接口关联（GAP）
6. **[+0x720]**：注册控制接口 **{2fb95b85-b487-45fe-bab4-717d1b908ed9}**（0x51e8 实测，旁存 "DMQU"/"DMCF" 名）：6 回调 {0x1290, 0x1290, **0x26c0 QueryStatus, 0x28a0 GetState, 0x2970 SetState, 0x2a40 ApplyProperties**}（DMF 式模块描述符；WDF 机制 GAP → WDM 用 IRP_MN_QUERY_INTERFACE 等价）

## ACPI 通道（与 acpitime 同族，信封不同）

- 同步下发助手 0x172c：WdfIoTargetSendIoctlSynchronously + **0x80000005 重试**（取所需大小重建缓冲，最多 2 次）
- **IOCTL 0x32c018**：'AeiF'(0x46696541) 信封 + 方法名 + 参数 → 'AeoB' 响应（0x1474 校验签名，失败 0xC014000F）
- **IOCTL 0x32c024**：取 Mux unicode 名 → ctx+0x20（RtlCreateUnicodeString，0x19c8）
- 响应通用格式：{+0x08 dword==1, +0x0c word(0 或 1), +0x0e word 长度(1..0x800), +0x10 载荷}

## PrepareHardware（0x9010 → 0x19c8 + 0x1f3c）

1. 0x19c8：IOCTL 0x32c024 取 Mux 名 → ctx+0x20
2. **DMQU(2)**：{1,0,8} 响应，载荷 qword = 位置数原始值 → 映射 {1→2, 2→3, 3→4, 其他→1} → ctx+0x00，并写接口属性 **pid 2**（DEVPROPKEY {fe347434-fde0-4b2a-905a-7d0127a9f01c}，UINT32）
3. **DMQU(3)/DMQU(4)**：取两个位置名（截断至 0x800）→ ctx+0x10/+0x18；**两名相同 → 错误 6**
4. **DMQU(1)**：取当前位置名，与 Pos1/Pos2 串匹配 → ctx+0x38 = 1/2；为 0 → 错误 8
5. 全过 → ctx+0x04 = 1（Ready）；任一失败：错误码 {3,5,6,7,8,9} 写 **pid 1** 属性（0x129c）+ [0x6140]=源码行

## 控制接口四函数（RequireReady = *(ctx+4)==1，否则 0xC00000AB）

| 函数 | 语义 |
|---|---|
| 0x26c0 QueryStatus | 组包 {+0x00 PositionCount, +0x08 Pos1Name(≤0x800), +0x808 Pos2Name(≤0x800), +0x1008 MuxName 的 ANSI 版（RtlUnicodeStringToAnsiString）} |
| 0x28a0 GetState | *out = ctx+0x38（1/2；为 0 → 0xC0000001） |
| 0x2970 SetState | 参数 0 → 0xC0000001；否则 0x1d48：目标==当前 → **0xC0000021**；否则 **DMCF**(目标位置名) → 响应 {1,0,8,qword 0} 校验 → ctx+0x38 更新 |
| 0x2a40 ApplyProperties | 最多 3 项 {type,subtype,data}：type 0/1/2 → 属性 **pid 3/4/5**（同 DEVPROPKEY 族），subtype 1={qword,dword}/2=NULL，IoSetDeviceInterfacePropertyData（type 0x1003，原始值记录） |

## 重写策略（KMDF → WDM 直译）

- AddDevice：FDO + 接口 {93c33929-…}；控制接口用 **IRP_MN_QUERY_INTERFACE**（GUID {2fb95b85-…}）暴露四函数（WDM 标准的回调表外授机制；原 KMDF 注册路径 GAP）
- ACPI 通道：IoBuildDeviceIoControlRequest 同步下发（0x32c018 'AeiF' 信封 / 0x32c024 名查询），0x80000005 重建重试
- 属性写入：IoSetDeviceInterfacePropertyData（MinGW 已有）
- watchdog/ZwQuerySystemInformation 标志：WdLog 剔除；[0x6144] 查询保留（bit1 语义 GAP）

## 已知缺口（诚实记录）

- [+0x720] 控制接口的 KMDF 注册机制（DMF 式 6 回调描述符）——WDM 侧以 QUERY_INTERFACE 等价，回调语义完整复刻
- 'AeiF' 信封精确帧格式（方法名/选择子布局按观察记录）
- [0x6144]（ZwQuerySystemInformation 类 0x67 bit1）语义与 [+0xe8] 配置含义
- 属性 type 0x1003 与 pid 3/4/5 的名称（DEVPROPKEY {fe347434-…} 族，pid 1=错误码、pid 2=位置数已坐实）
- FxStub/WdLog/CRT 按惯例剔除

## 符号地址表（PDB 实证，第 64 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`c0001010 |
| _GSHandlerCheck | 00000001`c0001020 |
| _GSHandlerCheckCommon | 00000001`c0001044 |
| _cpu_features_init | 00000001`c00010c0 |
| DisplayMuxFdoData::~DisplayMuxFdoData | 00000001`c0001188 |
| DisplayMuxDestroyFdoContainer | 00000001`c0001210 |
| WdfDeviceInterfaceReferenceNoOp | 00000001`c0001290 |
| guard_check_icall_nop | 00000001`c0001290 |
| WdfDeviceInterfaceDereferenceNoOp | 00000001`c0001290 |
| `CALLONEXIT<<lambda_dd5647662d1f411c504820c3f292e454> | 00000001`c000129c |
| AcpiEvaluateMethodIntArg | 00000001`c000131c |
| AcpiEvaluateMethodInternal | 00000001`c0001474 |
| AcpiEvaluateMethodStringArg | 00000001`c000151c |
| AcpiSendIrp | 00000001`c000172c |
| GetMuxAcpiName | 00000001`c00019c8 |
| ReadCurrentSwitchState | 00000001`c0001b2c |
