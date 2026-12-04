# ndiswan.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ndiswan.sys（256 KB，"MS PPP Framing Driver (Strong Encryption)" 10.0.26100.9818）
.text 92215 字节，另有 **PAGENWan 段 76342**（可分页代码几乎与主段相当）。
服务：`NdisWan`（无 Group）+ `ndiswanlegacy`（Group=**NDIS**）。

## 1. 形态

- FileDescription：**MS PPP Framing Driver (Strong Encryption)**
- 导入：**6 DLL / 184 函数** —— ntoskrnl(74) + **NDIS(77)** + **NETIO(19)** + **cng(9)** + **NDISTAPI(4)** + HAL(1)

## 2. 导入表 -> 机制

1. **PPP 呼叫管理器（NDIS 77）**：这是最特别的一组——
   `NdisClRegisterSap`/`NdisClOpenAddressFamilyEx`（注册服务访问点）、
   `NdisMCmActivateVc`/`NdisMCmDeactivateVc`（**激活/去激活虚电路**）、
   `NdisCmCloseCallComplete`/`NdisCmDispatchIncomingCloseCall`（**关闭呼叫**）、
   `NdisClIncomingCallComplete`（**来电应答**）、`NdisClCloseCall`/`NdisCoSendNetBufferLists`
   → 它同时扮演 **Call Manager（CM）与 Call Client（Cl）**，这是 WAN 拨号的标准模型
2. **强加密（cng 9）**：`BCryptGenerateSymmetricKey`/`BCryptEncrypt`/`BCryptCreateHash`/
   `HashData`/`FinishHash` + `BCryptDestroyKey`
   → **MPPE**（Microsoft Point-to-Point Encryption）：PPP 链路上的 RC4 变体，密钥由 MS-CHAP 派生；
   `CachedKeyCount` 串说明它**缓存会话密钥**
3. **定时器轮（NETIO 19）**：与 pacer 相同的 11 个 `Rtl*TimerWheel*` + `NmrRegisterClient` +
   **`WfpNblInfoClone`**（克隆 WFP 的 NBL 信息）+ `RtlCopyMdlToBuffer`/`CopyBufferToMdl`
4. **TAPI 接口（NDISTAPI 4）**：`NdisTapiRegisterProvider`/`IndicateStatus`/`CompleteRequest`
   → 向 **TAPI** 提供线路状态（传统拨号网络接口）
5. **分片与排序**：串表 `MinimumFragmentSize`/`MaximumFragmentSize`、
   **`MaxOutOfOrderDepth`**（乱序重排深度——PPP 多链路可以乱序到达）
6. **QoS**：`MinimumLinkBandwidth`、`QosTokenSizeFactor`/`QosPeakRateFactor`/`QosQueueLengths`
   → 多链路 PPP 的**带宽聚合**与令牌桶
7. **SList**：`ExpInterlockedPush/PopEntrySList`（包头池）
8. **旧协议开关**：**`DisableLegacyProtocol`** + `NdisWanLegacy` 串

## 3. 串表

```
\Device\NdisWan            \DosDevices\NdisWan
D:P(A;;GA;;;SY)(A;;GA;;;NS)          ← 仅 SYSTEM + Network Service
NdisWan\Parameters         NdisWan\Parameters\Protocols\
\Registry\Machine\SYSTEM\CurrentControlSet\Services\RemoteAccess\Parameters
DisableLegacyProtocol      ProtocolMaxSendPackets    NdisPacketPoolOverflow
MaxOutOfOrderDepth         MinimumLinkBandwidth      CachedKeyCount
MinimumFragmentSize        MaximumFragmentSize
Microsoft-Windows-Ras-NdisWanPacketCapture   ETW（诊断通道）
"Reciving NDIS Wan Packet (%3 bytes)"        ← 二进制里的拼写错误
```

设备 SDDL 只给 **SYSTEM 与 Network Service** —— 拨号数据是敏感的，普通用户不应直接打开。

## 4. 判断

**PPP 帧驱动（ndiswan）**：

1. 作为 NDIS 协议 + 呼叫管理器，处理 PPP 链路的建立/维持/拆除；
2. 支持**多链路 PPP**：多物理链路聚合成一个逻辑链路，因此需要
   **`MaxOutOfOrderDepth`**（乱序重排）与**带宽聚合**（`MinimumLinkBandwidth`）；
3. 分片/重组由 `Minimum/MaximumFragmentSize` 控制；
4. **MPPE 加密**：cng 派生对称密钥并加密载荷，`CachedKeyCount` 缓存密钥避免重复派生；
5. 用 NETIO 定时器轮做**重传与超时**（PPP 的 LCP 重传必须可扩展）；
6. 通过 NDISTAPI 向 TAPI 报告线路状态；
7. `DisableLegacyProtocol` 允许关闭旧协议栈（兼容 Windows 2000 时代的 PPP 扩展）；
8. 诊断：ETW 的 `Ras-NdisWanPacketCapture` 可抓 PPP 包（RAS 排障用）。

## 5. 已知缺口

- PPP 状态机（LCP/IPCP/CHAP 的报文与超时表）
- MPPE 密钥派生链（MS-CHAPv2 → 主密钥 → 会话密钥）
- 多链路重排算法与缓冲区管理
- QoS 令牌参数到速率的换算
- TAPI provider 的回调签名

## 6. 重写状态

已落地 src/ndiswan/ndiswan.c：CM/Cl 双角色骨架 + **SAP 注册与虚电路激活** +
**MPPE 密钥缓存与加解密路径** + **乱序重排缓冲（MaxOutOfOrderDepth）** + **多链路带宽聚合** +
分片/重组参数 + 定时器轮重传 + TAPI 状态上报 + 设备 SDDL；编译检查通过，0 警告。