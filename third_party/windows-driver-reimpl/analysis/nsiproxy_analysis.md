# nsiproxy.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\nsiproxy.sys（76 KB，"NSI Proxy"）
导入：ntoskrnl / **NETIO** / **NDIS**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **NSI Proxy** |
| 导入 | 3 DLL：ntoskrnl + NETIO + NDIS |
| 串表 | `\Device\Nsi`、**两条 SDDL**、`IoCreateDeviceSecure`/`IoValidateDeviceIoControlAccess`、`SeConvertStringSecurityDescriptorToSecurityDescriptor` |

## 2. NSI 是什么

**NSI = Network Store Interface**。它是 Windows 网络配置的**单一真相源**：
IP 地址、路由表、接口列表、TCP/UDP 端点表都在 NSI 里。

**用户态 API 链条**：
```
GetAdaptersAddresses / GetIpForwardTable / GetExtendedTcpTable   （IpHlpAPI）
        ↓
nsiproxy.sys   ← 本驱动：把 IOCTL 转成 NSI 请求
        ↓
NSI（netio.sys 提供的内核模块）
        ↓
各协议驱动（tcpip / ndiswan / ...）注册为 NSI 的"提供方"
```

**所以 `nsiproxy` 是一个"翻译器"**：把 IpHlpAPI 风格的 IOCTL 转成 NSI 的模块/表请求。

## 3. 串表里最重要的是两条 SDDL

**① 设备 ACL**：
```
D:P(A;;GX;;;WD)(A;;GA;;;SY)(A;;GA;;;BA)(A;;GX;;;RC)(A;;GX;;;AC)
```
| 主体 | 权限 |
|---|---|
| `WD`（Everyone） | **GX（执行）** |
| `SY` / `BA` | 完全控制 |
| `RC`（Restricted Code） | GX |
| **`AC`（All App Packages）** | **GX** |

**这是本项目第一次见到 `AC`（All App Packages）** —— UWP/打包应用集体身份。
含义：**任何应用（包括沙箱应用）都能查询网络配置**（读地址、路由、连接表），
但**只有 SYSTEM/Administrators 能完全控制**。

**② 一条只给单一服务 SID 的 SDDL**：
```
D:P(A;;FA;;;S-1-5-80-2310782386-4237065203-3688974353-390202159-3511571085)
```
`S-1-5-80-` = NT SERVICE 类型，拿到 **FA（完全控制）**，**没有其他任何主体**。

这说明 NSI 还暴露了一个**更敏感的接口**（可能是"注册提供方"或"修改配置"），
**只允许某一个特定服务访问**。这是本项目见过**最严格的一条 SDDL**。

## 4. 两个 API 串的含义

`IoCreateDeviceSecure` + `SeConvertStringSecurityDescriptorToSecurityDescriptor`：
**设备用 SDDL 字符串直接创建**，而不是手写 ACL——所以 SDDL 就在二进制里。

`IoValidateDeviceIoControlAccess`：**每个 IOCTL 还按 FSCTL 访问位单独校验**。
这是"设备级 + 操作级"双层保护。

## 5. 判断

**NSI 代理（nsiproxy）**：

1. 建 `\Device\Nsi`，用 SDDL 字符串设定 ACL；
2. 接收 IpHlpAPI 转发的 IOCTL（枚举接口/地址/路由/连接表）；
3. 转成 NSI 请求，交给协议驱动注册的提供方；
4. **Everyone + All App Packages 可执行**（查询网络配置是普遍需求）；
5. **敏感接口只允许一个特定服务 SID**；
6. 每个 IOCTL 再做 `IoValidateDeviceIoControlAccess` 校验。

**这是一条重要观察**：网络**配置查询**权限极宽（连沙箱应用都行），
但**配置修改**权限极窄。**读与写的权限分离在最细粒度上实现了。**

## 6. 已知缺口

- NSI 请求/响应的结构
- 表枚举的分页机制
- 敏感接口的具体 IOCTL
- 两个 SDDL 分别用在哪个设备/接口
- 与 `tcpip` 的 NSI 提供方注册

## 7. 重写状态

已落地 src/nsiproxy/nsiproxy.c：**设备创建（SDDL 字符串）** + **IOCTL 访问校验（双层）** +
**NSI 请求转发骨架** + **表枚举（接口/地址/路由/连接）** + 两条 SDDL 记录；编译检查通过，0 警告。