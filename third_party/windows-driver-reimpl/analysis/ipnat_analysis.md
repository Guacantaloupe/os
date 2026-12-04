# IPNAT.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\IPNAT.sys（256 KB，"IP Network Address Translator"）
导入：ntoskrnl / **WMILIB** / **cng** / **NETIO** / **NDIS** / **fwpkclnt**。

## 1. 形态：**与 `winnat`（368）是两代 NAT**

| 项 | **`IPNAT`（本轮）** | `winnat`（368） |
|---|---|---|
| FileDescription | **IP Network Address Translator** | Windows NAT Driver |
| 年代 | **Windows 2000/XP** | Windows 8+ |
| 体量 | 256 KB | **333 KB** |
| 串数 | 46 | （更多） |
| 导入 | WMILIB+cng+NETIO+NDIS+**fwpkclnt** | NETIO+NDIS+cng+ksecdd+fwpkclnt |

**所以本项目现在有**两代 NAT** ——
**而 `IPNAT` 是那个老的（来自 IP 过滤驱动时代）。**

**两者的分工**：
| 场景 | 用哪个 |
|---|---|
| **ICS（Internet 连接共享）** | 可能仍用 `IPNAT` |
| **Hyper-V/容器** | `winnat`（368） |

**而 `winnat` 是"重新设计"**（支持容器与虚拟化），
**`IPNAT` 是"老的家庭路由器式 NAT"。**

## 2. **`D:P(A;;GA;;;SY)` 是本项目最严格的 ACL**

**这条 SDDL 的含义**：
| 段 | 含义 |
|---|---|
| `D:` | **DACL** |
| `P` | **protected**（不继承父目录） |
| `A;;GA;;;SY` | **允许 SYSTEM 完全访问** |

**而**没有其他任何条目** ——
**即"只有 SYSTEM 能用这个设备"。**

**对比 `winnat`（368）的 SDDL**：
```
D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GR;;;WD)
```
**SYSTEM 完全、管理员读写执行、所有人读。**

**所以 `IPNAT` 比 `winnat` **严格得多** ——
**而这是**反直觉的**（老组件通常更宽松）。**

**为什么**：
**因为 `IPNAT` 的设备只有一个合法使用者 ——
**ICS 服务（以 SYSTEM 运行）。**

**所以"不需要给别人权限"** ——
**而 `winnat` 要给管理员和普通用户（因为要用 `netsh` 配置）。**

**这是"权限由使用模式决定"** ——
**而与"新旧"无关。**

**本项目"ACL 谱系"的最严格端**：
| 驱动 | 最宽权限 |
|---|---|
| **`IPNAT`（本轮）** | **SY only** |
| `RDPDR`（305）/`EhStorTcgDrv`（319） | SY only |
| `winnat`（368） | 管理员 + 所有人读 |
| `wdmaud`/音频 | 所有人 |

**所以"SY only"是一个小组，而非只有本轮** ——
**而它们的共同点是"单一内部使用者"。**

## 3. `IoValidateDeviceIoControlAccess` 是**纵深防御**

**这个 API 检查"调用者是否有权对设备发 IOCTL"** ——
**而它有 SDDL 之外**再加一层**。**

**为什么需要**：
**因为设备的**句柄**可以被子进程继承** ——
**而如果父进程有权限、子进程没有，
仅靠 SDDL 检查**打开时**的权限是不够的。**

**所以 `IoValidateDeviceIoControlAccess` 在**每次 IOCTL** 时再检查。**

**这是"每个操作都检查权限"** ——
**与 `winnat`（368）的序列号验证、`appid`（360）的每入口检查同族。**

**而 `SeConvertStringSecurityDescriptorToSecurityDescriptor`** 
**说明 SDDL 是**字符串**（便于审计），运行时转成二进制 SD。**

**这是"人类可读的安全策略"** ——
**与注册表里的明文 SDDL、`inf` 文件里的 ACL 同族。**

## 4. `NoDisplayClass` / `NoUseClass` 是 **WMI 限定符**

