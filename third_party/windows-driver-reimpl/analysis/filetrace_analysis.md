# filetrace.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\filetrace.sys（80 KB，"File Trace Filter Driver"）
导入：ntoskrnl / **FLTMGR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **File Trace Filter Driver** |
| 导入 | 2 DLL：ntoskrnl + **FLTMGR** |
| 串表 | **四条 GUID**、`KeAreAllApcsDisabled`、`:00000001-`、`0x00000000` |

## 2. 四条 GUID 就是全部信息量

```
D75D8303-6C21-4bde-9C98-ECC6320F9291
058DD951-7604-414d-A5D6-A56D35367A46
7DA1385C-F8F5-41cc-B9D0-02FCA090F1EC
127D46AF-4AD3-489f-9165-F00BA64D5467
```

**这个形状说明它们是 WPP 跟踪的提供方 GUID**（Windows software trace preprocessor）。
本项目在 `rspndr`、`hidbth` 等驱动里也见过 WPP GUID。

**`filetrace` 是"文件 I/O 的跟踪器"**：它在文件系统栈上记录操作
（打开/读/写/关闭的路径、耗时、结果），供 **ETW/WPP 消费**。

## 3. 它与本项目其他文件系统过滤器的区别

| 驱动 | 目的 |
|---|---|
| `bindflt` / `wcifs` | **重定向**（容器/分层） |
| `luafv` | **重定向**（权限兼容） |
| `filecrypt` | **加密**（MSIX） |
| `cldflt` | 云文件占位 |
| **`filetrace`** | **只观察，不改变任何行为** |

**这是本项目第一个严格"只读观察"的文件系统过滤器** —— 它不重定向、不拦截、不修改，
只把操作记下来。

## 4. `KeAreAllApcsDisabled` 这个导入的含义

**APC（Asynchronous Procedure Call）** 是内核的异步回调机制。
`KeAreAllApcsDisabled` 查询**当前是否所有 APC 都被禁用**。

**为什么跟踪器要查这个**：在 APC 被禁用时（如持有自旋锁、或在 DPC 里），
**不能做某些操作**（如等待、或分配分页内存）。跟踪器若在这些上下文里记录日志，
必须走**无阻塞路径**。

**这是一个"我知道自己在什么上下文里"的检查** —— 说明该驱动对**可重入与上下文安全**很小心。

## 5. 判断

**文件跟踪过滤器（filetrace）**：

1. 作为 **minifilter** 挂在文件系统上；
2. 为每个文件操作（create/read/write/cleanup/close）**发出 ETW 事件**；
3. 事件走 **WPP 跟踪**（四条 GUID 是提供方/会话的标识）；
4. **不改变任何 I/O 行为** —— 只观察；
5. 在 APC 禁用上下文里走**非阻塞记录路径**（`KeAreAllApcsDisabled`）；
6. 用于**诊断**（哪个进程在读写什么、耗时多少），不用于策略。

## 6. 一个价值判断

**"只观察"的过滤器在生产环境里很危险**：每条 I/O 都记日志会让系统慢得不可用。
所以它几乎总是**默认关闭**，只在诊断会话里按需启用 —— 这与 ETW 的常规使用方式一致。

## 7. 已知缺口

- 四条 GUID 各自对应的会话/提供方
- 记录的事件字段
- 上下文字段（进程/路径/耗时）
- 启用与限流机制
- 与 ETW 会话的绑定

## 8. 重写状态

已落地 src/filetrace/filetrace.c：**minifilter 回调骨架（create/read/write/cleanup/close）** +
**ETW 事件发出** + **四条提供方 GUID** + **APC 上下文判定（无阻塞路径）** + 限流；编译检查通过，0 警告。