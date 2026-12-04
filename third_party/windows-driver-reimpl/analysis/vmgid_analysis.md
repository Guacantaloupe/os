# vmgid.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\vmgid.sys（57 KB，"Virtual Machine Guest Infrastructure Driver" 10.0.26100.1150）
**`.text` 只有 3447 字节** —— 本项目最小的代码段。无 Group，Start=3（demand）。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Virtual Machine Guest Infrastructure Driver** |
| 导入 | **3 DLL / 9 个函数**（全项目最少） |
| 模式 | **KMDF**（WDFLDR 5 个动态加载） |
| 串表 | **只有 5 条有意义的**（文件里一共才 28 条宽字符串） |

## 2. 九个导入全部列出

```
ntoskrnl.exe (3)  DbgPrintEx, __C_specific_handler, RtlCopyUnicodeString
winhv.sys    (1)  WinHvQueryReferenceCounter
WDFLDR.SYS   (5)  WdfVersionBind, WdfVersionBindClass, WdfVersionUnbind,
                  WdfVersionUnbindClass, WdfLdrQueryInterface
```

**唯一的实质内核调用是 `WinHvQueryReferenceCounter`** —— 向 hypervisor 查询一个引用计数器。
其余 8 个是：KMDF 绑定（5）、诊断（1）、异常处理（1）、字符串复制（1）。

**一个驱动只用 9 个导入、3447 字节代码就能完成工作**，说明它做的事极度聚焦。

## 3. 串表：SDDL 是全部信息量

```
ND:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGWGX;;;LS)
\Device\VmGid
\DosDevices\VmGid
KmdfLibrary
```

**SDDL 逐项拆解**：

| 项 | 含义 |
|---|---|
| `SY` → `GA` | **SYSTEM 完全控制** |
| `BA` → `GRGWGX` | **Administrators 读/写/执行**（不是完全控制） |
| **`LS` → `GRGWGX`** | **LocalService 读/写/执行** |

`LS`（LocalService）出现在设备 ACL 里很说明问题：**普通服务账户需要访问它**，
而且只给了读写执行、没给删除或改权限——这是一个**刻意收窄的 ACL**。

## 4. 判断

**Hyper-V 客户机基础设施驱动（vmgid）**：

1. 建 `\Device\VmGid` 与 DOS 链接；
2. 设备 ACL 允许 **SYSTEM / Administrators / LocalService** 三类主体，后两类只有读写执行；
3. 通过 `WinHvQueryReferenceCounter` 向 hypervisor 查询**引用计数**；
4. 把该值通过 KMDF 接口暴露给上层的 Hyper-V 集成服务——这些服务以 **LocalService** 运行，
   所以 ACL 必须给它权限。

**这是"hypervisor 状态的最小桥"**：不需要 I/O、不需要缓冲、不需要队列，只要一个查询 + 一个设备。

## 5. 已知缺口

- `WinHvQueryReferenceCounter` 的具体语义（哪个对象的引用计数）
- 暴露给用户态的确切接口（KMDF 队列还是 IOCTL）
- 计数值的用途（防止卸载？引用租约？）
- KMDF 对象结构与设备名的对应

## 6. 重写状态

已落地 src/vmgid/vmgid.c：`\Device\VmGid` + DOS 链接 + **SDDL 三类主体的 ACL 记录** +
**引用计数查询路径** + KMDF 注册记录（`wdf.h` 缺失，记 GAP）；编译检查通过，0 警告。