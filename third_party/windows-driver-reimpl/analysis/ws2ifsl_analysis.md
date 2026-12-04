# ws2ifsl.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\ws2ifsl.sys`（64 KB）
身份：**Winsock2 IFS Layer** 10.0.26100.9974。`.text` 8810 字节。

## 导入表（节选，模式极简）

| 类别 | 导入 |
|---|---|
| **Wil 七件套** | `RtlRegisterFeatureUsageProvider`、`RtlArmFeatureUsageProviderFlushNotification`、`RtlRecordFeatureUsage`、`RtlQueryFeatureConfiguration`、`RtlQueryFeatureConfigurationChangeStamp`、`RtlRegister/UnregisterFeatureConfigurationChangeNotification` |
| **模式探测** | **`ExGetPreviousMode`**（区分用户/内核发起，做 ProbeForRead/Write 的前提） |
| 名字/完成 | `RtlInitUnicodeString`、`IofCompleteRequest` |

**没有任何 IoCreateDevice / IoAttachDeviceToDeviceStack / IofCallDriver** —— 说明它不开自己的设备栈，
而是通过**接口/回调**被调用（经典 IFS 层形态：由 winsock 侧注册、按请求回调）。

## 结构判断

**Winsock2 的 IFS（Installable File System）层**：为套接字提供与文件系统同构的入口
（`NtCreateFile`/`NtDeviceIoControlFile` 风格），核心是：
1. 由上层注册后接受请求；
2. `ExGetPreviousMode` 判断发起方模式，再对用户缓冲做探测；
3. Wil 特性框架控制行为开关并上报使用量（本项目第 20 条方法论**第 4 次**命中：acpidev、msisadrv、devmap、ws2ifsl）。

## 已知缺口

- 注册方与回调表结构（IFS 提供方 vs winsock 内核侧）
- 请求种类与参数编码（AFD 风格 IOCTL？）
- `ExGetPreviousMode` 之后探测的缓冲字段
- Wil feature id 与描述符内容
- 与 afd.sys / tcpip.sys 的关系

## 重写状态

已落地 `src/ws2ifsl/ws2ifsl.c`：Wil 提供方注册 + `ExGetPreviousMode` 驱动的用户缓冲探测骨架 + 请求分派桩；
编译检查通过，0 警告。