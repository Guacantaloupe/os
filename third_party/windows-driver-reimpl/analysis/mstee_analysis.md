# MSTEE (mstee.sys) — WDM Tee/Communication Transform Filter — 分析

来源：黑盒静态分析（objdump -x/-d、strings）。签名版本 10.0.26100.9818。
导入仅 ntoskrnl(RtlCompareMemory/ExAllocatePoolWithTag/ExFreePool) + ks.sys(KsInitializeDriver, KsFilterGetFirstChildPin, KsFilterGetChildPinCount, KsPinGetParentFilter, _KsEdit, KsPinGetConnectedPinInterface, KsPinGetNextSiblingPin)。纯 WDM/KS，无 WDF。

## 1. 节布局

| 节 | RVA | 说明 |
|---|---|---|
| .text | 0x1000 | 小 thunk + memcpy 助手 0x1200 |
| fothk | 0x2000 | hot-patch |
| .rdata | 0x3000 | unwind |
| .data | 0x4000 | 安全 cookie 0x4000 / 补码副本 0x4008 |
| .guids | 0x7000 | 7 个 GUID（见 §4） |
| PAGE | 0x8000 | 4 个 KS 分发函数 |
| PAGECONS | 0x9000 | KSDEVICE_DESCRIPTOR / KSFILTER_DESCRIPTOR / KSPIN_DESCRIPTOR 常量表 |
| INIT | 0xa000 | DriverEntry + __security_init_cookie |

## 2. DriverEntry（0xa010）

```
sub_0xa044()                        ; __security_init_cookie（校验 0x4000 != 0 / != 0x2B992DDFA232，
                                    ; 否则 __fastfail(6)；否则 取反→0x4008）
r8 = &0x9120                         ; KSDEVICE_DESCRIPTOR
return KsInitializeDriver(rcx=DriverObject, rdx=RegistryPath, r8=desc)
```

## 3. PAGE 分发函数

### 0x8010（pin 集状态同步，~80 行）
签名 (rcx=Filter/Pin ctx, rdx=IRP)。从 IRP 取 IoStack (+0x10)→Parameters(+0x8)：
- `rax = *(+0x10)` 源描述符；rcx = 目标 pin 描述符；edi=新状态(+0x30 源)，rsi=事件(+0x28 源)
- 目标 +0x34 = 新状态；遍历 pin 链（`rbx = *rbx; rbx += 8` 步进，+0x20 链指针判空）找状态不小于新状态的兄弟 pin
- 无匹配 → `STATUS_UNSUCCESSFUL (0xC0000001)`
- 找到 → 目标 +0x34 = 新状态；置 +0x3c = 1；从源 +0x4/+0x8..0x18 拷 24 字节队列头到目标 +0x10 处描述符（含 btr $9 清 +0x30 的 bit9）；剩余项（size>0x38 时）`call 0x1200`（memcpy 助手=RtlCompareMemory 版 memmove）
- 最后 `call 0x1200(rdi=state, rsi=event, rcx=目标+0x28)` 同步事件/状态
- 成功 → STATUS_SUCCESS

### 0x8100（拓扑连接属性处理，~70 行）
`call *0x140006020` = KsPinGetConnectedPinInterface（参数 = IRP 栈，xor 1 的 0x18 偏移选择 sink/source 侧）。
取得连接 pin 后比较接口 GUID：
- 比较 (rdi+0x20,+0x28) 与 (rcx+0x20,+0x28)，不匹配则与 .guids+0x00 处的 16 字节（全 0，"空接口"）兜底
- 第二对 (rdi+0x30,+0x38) 同样比较；完全不匹配 → `STATUS_NO_MATCH (0xC0000272)`
- 匹配后取源 (rcx)+0x00 的类型计数：
  - 调用方未给缓冲（+0x58(rsp)==0）→ `*(0x68(rsp)) = 计数`，返回 `0x80000005 (BUFFER_OVERFLOW)`
  - 调用缓冲(+0x58) < 计数 → `STATUS_BUFFER_TOO_SMALL (0xC0000023)`
  - 足够 → 写回计数，`call 0x1200` 拷贝列表，返回成功

