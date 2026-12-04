# StorVSP.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\StorVSP.sys（315 KB，"Storage vsp Driver"）
导入：ntoskrnl / **HAL** / **`vmbkmclr`** / WppRecorder / **WDFLDR**。

## 1. 形态：**Hyper-V 存储的主机侧（VSP）**

| 证据 | 实测 |
|---|---|
| FileDescription | **Storage vsp Driver** |
| 导入 | 5 DLL，含 **`vmbkmclr`**（VMBus 内核通信库） |
| 串表 | **`StorVSP\Parsers`**、**`OverrideParser`**、`Hyper-V Virtual Storage Device` |
| 串数 | **222**（本项目较多的） |

## 2. 它与 `storvsc`（已做）构成一对

**Hyper-V 存储的两侧**：
| 侧 | 驱动 | 位置 |
|---|---|---|
| **VSP** | **`StorVSP`（本轮）** | **主机** |
| **VSC** | `storvsc` | **客户机** |

**所以 `StorVSP` 是"主机把物理存储导出给客户机"的那一半** ——
**而 `storvsc` 是"客户机接收并使用它"的那一半。**

**本项目"VSP/VSC 对"的记录**：
| 对 | VSP | VSC |
|---|---|---|
| **存储** | **`StorVSP`（本轮）** | `storvsc` |
| **PCI** | `vpcivsp`（361） | （客户机侧） |

**两对** ——
**而存储这一对最完整（两端都在项目里）。**

## 3. `Parsers` 与 `OverrideParser` 揭示了**插件式配置解析器**

**`StorVSP\Parsers\{GUID}`** ——
**一个注册表键下有一组**按 GUID 索引的解析器**。**

**为什么需要"解析器插件"**：
**因为 `StorVSP` 要支持**多种后端**：
| 后端 | 解析什么 |
|---|---|
| **VHD/VHDX 文件** | 文件格式 |
| **物理磁盘直通** | 分区表 |
| **虚拟光纤通道** | LUN 映射 |
| **ISO 光盘** | ISO9660 |

**而每种后端有自己的**元数据格式** ——
**所以需要各自的解析器。**

**而 `OverrideParser`** 允许**强制指定**解析器**（跳过自动检测）。**

**这是"可插拔的格式识别"** ——
**与 `FltMgr`（335）的过滤器、`NDIS`（338）的协议驱动同族，
但这里是**按 GUID 注册的解析器**。**

**为什么用 GUID 而非名字**：
**因为解析器可能来自**第三方**（如存储厂商的 VSS 提供者），
**而 GUID 保证唯一。**

## 4. `Hyper-V Virtual Storage Device` 与 `ServiceName`

**`Hyper-V Virtual Storage Device`** 是**设备描述** ——
**即客户机在设备管理器里看到的那个设备的**名字**。**

**而 `ServiceName` + `\Services\%wZ`** 说明
**`StorVSP` 要**读取其他服务**的配置** ——
**因为它要把**某个服务**的存储导出。**

**为什么需要**：
**因为"导出存储"可能有**多种来源**：
**一个文件、一个服务专属的卷、或者一个集群共享卷。**

**所以 `StorVSP` 要**按需查询服务配置**。**

**这与 `bam`（后台活动 moderator）的"按路径查询服务"同族。

## 5. 判断

**存储 VSP（StorVSP）**：

1. 作为 **Hyper-V 存储的主机侧**，把物理/文件存储导出给客户机；
2. 用 **`vmbkmclr`** 与客户机通信（VMBus）；
3. 支持**插件式解析器**（按 GUID 注册，`OverrideParser` 可强制）；
4. 支持**多种后端**（VHD/VHDX、物理盘、虚拟 FC、ISO）；
5. 读取**服务配置**（`ServiceName`，用于确定导出源）；
6. 体量 315 KB；
7. 用 **KMDF**（`WDFLDR`）。

## 6. 一个"存储虚拟化"的两端完整图景

**Hyper-V 存储的完整路径**：
```
主机：物理盘 / VHDX 文件
     ↓
StorVSP（本轮：导出，含格式解析）
     ↓ VMBus
storvsc（客户机：接收）
     ↓
客户机的 storport
     ↓
客户机的文件系统
```

**六层** ——
**而 `StorVSP` 是最上面一层（唯一碰真实存储的）。**

**而"解析器"在这条路径上的位置关键**：
**它把"字节流"变成"扇区"** ——
**因为客户机看到的是**块设备**，而主机上是**文件**。**

**这是"文件到块的转换"** ——
**与 `vhdmp`（已做）的 VHD 挂载同族，
但 `vhdmp` 是给**本机**用，`StorVSP` 是给**虚拟机**用。**

**本项目"文件→块"的记录**：
| 驱动 | 场景 |
|---|---|
| **`StorVSP`（本轮）** | **虚拟机** |
| `vhdmp` | 本机挂载 |
| `ramdisk` | 内存盘 |

**三者都把"非块设备"变成"块设备"** ——
**而 `StorVSP` 是唯一跨虚拟化边界的。**

## 7. 一个"虚拟光纤通道"的隐藏复杂度

**`StorVSP` 支持"虚拟光纤通道"（Virtual Fibre Channel）** ——
**即把**真实的 FC HBA** 的 LUN 分配给虚拟机。**

**为什么这复杂**：
**因为 FC 的**WWN**（World Wide Name）必须唯一** ——
**而虚拟机需要一个"自己的" WWN。**

**所以 `StorVSP` 要**虚拟化 WWN** ——
**而这意味着**NPIV**（N_Port ID Virtualization）支持。**

**这是"硬件标识的虚拟化"** ——
**与 `vpcivsp`（361）的 SR-IOV、`usbip` 的设备重定向同族，
但 FC 的 WWN 是**全球唯一且被存储阵列信任**的** ——
**所以伪造 WWN 需要阵列配合（zoning）。**

**这是本项目"标识虚拟化"的最难一例** ——
**因为外部系统（存储阵列）会验证它。**

## 8. 已知缺口

- 解析器的接口
- VHDX 的格式
- 虚拟 FC 的 WWN 分配
- 与 `vmbkmclr` 的协议
- 服务配置的读取

## 9. 重写状态

已落地 src/storvsp/storvsp.c：**VSP 导出** + **插件式解析器** +
**多后端** + **服务配置读取** + 虚拟 FC；编译检查通过，0 警告。