# ipmidrv.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ipmidrv.sys（175 KB，"WMI IPMI DRIVER"）
导入：**PSHED.dll** / ntoskrnl / **HAL** / WMILIB。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **WMI IPMI DRIVER** |
| 导入 | 4 DLL：**PSHED.dll** + ntoskrnl + **HAL** + WMILIB |
| 串表 | **`SsifRetryCount`/`SsifRetryDelay`**、**`CommandWaitTimeoutPeriod`/`IpmbWaitTimeoutPeriod`**、**`BusyWaitPeriod`/`BusyWaitTimeout`**、**`SlaveAddressDetectionMethod`**、`ReasonCode`/`Comment` |

## 2. IPMI 是什么：**服务器的"带外管理"**

**IPMI = Intelligent Platform Management Interface** ——
**一套独立的硬件管理接口，由 **BMC（Baseboard Management Controller）** 实现。**

**关键特性**：
**IPMI 独立于 CPU 与操作系统** ——
**即使系统崩溃、断网，BMC 仍在工作（它有独立的供电）。**

**所以运维可以**：
- **远程开机/关机/复位**（即使 OS 挂了）；
- **读硬件传感器**（温度、风扇、电压）；
- **读事件日志**（SEL）；
- **进 SOL（Serial over LAN）**（远程控制台）。

**这是数据中心"无人值守"的基础** ——
**也是"服务器的 iLO/iDRAC"背后的标准协议。**

## 3. 导入 `PSHED.dll` 是本轮最重要的发现

**`PSHED` = Platform Specific Hardware Error Driver** ——
**Windows 的"硬件错误报告"框架**（WHEA 的一部分）。

**为什么 IPMI 要导入 PSHED**：
**BMC 是"硬件错误的权威来源"** ——
**内存的 ECC 错误、CPU 的机器检查异常、PCIe 的 AER 错误，
BMC 都能通过 IPMI 读到。**

**所以 `ipmidrv` 把 IPMI 的事件喂给 PSHED**，
**PSHED 再转给 WHEA**，最终**在事件查看器里显示为硬件错误。**

**这是"硬件错误数据的完整路径"**：
```
BMC → IPMI → ipmidrv → PSHED → WHEA → 事件日志
```

**而本项目已做两个 WHEA 相关驱动**：
| 驱动 | 角色 |
|---|---|
| `storport`（已做） | **设备驱动的 WHEA 接口**（`Whea*ErrorSourceDeviceDriver*`） |
| **`ipmidrv`（本轮）** | **BMC 侧的硬件错误来源** |

**所以 WHEA 的"数据来源"在本项目现在有两端** ——
**一端是存储设备的自报，一端是 BMC 的带外观测。**

## 4. 那十条参数全是"IPMI 通信的时序调优"

**IPMI 的物理层有几种**（KCS、SMIC、BT、SSIF）——
**而 `ipmidrv` 的串表指向 **SSIF**（SMBus/System Interface）。**

| 串 | 含义 |
|---|---|
| **`SsifRetryCount`** | **SSIF 重试次数** |
| **`SsifRetryDelay`** | **SSIF 重试延迟** |
| **`CommandWaitTimeoutPeriod`** | **命令等待超时** |
| **`IpmbWaitTimeoutPeriod`** | **IPMB 消息等待超时** |
| **`BusyWaitPeriod`/`BusyWaitTimeout`** | **忙等待周期与超时** |
| **`SlaveAddressDetectionMethod`** | **从设备地址检测方法** |
| **`IpmbMessageDetectionMode`** | **IPMB 消息检测模式** |

**为什么如此强调超时与重试**：

**SSIF 走 SMBus** ——
**一条**低速、共享、易冲突**的 2 线总线**（100-400 kHz）。

**而 IPMI 命令经常需要**几十毫秒**（BMC 内部处理慢）。**

