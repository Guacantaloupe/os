# uiomap.sys 逆向分析记录

目标文件：`C:\Windows\system32\DriverStore\FileRepository\uiomap.inf_amd64_16bca85dc6b65e2c\uiomap.sys`
（68 KB，**"Usermode IO Mapper Driver"** 10.0.26100.9818）`.text` 18871 字节，INF `Class = System`。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Usermode IO Mapper Driver"** |
| INF `Class` | **System** |
| 框架 | KMDF（`WDFLDR`）+ WPP（`WppRecorder.sys`） |
| 串表 | **`D:P(A;;GA;;;HO)`**（仅 Hyper-V Administrators）、`\device\uiomap`、`\dosdevices\uiomap`、`\domain` |

## 2. 导入表 → 机制（决定性）

| 导入 | 使能了什么 |
|---|---|
| **`IoGetIommuInterfaceEx`** | **取 IOMMU 接口** —— 这是整个驱动的核心：把用户态页通过 IOMMU 映射给设备 |
| **`MmProbeAndLockPages` / `MmUnlockPages`** + `IoAllocateMdl`/`IoFreeMdl` | 探测并**锁定用户缓冲**，再建 MDL 交给 IOMMU |
| **`ExAcquirePushLockExclusiveEx` / `ExRelease...`** + `KeEnter/LeaveCriticalRegion` | 映射表用推锁 + 临界区保护 |
| **`ObReferenceObjectByHandle` + `IoFileObjectType`/`ExEventObjectType`** | 句柄转对象并**校验类型**（文件对象与事件对象两类都要验） |
| `IoGetRelatedDeviceObject` | 从句柄找到关联设备对象（映射目标） |
| `NtQuerySystemInformation` | 查询系统信息（进程/页表相关） |
| **Wil 七件套** | 灰度 + 使用量（方法论 20 **第 6 次**命中：acpidev、msisadrv、devmap、ws2ifsl、rdpbus、**uiomap**） |
| `IoWMIRegistrationControl`、`RtlEqualUnicodeString`、`RtlCopyUnicodeString` | 诊断与名字比对（`\domain` 那项应是名字匹配） |

## 3. 判断

**用户态 I/O 映射驱动**：让用户态把一段缓冲**经 IOMMU** 映射给某个设备做 DMA（典型是虚拟化/容器场景下的安全直通）。

1. 从特权调用方（仅 **Hyper-V Administrators**，`GA;;;HO`）接收映射请求；
2. `ObReferenceObjectByHandle` 分别取**文件对象**与**事件对象**，且显式校验类型；
3. `MmProbeAndLockPages` 锁定用户缓冲 → `IoAllocateMdl`；
4. `IoGetIommuInterfaceEx` 拿到 IOMMU 接口，用其 Domain/Map 服务把该 MDL 映射进设备域；
5. 映射表由**推锁 + 临界区**保护；Wil 控制功能开关；WPP 记录每一步（可回放）。

## 4. 已知缺口

- IOMMU 接口函数表的具体调用顺序与 Domain 分配策略
- 映射请求的 IOCTL 结构与参数编码
- `\domain` 字符串的用途（域编号格式化？）
- 事件对象的用途（映射完成通知？）
- Wil feature id、WMI 类、WPP GUID

## 5. 重写状态

已落地 `src/uiomap/uiomap.c`：控制设备 + 观测 SDDL + 句柄→对象（带类型校验）+ `MmProbeAndLockPages`/MDL +
IOMMU 接口查询 + 推锁保护的映射表骨架；编译检查通过，0 警告。**骨架级**。