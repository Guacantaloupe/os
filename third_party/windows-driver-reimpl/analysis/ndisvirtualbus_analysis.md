# NdisVirtualBus.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\NdisVirtualBus.sys`（56 KB，PE32+ x86-64，10.0.26100.9818，~60 个函数）
身份：**Microsoft Virtual Network Adapter Enumerator**——虚拟网卡总线枚举驱动：作为 **NMR（Network Module Registrar）提供方**向客户端（虚拟迷你端口驱动）提供"创建/移除虚拟网卡"接口，并以 KMDF 子列表总线枚举子 PDO。
框架：真 KMDF + NETIO NMR + WPP 跟踪；契约核心（NMR 接口）框架无关，可 WDM 直译。

## 结构

- FxStub 样板（0x1bb4 DriverEntry → **0xa03c 真实 DriverEntry**）；WPP 解析/注册（0x8088/0x9320/0x8008/0x81d0，同前模式，剔除）
- 0xa03c：WDF_DRIVER_CONFIG {Size=0x20, EvtDriverDeviceAdd=**0x8f20**, EvtDriverUnload=**0x84f0**, PoolTag='NDvb'(0x6276444e)}
- .text 业务函数：0x1304（计数串安全复制，0x80000005 截断）、0x13d8（串校验）、0x158c（'NDvb' 池串复制）、0x1650（上下文三串释放）、0x1700（上下文 GUID 比较）、0x1790（上下文复制=child-list duplicate）、0x1850（从输入建串）、0x1920（串释放）、0x1984（**标识上下文构造**）

## EvtDriverDeviceAdd（0x8f20）——总线 + NMR 注册

1. [+0x210](设备类型 0x2a)、[+0x1f0](标志 1) 设备初始化配置
2. **[+0x410] = WdfChildListCreate**：WDF_CHILD_LIST_CONFIG {Size=0x60, EvtChildListCreateDevice=**0x8700**, Duplicate=**0x1790**, Compare=**0x1700**, Cleanup=**0x1650**, …}；句柄存总线扩展 [+0x420]
3. WdfDeviceCreate（EvtCleanupCallback=**0x8460**=NMR 注销）；单例检查（[0x5498] cmpxchg，冲突 0xC00000BD）
4. [+0x2a8]：GUID {63771199-214b-4244-83f5-f87c2f4f9c41}（0x42a8 实测）配置调用（接口/显示名，GAP）
5. **NmrRegisterProvider**：特征块 [0x5420] = {Version=0, Length=0x48, +0x08=**0x8560** ProviderAttachClient, +0x10=**0x12a0** ProviderDetachClient, +0x18=**0x1250** CleanupBindingContext, +0x20=0x280001, +0x28=NPI GUID **{2227e811-8d8b-11d4-abad-009027719e09}**（0x4150 实测）, +0x30=提供方 GUID **{eb004a25-9b1a-11d4-9123-0050047759bc}**（0x4178 实测）, +0x38/0x40=0}

## NMR 提供方接口（真正的外部契约）

### ProviderAttachClient（0x8560）
校验全部通过才接受（任一失败 → **0xC00002B9**）：
- 单客户端：[0x5480]==0 且 [0x5488]==0
- 客户端特征：Version==1、Length==0x28
- 客户端 [+0x10..+0x28) == {Length=0x18, Version=1, GUID **{eb004a11-9b1a-11d4-9123-0050047759bc}**}（0x4160 实测，24 字节）
- 客户端 [+0x18]==0、[+0x20]==0
通过后：登记三个上下文到 [0x5480]/[0x5488]/[0x5490]；输出：绑定上下文=0、**客户端分发表 = [0x5470] = {0x8c20, 0x8da0}**

### 提供方分发表（客户端可见的两个函数）
- **[0x5470]+0x00 = 0x8c20 CreateVirtualAdapter(str1, str2, str3)**：构造标识上下文（0x1984）→ [+0x48]=WdfChildListAddChild 上报子设备 → 销毁本地上下文副本
- **[0x5470]+0x08 = 0x8da0 RemoveVirtualAdapter(str1, str2, str3)**：同构造 → [+0x50]=WdfChildListRemoveChild（或 Update，GAP）→ 销毁副本

