# pdc.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\pdc.sys（"Power Dependency Coordinator Driver"）
导入：ntoskrnl / **HAL** / **CEA.sys**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Power Dependency Coordinator Driver** |
| 导入 | 3 DLL：ntoskrnl + HAL + **CEA.sys** |
| 串表 | `\PdcPort`、三层注册表（VetoPolicy/Activators/TaskClients）+ **一个 capability SID** |

## 2. 它解决的核心问题：**谁在阻止睡眠**

Windows 现代待机（Modern Standby，S0ix）要求系统在"看起来开机"时也进入低功耗。
但总有东西在活动（后台任务、下载、通知）。**如果系统立刻睡下去，任务被打断；
如果一直不睡，待机功耗就没了**。

`pdc` 就是仲裁者：**每个"需要跑完的任务"是一个 Activator，它们向 PDC 申请"暂时别睡"**；
PDC 汇总所有请求，决定**能否进入 DRIPS（最深低功耗状态）**。

## 3. 串表的结构

```
\...\Control\Power\PDC\VetoPolicy          ← 否决策略
\...\Control\Power\PDC\VetoPolicy\EA       ← 某一具体策略（EA = ？）
\...\Control\Power\PDC\Activators          ← 已注册的激活器
\...\Control\Power\PDC\TaskClients         ← 任务客户端
\PdcPort                                   ← 用户态通信端口
DefaultTask / DefaultSubtask               ← 默认任务归属
```

**三层结构 = 任务树**：一个 Task 有多个 Subtask，每个 Subtask 由 Activator 驱动。
这是 PDC 的数据模型。

## 4. 三个值得注意的细节

**① `EA:AusterityExperiment` 与 `CEA.sys`**
`CEA`（Connected Energy Advisor）+ "Austerity（紧缩）实验" —— **这是一套 A/B 实验框架**：
微软可以在**部分机器上开启更激进的省电策略**并测量效果。这是现代 Windows 的灰度实验机制。

**② 一个 capability SID**
```
S-1-15-3-1024-1502825166-...-1435953622
```
`S-1-15-3-` 前缀是 **Windows capability**（应用能力），1024 后是哈希化的能力名。
**这是给 UWP/打包应用的一个受控能力** —— 允许特定类型应用通过 `\PdcPort` 注册 Activator
（否则任何应用都能阻止系统睡眠 = 拒绝服务）。

**③ `PDC Suspend/Resume and Network-Refresh Activator`**
说明它自己也是 Activator：**网络刷新**（连接受限/恢复时刷新网络）需要系统保持唤醒。

## 5. 判断

**电源依赖协调器（pdc）**：

1. 建 `\PdcPort`，接收用户态/内核的 Activator 注册；
2. 维护**任务树**（Task → Subtask → Activator）；
3. 汇总所有"暂时别睡"请求，向电源管理器报告**能否进入 DRIPS**；
4. 用 **capability SID** 限制谁能注册 Activator（防拒绝服务）；
5. **否决策略**（`VetoPolicy`）允许策略层面阻止某些激活器生效；
6. 自身实现"网络刷新"激活器；
7. 参与 **Austerity 实验**（灰度省电策略）。

## 6. 已知缺口

- Task/Subtask/Activator 的结构
- 请求汇总算法与超时
- capability SID 对应的具体能力名
- Austerity 实验的开关与度量
- `\PdcPort` 的消息格式

## 7. 重写状态

已落地 src/pdc/pdc.c：**任务树（Task→Subtask→Activator）** + **Activator 注册与请求汇总** +
**能否进入 DRIPS 的判定** + **capability SID 校验** + **否决策略** + **Austerity 实验标记**；
编译检查通过，0 警告。