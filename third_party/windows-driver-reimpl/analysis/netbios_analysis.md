# netbios.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\netbios.sys（119 KB，"NetBIOS interface driver" 10.0.26100.9974）
.text 28791 字节。服务 Group = **NetBIOSGroup**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **NetBIOS interface driver** |
| 服务 Group | NetBIOSGroup |
| 导入 | **只有 2 个 DLL** —— ntoskrnl(69) + **TDI.SYS(2)** |
| 串表 | `\Device\Netbios`、**`LanaMap`**、`MaxLana`、`IrpStackSize`、`Linkage`、`Parameters` |

## 2. 判断：NetBIOS 到 TDI 的适配层

NetBIOS 是 1980 年代的会话层接口（`NetBIOS 名称` + `Lana 编号` + `NCB` 控制块）。
Windows 上 `netapi32!Netbios()` 调用最终落到本驱动。

**核心难题是 LANA 编号**：NetBIOS 程序用 **LANA（LAN Adapter）编号** 0..N 指代网络适配器，
而现代系统里适配器是动态的（USB 网卡、VPN、容器）。所以需要 **`LanaMap`**：
把**固定的 LANA 编号**映射到**当前的传输绑定**。这就是 `LanaMap` 与 `MaxLana` 两个串的意义。

## 3. 导入表 -> 机制

1. **TDI 两个导入**：`TdiRegisterPnPHandlers`/`TdiDeregisterPnPHandlers`
   → 向 TDI 注册 **PnP 事件处理器**：网卡增减时更新 LanaMap
2. **TDI 请求**：`IoBuildDeviceIoControlRequest`（构造 TDI 请求）、`IoAllocateIrp`/`IofCallDriver`、
   `IoGetRelatedDeviceObject`、`ZwCreateFile`（打开 `\Device\NetbiosSmb` 之类）
3. **地址空间切换**：**`KeStackAttachProcess`**/`KeUnstackDetachProcess`
   → 在**调用方进程上下文**里做 I/O（NetBIOS 的缓冲区是用户态内存）
4. **MDL**：`IoAllocateMdl`/`MmProbeAndLockPages`/`MmMapLockedPagesSpecifyCache`/`MmUnlockPages`/`IoFreeMdl`
   → 锁用户页直接读写，不拷贝
5. **同步**：ERESOURCE（`ExInitializeResourceLite`/`Acquire`/`Release`）、取消自旋锁、事件、定时器/DPC
6. **运行保护**：rundown 四件套（LanaMap 的并发访问）
7. **安全**：`ProbeForRead`/`ProbeForWrite`/`ExGetPreviousMode`/`IoIs32bitProcess`
   （NetBIOS 控制块在 32/64 位下布局不同）
8. **工作项**：`IoAllocateWorkItem`/`IoQueueWorkItem`（异步完成）

## 4. 串表

| 串 | 含义 |
|---|---|
| `\Device\Netbios` | 设备名（用户态 `Netbios()` 打开它） |
| **`LanaMap`** | **LANA 编号 → 传输绑定** 的映射表（注册表 + 内存各一份） |
| `MaxLana` | 最大 LANA 数量 |
| `IrpStackSize` | IRP 栈深度（NetBIOS 转 TDI 要多层，需要更深） |
| `Linkage` | 服务的绑定/绑定值（TDI 服务的标准注册表项） |
| `Parameters` | 参数子键 |

## 5. 判断

**NetBIOS 接口驱动**：

1. 建 `\Device\Netbios`，用户态 `Netbios()` 发 **NCB** 进来；
2. 按 `NCB_LANA_NUM` 查 **LanaMap** 找到对应的 TDI 传输设备；
3. 把 NCB 操作（CALL/LISTEN/SEND/RECEIVE/HANG UP）翻译成 TDI 请求
   （`TdiBuildConnect`/`TdiBuildSend` 等，在 TDI.SYS 里）；
4. `TdiRegisterPnPHandlers` 让网卡变化时能更新 LanaMap；
5. 用户缓冲用 MDL 锁页，在调用方进程上下文里访问；
6. 处理 32/64 位 NCB 布局差异。

## 6. 已知缺口

- LanaMap 的二进制格式与注册表位置
- NCB → TDI 的逐命令映射表
- PnP 事件处理器里的重映射逻辑
- 32/64 位 NCB 转换细节
- 最大 LANA 数的默认值

## 7. 重写状态

已落地 src/netbios/netbios.c：`\Device\Netbios` + **LanaMap（LANA→传输绑定，含 rundown 保护）** +
**NCB 命令分类与 TDI 请求构造骨架** + **PnP 事件处理器注册** + MDL 锁页 + 32/64 位判定 + 工作项异步完成；
编译检查通过，0 警告。