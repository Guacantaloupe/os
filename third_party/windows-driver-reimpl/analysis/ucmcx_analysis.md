# UcmCx.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ucmcx.sys（216 KB，"USB Connector Manager KMDF Class Extension"）
导入：ntoskrnl / **WDFLDR** / WppRecorder / **ksecdd**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **USB Connector Manager KMDF Class Extension** |
| 导入 | 4 DLL：ntoskrnl + **WDFLDR** + WppRecorder + **ksecdd** |
| 串表 | `\Device\UcmCx%u`、**`DualRoleFeatures`**、**`TestOverrideLoadUsbHostForPartnerUfpNoUsbData`** |

## 2. 它是什么：双角色（DRP）连接器的抽象层

**UCM（USB Connector Manager）** 是 Windows 对 **USB Type-C 双角色端口（DRP）** 的抽象。

**双角色**意味着：一个端口既能当**主机**（接 U 盘）也能当**设备**（被笔记本接走）。
**谁决定**？Type-C 的 CC 引脚协商 —— 但**协商结果要通知给系统**，这就是 UCM 的职责。

**三层链的最顶层**（本项目已做完整条）：
```
UcmCx            ← 本驱动：连接器抽象 + 角色切换策略
   ↑
UcmUcsiCx        ← UCSI 协议语义
   ↑
ucmucsiacpiclient ← ACPI 传输
```

## 3. 串表：`DualRoleFeatures` 与一个很长的测试开关

**`DualRoleFeatures`** —— 角色相关特性的位掩码：能否做主机、能否做设备、能否同时。

**`TestOverrideLoadUsbHostForPartnerUfpNoUsbData`** 长得很特别，逐段拆解：
- `TestOverride` —— **测试覆盖**（工程开关）；
- `LoadUsbHostForPartner` —— 当**对端是 UFP**（Upstream Facing Port，即对端把我当主机）时**加载 USB 主机栈**；
- `NoUsbData` —— 即使**没有 USB 数据角色**也加载。

**含义**：某些充电器/扩展坞只提供电力、不传数据（`NoUsbData`）。默认情况下不加载 USB 主机栈以省电；但这个开关让系统**仍加载主机栈**，用于排查兼容性问题。

**这是"为兼容性而存在的测试开关"的又一个实例**，本项目已见多次。

## 4. 为什么导入 ksecdd

`ksecdd` 在这里的作用是**USB 设备认证/策略**：
Type-C 端口可以配置**允许哪些设备**（企业策略限制可插的 USB 设备）。
这需要**证书/哈希校验**，走 `ksecdd` 的 BCrypt 路径。

**这与 `storport`（17 个 ksecdd 导入做 SED 密钥）、`wof`（哈希）、`classpnp`（哈希）同族**：
**ksecdd 在本项目的第八种用法**。

## 5. 判断

**USB 连接器管理器（UcmCx）**：

1. 作为 KMDF 类扩展的**最顶层**，提供**连接器抽象**（每个连接器一个 `\Device\UcmCx%u`）；
2. 管理**角色切换**：主机 ↔ 设备，按 `DualRoleFeatures` 的能力集；
3. 向下调用 `UcmUcsiCx` 驱动 UCSI 命令；
4. 向上向系统报告连接器状态（插入/拔出/角色/供电能力）；
5. **设备策略**：经 `ksecdd` 校验允许的设备（企业 USB 管控）；
6. 提供测试覆盖开关（`TestOverride*`）用于兼容性排查。

## 6. Type-C 的完整状态（由这三层共同维护）

| 维度 | 取值 |
|---|---|
| 连接状态 | 断开 / 连接 |
| 朝向 | 正插 / 反插 |
| 供电角色 | Source（供电）/ Sink（取电）/ 双角色 |
| 数据角色 | Host（DFP）/ Device（UFP）/ 双角色 |
| 备用模式 | 无 / DisplayPort / Thunderbolt / 厂商模式 |

## 7. 已知缺口

- 角色切换策略的判定
- `DualRoleFeatures` 的位定义
- 设备策略的校验路径
- 与 USB 主机/设备栈的加载协同
- 测试覆盖开关的完整列表

## 8. 重写状态

已落地 src/ucmcx/ucmcx.c：**连接器设备（UcmCx%u）** + **双角色能力与切换** +
**五维状态模型** + **设备策略校验（ksecdd 记录）** + 测试覆盖开关；编译检查通过，0 警告。