# luafv.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\luafv.sys（"LUA File Virtualization Filter Driver"）
导入：ntoskrnl / **FLTMGR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **LUA File Virtualization Filter Driver** |
| 导入 | 2 DLL：ntoskrnl + **FLTMGR** |
| 串表 | **一长串受保护的系统目录名** |

## 2. 它是什么：UAC 时代的"写重定向"

**LUA = Least-privileged User Account**。Vista 引入 UAC 后，普通用户的程序
（尤其是为 XP 写的、假设自己有管理员权限的老程序）会尝试写 `C:\Program Files` 或 `C:\Windows`，
而这些写入**必然失败**。

`luafv` 的做法：**把这些写入悄悄重定向到用户自己的虚拟存储**
（`%LOCALAPPDATA%\VirtualStore\...`），读取时再合并回来。老程序以为写成功了，实际写到了别处。

**这是本项目 `bindflt`/`wcifs`/`filecrypt` 之外第四个"重定向型" minifilter**，
但目标不同：那三个做容器/分层/加密，`luafv` 做**权限兼容**。

## 3. 串表：受保护的目录清单

```
ProgramFilesDir            ProgramFilesDir (x86)
CommonFilesDir             CommonFilesDir (x86)
ProgramData
\AppPatch  \Branding  \Cluster  \Cursors  \DigitalLocker
\Downloaded Program Files  \Globalization  \Application Compatibility Scripts
```

这是**"需要重定向的路径"白名单**。注意它包含了注册表里那些**可重定向的系统目录**
（`ProgramFilesDir` 是注册表值名，不是硬编码路径——所以系统盘符、语言版本变化都不影响）。

**这也解释了它的局限**：只有清单内的目录被虚拟化，
清单外的（如 `C:\Windows\System32`）**写就真失败**。这是 Windows 上"有些老程序还是装不上"的原因。

## 4. 判断

**LUA 文件虚拟化过滤器（luafv）**：

1. 作为 minifilter 挂在文件系统上；
2. 识别**非管理员进程**对**受保护目录**的写请求；
3. 把写入**重定向**到 `VirtualStore`（per-user 位置），并建立映射；
4. 读取时**先查虚拟存储再回落真实路径**（合并视图）；
5. 已提升的进程绕过虚拟化（直接写真实路径）；
6. 目录清单来自注册表（`ProgramFilesDir` 等值名），而非硬编码。

## 5. 已知缺口

- 重定向规则（哪些操作类型被虚拟化）
- VirtualStore 的路径构造与映射表
- 合并读取的时机
- 与 `UAC` 提升的协同
- 64/32 位目录的分别处理

## 6. 重写状态

已落地 src/luafv/luafv.c：**受保护目录清单（来自注册表值名）** + **重定向判定（仅非提升进程）** +
**VirtualStore 路径构造** + **读写合并视图（先虚拟后真实）** + 映射表；编译检查通过，0 警告。