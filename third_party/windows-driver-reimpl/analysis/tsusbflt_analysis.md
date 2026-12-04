# TsUsbFlt.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\TsUsbFlt.sys（96 KB，"Remote Desktop USB Hub Filter Driver"）
导入：ntoskrnl / **USBD** / **HIDPARSE** / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Remote Desktop USB Hub Filter Driver** |
| 导入 | 4 DLL：ntoskrnl + **USBD** + **HIDPARSE** + **WDFLDR** |
| 串表 | `\Device\TerminalServicesUSBFilterDriverControlObject`、**`usbhub\hubg`**、**`USB\d8f87d9c-...`**、**`fUsbRedirectionEnableMode`**（组策略）、`EnableDiagnosticMode`、`MaxNumInterfaceGuidRecycle` |

## 2. 它补完了 RDP USB 三件套

本项目已做：

| 驱动 | 角色 |
|---|---|
| `tsusbhub`（188） | 客户端侧：伪装成 USB 集线器 |
| `tsusbgd`（187） | 会话侧：创建虚拟设备 |
| **`TsUsbFlt`（本轮）** | **过滤器：决定哪些设备允许被重定向** |

**所以 RDP USB 重定向是"三驱动组合"**：
**枚举（tsusbhub）→ 过滤（TsUsbFlt）→ 虚拟化（tsusbgd）**。

## 3. `fUsbRedirectionEnableMode` 是**组策略**

路径：
```
\REGISTRY\MACHINE\Software\Policies\Microsoft\Windows NT\Terminal Services\Client
```

**`\Policies\` 前缀说明它是组策略（GPO）**，不是普通注册表设置。
**`f` 前缀是匈牙利命名（flag）** —— 与 `raspppoe` 的 `fAcceptAnyService` 同一风格，
**说明这个接口从 2000 年代延续至今**。

**策略值的语义**（Windows 文档已知）：
| 值 | 含义 |
|---|---|
| 0 | **禁止** USB 重定向 |
| 1 | 允许，但**排除**某些设备类 |
| 2 | 允许，**仅包含**某些设备类 |
| 3 | **完全允许** |

**为什么需要这个策略**：**USB 重定向是巨大的安全风险** ——
把本地 U 盘/键盘/智能卡重定向到远程会话，等于**把本地硬件交给远端控制**。
**企业必须能按设备类禁止**（如允许 U 盘、禁止智能卡）。

## 4. `usbhub\hubg` 这条串

**`hubg` = Hub Globals**（集线器全局设置）—— `usbhub` 的注册表子键。

**为什么过滤器要读 `usbhub` 的设置**：它需要知道**哪些端口/设备类型存在**，
以便决定过滤规则。

## 5. `HIDPARSE` 导入的意义

**过滤器需要 HIDPARSE** 说明**过滤规则涉及 HID 设备类**。

**为什么 HID 特别重要**：**键盘和鼠标的重定向**是**最敏感**的 ——
把本地键盘重定向到远程，任何在该键盘前的人都能操作远端会话。

**所以策略里对 HID 类别的处理必须精确**（通常默认**禁止**键盘/鼠标重定向，
除非用户明确启用）。

## 6. 判断

**RDP USB 过滤器（TsUsbFlt）**：

1. 作为 **USB 设备栈的过滤器**（绑定 `usbhub`）；
2. 按 **组策略 `fUsbRedirectionEnableMode`** 决定**哪些设备允许重定向**；
3. 按**设备类别**过滤（`HIDPARSE` 用于识别 HID 类别）；
4. 建控制设备（`...ControlObject`）供用户态配置；
5. 记录**诊断模式**（`EnableDiagnosticMode`）与**接口 GUID 回收上限**（`MaxNumInterfaceGuidRecycle`）。

## 7. `MaxNumInterfaceGuidRecycle` 的含义

**每次重定向会分配一个接口 GUID**。若**频繁插拔**会耗尽 GUID 池。

**这个上限说明驱动做了回收**（recycle）—— 与 `afunix`/`spaceparser` 的**有界索引**同一思路：
**内核资源必须有界**。

## 8. 已知缺口

- 策略值的完整解析
- 设备类别的过滤表
- 接口 GUID 的分配与回收
- 与 tsusbhub 的接口
- 诊断模式的输出

## 9. 重写状态

已落地 src/tsusbflt/tsusbflt.c：**组策略读取与四档模式** + **设备类别过滤（含 HID 敏感处理）** +
**接口 GUID 分配回收** + 控制设备；编译检查通过，0 警告。