### 0x8210（filter 处理钩子，~30 行）
`KsPinGetParentFilter` → 若 filter +0x10（连接计数？）非 0：
- 遍历子 pin（`KsFilterGetChildPinCount` 循环，0x20 为计数），累加返回值
- 总和 == 1 → `KsFilterGetFirstChildPin`（thunk 0x140006050），并把 filter +0x10 清零
返回 STATUS_SUCCESS。

### 0x82a0（数据流/分配路径主函数，~0x550 行，带 EH）
函数头做安全 cookie 校验（.data 0x4000 与 rsp 异或）。
- `KsPinGetParentFilter`（0x18 偏移 xor 1 两次，分别取 sink/source），失败走第二分支
- 比较两个 pin 的 +0x60 上下文 (rcx)/(rdx) 首 4 字节，不等 → 0x87c8 清理分支
- `KsFilterGetChildPinCount` 再比较数量
- `KsPinGetConnectedPinInterface(pin, &0x7060-GUID, -0x11(rbp)=&iface)` — 取 IStreamPointer/队列接口（GUID {28F54685-06FD-11D2-B27A-00A0C9223196}，=KSINTERFACESETID_Standard）
- 成功 → 栈上构造 0x18 字节 STREAM_DESCRIPTOR 初始化块（常量来自 0x9030 movaps：{1,0,1,1,0,0, GUID {D833F8F8-7894-11D1-B069-00A0C9062802}, 0,0,0, 0x80000083, 0x300}）
- `_KsEdit`（0x140006010）：对 pin 数据 +0x70 做原位编辑
- 错误码特判：`0xC0000225 (STATUS_NOT_FOUND)` / `0xC0000230 (STATUS_*PIPE_? INVALID_DEVICE_REQUEST 类)` → 走 0x40b 相容分支
- 成功后 `*(pin+0x70) += 0x38`；检查兄弟 pin 的 +0x70，取较小值同步
- 后续含 `bts $1`、状态写回 0x3c、两次 `call 0x1200` 拷贝等（细节为数据路径簿记）
- EH handler = 0x1048（.text）

### .text 助手
- 0x1200：`memcpy` 助手（基于 RtlCompareMemory/thunk 循环，0x14aa 尾）
- 0x1010/0x1030：异常/unwind 尾；0x1048：C-specific handler；0x106c/0x10e0：__scrt 尾块
- 0x1120/0x1150/0x1180：jmp thunk（转发到 ks.sys）

## 4. .guids（0x7000，原始字节序解码）

| 偏移 | GUID | 用途 |
|---|---|---|
| 0x7000 | 00000000-0000-0000-0000-000000000000 | "空接口" 兜底比较对象（0x8100） |
| 0x7010 | 0A4252A0-7E70-11D0-A5D6-28DB04C10000 | KSCATEGORY_COMMUNICATIONSTRANSFORM（PAGECONS 0x9018 引用） |
| 0x7020 | CF1DDA2C-9743-11D0-A3EE-00A0C9223196 | 本 filter 的引用 GUID（PAGECONS 0x9128/0x9220 引用） |
| 0x7030 | 1FDD8EE1-9CD3-11D0-82AA-0000F822FE8A | KS 标准格式/时间结构常量 |
| 0x7040 | 4A6D5FC4-7895-11D1-B069-00A0C9062802 | KS 结构常量 |
| 0x7050 | 1D58C920-AC9B-11CF-A5D6-28DB04C10000 | KS 结构常量 |
| 0x7060 | 28F54685-06FD-11D2-B27A-00A0C9223196 | 0x82a0 调 KsPinGetConnectedPinInterface 的接口集 |
| 0x7070 | D833F8F8-7894-11D1-B069-00A0C9062802 | 0x82a0 栈初始化块内嵌（队列/stream 头 GUID） |

