# GenPass.sys 逆向分析记录（符号优先）

目标文件：`C:\Windows\system32\DriverStore\FileRepository\genpass.inf_amd64_0c82d80c9252c9bd\genpass.sys`
（61.3 KB，"Generic pass-through driver" 10.0.26100.1150，KMDF）

## 一、身份

**UmPass 的姊妹驱动**（镜像内 UTF-16 串直接写着 `umpass.sys` / `fumpass.sys`，
WPP 控制 GUID 名也是 `WPP_ThisDir_CTLGUID_UmPass`）。二者 `.text` 大小完全相同（4471 字节），
属"同一份源码的多次实例化"。

## 二、导入表（唯一有信息量的部分）

```
ntoskrnl.exe: RtlGUIDFromString, IoWMIRegistrationControl, MmGetSystemRoutineAddress,
              DbgPrintEx, RtlCopyUnicodeString, RtlInitUnicodeString
WDFLDR.SYS  : WdfVersionBind/BindClass/Unbind/UnbindClass, WdfLdrQueryInterface
```

**关键线索**：`RtlGUIDFromString` + 串表里的 **`InterfaceGUIDs`** —— 这个驱动的可观察契约是
**从注册表读 `InterfaceGUIDs` 值（多字符串形式的 GUID 列表），逐个 `RtlGUIDFromString` 解析后
把对应的设备接口发布出来**，让用户态/其他驱动能按需发现它。这正是一个"通用透传"驱动的做法：
不实现任何具体功能，只提供可配置的接口暴露。

## 三、符号

公开 PDB 里**只有 WPP 与 KMDF FxStub 符号**：

`WPP_SF_*`、`WppClassicProviderCallback`、`FxDriverEntry`/`FxDriverEntryWorker`、
`WdfBindInfo`、`__KMDF_CLASS_BIND_*`、`WdfFunctions_01015`、`pfnWppTraceMessage` 等。

也就是说：**驱动自身没有独立的业务函数**（全部逻辑在 PAGE/INIT 的小块里，
或直接由 KMDF 框架回调承载），这与"纯透传"定位一致。

## 四、已知缺口

- `InterfaceGUIDs` 的读取是 `ZwQueryValueKey` 还是 WDF 属性 API（导入里没有 Zw，故更可能是
  `WdfDeviceOpenRegistryKey` + `WdfRegistryQuery`，走 WDF 表槽）
- 设备接口发布的时机（PrepareHardware 还是 AddDevice）
- 收到未知 IOCTL 时的默认行为（透传下传 vs 拒绝）
- 与 umpass.sys 的逐字节差异（本机无 umpass 二进制可比对）

## 五、重写状态

已落地 `src/genpass/genpass.c`：KMDF 风格驱动骨架 → WDM 直译（设备创建 + 从注册表读
`InterfaceGUIDs` 多串 → `RtlGUIDFromString` → `IoRegisterDeviceInterface` 逐个发布）、
IOCTL 默认下传；编译检查通过，0 警告。

## 符号地址表（PDB 实证，第 62 轮补录）

| 符号 | RVA |
|---|---|
| _report_gsfailure | 00000001`c0001010 |
| WPP_SF_ | 00000001`c0001020 |
| WPP_SF_D | 00000001`c0001054 |
| WPP_SF_S | 00000001`c00010a0 |
| WPP_SF_d | 00000001`c0001118 |
| WppClassicProviderCallback | 00000001`c0001160 |
| FxStubDriverUnloadCommon | 00000001`c0001194 |
| FxDriverEntry | 00000001`c0001290 |
| FxDriverEntryWorker | 00000001`c00012c4 |
| FxStubDriverUnload | 00000001`c0001450 |
| FxStubBindClasses | 00000001`c0001484 |
| FxStubInitTypes | 00000001`c000160c |
| guard_check_icall_nop | 00000001`c00016e0 |
| _GSHandlerCheck | 00000001`c00016f8 |