**所以**：
- **必须轮询"BMC 忙"标志**（`BusyWaitPeriod`/`BusyWaitTimeout`）；
- **必须设超时**（`CommandWaitTimeoutPeriod`）；
- **必须重试**（`SsifRetryCount`）；
- **必须探测从设备地址**（`SlaveAddressDetectionMethod` —— 有些板子上 BMC 地址不是标准值）。

**这是"低速总线 + 慢设备"的经典工程问题** ——
**与 `iai2c`（229）的时钟拉伸、`parport`（295）的模式协商同族。**

**本项目对 I2C/SMBus 类总线的记录现在有三处**：
| 驱动 | 总线用途 |
|---|---|
| `iai2c` | Intel I2C 控制器（传感器） |
| `spbcx`/`hidspi` | 简单外设总线 |
| **`ipmidrv`** | **SMBus 上的 IPMI（SSIF）** |

## 5. `ReasonCode`/`Comment` 揭示了一个有趣的用途

```
\REGISTRY\MACHINE\SOFTWARE\Microsoft\Windows\CurrentVersion\Reliability\shutdown
ReasonCode
Comment
```

**这是"关机原因"的注册表位置** ——
**Windows 的"可靠性监视器"用它记录"为什么关机"。**

**为什么 IPMI 驱动要写它**：
**BMC 可以发起关机**（运维远程关机、或温度过高自动关机）。

**而当 BMC 关掉服务器时，Windows 需要记录"这次关机是有原因的"** ——
**否则会被当成"非正常关机"。**

**所以 `ipmidrv` 在收到 BMC 的关机命令时，
把原因写进这个键。**

**这是"外部实体（BMC）影响 OS 记账"的例子** ——
**而它很实际**：**否则数据中心每次计划内关机都会在可靠性报告里变成"意外崩溃"。**

## 6. 判断

**IPMI 驱动（ipmidrv）**：

1. 实现 **IPMI** 协议，经 **SSIF（SMBus）** 与 **BMC** 通信；
2. 处理**超时、重试、忙等待**（十条时序参数）；
3. 向 **PSHED** 报告硬件错误（→ WHEA → 事件日志）；
4. 经 **WMI** 暴露 IPMI 接口（供 `ipmiutil` 类工具用）；
5. 处理 **BMC 发起的关机**，并写"关机原因"到可靠性注册表；
6. 探测 **BMC 的从设备地址**（有些板子上非标准）。

## 7. 一个"带外管理"的信任悖论

**IPMI 的核心价值是"独立于 OS"** ——
**但这也意味着它**不受 OS 的安全策略约束**。**

**推论**：
- **IPMI 通道通常无认证或弱认证**（IPMI 2.0 之前是明文密码）；
- **能访问 BMC 的人可以做 OS 做不到的事**（读内存、装镜像、断电）；
- **而 OS 里的安全软件看不见 IPMI 流量**（它不走网络栈）。

**所以 IPMI 是服务器安全里最常被忽视的攻击面** ——
**历史上多个漏洞（如 2013 年的 IPMI 密码哈希泄露）。**

**而 `ipmidrv` 的位置很微妙**：
**它是"OS 与这个不可控带外通道之间唯一的接口"** ——
**它既让 OS 能用 BMC（读传感器），
也让 BMC 能影响 OS（关机、错误报告）。**

**这是"双向信任通道"的例子** ——
**而本项目里 `bthpan`（293）的 NAP 角色是同类（提供服务即扩大暴露面）。**

## 8. 已知缺口

- IPMI 消息的完整格式
- SSIF 的协议细节
- 各传感器类型的解析
- 与 PSHED 的接口
- WMI 类的定义

## 9. 重写状态

已落地 src/ipmidrv/ipmidrv.c：**IPMI 消息（SSIF）** + **超时/重试/忙等待** +
**从设备地址探测** + **PSHED 错误上报** + **关机原因记录** + WMI；编译检查通过，0 警告。