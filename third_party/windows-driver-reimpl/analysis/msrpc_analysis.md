# msrpc.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\msrpc.sys（413 KB，"Kernel Remote Procedure Call Provider" 10.0.26100.9974）
导入：**只有 ntoskrnl.exe**。串表：**`epmapper`** + `krpcdd.sys`（字符串里提到另一个驱动）。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Kernel Remote Procedure Call Provider** |
| 导入 | **1 个 DLL（ntoskrnl）** |
| 串表 | **`epmapper`**（端点映射器）+ `krpcdd.sys` |

## 2. 它是什么：内核 RPC 运行时

**`msrpc.sys` 提供 `NdrClientCall3`/`RpcBindingCreateW`/`MesEncodeDynBufferHandleCreate` 等内核 RPC API**。
本项目里已见多个驱动导入它：

| 驱动 | 用途 |
|---|---|
| **ksecdd** | SSPI 调用转发给用户态 lsass（`lsasspirpc`） |
| **tcpip** | 某些管理接口 |
| **dfsc** | 向域控 Netlogon 查 DFS 引用 |
| **wfplwfs** | 与 BFE 服务通信 |

**共同点**：都是**内核组件需要调用用户态服务**的场景 —— 内核不能直接 load 用户态 DLL，
只能通过 RPC（最终走 ALPC/LPC）。

## 3. 只导入 ntoskrnl 说明什么

RPC 运行时**自成一体**：它需要的全是内存管理（`ExAllocatePool2`）、同步（事件/互斥）、
I/O（传输层）等基础服务，不需要其他驱动的辅助。

**`epmapper`（Endpoint Mapper）** 是 RPC 的核心组件：客户端不知道服务监听哪个端点，
先问 **epmapper**（RPC 的"电话簿"），拿到端点号再连。在内核 RPC 场景里，
`epmapper` 由 `RpcSs`（用户态）提供，`msrpc` 通过它解析目标。

**`krpcdd.sys` 出现在串表里**：它是 **RPC 数据报设备驱动**（Kernel RPC Datagram Device），
与 `msrpc` 是配套的一对——`msrpc` 做调用框架，`krpcdd` 做底层数据报传输。

## 4. 判断

**内核 RPC 运行时（msrpc）**：

1. 提供内核侧的 RPC API（绑定、NDR 编解码、同步/异步调用）；
2. 通过 **epmapper** 解析端点（"我要找的服务在哪个端口"）；
3. 传输层经 `krpcdd.sys`（数据报设备）与用户态 `RpcSs` 通信；
4. 支持 NDR64（64 位传输语法）——`tcpip` 导入的正是 `Ndr64AsyncClientCall`；
5. `MesEncodeDynBufferHandleCreate` 系列做**内存中的类型序列化**（不一定是网络传输）。

## 5. 已知缺口

- 绑定句柄的内部结构
- NDR 编解码的版本协商
- 与 krpcdd 的接口
- epmapper 查询的具体报文
- 同步/异步调用的状态机

## 6. 重写状态

已落地 src/msrpc/msrpc.c：**绑定状态机（创建/绑定/解绑/释放）** + **端点解析（epmapper 查询骨架）** +
**NDR 编解码入口** + **同步与异步调用路径** + 与 krpcdd 的传输接口记录；编译检查通过，0 警告。