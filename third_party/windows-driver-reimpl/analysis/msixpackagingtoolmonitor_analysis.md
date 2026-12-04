# MsixPackagingToolMonitor.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\MsixPackagingToolMonitor.sys`（64 KB）`.text` **18096 字节**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| `FileDescription` | **"Msix Packaging Tool Monitoring"** |
| 串表 | **`Instances` / `DefaultInstance` / `Altitude 385410`** → **minifilter** 的 INF 配置；**`\MsixPackagingToolModDrvPort`** → 通信端口；`\Device\MsixPackagingToolMonitor` + `\DosDevices\VE-UM` |

结论：**minifilter**（海拔 385410，位于文件系统栈较高位置），为 MSIX 打包工具做文件监控。

## 2. 导入表 → 机制

| 导入 | 使能了什么 |
|---|---|
| **`CcPurgeCacheSection`** | **主动清文件缓存**——minifilter 修改/重定向文件后必须让缓存失效，否则读到旧内容 |
| **`ZwOpenFile`** | 自己打开文件（绕过过滤栈，直接对底层卷操作） |
| **`PsSetCreateProcessNotifyRoutine`** | 进程创建/退出通知（跟踪打包工具与其子进程） |
| `ExInitializeResourceLite` / `ExReleaseResourceLite` | 读写锁保护的共享状态（打包会话表） |
| `ZwClose`、`ExFreePoolWithTag` | 资源释放 |

## 3. 判断

**MSIX 打包监视器**：
1. 作为 minifilter 挂在文件系统栈（海拔 385410），拦截打包工具涉及的创建/写/重命名；
2. 通过通信端口 `\MsixPackagingToolModDrvPort` 与用户态打包服务交换指令；
3. `PsSetCreateProcessNotifyRoutine` 跟踪进程树，把"哪些进程属于本次打包"记进会话表（`ERESOURCE` 保护）；
4. 必要时用 `CcPurgeCacheSection` 强制丢弃缓存，保证打包看到一致的文件内容；
5. `VE-UM` 这个符号链接名是"Virtualization Engine - User Mode"的缩写，说明它服务于虚拟化/容器化打包场景。

## 4. 已知缺口

- minifilter 回调集（哪几个 altitude 操作被拦截）
- 通信端口消息格式
- 会话表结构与进程归属判定
- `CcPurgeCacheSection` 的触发条件
- `VE-UM` 链接的用途（用户态服务端）

## 5. 重写状态

已落地 `src/msixpackagingtoolmonitor/msixpackagingtoolmonitor.c`：控制设备 + `VE-UM` 符号链接 + 进程通知 +
ERESOURCE 保护的会话表 + 缓存清理路径 + 端口/海拔常量；编译检查通过，0 警告。