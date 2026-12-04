# iaLPSSi_I2C.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\iaLPSSi_I2C.sys（110 KB，"Intel(R) Serial IO I2C Controller Driver"）
导入：ntoskrnl / **HAL** / **WDFLDR**。版本 **1.1.253.0**。

## 1. 形态：与 `iai2c` 是同一硬件的**两代驱动**

| 驱动 | 版本线 | 名字 |
|---|---|---|
| **`iaLPSSi_I2C`（本轮）** | **1.1.x** | **`iaLPSS` + `i`** |
| `iai2c`（229） | 30.x | `ia` + **`i2c`** |

**同一个 FileDescription 家族**（"Intel(R) Serial IO I2C"），
**两套命名、两个版本线** —— 这是 **Intel 驱动命名的历史遗留**：

| 世代 | 命名 | 平台 |
|---|---|---|
| **第一代** | `iaLPSSi_*`（LPSS = Low Power SubSystem） | **Bay Trail / Braswell** |
| **第二代** | `iaLPSS2i_*` / `iai2c` | **Skylake 之后** |

**所以本项目现在把 Intel Serial IO 的两代都做了**（`iaLPSSi_I2C` + `iai2c`、`iaLPSS2i_GPIO2` + `_BXT_P` + `_GLK`）。

## 2. 那条 SDDL 出现了两个没见过的组

```
D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGW;;;WD)(A;;GRGW;;;LS)(A;;GRGW;;;RC)
```

**`LS` 与 `RC` 是本项目第一次见到的两个主体**。

**它们的含义**（Windows 内置服务 SID）：
| 缩写 | 全称 |
|---|---|
| **`LS`** | **Local Service**（本地服务账户） |
| **`RC`** | **Restricted Code**（受限代码 —— 用于沙箱化执行） |

**为什么 I²C 驱动要给这两个账户权限**：

**I²C 总线上挂着传感器中枢（sensor hub）** ——
**传感器服务以 Local Service 运行**，需要读传感器数据。

**`RC`（受限代码）** 则可能是**为某个内置的受限组件**（如触摸/笔服务）开放。

**注意给的是 `GRGW`（读写）而非只读** ——
因为 **I²C 客户端需要向设备写配置命令**（不只是读数据）。

**这是本项目 ACL 演化的又一步**：从 `Everyone`/`IU`/`UD`，到现在出现**服务账户（`LS`/`RC`）**。

## 3. `MonitorOnIdleTimeout` 这条串

**含义**：**空闲多久后关闭监视**（可能是关闭 I²C 控制器的时钟）。

**为什么 I²C 需要**：
**I²C 控制器空闲时仍消耗功率**（时钟在跑、总线在监听）。

**`MonitorOnIdleTimeout`** 说明驱动会**在无活动一段时间后进入低功耗**，
**有访问时立即唤醒**。

**这与 `HidSpiCx`（260）的 `MaxPowerOnTime` 是同一权衡**：
**延迟 vs 功耗**，在触摸/传感器设备上尤其敏感。

## 4. `Failed to create delay timer` 这条错误串

**这是一条用户可见的失败消息** —— 说明驱动**创建延时定时器失败**。

**为什么需要延时定时器**：
**I²C 协议要求某些时序**（如传输后的恢复时间、总线释放时间）。

**如果定时器创建失败，驱动无法保证时序** —— 所以这是一条**应当上报的错误**。

**这条串的价值**：它证明**驱动确实在实现微秒级时序**（与 `iai2c` 的 `KeStallExecutionProcessor` 同理，但这里用定时器）。

## 5. 判断

**第一代 Intel Serial IO I²C 驱动（iaLPSSi_I2C）**：

1. 作为 **SPB 框架的客户端**（早期可能直接用 WDM/KMDF 而非 `spbcx`）；
2. 驱动 **Bay Trail/Braswell** 的 I²C 控制器；
3. 实现**传输时序**（延时定时器保证）；
4. 管理**空闲超时**（`MonitorOnIdleTimeout`）；
5. ACL 给 **`LS`（Local Service）与 `RC`（Restricted Code）读写权限**；
6. 用 **HAL** 做高精度延时。

## 6. 与 `iai2c`（229）的完整对照

| 项 | `iaLPSSi_I2C` | `iai2c` |
|---|---|---|
| 版本 | 1.1.253.0 | 30.x |
| 平台 | Bay Trail | Skylake+ |
| 时序 | **延时定时器** | **`KeStallExecutionProcessor`** |
| 电源 | **`MonitorOnIdleTimeout`** | 未提及 |
| ACL | **含 `LS`/`RC`** | 未显示 |

**两代驱动解决了同一问题，但实现细节不同** ——
**这正是"同源变体"的另一面：不是复制粘贴，而是随平台演进重构。**

## 7. 已知缺口

- 两代驱动的代码共享度
- 传输时序的具体参数
- 空闲超时的值
- `LS`/`RC` 权限的具体消费者
- 与 spbcx 的关系

## 8. 重写状态

已落地 src/ialpssi_i2c/ialpssi_i2c.c：**I²C 传输（延时定时器保证时序）** + **空闲超时** +
**服务账户 ACL（`LS`/`RC`）** + 两代差异标记；编译检查通过，0 警告。