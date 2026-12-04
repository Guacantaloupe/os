# raspppoe.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\raspppoe.sys（"RAS PPPoE mini-port/call-manager driver"）
导入：ntoskrnl / **NDIS** / NETIO。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **RAS PPPoE mini-port/call-manager driver** |
| 导入 | 3 DLL：ntoskrnl + **NDIS** + NETIO |
| 串表 | 一串**超时与窗口参数** + `fAcceptAnyService` |

## 2. 它是什么：PPPoE 的 WAN 迷你端口 + 呼叫管理器

**PPPoE（PPP over Ethernet）** 是宽带拨号（DSL、部分光纤）的标准：
把 PPP 帧封装在以太网帧里，先做**发现阶段**（PADI/PADO/PADR/PADS 四步）找到接入集中器，
再做**会话阶段**跑 PPP（LCP/CHAP/IPCP）。

`FileDescription` 里 "mini-port/call-manager" 两个词很精确：
- **迷你端口**：它是 NDIS WAN 的迷你端口，向 NDIS 暴露一条 WAN 链路；
- **呼叫管理器**：它实现 PPPoE 的**发现与呼叫建立**（与 `ndiswan` 的 CM/Cl 角色互补——
  `ndiswan` 做 PPP 帧，`raspppoe` 做 PPPoE 封装与发现）。

## 3. 串表：全是要么超时、要么窗口

| 串 | 含义 |
|---|---|
| **`SendTimeout`** / **`RecvTimeout`** | 发送/接收超时——PPPoE 发现阶段**必须重传**（PADI 可能丢），没有超时就会卡死 |
| **`MaxTimeouts`** | 最大重传次数（放弃阈值） |
| `SendWindowSize` | 发送窗口（未完成请求的上限） |
| **`fAcceptAnyService`** | **接受任何服务名**：PPPoE 发现时请求特定"服务名"，多数 ISP 用空服务名；此项放宽匹配以兼容非标准实现 |

`fAcceptAnyService` 的名字带 **`f` 前缀（匈牙利命名"flag"）** —— 这是很老的代码风格痕迹，
说明该驱动从 NT4/2000 时代延续至今。

## 4. 判断

**PPPoE WAN 迷你端口（raspppoe）**：

1. 作为 NDIS WAN 迷你端口，向上暴露一条链路给 `ndiswan`；
2. **发现阶段**：发 PADI（广播）→ 收 PADO（多个集中器可能应答）→ 发 PADR（选定）→ 收 PADS（得到会话 ID）；
3. **重传**由 `SendTimeout`/`MaxTimeouts` 控制；
4. **会话阶段**：把 PPP 帧加 PPPoE 头（6 字节）与以太网头（14 字节）后发出；
5. `fAcceptAnyService` 放宽服务名匹配；
6. `SendWindowSize` 限制在途请求数（防拥塞）。

## 5. 已知缺口

- PPPoE 报文结构（PADI/PADO/PADR/PADS 的 tag 布局）
- 会话 ID 的分配与校验
- MTU/MRU 协商（PPPoE 有 8 字节开销，MTU 通常 1492）
- 与 ndiswan 的接口
- 重传的退避策略

## 6. 重写状态

已落地 src/raspppoe/raspppoe.c：**PPPoE 发现四步状态机（PADI/PADO/PADR/PADS）** + **重传与超时（SendTimeout/MaxTimeouts）** +
**服务名匹配（含 fAcceptAnyService 放宽）** + **发送窗口** + **PPPoE/以太网头封装** + **MTU 计算（1492）**；
编译检查通过，0 警告。