# tcpipreg.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\tcpipreg.sys（84 KB，"TCP/IP Registry Compatibility Driver" 10.0.26100.9974）
.text 33591 字节。无 Group，Start=2（auto），Type=1。

## 1. 形态

- FileDescription：TCP/IP Registry Compatibility Driver
- 导入：**2 个 DLL** —— ntoskrnl(**47**) + **NETIO(15)**

## 2. 两个 DLL 的分工说明了全部

**ntoskrnl 侧 = 注册表**：
`ZwOpenKey`/`ZwQueryKey`/`ZwEnumerateKey`/`ZwEnumerateValueKey`/`ZwQueryValueKey`/`ZwSetValueKey`/
`ZwDeleteValueKey`/`ZwCreateKey`/`ZwNotifyChangeKey`、`RtlEqualUnicodeString`、`wcscmp`、
`RtlIpv4StringToAddressW`/`RtlIpv4AddressToStringW`（IP 地址文本 ↔ 二进制）、
`RtlUnicodeStringToInteger`、`RtlStringFromGUID`/`RtlGUIDFromString`、
`KeAcquireInStackQueuedSpinLock(AtDpcLevel)`、`KeInitializeMutex`、`KeTestSpinLock`

**NETIO 侧 = 把注册表值同步到网络栈**：
```
NsiSetParameter                NsiSetAllParameters
NsiEnumerateObjectsAllParametersEx
NsiClearPersistentSetting
NsiRegisterLegacyHandler       NsiDeregisterLegacyHandler
NmrRegisterClient              NmrClientAttachProvider
NmrDeregisterClient            NmrClientDetachProviderComplete
ConvertLengthToIpv4Mask        ConvertIpv4MaskToLength
RtlInvokeStartRoutines         RtlInvokeStopRoutines
```

## 3. 串表：它处理的具体参数

```
\Registry\Machine\SYSTEM\CurrentControlSet\Services\Tcpip\Parameters
\Registry\Machine\SYSTEM\CurrentControlSet\Services\Tcpip\Parameters\Interfaces
MaxUserPort   Tcp1323Opts   DefaultTTL
DisableIPSourceRouting   ArpRetryCount
IPAutoconfigurationSubnet   IPAutoconfigurationMask
```

这些全是**经典的 TCP/IP 注册表调整项**（端口范围、窗口缩放、TTL、源路由、ARP 重试、APIPA 地址）。

## 4. 判断

**TCP/IP 注册表兼容驱动**：把持久化在注册表里的网络参数灌进内核网络栈。

1. `NmrRegisterClient` 注册为 NETIO 客户端，与网络栈模块对接；
2. `RtlInvokeStartRoutines` —— 在栈**启动时**把参数写入（这是关键：内核网络栈的参数由 NSI 管理，注册表是持久化副本）；
3. 用 `NsiSetParameter`/`NsiSetAllParameters` 把 `Tcpip\Parameters` 与 `Interfaces` 下的值同步进 NSI；
4. `NsiEnumerateObjectsAllParametersEx` 反向枚举（把当前值读回来）；
5. `ZwNotifyChangeKey` 监听注册表变化，运行时改动立即生效；
6. `NsiRegisterLegacyHandler` 兼容老式参数接口；
7. `ConvertLengthToIpv4Mask`/`ConvertIpv4MaskToLength` 处理子网掩码的前缀长度 ↔ 掩码转换（APIPA 用）。

这就是"兼容"二字的含义：**注册表是老接口，NSI 是新接口，本驱动做桥**。

## 5. 已知缺口

- 参数表（名字 → NSI 参数的映射）
- 启动例程与 NSI 的注册顺序
- 通知触发的重读策略
- 哪些参数是只读/可写

## 6. 重写状态

已落地 src/tcpipreg/tcpipreg.c：NETIO 客户端注册 + **注册表参数枚举/读取/写入** +
**IP 文本↔二进制与掩码前缀转换** + **NSI 同步骨架** + 注册表变更通知 + 启动例程；编译检查通过，0 警告。