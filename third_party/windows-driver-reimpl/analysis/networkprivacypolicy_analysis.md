# NetworkPrivacyPolicy.sys 逆向分析记录

**来源**：DriverStore —— `...\networkprivacypolicy.inf_amd64_2bb4f88eeb3f7139\NetworkPrivacyPolicy.sys`（120 KB）
导入：ntoskrnl / **fwpkclnt** / **msrpc** / **WDFLDR**。

## 1. 形态：**没有描述，但串表讲得很清楚**

**FileDescription 为空** —— 本项目第二个"无描述"的驱动（第一个是 `PlutonHsp2` 405）。

**而 19 条 Unicode 串足以说明它是干什么的**：
```
Network Privacy Ale Endpoint Closure Filter
Network Privacy Ale Endpoint Closure Callout
Network Privacy Ale Flow Established Callout
Network Privacy Ale Resource Assignment Callout
wifiData
WIN://SYSAPPID
WIN://PKG
Impersonation
ActivePolicyCode
\REGISTRY\MACHINE\SOFTWARE\Microsoft\Windows\CurrentVersion\DeviceAccess
backgroundtransferhost.exe
onedrive.exe
onedriveupdaterservice.exe
```

## 2. **`ALE` = Application Layer Enforcement —— 这是 WFP 的应用层过滤**

**WFP（Windows Filtering Platform）有三层**：
| 层 | 能看到什么 |
|---|---|
| **网络层** | IP 地址、端口 |
| **传输层** | 连接状态 |
| **`ALE`（应用层）** | **哪个进程/哪个应用** |

**而 `Network Privacy` 的四个 callout 全在 ALE 层** ——
**因为它们要回答"**这个应用**能不能联网"。**

**四个 callout 的分工**：
| Callout | 时机 |
|---|---|
| **Endpoint Closure** | **连接关闭时**（回收状态） |
| **Flow Established** | **流建立时**（记账） |
| **Resource Assignment** | **分配资源时**（配额） |
| **Filter** | **判决** |

**这是本项目"WFP callout"的第二个样本** ——
**第一个是 `wdnisdrv`（285）的 WFP 重注入。**

## 3. `WIN://SYSAPPID` / `WIN://PKG` 是**包身份属性**

**这两个是 Windows 的**安全属性名**（`WIN://` 前缀是 Windows 的专有命名空间）**：
| 属性 | 含义 |
|---|---|
| **`WIN://PKG`** | **包身份（MSIX/APPX 的家族名）** |
| **`WIN://SYSAPPID`** | **系统应用 ID** |

**所以驱动用**包身份**而非**进程路径**来标识应用** ——
**这是现代 Windows 的做法**（因为包可以被重定位、路径不可靠）。

**与本项目 `appid`（360）的五种标识方式对比**：
| 驱动 | 标识方式 |
|---|---|
| **`NetworkPrivacyPolicy`（本轮）** | **包身份（`WIN://PKG`）** |
| `appid`（360） | **路径/FQBN/哈希（五种）** |

**两者是"新旧两代"**：
**`appid` 是 Win7 时代的路径优先，
而本轮是 Win10 时代的包身份优先。**

**而 `Impersonation`** 说明它要处理**模拟**（服务以用户身份检查）。

## 4. 那三个硬编码 exe 是**特权豁免清单**

```
backgroundtransferhost.exe
onedrive.exe
onedriveupdaterservice.exe
```

**为什么硬编码**：
**因为这几个进程需要**后台网络访问**（OneDrive 同步、后台传输），
而默认策略可能禁止。**

**所以它们是**白名单**。**

**这是本项目"硬编码应用清单"的第二例** ——
**第一例是 `ucpd`（302）的硬编码进程列表。**

**而硬编码 OneDrive 在系统驱动里值得记一笔** ——
**它是**产品内嵌**而非配置，用户无法移除。**

## 5. 判断

**网络隐私策略驱动（NetworkPrivacyPolicy）**：

1. 作为 **WFP callout 驱动**，在 **ALE 层**判决应用能否联网；
2. 用**包身份**（`WIN://PKG`/`WIN://SYSAPPID`）标识应用；
3. 四个 callout（Filter/Flow Established/Endpoint Closure/Resource Assignment）；
4. 有**特权豁免白名单**（三个硬编码 exe）；
5. 从 `DeviceAccess` 注册表读策略（`ActivePolicyCode`）；
6. 用 **`msrpc`** 与策略服务通信；
7. `wifiData` 说明它也管 Wi-Fi 相关的隐私。

## 6. 一个"网络隐私"的三层实现

**Windows 的应用联网控制有三层**：
| 层 | 机制 | 驱动 |
|---|---|---|
| **防火墙** | 端口/地址规则 | `mpsdrv` |
| **隐私策略** | **哪个应用**能联网 | **本轮** |
| **计量/后台** | 是否允许后台流量 | `ndu`/QoS |

**三者正交** ——
**而本轮是唯一"按应用身份"判决的。**

**而它的动机是**隐私**而非安全** ——
**"这个应用能不能把我的数据发出去"，而不是"这个连接是不是恶意的"。**

**这与 `MsSecFlt`（353）的 DLP 同族但层次不同**：
**DLP 看**内容**，本轮看**应用**。**

## 7. 已知缺口

- 策略的格式
- 四个 callout 的具体判决逻辑
- 与策略服务的 RPC 协议
- `wifiData` 的用途

## 8. 重写状态

已落地 src/networkprivacypolicy/networkprivacypolicy.c：**ALE 层四 callout** +
**包身份识别** + **白名单** + **策略读取** + RPC；编译检查通过，0 警告。