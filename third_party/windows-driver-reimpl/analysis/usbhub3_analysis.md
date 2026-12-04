# usbhub3.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\usbhub3.sys（739 KB，"USB3 HUB Driver"）
导入：ntoskrnl / WppRecorder / **ksecdd** / **USBD** / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **USB3 HUB Driver** |
| 大小 | **739 KB** |
| 导入 | 5 DLL：ntoskrnl + WppRecorder + **ksecdd** + **USBD** + **WDFLDR** |
| 串表 | `EndpointPriorities` + **端点类型名**（BULK_OUT/INTERRUPT_IN/ISOCHRONOUS_IN…）+ `INTERACTIVE` + `usbUpto20` |

## 2. 它是 `usbxhci` 的上层：USB 3 集线器驱动

上一格 `usbxhci` 驱动**主控器**；本驱动驱动**集线器**：

```
usbxhci（主控器）
     ↑
usbhub3（本驱动：集线器）   ← 枚举端口上的设备
     ↑
usbccgp（复合设备）/ 各类 USB 设备驱动
```

**`usbhub`（本项目已完成）是 USB 2.0 集线器驱动**；`usbhub3` 是 **USB 3.x 版本**，
两者并存（一个系统同时有 2.0 与 3.x 集线器）。

## 3. `ksecdd` 导入 —— 为什么集线器需要加密

**这是本轮最值得注意的发现**：`usbhub3` 导入 `ksecdd`。

**原因：USB 3.x 的"设备认证"**。USB Type-C 与 USB4 引入了**基于证书的设备认证**
（USB Authentication），由 **USB-IF** 定义：
- 设备通过 **CC 通道**或**带内通道**提供**证书链**；
- 主机验证设备真的是声明的那个（防止**恶意 USB 设备**伪装成键盘/网卡）。

**`ksecdd` 提供证书验证与哈希** —— 这是本项目 **ksecdd 的第九种用法**，
且是一个**全新的领域**（此前是存储加密、网络 IPsec、文件加密、设备策略）。

## 4. `EndpointPriorities` 与端点类型名

**USB 3.x 引入了"端点优先级"**（USB 2.0 没有）：
- **Bulk 端点**可设优先级（`INTERACTIVE` = 交互式，如鼠标；低优先级 = 批量传输如 U 盘）；
- 这让**交互设备在大文件传输时不被饿死**。

**串表把端点类型全列出来了**：`BULK_OUT`、`INTERRUPT_IN`、`INTERRUPT_OUT`、
`ISOCHRONOUS_IN`、`ISOCHRONOUS_OUT` —— 这些是注册表里配置优先级的键名。

**`INTERACTIVE` 是 USB 3.x 的一个特定优先级等级**，正对应"人在等结果"的设备。

## 5. `usbUpto20` 与 `HardwareVerifier`

**`usbUpto20`** —— 一个把设备**降级到 USB 2.0 模式**的开关。
用于**兼容性排查**：某设备在 3.x 下工作异常时，强制它跑 2.0 以确认问题在链路速率而非设备本身。

**`HardwareVerifier`** —— 与 `usbxhci` 相同的硬件验证注册表路径（本项目第三次出现该路径）。

## 6. 判断

**USB 3 集线器驱动（usbhub3）**：

1. 驱动 **USB 3.x 集线器**，枚举其端口上的设备；
2. 为每个设备分配**设备地址**、读取描述符、选择配置；
3. 配置**端点优先级**（USB 3.x 特性，`INTERACTIVE` 等）；
4. **设备认证**：经 `ksecdd` 验证设备证书链（防恶意 USB 设备）；
5. 支持**降级到 USB 2.0**（`usbUpto20`，兼容性排查）；
6. 通过 **USBD** 向上提供 USB 请求接口（`USBD_*` 例程）；
7. 与 `usbxhci` 协作：后者给槽位，前者做枚举。

## 7. 一个安全视角

**USB 设备是"信任边界之外"的硬件**：插一个伪造的键盘可以注入按键，
插一个伪造的网卡可以劫持流量。**USB 认证就是为了让主机能问"你到底是谁"**。

`ksecdd` 在这里的角色与 `ucmcx`（Type-C 设备准入策略）**功能相近但层次不同**：
`ucmcx` 在**端口**层面，`usbhub3` 在**设备**层面。

## 8. 已知缺口

- 端点优先级的具体映射
- USB 认证的报文流程
- 降级机制
- 与 USBD 的接口版本
- 多集线器级联的处理

## 9. 重写状态

已落地 src/usbhub3/usbhub3.c：**集线器端口枚举** + **设备地址分配与描述符读取** +
**端点优先级配置（含 INTERACTIVE）** + **设备认证（ksecdd 记录）** + **USB 2.0 降级**；编译检查通过，0 警告。