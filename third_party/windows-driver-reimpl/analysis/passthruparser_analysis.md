# passthruparser.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\passthruparser.sys`（64 KB，**"Pass thru parser"** 10.0.26100.1150）
`.text` 11191 字节。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Pass thru parser"** |
| INF `Class` | 未在本机定位到 passthruparser.inf |
| 串表 | 除版本与 WMI/ETW 外几乎为空 —— 配置不来自串 |

## 2. 导入表 → 机制

| 导入 | 使能了什么 |
|---|---|
| **`MmBuildMdlForNonPagedPool`** + **`IoAllocateMdl`** | **为调用方的非分页缓冲建 MDL** —— "pass thru"必须把缓冲以 MDL 形式交给下层 |
| **`IoFreeIrp`** | 自建 IRP 下发后释放（配合 `IoAllocateIrp`，在导入表后续项） |
| **`ExAcquirePushLockExclusiveEx`** | 独占推锁：解析上下文有**写者稀有、读者频繁**的特征 |
| `KeInitializeSpinLock` | 短临界区 |
| `ObfDereferenceObject` | 释放下层设备引用 |

## 3. 判断

**透传解析器**：在下层驱动之上做一个"解析但不改变语义"的层——
把上层请求的缓冲用 `IoAllocateMdl` + `MmBuildMdlForNonPagedPool` 描述成 MDL，
再原样下发给下层（典型是 SCSI/存储 pass-through 或 USB 控制传输透传）。
`ExAcquirePushLockExclusiveEx` 独占获取说明它在解析时**会更新共享上下文**（如统计/序列号），
而查询路径应当是共享推锁。

## 4. 已知缺口

- 解析的报文/命令结构（透传的是什么协议）
- 推锁保护的具体上下文结构
- MDL 的生命周期（是否跨请求缓存）
- 与哪个下层驱动协作（磁盘/端口/总线）
- ETW 事件与 WMI 类

## 5. 重写状态

已落地 `src/passthruparser/passthruparser.c`：MDL 构建 + 自建 IRP 下发/释放 + 推锁保护的解析上下文 +
分发骨架；编译检查通过，0 警告。