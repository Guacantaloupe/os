# atapi.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\atapi.sys（"ATAPI IDE Miniport Driver" 10.0.26100.9974）
导入：**只有 ataport.SYS**（一个！）。串表只有版本资源。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **ATAPI IDE Miniport Driver** |
| 导入 | **1 个 DLL：ataport.SYS** |
| 串表 | 只有版本资源 |

## 2. 它是"纯迷你端口"的最纯粹例子

本项目已见多个迷你端口（USBPORT 的 usbuhci/usbohci、StorPort 的各控制器、
NDIS 的 netvsc），但**它们通常还导入 ntoskrnl**（要用 `ExAllocatePool2`、`Ke*` 等）。

**`atapi` 只导入 `ataport`** —— 意味着它把**所有内核服务也经 ataport 转手**，
自己几乎是"一段纯硬件协议代码"。这是**接口边界最彻底的实现**：
`ataport` 定义接口，`atapi` 只填实现，连内存分配都走对方。

## 3. ATAPI 是什么

**ATAPI（ATA Packet Interface）** 是把 **SCSI 命令集**跑在 **ATA/IDE 总线**上的协议。
光盘驱动器、磁带机、早期的 ZIP 驱动器用它。

关键点：**ATA 是寄存器级接口**（命令寄存器、数据端口、状态位），而 **SCSI 是命令块**。
ATAPI 做的是**把 SCSI CDB 打包进 ATA 的"packet"命令**：
- 发 `PACKET` 命令（0xA0）
- 把 12 或 16 字节的 CDB 写进数据寄存器
- 轮询/中断读取结果

**所以 `atapi.sys` 的工作就是"SCSI 命令 ↔ ATA 寄存器"的双向搬运**。

## 4. 判断

**ATAPI 迷你端口（atapi）**：

1. 作为 `ataport` 的迷你端口，实现读/写/执行 SCSI 命令的回调；
2. 把 SCSI CDB 通过 **ATA PACKET 命令**发给设备；
3. 处理 **PIO 与 DMA** 两种传输模式（PIO 是 CPU 搬，DMA 是控制器搬）；
4. 读 ATA 状态寄存器判断完成/错误（`BSY`/`DRQ`/`ERR`）；
5. 处理 **ATAPI 特有的错误**（如"介质未就绪"、"命令中止"）；
6. 不碰任何内核服务（全部经 ataport）。

## 5. 为什么只有一个导入

`ataport`（IDE 端口驱动）向迷你端口提供**一组回调 + 一组服务**：
内存分配、寄存器访问、DMA 建立、超时管理。所以迷你端口**不需要直接调 ntoskrnl**。

**这是"端口/迷你端口"模式的最强形式**：连 `ntoskrnl` 都通过端口驱动获得。
对比 `usbuhci`（仍直接导入 ntoskrnl 若干函数），`atapi` 的边界更彻底。

## 6. 已知缺口

- ATAPI 命令块的具体布局
- PIO/DMA 模式的切换条件
- 状态寄存器轮询的超时
- 错误码到 SCSI 状态的映射
- `ataport` 的回调表内容

## 7. 重写状态

已落地 src/atapi/atapi.c：**ATA 状态/命令/控制寄存器模型** + **PACKET 命令构造（CDB 搬运）** +
**PIO/DMA 模式** + **状态轮询与超时** + **ATAPI 错误到 SCSI 状态映射**；编译检查通过，0 警告。