## 5. 描述符表（PAGECONS）

- 0x9120 `KSDEVICE_DESCRIPTOR`：Dispatch=0，FilterDescriptorsCount=2，FilterDescriptors=0x9008（={0x9270, 0x9288} 两个 KSFILTER_DESCRIPTOR）
- 0x9270：类别表 {0x7010, 1}；两个 KSPIN_DESCRIPTOR（0x7020 数组，size 0x88 ×2）；nodes 0；自动化表 0x9328；其余域 GAP
- 0x9288：同一 pin 表另一实例（自动化 0x93a0）
- 0x9100/0x9110/0x9090 等：boolean 属性集 / 事件集 / 方法集表（GAP：内部项目项）
- 0x92e0、0x92f0、0x9310：3 个属性/自动化描述符（指针 0x9038/0x9090/0x9000/0x9010）

## 6. 全局状态

- .data 0x4000：__security_cookie；0x4008：~cookie 副本。无驱动级可写全局（无 start 门禁、无 lookaside）。

## 7. 重写要点

- DriverEntry：`__security_init_cookie` 等价物 + `KsInitializeDriver(drv, reg, &desc)`，desc 为静态常量
- 4 个 PAGE 回调以观测签名重写；队列簿记/属性表内容标 GAP
- 0x1200 memcpy 助手直接用 `memcpy`（GCC 内建）等价替代
- 无设备创建、无 IOCTL、无 SDDL、无 WMI —— 全部由 ks.sys 框架经描述符表处理

## KS 分派与 Pin/接口地址（PDB 实证，第 42 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| KS 分派 | guard_dispatch_icall | 00000001`40001120 |
| KS 分派 | guard_dispatch_icall_nop | 00000001`40001150 |
| KS 分派 | guard_xfg_dispatch_icall_nop | 00000001`40001180 |
| KS 分派 | guard_dispatch_icall$thunk$10345483385596137414 | 00000001`40002010 |
| KS 分派 | _imp_KsPinGetNextSiblingPin | 00000001`40006000 |
| KS 分派 | _imp_KsPinGetConnectedPinInterface | 00000001`40006008 |
| KS 分派 | _imp__KsEdit | 00000001`40006010 |
| KS 分派 | _imp_KsInitializeDriver | 00000001`40006018 |
| KS 分派 | _imp_KsFilterGetFirstChildPin | 00000001`40006020 |
| KS 分派 | _imp_KsPinGetParentFilter | 00000001`40006028 |
| KS 分派 | _imp_KsFilterGetChildPinCount | 00000001`40006030 |
| KS 分派 | ks_NULL_THUNK_DATA | 00000001`40006038 |
| Pin/接口 | _imp_KsPinGetNextSiblingPin | 00000001`40006000 |
| Pin/接口 | _imp_KsPinGetConnectedPinInterface | 00000001`40006008 |
| Pin/接口 | _imp_KsFilterGetFirstChildPin | 00000001`40006020 |
| Pin/接口 | _imp_KsPinGetParentFilter | 00000001`40006028 |
| Pin/接口 | _imp_KsFilterGetChildPinCount | 00000001`40006030 |
| Pin/接口 | _IMPORT_DESCRIPTOR_ntoskrnl | 00000001`400061e0 |
| Pin/接口 | _IMPORT_DESCRIPTOR_ks | 00000001`400061f4 |
| Pin/接口 | _NULL_IMPORT_DESCRIPTOR | 00000001`40006208 |
| Pin/接口 | KSPROPSETID_StreamInterface | 00000001`40007030 |
| Pin/接口 | PinClose | 00000001`40008210 |
| Pin/接口 | PinCreate | 00000001`400082a0 |
| Pin/接口 | PinFormatRanges | 00000001`40009000 |
| 设备/PNP | PinClose | 00000001`40008210 |
| 设备/PNP | PinCreate | 00000001`400082a0 |
| Driver | GsDriverEntry | 00000001`4000a010 |
| Driver | DriverEntry | 00000001`4000a078 |
