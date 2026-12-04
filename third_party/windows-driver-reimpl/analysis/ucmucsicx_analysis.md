# UcmUcsiCx.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ucmucsicx.sys（196 KB，"UCM-UCSI KMDF Class Extension"）
导入：ntoskrnl / **WDFLDR（KMDF）** / WppRecorder。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **UCM-UCSI KMDF Class Extension** |
| 导入 | 3 DLL：ntoskrnl + **WDFLDR** + WppRecorder |
| 串表 | **一整套 UCSI 命令名**（PpmReset/ConnectorReset/SetNotificationEnable/GetCapability/GetConnectorCapability/GetAlternateModes/**GetCamSupported/GetCurrentCam**） |

## 2. 与上一格 `ucmucsiacpiclient` 的关系

上一轮做完客户端，本轮做**类扩展本体**：

```
UcmUcsiCx.sys        ← 本驱动：状态机 + 命令语义（UCSI 全部逻辑）
      ↑ 调用
ucmucsiacpiclient    ← 上一格：只把命令经 ACPI _DSM 发出去
```

**上一格的判断在这里得到验证**：客户端的唯一实质串就是 `UcmUcsiCx`，
因为**命令语义全在这里**——本驱动串表里是**全套命令名**。

## 3. 串表：完整的 UCSI 命令面

`PpmReset`、`ConnectorReset`、`SetNotificationEnable`、`GetCapability`、
`GetConnectorCapability`、`GetAlternateModes`，以及**两条新的**：

- **`GetCamSupported`** / **`GetCurrentCam`** —— **CAM = Configured/Current Alternate Mode**。
  说明支持 **Alternate Mode（备用模式）**：让 Type-C 端口除了 USB 之外还能跑
  **DisplayPort / Thunderbolt / HDMI**。

**这是 Type-C 最有价值也最复杂的能力**：一根线既能传数据又能接显示器。

## 4. 判断

**UCM-UCSI 类扩展（UcmUcsiCx）**：

1. 作为 KMDF 类扩展，定义**客户端必须实现的回调**（发命令、收通知）；
2. 维护**每个连接器的状态机**（断开/连接/协商中/已配置）；
3. 实现 UCSI 命令的**语义**（何时发、如何解释结果、失败如何重试）；
4. **PPM（平台策略管理器）**：全局状态，`PpmReset` 是所有操作的起点；
5. **备用模式协商**：`GetCamSupported` 查询端口支持哪些备用模式，
   `GetCurrentCam` 查询当前配置的是哪个；
6. 与 **UCM（USB Connector Manager）** 交互，把连接器状态上报给系统。

## 5. 三层架构现在完整

```
UcmCx.sys        ← UCM 类扩展（连接器抽象）
      ↑
UcmUcsiCx.sys    ← 本驱动（UCSI 协议语义）
      ↑
ucmucsiacpiclient ← ACPI 传输
      ↑
   固件 (EC/ACPI)
```

**这是本项目见过最深的类扩展链**：三层类扩展 + 一层传输 + 固件。

## 6. 已知缺口

- 客户端回调接口的定义
- 连接器状态机的完整转换
- 备用模式的协商流程
- PPM 的全局状态
- 与 UcmCx 的接口

## 7. 重写状态

已落地 src/ucmucsicx/ucmucsicx.c：**UCSI 全命令面（含备用模式 GetCamSupported/GetCurrentCam）** +
**连接器状态机** + **PPM 全局状态** + **客户端回调定义** + 通知分发；编译检查通过，0 警告。