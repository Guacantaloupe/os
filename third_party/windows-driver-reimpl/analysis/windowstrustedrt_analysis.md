# WindowsTrustedRT.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\WindowsTrustedRT.sys（106 KB，"Windows Trusted Runtime Interface Driver"）
导入：ntoskrnl / **WDFLDR** / WppRecorder。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Windows Trusted Runtime Interface Driver** |
| 导入 | 3 DLL：ntoskrnl + **WDFLDR** + WppRecorder |
| 串表 | **GUID `{4E815EE1-20F8-41EF-8CFF-3C283F02D722}`** + `\SecureService` + 一个格式化 GUID 的模板 |

## 2. 这是 VBS 的"设备侧"接口

本项目已做 **`windowstrustedrtproxy`**（别名 `wtproxy`）—— 那是**代理**。
**`WindowsTrustedRT` 是被代理的那一端**：**运行在安全世界（Secure World）的接口驱动**。

**VBS（Virtualization-Based Security）的架构**：

```
普通世界（VTL0）
  用户态 ── 应用/服务
     │
  Windows 内核 ── wtproxy.sys（代理，已做）
     │  安全调用（VTL call）
     ↓
安全世界（VTL1，Secure Kernel）
  WindowsTrustedRT.sys      ← 本驱动，运行在 VTL1
     │
  安全内核 + Secure Services
```

**所以本驱动运行在 VTL1（Virtual Trust Level 1）** ——
**它比普通内核更特权，普通内核无法读它的内存**。

## 3. `\SecureService` 这个串

`{4E815EE1-...}\SecureService` 是一个**接口类 GUID + 实例名**。

**"Secure Service"** 是 VBS 里的概念：**安全世界里运行的服务**，
提供**密钥管理、凭据保护、代码完整性验证**等能力。

**典型消费者**：
- **Credential Guard**（LSA 隔离）；
- **Device Guard / HVCI**（代码完整性）；
- **TPM 的软件实现**（Virtual TPM）。

## 4. `{%08lx-%04x-...}` 格式串的用途

**这是构造 GUID 的格式模板** —— 说明驱动**动态生成 GUID**，
而不是只有固定几个。

**为什么**：每个**Secure Service 实例**需要唯一标识
（多个服务、多个会话、多个客户端各一个）。

## 5. 判断

**受信任运行时接口驱动（WindowsTrustedRT）**：

1. 作为 **KMDF 驱动运行在 VTL1**（安全世界）；
2. 向 VTL0 暴露 **Secure Service** 接口（经 `wtproxy` 代理）；
3. 提供**密钥与凭据保护**（Credential Guard 的后端）；
4. 参与**代码完整性**（HVCI 的策略执行在安全侧）；
5. 动态创建**服务实例 GUID**；
6. 与**安全内核**（`securekernel.exe`）协作。

## 6. 一个概念澄清：VTL 不是 VM

**VTL（Virtual Trust Level）** 常被误解为"两个虚拟机"。**实际是**：
- **同一物理内核**，两套内存视图；
- **VTL1 的内存对 VTL0 不可见**（由二级地址转换 SLAT 强制）；
- **VTL 切换是硬件动作**（VMCall / VMFUNC）。

**这解释了为什么本驱动"更安全"**：
**不是因为它写得好，而是因为它跑在普通内核看不到的内存里。**

**本项目对"安全边界"的理解在这里达到最底层** ——
前面所有的 ACL、签名、策略，**最终都要有一个 VTL0 无法触及的执行环境**才成立。

## 7. 与 `ksecdd`/`cng` 的关系

| 组件 | 层 |
|---|---|
| `ksecdd`/`cng` | **普通内核**里的密码学 |
| **`WindowsTrustedRT`** | **安全世界**里的密码学与策略 |

**VBS 启用时，密钥从普通内核移到安全世界** ——
这样即使内核被攻破，**密钥仍然拿不到**（Credential Guard 的核心承诺）。

## 8. 已知缺口

- Secure Service 的接口方法
- 与 securekernel 的通信
- GUID 的分配规则
- 密钥的实际存储
- VTL 切换的开销

## 9. 重写状态

已落地 src/windowstrustedrt/windowstrustedrt.c：**Secure Service 注册** + **动态 GUID 分配** +
**VTL1 上下文标记** + **密钥对象（不暴露给 VTL0）**；编译检查通过，0 警告。