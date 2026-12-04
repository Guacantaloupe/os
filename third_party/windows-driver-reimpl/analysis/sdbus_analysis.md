# sdbus.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\sdbus.sys（347 KB，"SecureDigital Bus Driver"）
导入：ntoskrnl / **HAL**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **SecureDigital Bus Driver** |
| 导入 | 2 DLL：ntoskrnl + **HAL** |
| 串表 | **`\Device\RESOURCE_HUB\`**、`NonremovableDevice`、**`PollTimerInterval`**、**`MemCardInitTimeout`/`IoCardInitTimeout`** |

## 2. 它在 SD 栈的位置：**总线驱动**

上一格 `sdstor` 是**存储类驱动**（只处理存储卡）；`sdbus` 是**总线驱动**：

```
sdstor（存储类驱动，上一格）        ← 只管存储卡
     ↑
sdbus（本驱动：SD 总线）           ← 枚举 ALL 卡类型，建 PDO
     ↑
SD 主机控制器
```

**关键区别**：SD 槽**不只插存储卡**——还能插：
- **SDIO 卡**（Wi-Fi、蓝牙、GPS 模块）；
- **SD 存储卡**（SDSC/SDHC/SDXC）；
- **SD 组合卡**（存储 + IO）。

**`sdbus` 负责枚举所有这些类型并为每张卡建 PDO**，
然后按类型加载不同驱动（存储卡 → `sdstor`，SDIO → 功能驱动）。

## 3. `IoCardInitTimeout` 与 `MemCardInitTimeout` 的区分

**这两个超时分开设置，正是"两类卡"的直接证据**：

| 串 | 卡类型 |
|---|---|
| **`MemCardInitTimeout`** | **存储卡**初始化超时 |
| **`IoCardInitTimeout`** | **IO 卡（SDIO）**初始化超时 |

**为什么必须分开**：SDIO 卡（Wi-Fi 模块）初始化要**加载固件**，可能耗时数百毫秒；
存储卡初始化只需几十毫秒。**用同一个超时要么把 SDIO 卡误判为失败，要么让存储卡故障等太久。**

## 4. `PollTimerInterval` 与 `NonremovableDevice`

**`PollTimerInterval`** —— SD 卡**没有标准的插入检测机制**（不像 USB 有电气检测）。
主机控制器通常有一个"卡检测"引脚（CD），但**有些平台用轮询**。
这个参数就是轮询间隔。

**`NonremovableDevice`** —— 某些设备把 SD 卡**焊在板子上**（eMMC 的 SD 变体、嵌入式存储），
此时不能当可移动设备处理（否则用户会被允许"安全删除"一块系统盘）。

## 5. `RESOURCE_HUB` 第五次出现

链条继续延长：

```
acpiex（156）RESOURCE_HUB + UD 权限
 ├─ msgpioclx（210）GPIO
 ├─ spbcx（211）SPB
 ├─ hidspi（212）SPI 中断/复位
 └─ sdbus（本轮）SD 卡检测引脚（CD）+ 电源控制引脚
```

**SD 卡检测与供电都需要 GPIO** —— 所以总线驱动也必须访问资源中枢。

## 6. 判断

**SD 总线驱动（sdbus）**：

1. 作为 **SD 总线驱动**，枚举槽中所有卡类型并为每张建 **PDO**；
2. 区分**存储卡**与 **SDIO 卡**，按类型加载驱动；
3. **分开的初始化超时**（存储 vs IO）——因为 SDIO 卡要加载固件；
4. **卡检测**：优先用 CD 引脚，必要时**轮询**（`PollTimerInterval`）；
5. 从 **`RESOURCE_HUB`** 取 CD 引脚与电源控制 GPIO；
6. 处理**不可移动设备**（焊死的 SD）；
7. 电源管理（SD 卡的供电与时钟开关）。

## 7. 已知缺口

- 卡类型识别序列
- SDIO 的枚举细节
- 轮询与中断检测的切换
- 电源时序
- 与主机控制器的接口

## 8. 重写状态

已落地 src/sdbus/sdbus.c：**卡类型识别（存储/IO/组合）** + **PDO 创建** + **双超时（存储/IO 分开）** +
**卡检测（CD 引脚 + 轮询回退）** + **不可移动处理** + 电源控制；编译检查通过，0 警告。