**这两个是 **WMI 的 MOF 限定符**（qualifier）**：
| 限定符 | 作用 |
|---|---|
| **`NoDisplayClass`** | **不在 WMI 工具里显示这个类** |
| **`NoUseClass`** | **不允许客户端使用这个类** |

**为什么需要**：
**因为 MOF 里定义了**辅助类**（如 `Properties`）——
**它们是**实现细节**，不该暴露给 WMI 客户端。**

**所以用限定符**藏起来**。**

**而 `Properties` / `Security` / `DeviceType` 是那些辅助类的属性名。**

**这是本项目"元数据的元数据"的又一例** ——
**WMI 类可以标记自己不可见。**

**对比**：
| 机制 | 标记什么 |
|---|---|
| **`NoDisplayClass`（本轮）** | **WMI 类不可见** |
| `$OBSOLETE`（379） | 文件系统属性已退休 |
| `OverrideParser`（388） | 解析器被强制 |

**三者都是"用元数据控制元数据的行为"。**

## 5. 判断

**IP NAT（IPNAT）**：

1. 实现**网络地址转换**（Windows 2000/XP 时代的设计）；
2. 用 **`fwpkclnt`** 与防火墙协作；
3. 用 **`cng`** 做（可能）随机端口分配；
4. 设备 ACL **只允许 SYSTEM**（最严格）；
5. 每个 IOCTL 再验证访问（`IoValidateDeviceIoControlAccess`）；
6. 通过 **WMI** 暴露配置，但辅助类被 `NoDisplayClass` 隐藏；
7. 体量 256 KB。

## 6. 一个"两代 NAT"的技术对比

**两者的根本差别**：
| 方面 | `IPNAT`（老） | `winnat`（新） |
|---|---|---|
| **拓扑** | **单外部接口**（拨号/DSL） | **多接口 + 故障转移** |
| **端口分配** | 简单 | **按块分配**（`PortChunkSize`） |
| **卸载感知** | **无** | **RSC/URO aware** |
| **MSS 钳制** | 可能无 | **有** |
| **序列号加固** | 无 | **有** |
| **容器支持** | 无 | **有** |

**所以 `winnat` 是"全面重写"** ——
**而 `IPNAT` 是"够用就好"。**

**而两者的 ACL 差异（SY only vs 管理员可配）**
**正说明**：
**`IPNAT` 没有"用户配置"的概念（只由 ICS 服务用），
而 `winnat` 有（`netsh` 命令行）。**

**这是"功能范围决定攻击面"** ——
**而 `IPNAT` 因为功能少所以更安全。**

**本项目"少功能=更安全"的记录**：
| 驱动 | 约束 |
|---|---|
| **`IPNAT`（本轮）** | **只给 SYSTEM** |
| `sbp2port` | 被放弃（DMA 攻击） |
| `rdyboost`（351） | 只读缓存（无一致性风险） |

## 7. 一个"NAT 的三种位置"的完整图景

**本项目的 NAT 有三个层次**：
| 驱动 | 位置 | 用途 |
|---|---|---|
| **`IPNAT`（本轮）** | **ICS 服务** | **家庭/小型办公** |
| `winnat`（368） | **主机 NAT** | **容器/WSL** |
| `vfpext`（380） | **交换机级** | **Azure 租户隔离** |

**三者都做地址转换，但位置完全不同** ——
**而"位置"决定了**谁能配、谁能用、谁能看**。**

**而 `IPNAT` 在最外面（用户场景），
`winnat` 在中间（开发场景），
`vfpext` 在最里面（云场景）。**

**这是本项目"同一功能不同位置"的最清晰三例** ——
**而位置又决定了 ACL（SY only → 管理员 → 平台）。**

## 8. 已知缺口

- NAT 表的实现
- 端口分配的算法
- ALG 的支持
- WMI 类的定义
- 与 ICS 服务的协议

## 9. 重写状态

已落地 src/ipnat/ipnat.c：**地址转换** + **严格 ACL** + **IOCTL 再验证** +
**WMI（含隐藏类）** + 防火墙协作；编译检查通过，0 警告。