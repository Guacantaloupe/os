# rdpbus.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\rdpbus.sys`（64 KB）`.text` 8247 字节。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Microsoft RDP Bus Device driver"** |
| INF `Class` | **System** |
| 串表 | `\Device\RdpDr`、`\Device\RdpBus`、`D:P(A;;GA;;;SY)`（仅 SYSTEM） |

结论：RDP 会话内的**软件总线**，承载重定向设备（`RdpDr` = RDP 设备重定向器端点）。

## 2. 导入表 → 机制

| 导入 | 使能了什么 |
|---|---|
| `IoRegisterDeviceInterface` | 总线设备作为**接口**发布，重定向器据此枚举子设备 |
| `IoDetachDevice` | 会话结束时从栈上摘下 |
| `PoCallDriver` | 电源 IRP 转发（会话休眠/唤醒） |
| **Wil 七件套** | 灰度与使用量上报（方法论 20 的**第 5 次**命中：acpidev→msisadrv→devmap→ws2ifsl→**rdpbus**） |

## 3. 判断

两个设备：`\Device\RdpBus`（总线本体，对外发布接口）与 `\Device\RdpDr`（重定向端点的控制设备），
均只允许 SYSTEM 访问（`GA;;;SY`）——因为重定向涉及剪贴板/驱动器/打印机，权限必须最紧。

## 4. 已知缺口

- 子设备（重定向设备）的硬件 ID 与枚举顺序
- 两个设备各自的分工（RdpBus 发布接口 vs RdpDr 处理重定向请求）
- 设备接口 GUID
- Wil feature id
- 会话建立/断开的时序

## 5. 重写状态

已落地 `src/rdpbus/rdpbus.c`：双设备（观测 SDDL）+ 符号链接 + 设备接口注册 + Wil 提供方 + 电源转发骨架；
编译检查通过，0 警告。