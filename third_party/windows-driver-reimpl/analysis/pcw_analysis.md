# pcw.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\pcw.sys（111 KB，"Performance Counters for Windows Driver"）
导入：**只有 ntoskrnl.exe**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Performance Counters for Windows Driver** |
| 导入 | **1 个 DLL（ntoskrnl）** |
| 串表 | `\Device\PcwDrv`、**`PcwObject`**、`...\Control\PCW\Security`、一条**含应用容器 SID 的 SDDL** |

## 2. 那条 SDDL 是本项目最特殊的一条

```
D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GR;;;WD)
(A;;GRGW;;;S-1-15-3-1024-1221526253-3924910130-1751405008-69508222-1499930412-38408379-3528704847-309525946)
```

**最后那个 SID `S-1-15-3-1024-...` 是"应用容器 SID"**
（AppContainer SID，即 UWP/沙箱应用的包 SID）。

**本项目第一次见到 AppContainer SID 出现在驱动的 ACL 里**（此前见过 `AC`＝All App Packages、
`UD`＝User Mode Drivers、`IU`＝Interactive Users）。

**含义**：**PCW 允许沙箱应用（如商店应用）读取性能计数器**，
且授予**读 + 写**（`GRGW`）—— 因为 **PCW 的模型是"提供者注册计数器集，消费者读取"**，
沙箱应用可能既是消费者也是提供者。

**为什么单独列一个 AppContainer SID 而不是用 `AC`**：
`AC` 覆盖**所有**应用包，而这里只给**某一个特定包** ——
这是**精确授权**，说明 PCW 对某个特定系统组件开放了权限。

## 3. `PcwObject` 与 `\Device\PcwDrv`

**`PcwObject`** 是对象管理器里的**对象类型名** ——
说明 PCW **创建自己的内核对象类型**（不只是设备对象）。

**为什么需要自定义对象类型**：性能计数器**提供者**需要在核心里注册，
每个提供者是一个对象，有生命周期与引用计数。

**这是本项目第二个见到的自定义内核对象类型**（第一个是 `acpiex` 的 `\Device\RESOURCE_HUB` 相关机制）。

## 4. PCW 是什么：**新一代性能计数器**

**PCW = Performance Counters for Windows**，Windows 10 起的**现代性能计数器框架**。

**它替代/补充了旧的 `PerfLib`（注册表里的 `Perflib` 键 + 文本计数器）**：

| 框架 | 格式 | 注册方式 |
|---|---|---|
| 旧 `Perflib` | **注册表 + 索引二进制** | INF / `lodctr` |
| **`PCW`** | **`PERF_COUNTERSET` 结构** | **API 调用（`PcwRegister`）** |

**PCW 的关键改进**：
- **提供者在运行时注册**（不必重启 `perfmon`）；
- **强类型**（计数器有类型、单位、描述）；
- **支持实例**（每个磁盘、每个进程各一实例）；
- **内核与用户态统一**（同一个框架）。

## 5. 判断

**性能计数器驱动（pcw）**：

1. 建 `\Device\PcwDrv`，ACL 允许 SYSTEM/管理员/Everyone 读，
   以及**某个特定 AppContainer 包**读写；
2. 创建 **`PcwObject`** 对象类型，为每个计数器提供者建对象；
3. 维护**计数器集定义**（`PERF_COUNTERSET`：计数器 ID、类型、单位）；
4. 支持**实例**（同一计数器多实例，如每块磁盘）；
5. 向 `perfmon`/`typeperf`/ETW 消费者提供**当前值**；
6. 只导 ntoskrnl —— 因为它**只管数据模型与注册**，数据采集靠提供者自己。

## 6. 一个架构观察：性能计数器从"注册表驱动"变成"API 驱动"

**旧模型的痛点**：
- 计数器定义**写在注册表里**（难版本管理）；
- **加一个计数器要改 INF 并重启服务**；
- **类型信息靠约定**（`PERF_*` 常量），容易错。

**PCW 的模型**：
- **提供者用 API 声明计数器**（代码里，可版本化）；
- **类型是编译期常量**（`PcwAddCounter` 带类型）；
- **回归风险低**。

**这是"把配置从数据文件搬到代码里"的又一例** ——
与 `wimmount`（特性开关从注册表搬到 `Rtl*Feature*` API）方向一致。

## 7. 已知缺口

- `PcwObject` 的完整结构
- 计数器集的序列化格式
- 与 ETW 的连接
- 特定 AppContainer SID 是哪个组件
- 实例枚举

## 8. 重写状态

已落地 src/pcw/pcw.c：**计数器集注册（类型/单位/描述）** + **实例管理** +
**自定义对象类型** + **精确 ACL（含 AppContainer SID）** + 查询路径；编译检查通过，0 警告。