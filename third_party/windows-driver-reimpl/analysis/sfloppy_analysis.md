# sfloppy.sys — SCSI Floppy Driver (classpnp 客户端) — 分析

来源：黑盒静态分析（objdump -x/-d -s、strings）。版本 10.0.26100.9818。纯 WDM，无 WDF。

## 1. 概览

SCSI 软盘类驱动，基于 CLASSPNP.SYS 类框架。导入：
- CLASSPNP：ClassInitialize, ClassCreateDeviceObject, ClassClaimDevice, ClassInitializeSrbLookasideList, ClassDeleteSrbLookasideList, ClassInitializeMediaChangeDetection, ClassDeviceControl, ClassCompleteRequest, ClassSendSrbSynchronous/Asynchronous, ClassAcquireRemoveLockEx, ClassReleaseRemoveLock, ClassReadDriveCapacity, ClassModeSense, ClassFindModePage, ClassQueryTimeOutRegistryValue, ClassAsynchronousCompletion
- ntoskrnl：内存/事件/IRP 构建/符号链接/设备接口注册/配置信息/_vsnprintf/_vsnwprintf/RtlFreeUnicodeString

字符串：`\Device\Floppy%u`、`\ArcName\scsi(%u)disk(%u)fdisk(%u)`、`\ArcName\multi(%u)disk(%u)fdisk(%u)`。版本资源 "SCSI Floppy Driver"。

## 2. 节布局

| 节 | RVA | 内容 |
|---|---|---|
| .text | 0x1000 (0x1477) | 核心逻辑 + INIT 辅助 |
| .rdata | 0x4000 (0x6e4) | 模式页表（0x46a0-0x46e0：密排 0x70/0x06/0x16 字节组）、unwind |
| .data | 0x5000 | 安全 cookie 0x5000 / 补码 0x5008、驱动全局 |
| PAGE | 0x8000 (0x14a3) | 分发/电源/PNP/超时查询代码 |
| INIT | 0xa000 | DriverEntry 0xa010、cookie init 0xa044、init 0xa078 |

主要函数（pdata）：0x1010-0x46e0 .text；0x8000-0x94a3 PAGE；0xa010/0xa078 INIT。

## 3. DriverEntry（0xa010 → 0xa078）

- 调 0xa044 = __security_init_cookie（默认 0x2B992DDFA232，== 默认或未设 → __fastfail(6)；否则 ~cookie → 0x5008）
- 0xa078：栈上构建 0x188 字节 CLASS_INIT_DATA（先 0x1f80 = memset 清零），按**观测偏移**：
  - +0x00 Size=0x188
  - +0x08 FdoExtensionSize=0x4D8
  - +0x0C PdoExtensionSize=7
  - +0x14 =5
  - +0x18 =0x1770（回调 A）
  - +0x20 =0x19E0（回调 B）
  - +0x28 =0x1110（回调 C）
  - +0x30 =0，+0x38 =0
  - +0x40 ClassError=0x1650
  - +0x48 =0x8B30（回调 D，PAGE）
  - +0x50/+0x58? =0
  - +0x60 =0x1A10（ClassAddDevice）
  - +0x70? … =0
  - +0x158 =0x8870（回调 E，PAGE）
  - +0x170 =0
  - +0x178 =0x8D70（回调 F，PAGE）
- rcx=DriverObject, rdx=RegistryPath, r8=&data，`call ClassInitialize`（IAT 0x140007038）

语义对应（依 classpnp 公开契约推定，标注 probable）：FDO ext 0x4D8 字节、PDO ext 7、错误回调 0x1650、AddDevice 0x1A10、设备控制 0x1110、StartIo 0x19E0、电源 0x8A20/0x8870、超时查询 0x8D70。

## 4. PAGE 函数摘录

- 0x8000：SRB/功能分发雏形——`ExAllocatePool2(tag='SFop')`（imm 'S','F','o','p'），对功能码 0xc00000c0（DeviceIoControl）/0x105458b（= 'S'+… 掩码）分支，走 ClassSendSrbAsynchronous / ClassCompleteRequest。
- 0x8870：电源处理（IRP_MJ_POWER 路径，调用 ClassQueryTimeOutRegistryValue 与事件初始化）。
- 0x8a20：PNP 查询/设备接口状态（IoSetDeviceInterfaceState、ExFreePoolWithTag）。
- 0x8b30：StartIo/读写验证（构建异步/同步 FSD 请求，IoSetHardErrorOrVerifyDevice）。
- 0x8d70：超时注册表查询包装（ClassQueryTimeOutRegistryValue）。

## 5. .text 函数摘录

- 0x1110：设备控制处理（switch IRP 控制码，media change 检测挂接 ClassInitializeMediaChangeDetection）
- 0x1650：ClassError 回调（错误日志 _vsnprintf 格式化）
- 0x1770：读写验证回调（IoBuildSynchronousFsdRequest → IofCallDriver，KeWaitForSingleObject）
- 0x19e0：StartIo 回调（SRB 构建 + ClassSendSrbSynchronous）
- 0x1a10：AddDevice（ClassCreateDeviceObject + ClassInitializeSrbLookasideList + IoRegisterDeviceInterface + IoCreateSymbolicLink(\Device\Floppy%u) + ClassClaimDevice + IoAttachDeviceToDeviceStack）
- 0x1a40..0x22c7：PNP/电源/移除子流程（KeInitializeEvent、lookaside 删除、接口状态翻转）
- 0x46a0-0x46e0：rdata 模式页/密度表（GAP：逐字节含义）

## 6. 全局

- .data 0x5000/0x5008：security cookie / 补码
- 其余 .data 0x5010-0x53c0：设备扩展镜像与 lookaside 头（GAP）

## 7. 重写要点

- DriverEntry 按观测偏移构建 0x188 字节 init 块 → ClassInitialize
- 回调骨架（AddDevice/StartIo/DeviceControl/Error/Power/PnP/TimeoutQuery）按观测行为重写；SRB 体、模式页表、密度/格式簿记标 GAP
- 'SFop' 池标签、`\Device\Floppy%u`、ArcName 两种形态保留

## 符号地址表（PDB 实证，第 58 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`40001010 |
| RtlStringCbPrintfA | 00000001`40001020 |
| RtlStringCbPrintfW | 00000001`40001094 |
| ScsiFlopDeviceControl | 00000001`40001110 |
| ScsiFlopInitDevice | 00000001`40001650 |
| ScsiFlopProcessError | 00000001`40001770 |
| ScsiFlopReadWriteVerification | 00000001`400019e0 |
| ScsiFlopStopDevice | 00000001`40001a10 |
| _GSHandlerCheck | 00000001`40001a1c |
| _GSHandlerCheckCommon | 00000001`40001a40 |
| _cpu_features_init | 00000001`40001ab0 |
| guard_check_icall_nop | 00000001`40001b80 |
| _security_check_cookie | 00000001`40001ba0 |
| guard_dispatch_icall_nop | 00000001`40001be0 |
