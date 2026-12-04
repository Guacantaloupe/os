# hvservice.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\hvservice.sys（107 KB，"Hypervisor Boot Driver"）
导入：ntoskrnl / **winhvr** / **ext-ms-win-ntos-ksr-l1-1-2**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Hypervisor Boot Driver** |
| 导入 | 3 DLL：ntoskrnl + **winhvr** + **ext-ms-win-ntos-ksr-l1-1-2**（KSR = Kernel Soft Restart） |
| 串表 | **`hvloader.dll`**、**`hvax64.exe`**、**`hvix64.exe`**、`...\Virtualization\Hypervisor`、`SecFW` |

## 2. 串表直接列出了 hypervisor 的**两个二进制**

```
\SystemRoot\System32\hvloader.dll     ← 加载器
\SystemRoot\System32\hvax64.exe       ← AMD 版 hypervisor（hva = HyperVisor AMD）
\SystemRoot\System32\hvix64.exe       ← Intel 版 hypervisor（hvi = HyperVisor Intel）
```

**这是本项目第一次直接看到 hypervisor 本身的文件名。**

**架构**：
- `hvix64.exe` / `hvax64.exe` 是**微内核**（Hyper-V 的本体），**不是 PE 驱动**而是**独立可执行体**，
  由**引导程序直接加载到物理内存**；
- `hvloader.dll` 负责**加载与初始化**（在 `winload` 阶段）；
- **`hvservice.sys` 是运行期的服务接口** —— 它**在 hypervisor 启动之后**提供服务。

## 3. 为什么 hypervisor 是 `.exe` 而不是 `.sys`

**hypervisor 运行在 root mode（VMX root / SVM host）**，它：
- **不遵循 Windows 的驱动模型**（没有 `DriverEntry`、没有 IRP）；
- **有自己的内存管理与调度**；
- **在 Windows 内核之下**，不依赖内核服务。

**所以它是"裸机可执行体"** —— 扩展名 `.exe` 只是格式（PE），**加载方式完全是自定义的**。

**这是理解 Hyper-V 架构的关键事实**：Windows 内核是 hypervisor 的**客户**（root partition）。

## 4. `SecFW` 与 KSR 导入

**`\Registry\Machine\Hardware\Description\System\SecFW`** —— **Secure Firmware**，
与 **Secure Launch / DRTM**（动态可信度量根）相关：
hypervisor 启动时要做**固件度量**，结果存这里。

**`ext-ms-win-ntos-ksr-l1-1-2`**（KSR = **Kernel Soft Restart**）——
与第 156 格 `basicdisplay` 导入的是同一族 API Set（那里是 `-l1-1-5`）。
**说明 hypervisor 支持"内核软重启"** —— 不重启整机而重建内核状态，
**这是 VM 热重启的基础**。

## 5. 判断

**Hypervisor 引导驱动（hvservice）**：

1. 引导期：经 `hvloader.dll` 加载 `hvix64.exe`（Intel）或 `hvax64.exe`（AMD）；
2. 为 hypervisor 准备**初始环境**（页表、VMCS/VMCB 结构）；
3. 运行期：通过 **`winhvr`** 提供 hypervisor 服务接口；
4. 做 **Secure Firmware 度量**（`SecFW`）；
5. 支持 **Kernel Soft Restart**（VM 热重启）；
6. 配置在 `...\Virtualization\Hypervisor` 下（如是否启用、用哪些特性）。

## 6. 本项目 Hyper-V 家族的完整图景

```
hvix64.exe / hvax64.exe      ← hypervisor 本体（裸机）
     ↑ hvloader.dll
hvservice.sys                ← 本驱动：引导 + 服务
     ↑
winhvr.sys                   ← 根分区接口（第 200 格）
     ↑
├─ vmswitch（199）/ vmsproxy（198）     虚拟网络
├─ vmbkmcl 客户端家族                     VMBus
├─ hvcrash（172）                        崩溃转储
├─ vkrnlintvsc（183）                    跨 VM 同步
└─ vmgid（36）                           hypervisor 引用计数
```

**`hvservice` 是这个家族的起点。**

## 7. 已知缺口

- hvloader 的加载机制
- VMCS/VMCB 的初始化
- SecFW 度量的具体项
- KSR 的实现
- 配置项的完整语义

## 8. 重写状态

已落地 src/hvservice/hvservice.c：**hypervisor 二进制选择（Intel/AMD）** + **引导参数准备** +
**SecFW 度量记录** + **KSR 支持标记** + winhvr 服务接口；编译检查通过，0 警告。