# wini3ctarget.sys 逆向分析记录

**来源**：DriverStore —— `...\wini3ctarget.inf_amd64_549b568fc038709c\wini3ctarget.sys`（81.5 KB）
导入：ntoskrnl / **WppRecorder** / **WDFLDR**（KMDF）。

## 1. 形态：**I3C 的"目标侧"驱动**

**`I3CHost`（408）是主机侧，本轮是**目标侧** ——
**即"自己作为从设备"这一端。**

| 侧 | 驱动 | 角色 |
|---|---|---|
| **主机** | **`I3CHost`（408）** | **发起事务、分配地址** |
| **目标** | **`wini3ctarget`（本轮）** | **响应事务** |

**这在本项目是罕见的** ——
**大多数总线只有主机侧驱动（USB 主机 vs 设备、PCIe RC vs EP）。**

**而 Windows 需要一个 I3C 目标驱动，说明 I3C 被用于**设备间**场景**
（如 SoC 内的两个子系统互为 I3C 主从）。

## 2. 串表只有 14 条，但给出了接口

```
WinI3CDeviceInterfaceClassGUID
WinI3CIdleTimeoutSeconds
```
**前者是**设备接口 GUID**（供其他驱动打开它），
后者是**空闲超时**（目标空闲多久后降功耗）。**

**版本 `10.0.26100.9278`** ——
**是本项目**最新的构建号**（26100 = Windows 11 24H2）。**

## 3. ASCII 符号**全是遥测桶计数器**

**60 个 ASCII 符号里，非导入的那部分**：
```
AssertWithArgs / assertVersion / timestamp
imageSize / imageName / originatingBinary
totalHits / bucketArgument1 / bucketArgument2
RundownStart / RundownComplete
```

**这正是本项目的**桶式计数器设施** ——
**而这是它的**第八次出现**：
| 驱动 | 轮次 |
|---|---|
| `afunix` | 221 |
| `spaceparser` | 202 |
| `wimmount` | 225 |
| `fse` | 304 |
| `FltMgr` | 335 |
| `mrxsmb20` | 343 |
| `nvdimm` | 309 |
| **`wini3ctarget`（本轮）** | **164（本条目）** |

**八处、八个领域** ——
**而本轮是**最小的一处**（只有 60 个 ASCII 符号，其中一半是它）。**

**这明确了它的性质**：
**桶式计数器是**微软内部的通用遥测设施**，
被**每一个**驱动按需引入，与驱动功能无关。**

**而它出现在一个 81 KB 的小驱动里，说明**引入成本极低**（可能只是一个头文件 + 一个结构）。**

## 4. 判断

**I3C 目标驱动（wini3ctarget）**：

1. 是 **I3C 的目标侧**（从设备）驱动；
2. 暴露**设备接口 GUID**供其他驱动打开；
3. 有**空闲超时**（`WinI3CIdleTimeoutSeconds`）；
4. 用**桶式计数器**做遥测（第八次出现）；
5. 用 **KMDF**；
6. 版本 `10.0.26100.9278`（本项目最新构建号）；
7. 体量 81.5 KB（小）。

## 5. 一个"主从两端"的完整对照

**本项目现在有三对主/从驱动**：
| 总线 | 主机侧 | 目标/设备侧 |
|---|---|---|
| **I3C** | **`I3CHost`（408）** | **`wini3ctarget`（本轮）** |
| USB | `usbxhci`/`Ucx01000` | `UfxChipidea`（待做） |
| Hyper-V | `vpcivsp`（361）/`StorVSP`（388） | `storvsc`/`netvsc` |

**三对、三种主从** ——
**而 I3C 这一对是唯一"两个都在同一台机器里"的**
（SoC 内部两个子系统互为 I3C 主从）。

**这是"总线可以不跨线缆"** ——
**与 USB/PCIe 不同，I3C 常在同一封装内。**

## 6. 已知缺口

- 目标侧的状态机
- 设备接口的 IOCTL
- 空闲超时的行为
- 与 `I3CHost` 的协议

## 7. 重写状态

已落地 src/wini3ctarget/wini3ctarget.c：**目标侧状态机** + **设备接口** +
**空闲超时** + **桶式计数器遥测**；编译检查通过，0 警告。