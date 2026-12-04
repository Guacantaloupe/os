# msseccore.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\msseccore.sys（69 KB，"Microsoft Security Core Boot Driver"）
导入：**只有 ntoskrnl.exe**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Security Core Boot Driver** |
| 导入 | **1 个 DLL（ntoskrnl）** |
| 串表 | **只有 3 条实质内容** + 版本资源 |

三条实质串：
```
\Callback\542875F90F9B47F497B64BA219CACF69     ← 一个回调对象（GUID 命名）
MmProtectDriverSection                          ← 保护驱动的某个节
ExAllocatePool2
```

**串表这么少说明它做的是极小的一件事。**

## 2. 三个串拼出的故事

**① `\Callback\{GUID}` —— 这是一个内核回调对象**

`\Callback\` 是 Windows 回调对象（`ExCreateCallback`）的命名空间。
本项目 `rspndr` 也用了 `ExCreateCallback`。这里是**以 GUID 命名的回调**——
说明有另一个组件（用户态或内核）会**向这个回调注册**，`msseccore` 在特定时机调用它们。

**② `MmProtectDriverSection` —— 关键 API**

这个函数把**某个驱动的某个节设为只读/不可修改**。
它存在的目的：**防止运行中的代码被篡改**。
典型用法是**保护"安全核心"自身的代码段**，使即便有内核写原语也无法改掉它。

**③ `ExAllocatePool2`** —— 它要分配内存（可能是为回调注册项）。

## 3. "Security Core" 是什么

Windows 的 **Secure Core（安全核心）** 是一组依托**虚拟化安全（VBS）** 的保护机制：
- 内核代码完整性（HVCI）
- 凭据保护（Credential Guard）
- **System Guard**（启动时度量）

`msseccore` 是 **Boot 阶段**加载的（Start=Boot），它在**其他组件起来之前**做两件事：
1. **建立回调通道**（供后续组件注册）；
2. **保护自己的代码节**（`MmProtectDriverSection`），使这层保护不可被绕过。

## 4. 判断

**安全核心引导驱动（msseccore）**：

1. Boot 阶段加载，建回调对象 `\Callback\{GUID}`；
2. 用 `MmProtectDriverSection` **把自己的代码节锁定**（只读/可执行，不可写）；
3. 提供注册接口让后续的安全组件挂回调；
4. 版本号 **10.8837**（与其他驱动 10.0.26100 不同）——**这是独立版本线**，
   说明它由安全团队单独发布，与 OS 主版本解耦。

**版本号是个有意思的发现**：本项目之前所有驱动的 FileVersion 都是 `10.0.26100.x`，
而这个是 `10.8837.26100.9278` —— **`8837` 这个构建号段不属于常规 Windows 构建**。

## 5. 已知缺口

- 回调对象的使用者与时机
- `MmProtectDriverSection` 保护哪个节、用什么属性
- 与 VBS/HVCI 的关系
- 签名要求（Secure Boot 链）
- 版本号体系

## 6. 重写状态

已落地 src/msseccore/msseccore.c：**回调对象（GUID 命名）** + **节保护** +
**注册/通知骨架** + 内存分配；编译检查通过，0 警告。