### 标识上下文（0x48 字节，0x1984 构造）
{+0x00 Size=0x48, +0x08 Str1, +0x18 Str2, +0x28 Str3, +0x38 GUID}——三串 'NDvb' 池复制；**GUID = 调用方给定，否则 RtlGUIDFromString(Str2) 派生**（IRQL!=0 时不能派生 → 0xC0000005）；duplicate=0x1790 / compare=0x1700（比 GUID）/ cleanup=0x1650（释放三串）

## EvtChildListCreateDevice（0x8700）——子 PDO 创建

- 设备类型 **FILE_DEVICE_NETWORK(0x12)**（[+0x210] r8=0x12）；特征含 0x409（GAP）
- 配置序列 [+0x6a0]/[+0x6a8]/[+0x6b0]/[+0x6c0](0x409)/[+0x6c8]（设备初始化，GAP 细节）
- WdfDeviceCreate（EvtCleanupCallback=0x1920）；上下文复制 Str2→+0x08（0x1304 截断 0x120 字符）
- [+0x298] 子标识配置（GAP）；**[+0x720]** 接口/PDO 配置：回调 {0x1580, 0x1580, 0x1850} + 子接口 GUID **{70211b0e-0afb-47db-afc1-410bf842497a}**（0x42c8 实测）
- 显示名 **"NDIS Virtual Network Adapter"**（0x42d8 实测，经 [+0x2a8]/配置串）

## 卸载链

EvtDriverUnload(0x84f0) → [+0x3b0] → 0x8008（WPP 清理）；设备清理 0x8460：**NmrDeregisterProvider → 若 PENDING 则 NmrWaitForProviderDeregisterComplete** → 清句柄与提供方上下文

## 重写策略（KMDF → WDM 直译）

- 总线：WDM 总线驱动——子列表用 LIST_ENTRY 自维护，IRP_MN_QUERY_DEVICE_RELATIONS(BusRelations) 动态组包；增删子设备后 IoInvalidateDeviceRelations 触发重枚举
- NMR：手工声明 NMR_PROVIDER_CHARACTERISTICS（pktmon.c 已建立 _LOCAL 声明模式）；注册/注销/等待按观察；Attach 校验逻辑逐条复刻；分发表 {Create, Remove} 两函数
- 子 PDO：IoCreateDevice(FILE_DEVICE_NETWORK) + 注册子接口 {70211b0e-…}；标识上下文 0x48 结构与 GUID 派生复刻（RtlGUIDFromString 手工声明）

## 已知缺口（诚实记录）

- [+0x2a8]/[+0x298]/[+0x720] 等 WDF 配置调用的精确语义（显示名/接口注册的 KMDF 内部路径）；特征值 0x409
- Remove 用 WdfChildListRemoveChild 还是 UpdateChild（[+0x50] 索引推断）
- NMR 特征块 +0x18/+0x20 字段名（按 pktmon 客户端布局类推）
- 子 PDO 的 PNP 细节（KMDF 托管，WDM 直译只保证 BusRelations 契约）
- FxStub/WPP/CRT 按惯例剔除；WDF 偏移→API 名称为语义推断

## 符号地址表（PDB 实证，第 63 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`40001010 |
| WPP_SF_ | 00000001`40001020 |
| WPP_SF_d | 00000001`4000104c |
| WPP_SF_q | 00000001`40001098 |
| WPP_SF_qd | 00000001`400010dc |
| WPP_SF_qqL | 00000001`40001138 |
| WPP_SF_qqd | 00000001`400011a0 |
| WppClassicProviderCallback | 00000001`40001210 |
| ndisVBusNmrProviderCleanupBindingContext | 00000001`40001250 |
| ndisVBusNmrProviderDetachClient | 00000001`400012a0 |
| RtlUnicodeStringCopy | 00000001`40001304 |
| RtlUnicodeStringValidateWorker | 00000001`400013d8 |
| WPP_SF_L | 00000001`40001420 |
| WPP_SF_qD | 00000001`40001468 |
| WPP_SF_qq | 00000001`400014c0 |
| WPP_SF_qqD | 00000001`40001518 |
