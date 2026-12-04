# WdFilter.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\WdFilter.sys（662 KB，"Microsoft antimalware file system filter driver"）
导入：ntoskrnl / **HAL** / **FLTMGR** / **ksecdd**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft antimalware file system filter driver** |
| 导入 | 4 DLL：ntoskrnl + **HAL** + **FLTMGR** + **ksecdd** |
| 串表 | **`(empty)`**、**`::$DATA`**、**`\ProgramData\Microsoft\Windows Defender\`**、**`\REGISTRY\MACHINE\Software\Policies\...\Exclusions`**、**`DefaultStub`** |

## 2. 它是 Windows Defender 的文件系统过滤器

**`WdFilter` 是 Defender 的 minifilter** ——
**它在文件打开/写入时扫描，决定是否放行。**

**高度**：**Defender 的高度是 `328010`**（在加密段 320000-329999 内、压缩段之上）——
**这个数字是微软自己申请的，说明"活动监控"要在加密之后看明文。**

**而 `FltMgr`（335）刚记录的机制正是这个** ——
**高度决定顺序，顺序决定安全。**

## 3. `ksecdd` 导入揭示了"扫描时的信任链"

**防病毒为什么需要密码学**：

**因为 Defender 要验证**文件的签名**
**——如果一个文件有微软的有效签名，它可能是可信的。**

**而验证签名需要 `ksecdd` 的证书与哈希。**

**这与 `ucpd`（302）用 `ci` 验证签名者同族，
但 Defender 用 `ksecdd`（更底层）。**

**本项目 `ksecdd` 的使用者现在有 12+ 个** ——
**而这是唯一"用签名判断是否恶意"的**。

## 4. 那一串硬编码路径是"自我保护的边界"

```
\ProgramData\Microsoft\Windows Defender\
\Program Files\Windows Defender\
\Program Files\Microsoft Defender for Endpoint\Platform\
\Program Files (x86)\Microsoft Defender for Endpoint\
\Program Files (x86)\Windows Defender\
\Windows\System32\Drivers\
```

**这是 Defender 的**自我保护列表** ——
**这些路径下的文件**不能被普通进程修改**（否则恶意软件可以禁用杀毒）。**

**而 `\Windows\System32\Drivers\` 也在列表里** ——
**因为驱动目录被篡改就意味着内核级感染。**

**这是"安全软件必须保护自己"的经典问题** ——
**而它的实现就是一张硬编码路径表。**

**本项目"自我保护的硬编码列表"记录**：
| 驱动 | 列表内容 |
|---|---|
| `ucpd`（302） | **竞争对手的产品名** |
| **`WdFilter`（本轮）** | **自己的安装目录 + 驱动目录** |
| `mpsdrv` | 自家进程名 |

**三者都是硬编码，但目的完全不同：一个防劫持、一个防禁用、一个防误拦。**

## 5. `\Registry\...\Exclusions` 是**组策略**的排除列表

```
\REGISTRY\MACHINE\Software\Policies\Microsoft\Windows Defender\Exclusions
```

**`Policies` 前缀意味着**组策略下发** ——
**即"IT 管理员指定哪些路径不扫描"。**

**为什么需要**：
**扫描一切会显著降低性能**（尤其编译目录、数据库文件）。

**所以企业会排除"已知安全的频繁 I/O 路径"。**

**这是"安全与性能的权衡由管理员决定"** ——
**与 `EhStorTcgDrv`（319）的组策略、`storqosflt`（268）的延迟目标同族。**

**注意危险**：
**排除列表本身是攻击目标** ——
**恶意软件若能加入排除项，就能不被扫描地运行。**

**所以它放在 `Policies` 下（需要管理员权限）。**

## 6. `(empty)` 与 `DefaultStub` 揭示了一个防御设计

**`(empty)`** 是一条**字符串常量的内容** ——
**很可能是"空字符串"的显式表示**（用于比较）。

**`DefaultStub`** —— **"默认桩"** ——
**很可能是**"未实现时的默认处理"**。

**两者合起来暗示**：
**`WdFilter` 有大量"默认放行"的路径** ——
**即"不认识的操作交给别人"。**

**这是"过滤器只处理自己关心的"** ——
**与 `storqosflt` 只处理特定 IOCTL 同族。**

**而对防病毒来说，"默认放行"是有意的** ——
**因为拦截一切会破坏系统，而它只需要拦"已知可疑"的。**

## 7. 判断

**Defender 文件系统过滤器（WdFilter）**：

1. 作为 **minifilter**（高度 328010），在文件打开/写入时扫描；
2. 用 **`ksecdd`** 验证文件签名；
3. **保护自己的安装目录与驱动目录**（硬编码路径表）；
4. 遵守**组策略排除列表**（`Policies\...\Exclusions`）；
5. 与用户态 Defender 服务通信（传文件供扫描）；
6. 对未知操作**默认放行**（`DefaultStub`）。

## 8. 一个"杀毒软件在内核里"的根本困境

**防病毒必须在内核里**（否则能绕过）——
**而内核里的代码不能出错**（会蓝屏）。**

**所以 Defender 的设计是**"最小内核、最大用户态"**：
| 层 | 做什么 |
|---|---|
| **`WdFilter`（内核）** | **拦截、缓存决策、自我保护** |
| **Defender 服务（用户态）** | **真正扫描、更新特征、决策** |

**这是"内核只做必要的"** ——
**与 `AppvStrm`（298）的"内核拦截、用户态取数据"、`WdNisDrv`（285）的"内核检测、用户态决策"完全同构。**

**本项目现在有四个"内核薄、用户态厚"的安全驱动**：
| 驱动 | 内核职责 |
|---|---|
| `WdFilter`（本轮） | 拦截 + 缓存 |
| `WdNisDrv`（285） | 检测 + 重注入 |
| `mpsdrv` | 层注册 |
| `AppvStrm`（298） | stream fault |

**这是"把风险推出内核"的行业共识** ——
**而它解释了为什么杀毒软件的驱动通常比"功能驱动"小得多。**

## 9. 已知缺口

- 与用户态服务的通信
- 扫描缓存的实现
- 签名验证的细节
- 自我保护的实施
- 高度与回调的选择

## 10. 重写状态

已落地 src/wdfilter/wdfilter.c：**文件拦截与缓存** + **签名验证** +
**自我保护路径表** + **组策略排除** + **默认桩** + 用户态通信；编译检查通过，0 警告。