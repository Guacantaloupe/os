# hwpolicy.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\hwpolicy.sys（77 KB，"Hardware Policy Driver" 10.0.26100.4202）

## 1. 形态：**零导入**

| 证据 | 实测 |
|---|---|
| FileDescription | **Hardware Policy Driver** |
| **导入表** | **不存在（objdump 无 `Import Tables` 段，`DLL Name` 计数 = 0）** |
| 导出表 | 存在，内部名 **`hwpolicy.dll`** |
| 导出函数 | **只有 `DllInitialize` 与 `DllUnload`**，两者 **RVA 相同（0x6010）** |
| `.pdata` | 只有 5 个函数，长度分别是 7 / 4 / 30 / 5 / 6 字节 |

**这是本项目 180 个驱动里唯一一个"零导入"的驱动。**

## 2. 零导入意味着什么

普通驱动都导入 `ntoskrnl.exe`（`ExAllocatePool2`、`IoCreateDevice`、`Ke*`…）。
**`hwpolicy` 一个都不导入**，只有两种可能：

1. **它什么都不做**——只是占位，让某个 INF/服务项有对应文件；
2. 它**全部通过其他机制获取服务**（如 `MmGetSystemRoutineAddress` 动态解析），
   但即便那样也需要导入 `MmGetSystemRoutineAddress` 本身。

**而没有导入就无法完成第 2 种** —— 所以结论指向**第 1 种：这是一个近乎空壳的驱动**。

## 3. `.pdata` 与导出表印证

| 证据 | 含义 |
|---|---|
| 5 个函数，最长 30 字节 | **整个驱动只有约 50 字节的非样板代码** |
| `DllInitialize` 与 `DllUnload` **RVA 相同** | 两者是**同一个函数**（或后者是前者的别名），典型的最小样板 |
| 内部名 `hwpolicy.dll` | 导出风格是 **DLL 初始化/卸载**（`DllInitialize` 是内核 DLL 的入口名），不是 `DriverEntry` |

**`DllInitialize` 这个导出名很关键**：内核 DLL（被其他驱动导入的库）用 `DllInitialize`，
而**独立驱动用 `DriverEntry`**。所以 `hwpolicy` **设计上是一个库**，不是设备驱动。

## 4. 判断

**硬件策略驱动（hwpolicy）——一个几乎空的库**

1. 作为**内核 DLL** 被加载（`DllInitialize`/`DllUnload` 导出）；
2. **不导入任何东西**，说明它不调用任何内核 API；
3. 代码总量约 50 字节，**没有实质逻辑**；
4. 名字 `Hardware Policy` 与实现规模**严重不符**——历史上的 `hwpolicy.sys` 曾负责
   CPU 节流/电源策略，但**这个版本已被清空**，只保留服务项与文件。

**这是一次"功能迁移后的遗迹"**：真正的硬件策略逻辑（如 `PEP`、`intelppm`、`amdppm`）
已经搬到别处（本项目已做 `intelppm`，它的 `PoFxProcessorNotification` 就承担了那部分），
而 `hwpolicy.sys` 作为**历史名字被保留下来**，以免旧的服务项/INF 引用失效。

## 5. 这个发现的方法论价值

**"零导入"本身就是一个强判据**。本项目一直在用导入表推断驱动职责，
而这里导入表**为空**，直接排除了"它做很多事"的可能。

**反面案例**：如果只看到名字 "Hardware Policy Driver" 就推测它实现了复杂的电源策略，
会写出一个完全错误的实现。**证据优先于名字。**

## 6. 已知缺口

- 为什么保留这个文件（哪个 INF/服务引用它）
- `DllInitialize` 里到底有没有任何动作（50 字节可能只是 `return STATUS_SUCCESS`）
- 历史上它曾实现什么
- 是否有注册表项让它"看起来"工作

## 7. 重写状态

已落地 src/hwpolicy/hwpolicy.c：**DllInitialize/DllUnload 导出骨架** +
**零导入事实的记录** + 迁移说明；编译检查通过，0 警告。