# lunparser.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\lunparser.sys`（68 KB，**"lun parser"** 10.0.26100.1150）
`.text` 14967 字节。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"lun parser"** |
| INF `Class` | 未定位到 lunparser.inf |
| 串表 | 除版本与 WMI/ETW 外为空 |

## 2. 导入表 → 机制

| 导入 | 使能了什么 |
|---|---|
| **`IoCreateFile`** | **自己按名字打开设备/卷**（不是从 PHY 设备链上被调用） |
| **`IoAllocateIrp`** | 自建 IRP 发往下层，做查询类操作 |
| **`ObReferenceObjectByHandle`** + **`IoFileObjectType`** | 从**句柄**取文件对象，并**校验对象类型确为文件对象**（安全要点） |
| `ObfReferenceObject`/`ObfDereferenceObject` | 对象生命周期 |
| **`MmGetSystemRoutineAddress`** | 动态解析（版本相关入口，暗示要兼容多代 OS） |
| `KeInitializeSpinLock` | LUN 表并发保护 |
| `ExAllocatePool2` | LUN 记录分配 |

## 3. 判断

**LUN 解析器**：把"设备路径 → LUN 编号"的映射算出来。

1. 用 `IoCreateFile` 打开目标设备/卷；
2. 用 `ObReferenceObjectByHandle` + `IoFileObjectType` 把句柄转成文件对象（**显式校验类型**，防止句柄混淆攻击）；
3. `IoAllocateIrp` 下发查询（典型是 `IOCTL_SCSI_GET_ADDRESS` / 存储查询，从返回的 PathId/TargetId/Lun 得到 LUN）；
4. LUN 记录放进自旋锁保护的表；
5. `MmGetSystemRoutineAddress` 用于跨版本兼容的分支选择。

## 4. 已知缺口

- 查询用的具体 IOCTL 与返回结构
- LUN 表的键（设备路径 vs 序号）与容量
- 动态解析的目标函数
- 与挂载管理器/分区管理器的协作
- ETW 事件

## 5. 重写状态

已落地 `src/lunparser/lunparser.c`：打开设备 + 对象类型校验 + 自建 IRP 查询 + 自旋锁 LUN 表骨架；
编译检查通过，0 警告。