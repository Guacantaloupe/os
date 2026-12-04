# ksthunk.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ksthunk.sys（"Kernel Streaming WOW Thunk Service" 10.0.26100.9818）
导入：ntoskrnl / **ks.sys**。串表几乎为空，但有一条 **GUID**：
`{146F1A80-4791-11D0-A5D6-28DB04C10000}`。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Kernel Streaming WOW Thunk Service** |
| 导入 | 2 DLL：ntoskrnl + **ks.sys**（Kernel Streaming 核心） |
| 串表 | 一条 GUID + 版本资源 |

## 2. "WOW Thunk" 是什么意思

**WOW = Windows on Windows**（32 位程序跑在 64 位系统上）。
**Thunk = 参数转换层**。

问题：`ks.sys`（内核流）的 IOCTL 里带**指针**。一个 **32 位**用户态程序看到的指针是 32 位的，
而 64 位驱动的结构里指针字段是 64 位——**直接把 32 位指针塞进 64 位结构会读错地址**。

`ksthunk` 的职责：**在 32 位调用方与 64 位 ks.sys 之间转换 IOCTL 结构**——
把 32 位结构展开成 64 位（补零/重排），调用 ks.sys，再把结果压回 32 位。

**这与本项目已见的 `IoIs32bitProcess` 是同一类问题的不同解法**：
- `tdi`/`afd` 用 `IoIs32bitProcess` **在同一个结构里分支处理**；
- `ksthunk` 用**独立的过滤驱动**处理，好处是 `ks.sys` 完全不需要关心 32 位。

## 3. 那条 GUID

`{146F1A80-4791-11D0-A5D6-28DB04C10000}` —— 这是 **KSCATEGORY 类 GUID 族**的形态
（`146F1A80-4791-11D0` 是 KS 分类的基础前缀，1990 年代 DirectShow 时期分配）。
KS 设备通过 **KSCATEGORY** GUID 声明自己属于哪一类（音频、视频捕获、调谐器…），
`ksthunk` 按分类决定是否需要转换。

## 4. 判断

**KS 的 32→64 位 thunk（ksthunk）**：

1. 作为**上层过滤驱动**挂在 KS 设备之上；
2. 检测调用方是否 **32 位**（`IoIs32bitProcess`）；
3. 若为 32 位，把 IOCTL 的**输入结构从 32 位展开成 64 位**（指针字段补零、对齐修正）；
4. 调用下层 `ks.sys`；
5. 把**输出结构压缩回 32 位**；
6. 按 **KSCATEGORY GUID** 区分设备类别（不同类别的 IOCTL 结构不同）。

## 5. 一个设计洞察

**为什么用独立驱动而不是在 ks.sys 里分支？**

因为 KS 的 IOCTL 结构非常多（`KSSTREAM_POINTER`、`KSPROPERTY_*` 等几十种），
如果每处都写 `if (IoIs32bitProcess)` 会污染核心代码。**独立 thunk 层让 ks.sys 保持纯净**——
代价是多一次设备栈跳转。

这与 `wudfpf`（UMDF 反射器）是同一类思维：**把"跨界适配"集中到一个独立层**。

## 6. 已知缺口

- 具体哪些 KS IOCTL 需要 thunk
- 32→64 结构展开的字段级规则
- KSCATEGORY GUID 到结构的映射表
- 是否也处理 64 位调用方访问 32 位驱动（几乎不会发生）

## 7. 重写状态

已落地 src/ksthunk/ksthunk.c：**32 位调用方检测** + **IOCTL 结构双向转换骨架（展开/压缩）** +
**KSCATEGORY GUID 表** + 设备附加；编译检查通过，0 警告。