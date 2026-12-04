# hnswfpdriver.sys — HNS WFP 出站连接重定向 callout — 分析

来源：黑盒静态分析（objdump -x/-d -s、strings）。版本 10.0.26100.4202。纯 WDM + fwpkclnt，无 WDF、无设备创建、无 IOCTL。

用途（版本资源/字符串）：HNS（Host Network Service）流量代理。"HNS WFP Proxy Outbound Connect Redirect Callout"、"HNS WFP Driver Sublayer"、"Network driver for proxying traffic"。

## 1. 节与入口

- INIT 0xa010 DriverEntry → 0xa044 __security_init_cookie（默认 0x2B992DDFA232，否则 __fastfail(6)）→ 0x138c
- 0x138c：DriverObject->DriverUnload = 0x13d0；call 0x15d4 注册；失败调 Unload 清理

## 2. 注册流程（0x15d4）

1. `FwpsInjectionHandleCreate0`（IAT 0x7088，flags=0xBC? 观测：edx=0xbc、r8=&0x51c8）→ injection handle 存 .data 0x51c8
2. `FwpmEngineOpen0(NULL, 0xA, NULL, NULL, &engine)`（0x7080）→ 0x51c0
3. `FwpmTransactionBegin0(engine, 0)`（0x7090）
4. `FwpmSubLayerAdd0(engine, &subLayer, NULL, NULL)`（0x7000）：displayData/name GUID 来自 rdata 0x42b8，weight=0x40；容忍 `0xC0220009`（FWP_E_ALREADY_EXISTS）→ 继续
5. call 0x1478：callout 注册循环——遍历 .data 0x5010 起 0x30 步长表 2 项，每项 `FwpmCalloutAdd0(engine, &desc, NULL, &id)`（0x7018），容忍 0xC0220009；随后 `FwpmSubLayerDeleteByKey0`（0x7068，观测调用点 0x155a）
6. 成功 → `FwpmTransactionCommit0`（0x7060）；失败 → `FwpmTransactionAbort0`（0x70a0）
7. 全程 DbgPrintEx(0x1960 错误打印，字符串 "FwpmSubLayerAdd failed with %d" 等）

callout 表项（.data 0x5010）：{0xc0004150 desc?, 0xc0001020 classify, 0xc00012b0 notify}。

## 3. Unload（0x13d0）

- call 0x178c：过滤器枚举清理（`FwpmFilterCreateEnumHandle0` 0x7058 起，遍历删 filter：0x7098 FwpmFilterDeleteByKey0、0x7008 FwpmFilterEnum0 循环、0x18ce `FwpsCalloutUnregisterById0` 0x7050、0x18f5 `FwpmCalloutDeleteById0` 0x70a8）
- 若 engine(0x51c0) 非 0：观测调用 *0x7070、*0x7010（IAT 名 FwpsCalloutRegisterWithoutDevice0/FwpmEngineClose0，位置 0x13fe/0x1423——按 IAT 表记录，语义存疑，照抄）
- 0x1441：若 injection handle(0x51c8) 非 0 → `FwpsInjectionHandleDestroy0`（0x7078）

## 4. classify（0x1020，出站连接重定向 v6/connect 层）

观测流程（inFixedValues=rdi, inMetaValues=rsi, layerData, classifyOut=0x60(rbp) 等）：
1. 入口按 16 字节步长在 16 项表内匹配 layerKey（r15 = 匹配上下文；无匹配 → DbgPrintEx 字符串 0x41c0 "GetRedirectHandle returned a null" → action 分支）
2. fixedValues+0x18 bit0 检测（flags）；metaValues+0x98 &4 检测；`cmpw $0x42,(%rsi)`（af 检查）
3. `FwpsQueryConnectionRedirectState0(redirectHandle=0xd8(r10), redirectCtx=r15, 0)`（0x7040）；返回-1 ∈{0,2} → classifyOut action=`0x1002`（放行）并释放
4. `FwpsAcquireClassifyHandle0(filter=r12, 0, &h)`（0x7048）失败 → 错误路径
5. `FwpsAcquireWritableLayerDataPointer0(h, classifyOut, 0, &writable)`（0x7028）失败 → 错误路径
6. `ExAllocatePoolWithTag(0x600, 0x17*8?, tag='Wptc'=0x63747057)`（0x70c8）；失败 → block
7. 从 meta 拷目的地址/端口：remote addr = meta+0x8 → +0x68(ecx)；端口 movzwl meta+0x88 → +0x4
8. writable 改写（重定向到 loopback 代理）：
   - 若 writable+0x80 == 0x17：保持 0x17，清 0x84/0x88，置 0x97=1、0x84=0、0x98=0
   - 否则：writable+0x80=0x2（AF_INET）、+0x84=0x100007f（127.0.0.1）、+0x88=0
   - +0x82 = 端口 ror 8（字节序）；+0x108 = -0xc(rbp)；+0x120 = r15（redirectCtx）；+0x128 = 池块；+0x130 = 6（IPPROTO_TCP）
9. `FwpsApplyModifiedLayerData0(h, writable, 0)`（0x7020）；action=`0x1002`
10. 错误统一出口：`andl $0xfffffffe, classifyOut+0x18`（清 bit0），action=`0x1001`（拒绝）
11. classifyHandle 非 0 → `FwpsReleaseClassifyHandle0`（0x7038）

## 5. notify（0x12b0）

- `FwpsRedirectHandleCreate0(&guid@0x42d8, 0, &handle)`（0x7030）→ 互锁发布到 .data 0x50c0（发布前 cmpxchg 检查）
- 失败 → DbgPrintEx "FwpsRedirectHandleCreate failed with %d"（0x4288）

## 6. GUID（rdata 原始字节）

| 地址 | GUID（按 16 字节 LE 解码） |
|---|---|
| 0x42b8 | {10000000-0000-0000-0000-EF9D6B4B168C}（sublayer） |
| 0x42c8 | {10000000-0000-0000-0000-FC78E1762067} |
| 0x42d8 | {10000000-0000-0000-0000-DB93106F3A2C}（redirect provider GUID） |

层 GUID 表（classify 入口匹配用）GAP：指针来自 rdata 0x4000 区描述符（0x7230/0x7238/0x9000）。

## 7. 全局（.data）

- 0x5000：ptr 表 {0xc0004160, 0xc00042c8}
- 0x5010：callout 表 3 指针
- 0x5040/0x5048：security cookie / 补码
- 0x50c0：redirect handle（互锁发布）
- 0x51c0：WFP engine handle；0x51c8：injection handle

## 8. 重写要点

- DriverEntry：cookie + Unload 挂接 + 注册（injection/engine/transaction/sublayer/2×callout/commit）
- Unload：枚举删 filter + 注销 callout + 关 engine + 毁 injection
- classify：按 §4 观测序列重写；层 GUID 匹配表与策略内部（池块布局 0x17*8）GAP
- notify：lazy redirect handle 创建

## 符号地址表（PDB 实证，第 62 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`c0001010 |
| OutboundCalloutConnectRedirectClassifyFn | 00000001`c0001020 |
| OutboundCalloutNotifyFn | 00000001`c00012b0 |
| DriverEntry | 00000001`c000138c |
| DriverUnload | 00000001`c00013d0 |
| register_callouts | 00000001`c0001478 |
| register_wfp | 00000001`c00015d4 |
| unregister_callouts | 00000001`c000178c |
| Error | 00000001`c0001960 |
| _GSHandlerCheck | 00000001`c0001a20 |
| _GSHandlerCheckCommon | 00000001`c0001a44 |
| _cpu_features_init | 00000001`c0001ac0 |
| guard_check_icall_nop | 00000001`c0001b90 |
| _security_check_cookie | 00000001`c0001bb0 |
