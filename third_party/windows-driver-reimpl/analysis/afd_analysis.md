# afd.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\afd.sys（"Ancillary Function Driver for WinSock"）
服务 Group = **PNP_TDI**。导入 DLL：ntoskrnl / NDIS / **TDI.SYS** / NETIO / **msrpc**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Ancillary Function Driver for WinSock** |
| 服务 Group | PNP_TDI |
| 导入 DLL | 5 个：ntoskrnl / NDIS / **TDI.SYS** / NETIO / **msrpc** |
| 串表 | **每个传输层一个设备名**（见下） |

## 2. 它是什么：Winsock 与 TDI 之间的唯一桥

Windows 的 socket API 在用户态是 `ws2_32.dll`，它发 **AFD IOCTL** 到本驱动；
本驱动再把请求转成 **TDI**（Transport Driver Interface）请求发给具体传输层。
**所有 socket 操作都要经过 afd.sys** —— 它是用户态网络 I/O 的入口点。

## 3. 串表：它代理的传输层

```
\Device\Tcp        \Device\Tcp6
\Device\Udp        \Device\Udp6
\Device\RawIp      \Device\RawIp6
\Device\BTHMS_RFCOMM    ← 蓝牙 RFCOMM
\Device\IrDA            ← 红外
\Device\Pgm             ← 务实组播（Pragmatic General Multicast）
Microsoft Winsock BSP
```

这份清单很说明问题：**TCP/UDP/RawIP 各有 IPv4 与 IPv6 两个设备**（所以是 6 个），
加上蓝牙、红外、PGM —— **afd 不关心下层是什么协议**，它只按设备名转发。

## 4. 调优参数

```
DefaultReceiveWindow   DefaultSendWindow   DynamicSendBufferDisable
TcpReceiveWindowMax    HugeBufferSize
```

`HugeBufferSize` 值得注意：为超大缓冲预留的路径（大带宽长肥管道需要）。

## 5. 其它导入推断

- **TDI.SYS**：`TdiBuildInternalDeviceControlIrp` 等——构造 TDI 请求
- **NETIO**：WFP 相关（socket 要过防火墙）
- **msrpc**：某些 Winsock 扩展/名字解析走 RPC
- **NDIS**：NBL 级别操作（零拷贝路径）
- **ntoskrnl**：I/O 与同步

## 6. 判断

**WinSock 辅助功能驱动（afd）**：

1. 建 `\Device\Afd`，用户态 socket 通过 IOCTL 进来；
2. 按地址族/协议类型选目标传输设备（`\Device\Tcp`/`Tcp6`/`Udp`/…）；
3. 用 TDI 构造请求，转发给传输层；
4. 管理 socket 状态：非阻塞、事件选择（select/WSAEventSelect 的内核侧）、
   重叠 I/O 完成端口关联；
5. socket 创建要过 WFP（NETIO）；
6. 提供缓冲调优（收发窗口、超大缓冲）。

## 7. 已知缺口

- AFD IOCTL 集合（每个 socket 操作对应一个）
- select/事件通知的内核实现
- 完成端口关联机制
- TDI 请求的构造细节
- 缓冲参数到实际窗口的换算

## 8. 重写状态

已落地 src/afd/afd.c：**传输设备表（8 个设备名）** + **按地址族选传输** + TDI 请求构造骨架 +
**socket 状态机（非阻塞/事件通知）** + **完成端口关联** + 缓冲参数 + WFP 检查点；
编译检查通过，0 警告。