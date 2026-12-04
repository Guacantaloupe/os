# cldflt.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\cldflt.sys（"Cloud Files Mini Filter Driver"）
服务 Group = **FSFilter HSM**（分层存储管理）。导入 DLL：ntoskrnl / HAL / **FLTMGR** / **cng**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Cloud Files Mini Filter Driver** |
| 服务 Group | **FSFilter HSM** |
| 导入 DLL | 4 个：ntoskrnl + HAL + FLTMGR + **cng** |
| 串表 | **`:{3D0CE612-FDEE-43f7-8ACA-957BEC0CCBA0}.`**、`\$Extend\$Reparse:$R:$INDEX_ALLOCATION`、`:{...}.Bitmap.%d.%c%c`、`\DosDevices\`、`CldFlt` / **`CldFltUpper`**、`CldFlt0.etl` |

## 2. 判断：OneDrive / Cloud Files 的内核引擎

`cldflt` 是 **Cloud Files API** 的内核部分。用户态同步引擎（OneDrive 等）通过它把云端文件
呈现为**占位文件（placeholder）**：文件有元数据与大小，**内容按需下载（hydration）**。

**`{3D0CE612-FDEE-43f7-8ACA-957BEC0CCBA0}`** 就是 **Cloud Files 重解析点（reparse tag）的 GUID** ——
占位文件靠它标记"我是云端占位符，不是普通文件"。这是整个机制的核心标识。

## 3. 串表解读

| 串 | 含义 |
|---|---|
| `:{3D0CE612-...}.` | **每个占位文件旁的元数据流**（命名流，前缀是冒号 + GUID） |
| `:{...}.Bitmap.%d.%c%c` | **位图流**：按块记录哪些区段已下载（hydration bitmap） |
| `\$Extend\$Reparse:$R:$INDEX_ALLOCATION` | **重解析点索引**（NTFS 的 \$Extend 元数据目录） |
| **`CldFltUpper`** | **上层实例名**——说明有 Upper/Lower 两个实例（双重挂载） |
| `CldFlt0.etl` | ETW 跟踪日志文件名 |
| `\DosDevices\` | DOS 设备路径前缀 |

## 4. 机制（从 Group + 导入 + 串推断）

1. **FSFilter HSM 高度**：分层存储管理——文件内容可能在**慢速层**（云端）而不在本地；
2. **占位文件**：用 `{3D0CE612-...}` 重解析点标记；文件大小与元数据本地可见，**数据不在本地**；
3. **水合（hydration）**：应用读取时，若该块未下载，minifilter **拦截读取**、向用户态服务请求数据、
   等待、再放行——表现为"文件打开变慢"；
4. **位图流**（`.Bitmap.%d.%c%c`）记录已下载区段，避免重复下载；
5. **cng**：对元数据/清单做哈希（完整性校验）；
6. **`CldFltUpper`**：双重实例——可能一个处理占位文件本身、一个处理水合后的数据路径；
7. 用 `IoBuildPartialMdl`/`MmMapLockedPagesSpecifyCache` 类操作把下载的数据块映射进用户缓冲。

## 5. 已知缺口

- 重解析点数据结构（占位符的元数据字段）
- 水合请求的协议（用户态 ↔ 内核）
- 位图流的具体布局
- Upper/Lower 双实例的分工
- 何时"脱水"（dehydration）释放本地空间

## 6. 重写状态

已落地 src/cldflt/cldflt.c：minifilter 骨架 + **Cloud Files 重解析点标记** + **占位文件与元数据流** +
**水合位图（按块）** + **水合请求路径（拦截→请求→等待→放行）** + 双实例（Upper/Lower）+ 哈希校验桩；
编译检查通过，0 警告。