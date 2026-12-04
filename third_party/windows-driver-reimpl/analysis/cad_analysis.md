# cad.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\cad.sys（111 KB，"Charge Arbiration Driver"——微软自己的串把
Arbitration 拼成了 **Arbiration**）
导入：ntoskrnl / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Charge Arbiration Driver**（**含拼写错误，原样保留**） |
| 导入 | 2 DLL：ntoskrnl + **WDFLDR** |
| 串表 | 见下，**含两条 `C:\Dpp\...` 工厂生产路径** |

## 2. 串表是本次最富信息的一组

| 串 | 含义 |
|---|---|
| `\KernelObjects\CadRequestPowerSourcePredictions` | **内核事件对象**，请求"电源预测" |
| `...\Control\Power\CAD` | 配置键 |
| **`MinimumPredictionConfidenceRequired`** | 预测的**最低置信度**要求 |
| **`ForwardLookingBatteryPredictionDuration`** | **向前看**的电池预测时长 |
| `EvaluateHpmiHintDelay` | HPMI 提示的评估延迟 |
| **`\??\C:\Dpp\Microsoft\UsbNoCurrentDraw.txt`** | **工厂生产（DPP）文件：USB 不取电** |
| **`\??\C:\Dpp\Microsoft\UsbKdMaxCurrent500mA.txt`** | **工厂文件：KD 时限制 USB 取电 500 mA** |
| `UsbKdMaxCurrent900mA.txt` | 同上，900 mA |

## 3. "电源预测"是本驱动最特别的地方

**`CadRequestPowerSourcePredictions` + `MinimumPredictionConfidenceRequired` +
`ForwardLookingBatteryPredictionDuration`** 三个串拼出一件事：

**驱动会向系统请求"未来一段时间电源会怎样"的预测**，并且**要求最低置信度**。

**为什么需要预测**：**瞬时功耗可能超过适配器能力**。
例如：一台用 45 W 适配器的笔记本，**插上一个 65 W 的 GPU 外设**——
**预测**会告诉驱动"接下来 10 秒电池会掉"，于是**提前限制**，而不是等到电压崩了才反应。

**"置信度"要求说明预测本身不确定**：电量模型基于历史放电曲线，
**负载突变时预测会失准**，所以驱动**只在置信度够高时才采信**。

**这是本项目见到的最"前瞻性"的电源管理机制** ——
此前所有驱动都是**反应式**（检测到变化才处理），**`cad` 是预测式**。

## 4. `C:\Dpp\` 是工厂生产路径

**`Dpp`** = **Device Provisioning Package** 或 **Direct Provisioning Path**（OEM 工厂工具用的目录）。

**这两个文件的作用是"出厂时写入的限制"**：
- `UsbNoCurrentDraw.txt` —— **完全禁止 USB 取电**（产线调试用）；
- `UsbKdMaxCurrent500mA.txt` / `900mA.txt` —— **内核调试时限制 USB 取电**。

**为什么需要**：**产线测试夹具的 USB 供电能力有限**，
若设备按正常电流取电，夹具可能过载。**所以允许工厂/调试场景下调限制**。

**这是本项目第一次见到"工厂生产配置文件"** —— 且**用文件存在性作为开关**
（文件在=限制生效），这是**最原始也最可靠**的配置方式（不需要解析格式）。

## 5. 判断

**充电仲裁驱动（cad）**：

1. 作为 **KMDF 驱动**，**仲裁**多个电源来源（适配器 / USB-C / 电池）；
2. 请求并采信**电源预测**（`MinimumPredictionConfidenceRequired` 门槛）；
3. 按预测**提前限制**瞬时功耗，避免电压崩塌；
4. 支持**工厂/调试限制**（`C:\Dpp\` 文件存在即生效）；
5. 用内核事件对象 `CadRequestPowerSourcePredictions` 与消费者通信；
6. 处理 **HPMI**（Hardware Power Management Interface）提示。

## 6. 一个架构观察：从"反应"到"预测"

| 层次 | 例子 |
|---|---|
| **反应式**（检测后处理） | `pdc`、`battc`、`intelppm` |
| **配额式**（预先分配） | `mmcss`（CPU）、`qWave`（带宽） |
| **预测式**（向前看） | **`cad`** |

**`cad` 需要预测，是因为电源是唯一"来不及反应"的资源** ——
电压掉下去就是**立即关机**，没有第二次机会。**CPU 慢了只是变慢，电没了就是没了。**

## 7. 已知缺口

- 预测的来源（哪个组件提供）
- 置信度的计算
- HPMI 的语义
- 仲裁的具体策略
- DPP 文件的其他用途

## 8. 重写状态

已落地 src/cad/cad.c：**多源仲裁** + **预测请求与置信度门槛** + **提前限流** +
**工厂限制（文件存在性开关）** + 内核事件对象；编译检查通过，0 警告。