# WindowsTrustedRTProxy.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\WindowsTrustedRTProxy.sys`（58.4 KB，PE32+ x86-64，10.0.26100.4484，~15 个函数，Boot 启动）
身份：**Windows Trusted Runtime Service Proxy Driver**——Windows 可信运行时（VTL1 Trusted Runtime）的服务代理：把本驱动创建的设备按"设备名 basename 派生 GUID"注册到 Trusted Runtime。
框架：真 KMDF + **WindowsTrustedRT KMDF 类扩展绑定**（类名见字符串表首项）；核心业务 2 个函数。

## 全部业务逻辑

- `0x803c` 真实 DriverEntry：WdfDriverCreate(EvtDriverDeviceAdd=**0x7010**, EvtDriverUnload=ret-0 stub)；成功后 **IoRegisterDriverReinitialization(DriverObject, 同一 stub, NULL)**——占位再初始化钩子（例程为空操作）
- `0x7010` EvtDriverDeviceAdd：
  1. [+0x3f8] 设备创建/初始化配置（参数 {1, 0x200}，输出设备对象，精确语义 GAP）
  2. [+0x610] 取设备名称字符串；校验结尾后**从尾部扫描最后一个 '\\'**，取 basename
  3. basename 组 UNICODE_STRING → **RtlGUIDFromString** → GUID
  4. **经 [0x4328] 函数指针（上下文 [0x4350]）调用 Trusted Runtime 注册函数**(context, device, &guid, 0, &out)——该函数表来自 **WindowsTrustedRT KMDF 类扩展**（FxStubBindClasses 绑定，0x1324），是本驱动的"代理"本质

## 架构结论

代理模式：设备创建与 GUID 派生在本驱动，真正的 TR 注册通道由 WindowsTrustedRT 类扩展（VTL1 可信运行时的 KMDF 绑定接口）提供。Boot 启动 + 再初始化占位表明它需要在系统启动早期就位。

## 重写策略

WDM 直译：AddDevice 建设备；用 IoGetDeviceProperty(DevicePropertyPhysicalDeviceObjectName) 取 PDO 名，basename → RtlGUIDFromString；注册函数按二进制形态做成全局函数指针钩子（**GAP：WindowsTrustedRT 类扩展绑定通道**，与 gencounter/acpitime 的 ACPI 通知通道同类处理）；IoRegisterDriverReinitialization 保留（手工声明）。

## 已知缺口

- [+0x3f8]/[+0x610] 两个 WDF 调用的精确名称（设备创建与取名路径）
- WindowsTrustedRT 类扩展的函数表布局与注册函数语义（仅有 5 参调用形态）
- FxStub/CRT 按惯例剔除

## 符号地址表（PDB 实证，第 60 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`c0001010 |
| DriverReinitialize | 00000001`c0001020 |
| DriverUnload | 00000001`c0001020 |
| guard_check_icall_nop | 00000001`c0001020 |
| FxStubDriverUnloadCommon | 00000001`c000102c |
| FxDriverEntry | 00000001`c0001130 |
| FxDriverEntryWorker | 00000001`c0001164 |
| FxStubDriverUnload | 00000001`c00012f0 |
| FxStubBindClasses | 00000001`c0001324 |
| FxStubInitTypes | 00000001`c00014ac |
| _GSHandlerCheck | 00000001`c0001578 |
| _GSHandlerCheckCommon | 00000001`c000159c |
| _security_check_cookie | 00000001`c0001610 |
| guard_dispatch_icall | 00000001`c0001650 |
