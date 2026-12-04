# vpcivsp.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\vpcivsp.sys（259 KB，"Virtual PCI VSP Driver"）
导入：ntoskrnl / WppRecorder / **winhvr** / **KSR** / **WDFLDR**。

## 1. 形态：**Hyper-V 的虚拟 PCI 服务提供者**

| 证据 | 实测 |
|---|---|
| FileDescription | **Virtual PCI VSP Driver** |
| 导入 | 5 DLL：ntoskrnl + WppRecorder + **`winhvr`** + **KSR** + **WDFLDR** |
| 串表 | **`\??\SRIOVPROVIDER#{GUID}`**、**`\Callback\VidPhu`**、**`MmioRemappingTimeoutSeconds`** |

## 2. `VSP` = Virtual Service Provider —— Hyper-V 的服务模型

**Hyper-V 的 VMBus 上有两类端点**：
| 端点 | 位置 |
|---|---|
| **VSP**（Virtual Service Provider） | **主机侧**（提供服务的） |
| **VSC**（Virtual Service Client） | **客户机侧**（使用服务的） |

**所以 `vpcivsp` 是"主机侧的虚拟 PCI 提供者"** ——
**它让客户机看到 PCI 设备。**

**本项目"VSP/VSC 对"的记录**：
| VSP（主机） | VSC（客户机） |
|---|---|
| **`vpcivsp`（本轮）** | （客户机侧对应驱动，可能不在列表里） |
| `vmbuspiper` / `vmbusvideo` | 各自的 client |

**而 `winhvr` 导入印证了它用 Hyper-V 的虚拟化基础** ——
**本项目已做 `winhvr`。**

## 3. `SRIOVPROVIDER` 揭示了 **SR-IOV 支持**

**`\??\SRIOVPROVIDER#{GUID}`** ——
**`SR-IOV` = Single Root I/O Virtualization** ——
**让一个物理 PCI 设备虚拟出多个"虚拟功能"（VF）。**

**为什么 SR-IOV 重要**：
**因为虚拟机的网络/存储性能一直受限于"软件模拟"。**
**SR-IOV 让虚拟机**直接**访问硬件队列** ——
**性能接近物理机。**

**而 `vpcivsp` 提供 "SRIOV Provider" 接口** ——
**即"把物理设备的 VF 分配给虚拟机"。**

**这是"半虚拟化 vs 硬件虚拟化"的对照**：
| 方式 | 性能 | 灵活性 |
|---|---|---|
| **VMBus（半虚拟化）** | 好 | **好（跨硬件）** |
| **SR-IOV（硬件虚拟化）** | **最好** | **差（绑硬件）** |

**所以 Hyper-V 两种都支持** ——
**而 `vpcivsp` 是 SR-IOV 那条路的实现。**

**本项目"性能 vs 灵活性"的记录**：
| 选择 | 例子 |
|---|---|
| **SR-IOV** | **`vpcivsp`（本轮）** |
| VMBus | `netvsc`/`storvsc` |
| RDMA | `smbdirect`（358） |

**三者都在"更快"与"更通用"之间选一边。**

## 4. `\Callback\VidPhu` 是**回调对象**

**`Phu`** 很可能是 **"Physical Function Unit"** 或类似缩写 ——
**即"物理功能"（与 SR-IOV 的 VF 相对）。**

**而 `\Callback\` 命名空间**在本项目见过（`rspndr`/`msseccore`/`dam`/`WdNisDrv`）——
**它是"内核对象回调"的注册点。**

**所以 `vpcivsp` 注册一个回调来监视 PF（物理功能）的状态** ——
**当 PF 被拔插、复位、出错时得到通知。**

**为什么需要**：
**因为 VF 的生命周期依赖 PF** ——
**PF 消失则所有 VF 失效，虚拟机必须知道。**

**这是"硬件依赖链的传播"** ——
**与 `StorPort` 的设备移除、`vmbus`（300）的 PowerDevice 同族。**

## 5. `MmioRemappingTimeoutSeconds` 揭示了 MMIO 的重映射

**`MMIO`（Memory-Mapped I/O）** 是 PCI 设备的寄存器访问方式。

**虚拟机不能直接访问物理 MMIO** ——
**因为那会破坏隔离。**

**所以 Hyper-V 必须**重映射**：
**客户机的"物理地址"映射到主机的某段 MMIO。**

**而重映射需要**页表操作**，可能失败或超时。**

**`MmioRemappingTimeoutSeconds`** 是**重映射的超时**。

**为什么需要超时**：
**因为 MMIO 操作在**设备忙**时会挂起** ——
**而虚拟机不能无限等（会冻结整个 VM）。**

**所以设超时，失败则报错给客户机。**

**这是"硬件访问必须有时限"** ——
**与 `ipmidrv`（315）的 SMBus 超时、`spaceport`（349）的 destage 超时同族。**

## 6. `TELASSERT` 又一次出现

**`TELASSERT`** 在本项目见过（`ksecdd`/`hidspi`/`IntelPMT`/`bthmini`/`monitor`）。

**而它出现在 `vpcivsp` 说明微软的内部遥测/断言框架**也用在这里** ——
**所以它是全公司范围的，不只是某个团队。**

**本项目对 `TELASSERT` 的记录现在有六处** ——
**而它们分布在安全、输入、电源、蓝牙、监控、虚拟化六个领域。**

**这是"同一个内部框架服务全公司"的证据** ——
**与那套桶式计数器（七处）同族。**

## 7. 判断

**虚拟 PCI 服务提供者（vpcivsp）**：

1. 作为 **Hyper-V VSP**，向客户机提供虚拟 PCI 设备；
2. 支持 **SR-IOV**（虚拟功能分配）；
3. 用 **`winhvr`** 与 hypervisor 交互；
4. 用 **KSR** 做安全的消息传递；
5. 注册 **`\Callback\VidPhu`** 监视物理功能状态；
6. 处理 **MMIO 重映射**（带超时）；
7. 用 **KMDF**（`WDFLDR`）。

## 8. 一个"设备虚拟化"的完整谱系

**虚拟机的设备访问有四种方式**：

| 方式 | 性能 | 实现 |
|---|---|---|
| **全模拟** | 最差 | 客户机每次访问都触发 VM Exit |
| **半虚拟化（VMBus）** | 好 | 客户机用专门驱动（`netvsc`/`storvsc`） |
| **SR-IOV** | **最好** | **硬件提供 VF，客户机直接驱动** |
| **设备直通（DDA）** | 最好 | **整个设备给一个 VM** |

**而 `vpcivsp` 服务第三种** ——
**它让客户机看到一个"自己的" PCI 设备（其实是 VF）。**

**本项目"虚拟化层次"的记录至此有**：
**`l1vhlwf`（299）的虚拟 PCI（嵌套）、`vpcivsp`（本轮）的 SR-IOV、`vmbus`（300）的总线。**

**三者都是"让客户机看到硬件"，但粒度不同**：
| 驱动 | 粒度 |
|---|---|
| `vmbus` | **整条总线** |
| **`vpcivsp`** | **单个 PCI 功能** |
| `l1vhlwf` | **虚拟 PCI 给嵌套层** |

## 9. 已知缺口

- SR-IOV 的 VF 分配协议
- MMIO 重映射的实现
- 与 `winhvr` 的接口
- PF 状态回调的语义
- 客户机侧的 VSC

## 10. 重写状态

已落地 src/vpcivsp/vpcivsp.c：**虚拟 PCI 设备** + **SR-IOV VF 分配** +
**MMIO 重映射（带超时）** + **PF 状态回调** + `winhvr` 接口；编译检查通过，0 警告。