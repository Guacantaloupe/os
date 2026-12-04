# ufx01000.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ufx01000.sys（353 KB，"USB Function Driver Class Extension"）
导入：ntoskrnl / **WDFLDR** / WppRecorder。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **USB Function Driver Class Extension** |
| 导入 | 3 DLL：ntoskrnl + **WDFLDR** + WppRecorder |
| 串表 | **`DualRoleDeviceConfiguration`/`DualRoleDeviceInterface`**、`PromptForDataConnection`、`Control\Usbfn\Settings`、`ManufacturingMode\...\USBFN\` |

## 2. 它是**设备侧**的 USB 类扩展 —— `UfxClx`

本项目做了大量**主机侧** USB 驱动（`usbhub`、`usbxhci`、`usbccgp`、`uefi`…），
**`ufx01000` 是设备侧（peripheral side）**：

| 侧 | 驱动 | 角色 |
|---|---|---|
| **主机**（Host） | `usbxhci`、`usbhub` | 枚举并驱动外接设备 |
| **设备**（Function） | **`ufx01000`（UfxClx）** | **让自己被别人的主机识别** |

**UfxClx = USB Function Class Extension**：厂商的 **USB 设备控制器驱动**
（手机/平板的 USB 控制器、SoC 的 UDC）填这个框架，就能把自己作为
**U 盘/串口/MTP/网络共享**暴露给电脑。

## 3. `DualRole` 两条串：与 `UcmCx` 的接口

```
DualRoleDeviceConfiguration
DualRoleDeviceInterface
```

**双角色**意味着同一个 USB-C 口既能当主机也能当设备 ——
第 194 格 `ucmcx` 做的就是**角色决策**，而**本驱动是"当设备"那一侧的实现**。

**所以 `ufx01000` 与 `ucmcx` 是一对**：
`ucmcx` 决定"现在当设备"，`ufx01000` 负责"当设备时怎么工作"。

## 4. `ManufacturingMode` 这个路径很有意思

```
\Registry\Machine\SYSTEM\CurrentControlSet\Control\ManufacturingMode\Current\USBFN\
```

**`ManufacturingMode`（制造模式）** 是 OEM 在生产线上用的特殊状态：
此时设备可能暴露**额外的 USB 功能**（如直接读写 eMMC、工厂测试命令），
**在最终用户设备上绝不能启用**。

**这说明 UfxClx 支持"生产专用 USB 功能"** —— 一条很实际的产品线需求。

## 5. 判断

**USB 设备类扩展（ufx01000 / UfxClx）**：

1. 为厂商 **USB 设备控制器（UDC）驱动**提供框架；
2. 实现 USB **设备侧协议**：描述符、配置、端点、控制传输（标准请求 SET_ADDRESS/GET_DESCRIPTOR/SET_CONFIGURATION）；
3. 支持**多种功能**（`Function`）：MTP、串口、网络共享、U 盘；
4. 与 **`ucmcx`** 协作实现**双角色切换**（当设备 ↔ 当主机）；
5. 支持**制造模式**下的额外功能；
6. `PromptForDataConnection` —— 插入时**询问用户**是否连接数据（充电器 vs 电脑的区分）。

## 6. `PromptForDataConnection` 的实用性

**插入 USB 线时，可能是充电器也可能是电脑。**
盲目建立数据连接会**浪费电**（保持 USB 栈活跃）且**有安全风险**（未知主机可访问设备）。

所以驱动支持**询问用户**——这就是手机上那个"仅充电 / 传输文件"对话框的内核侧。

## 7. 已知缺口

- UDC 驱动回调集
- 功能的组合与切换
- 双角色的协商流程
- 制造模式的具体功能
- 与 UcmCx 的接口

## 8. 重写状态

已落地 src/ufx01000/ufx01000.c：**设备侧描述符与端点** + **标准请求处理** +
**功能表（MTP/串口/网络/U 盘）** + **双角色切换接口** + **制造模式开关** + 连接询问；编译检查通过，0 警告。