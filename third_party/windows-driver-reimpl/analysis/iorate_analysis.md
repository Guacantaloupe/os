# iorate.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\iorate.sys（86 KB，"I/O rate control Filter"）
导入：**只有 ntoskrnl.exe**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **I/O rate control Filter** |
| 导入 | **1 个 DLL（ntoskrnl）** |
| 串表 | **一串关键进程的完整路径** + `-k dcomlaunch` |

## 2. 串表是本驱动最有价值的部分

```
\system32\smss.exe      \system32\csrss.exe     \system32\wininit.exe
\system32\services.exe  \system32\lsass.exe     \system32\winlogon.exe
\system32\audiodg.exe   \system32\sihost.exe    \system32\dwm.exe
\system32\logonui.exe   \system32\svchost.exe
-k dcomlaunch
```

这是**一份"关键进程白名单"**，而且顺序几乎就是**开机顺序**：
`smss`（会话管理器）→ `csrss`（子系统）→ `wininit` → `services` → `lsass` → `winlogon`。

**`-k dcomlaunch` 是 svchost 的命令行参数**——说明匹配不是只比进程名，还要看**命令行**
（区分 `svchost -k dcomlaunch`（DCOM 服务宿主）与其他 svchost 实例）。

## 3. 它做什么：I/O 限速，但关键进程豁免

Windows 有"I/O 优先级"机制（进程可以声明自己的 I/O 优先级，如低优先级的后台复制）。
**`iorate` 是限速器**：对**低优先级 I/O 做速率限制**，防止一个后台任务
（Windows Update、索引服务、云同步）把磁盘占满，让用户界面卡死。

而**关键进程必须豁免**：`smss`/`csrss`/`lsass` 等若被限速，系统会失去响应甚至无法登录。
**这份白名单就是豁免机制**。

## 4. 为什么只导入 ntoskrnl

它不需要任何下层驱动：它不**转发** I/O，而是**观察与延迟**——
在 I/O 路径上插入延迟（`KeDelayExecutionThread` 或定时器）即可限速，不需要与磁盘驱动交互。

这与本项目的其他过滤器（`bindflt`/`wcifs`/`luafv` 需要 FLTMGR）不同：**它可能挂在文件系统驱动之上
而不使用 minifilter 框架**，或者在 I/O 管理器层面工作（GAP：具体挂载点）。

## 5. 判断

**I/O 速率控制过滤器（iorate）**：

1. 识别**低优先级 I/O**（进程声明的 I/O 优先级）；
2. 对其实施**速率限制**（插入延迟，把带宽压到阈值以下）；
3. **关键进程白名单豁免**：smss/csrss/wininit/services/lsass/winlogon/audiodg/sihost/dwm/logonui/svchost；
4. `svchost -k dcomlaunch` 需要**命令行匹配**（同一 exe 不同实例不同待遇）；
5. 阈值与开关来自注册表（GAP）。

## 6. 已知缺口

- 挂载点（I/O 管理器层？文件系统过滤？）
- 限速算法（令牌桶？延迟注入？）
- 优先级到速率的映射
- 白名单的完整匹配规则（是否含路径规范化）
- 策略的注册表位置

## 7. 重写状态

已落地 src/iorate/iorate.c：**关键进程白名单表（11 项 + 命令行参数）** + **匹配（路径 + 命令行）** +
**低优先级判定** + **令牌桶限速** + 豁免路径；编译检查通过，0 警告。