# wudfpf.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\wudfpf.sys（175 KB，"Windows Driver Foundation - User-mode Driver Framework Platform Driver"）
导入：**只有 ntoskrnl.exe**（这是关键判据）。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **WDF - User-mode Driver Framework Platform Driver** |
| 导入 | **1 个 DLL（ntoskrnl）** |
| 串表 | **源码路径 + LPC 端口名 + 生命周期 ID** |

## 2. 它是什么：UMDF 的反射器（Reflector）

UMDF 驱动跑在**用户态**（`WUDFHost.exe`），但设备栈在内核里。
**`wudfpf` 就是两者之间的反射器**：
- 内核侧出现一个"影子设备栈"，PnP 把它当作真正的功能驱动；
- 用户态出现一个"影子文件对象"，驱动对它的 I/O 调用被打包成 **LPC 消息**发给内核侧；
- 内核侧收到后转成真正的 IRP 下发到下层。

**所以它只导入 ntoskrnl**：它与用户态通信靠的是 **LPC（本地过程调用）端口**对象，
而那些是 ntoskrnl 提供的（`NtCreatePort`/`NtRequestWaitReplyPort` 系列），不需要其他驱动。

## 3. 串表：源码路径泄露了架构

```
minkernel\wdf\framework\umdf\common\lpc\lpcmsg.cpp
minkernel\wdf\framework\umdf\common\inc\clientserver\object.hpp
LpcMessage
```

这三条直接给了模块划分：`framework/umdf/common/lpc/`（LPC 消息层）+
`inc/clientserver/`（客户端-服务端共享对象定义）。

**四个端口名**是完整的通信面：
```
IoEventPortName            ← I/O 完成事件
IoCancelPortName           ← 取消
SystemEventPortName        ← 系统事件（PnP/电源）
NonStateChangingEventPortName  ← 不改变状态的事件（如状态查询）
```

**`LifetimeId` + GUID 格式串**：每个 UMDF 实例有生命周期 ID，格式
`%s%08lx-%04x-...`（前缀 + GUID），用于命名端口 —— **前缀就是实例隔离的手段**，
多个 UMDF 宿主进程的端口互不冲突。

## 4. 判断

**UMDF 反射器（wudfpf）**：

1. 为每个 UMDF 驱动实例在内核建**影子设备栈**，让 PnP 正常加载；
2. 用 **LPC 端口**与 `WUDFHost.exe` 通信，端口名由**生命周期 GUID** 唯一化；
3. 把内核侧的 IRP 转成 LPC 消息发给用户态驱动（`LpcMessage`）；
4. 把用户态的"完成"转回 IRP 完成；
5. 四个事件端口分别处理 I/O 完成、取消、系统事件、非状态改变事件；
6. PnP/电源请求走 `SystemEventPortName`，不能与普通 I/O 混在一起——**否则电源转换时会被 I/O 阻塞**。

**这是本项目第一个"只导入 ntoskrnl 却仍是活跃驱动"的例子**：
它没有下层驱动可依赖，因为它的对端是**用户态进程**，不是内核栈。

## 5. 已知缺口

- LPC 消息的结构与协议版本
- 影子设备栈的构造细节
- 四个端口各自的消息类型
- 生命周期 ID 的分配与回收
- 与 `WUDFHost.exe` 的握手

## 6. 重写状态

已落地 src/wudfpf/wudfpf.c：**宿主动器表（按生命周期 GUID 命名）** + **四个端口语义（IO/Cancel/System/NonStateChanging）** +
**LPC 消息分发骨架** + **影子设备栈记录** + **生命周期 ID 生成**；编译检查通过，0 警告。