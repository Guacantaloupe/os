# hvcrash.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\hvcrash.sys（73 KB，"Hyper-V Crashdump" 10.0.26100.3912）
导入：ntoskrnl / **HAL** / **WDFLDR（KMDF）**。串表：`\Device\HvCrashDump`、`DebugFlags`。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Hyper-V Crashdump** |
| 导入 | 3 DLL：ntoskrnl + HAL + **WDFLDR**（KMDF） |
| 串表 | `\Device\HvCrashDump` + `DebugFlags` |

## 2. 它解决什么：虚拟机里的崩溃转储

上一轮 `dumpata` 解决"物理机崩溃时如何写盘"。**虚拟机里问题不同**：
- 客户机（guest）崩溃时，**磁盘是虚拟的**（VHD/VHDX），背后可能是远程存储；
- 写虚拟磁盘需要完整存储栈（`vhdmp`/`storvsc`/`storport`），而崩溃时这些都不可用；
- 所以**客户机不能可靠地自己写转储**。

**解法：把内存镜像交给 hypervisor**。`hvcrash` 通过 **Hyper-V 的崩溃转储接口**把
客户机内存转储交给宿主处理——宿主有完整的存储栈和真实的磁盘。

这也是为什么它导入 **HAL**：需要访问物理内存与 hypervisor 的 hypercall 接口。

## 3. 判断

**Hyper-V 崩溃转储驱动（hvcrash）**：

1. 建 `\Device\HvCrashDump`，作为转储路径的接收端；
2. 客户机崩溃时，把**物理内存镜像**通过 hypervisor 接口交出去；
3. `DebugFlags` 控制调试行为（哪些区域要包含）；
4. 宿主侧再把镜像落盘（宿主的存储栈完好）。

**与本项目其他"跨边界"驱动的对照**：

| 驱动 | 边界 | 方向 |
|---|---|---|
| `wudfpf` | 内核 ↔ 用户态 | 双向 |
| `ksecdd` | 内核 ↔ lsass | 请求/应答 |
| `msrpc` | 内核 ↔ 用户态 RPC | 请求/应答 |
| **`hvcrash`** | **客户机 ↔ hypervisor** | **单向（交出镜像）** |

## 4. 一个设计洞察

**崩溃转储的本质是"在最坏的条件下保存现场"**，而每层虚拟化都让"最坏条件"更糟：

| 环境 | 可用手段 |
|---|---|
| 物理机 | `dumpata` 直接 PIO 写盘 |
| 虚拟机 | **自己写不了** → 交给 hypervisor |
| 嵌套虚拟化 | 交给上一层 hypervisor |

**`hvcrash` 就是这条降级链上的一环**：当"自己写"不可行时，"交出去"是唯一选择。

## 5. 已知缺口

- hypervisor 接口的具体调用
- 内存区域的选取与顺序
- `DebugFlags` 的位定义
- 与 `crashdmp` 的接口
- 宿主侧落盘的格式

## 6. 重写状态

已落地 src/hvcrash/hvcrash.c：**转储接口设备** + **物理内存区域枚举** + **镜像交出路径** +
`DebugFlags` 策略 + KMDF 注册记录（`wdf.h` 缺失，记 GAP）；编译检查通过，0 警告。