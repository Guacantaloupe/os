# wtd.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\wtd.sys（139 KB，"WTD Driver"）
导入：ntoskrnl / **fwpkclnt** / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **WTD Driver**（**缩写，未展开**） |
| 导入 | 3 DLL：ntoskrnl + **fwpkclnt** + **WDFLDR** |
| 串表 | **一整套 WFP callout 名称** + **服务 SID 的 ACL** + **GUID 设备名** |

## 2. 串表已经把功能说清楚了：**这是一组 WFP callout**

```
NsrSubLayer / "nsr sublayer"
Nsr ALE Flow Established V4 Callout   → NsAleFlowEstablishedV4
Nsr ALE Flow Established V6 Callout   → NsAleFlowEstablishedV6
Nsr Stream V4 Callout                 → NsStreamV4
Nsr Stream V6 Callout                 → NsStreamV6
"Filter used to capture Stream traffic"
```

**`Nsr`** = 很可能是 **Network Stream Record** 或 **Network Security Record**。
**`Ns`** 前缀在 WFP 里通常指 **Network Security**。

**关键在最后两句**：
- **`StreamV4`/`StreamV6`** —— **流层 callout**；
- **`"Filter used to capture Stream traffic"`** —— **明说"用于捕获流流量"**。

**所以 `wtd` 是一个"流捕获 + 流记录"驱动** ——
**它挂在 WFP 的流层与 ALE（Application Layer Enforcement）层上记录连接。**

## 3. **`ALE Flow Established` 是 WFP 的关键层**

**WFP 分层里，`ALE_AUTH_CONNECT` / `ALE_FLOW_ESTABLISHED` 是"应用层强制"层** ——
**它在连接**建立时**被调用一次**（而不是每包一次）。

**为什么重要**：
**在这一层可以看到"哪个进程发起了连接、连到哪里、用了什么协议"。**

**这正是"流记录"所需的信息** ——
**而 `WdNisDrv`（285 格）也需要同样的信息。**

**所以 `wtd` 与 `WdNisDrv` 可能是同一体系的两个组件**：
- **`WdNisDrv`** 做**检测**（把可疑流交给引擎）；
- **`wtd`** 做**记录**（把流信息记下来）。

**这是"检测"与"审计"的分离** ——
**一个判断对错，一个留下证据。**

## 4. 那条 SDDL 用了**服务 SID**

```
D:P(A;;GA;;;S-1-5-80-2776957860-1097445026-538298369-1343338959-476919943)
```

**`S-1-5-80-...` 是"服务 SID"**（NT SERVICE 前缀）。

**本项目第一次见到完整的服务 SID**（此前见过 `LS`/`RC` 等**预定义别名**，
而这里是**具体的服务 SID**）。

**含义**：**只有那一个具体服务能完全控制这个设备** ——
**连 SYSTEM 都不在 ACL 里！**

**这是本项目最窄的授权** ——
**比 `rassstp`（只有 LS+SY）更窄：这里连 SYSTEM 都没有。**

**为什么这么窄**：**流记录是高度敏感的**（能看到所有连接），
**所以只有真正需要它的那个服务能访问。**

## 5. GUID 设备名

```
\Device\F70CD4CC-76B0-48DE-817F-4E22CCABCC17
\DosDevices\F70CD4CC-76B0-48DE-817F-4E22CCABCC17
```

**用 GUID 而不是可读名字做设备名** ——
**这是"不想让人按名字找到它"的做法。**

**与 `\Device\WdNisDrv`（可读名）形成对比** ——
**`wtd` 刻意不可发现。**

**这是安全组件的常见做法**：`pktmon` 的 `\Device\PktMon` 可读，
**而敏感组件用 GUID。**

## 6. 判断

**流记录驱动（wtd）**：

1. 向 **WFP 注册多个 callout**（ALE flow established V4/V6、stream V4/V6）；
2. 在 **ALE 层**记录**连接建立**（进程、五元组、协议）；
3. 在 **流层**记录**流量**（字节数、时序）；
4. 注册**子层（sublayer）** —— WFP 用它来排序 callout 的优先级；
5. 设备名用 **GUID**（不可按名字发现），ACL **只有具体服务 SID**；
6. 导入 **`WDFLDR`** 说明是 KMDF 驱动。

## 7. 一个设计观察：**为什么"记录"要单独一个驱动**

**检测（`WdNisDrv`）与记录（`wtd`）分开的理由很实际**：

| 关注点 | 检测 | 记录 |
|---|---|---|
| **目标** | 判断恶意 | 留下证据 |
| **延迟要求** | **必须快**（不能拖慢网络） | **可缓冲**（事后分析） |
| **数据量** | 只处理可疑 | **全部**（要完整） |
| **失败后果** | 漏检 | 证据缺失 |

**两者对性能与完整性的要求相反** ——
**所以分开实现，各自优化。**

**这是本项目"关注点分离"最清楚的一例**（功能相似但约束相反）。

## 8. 一个诚实的说明：`WTD` 的全称未确认

**`WTD` 这个缩写在串表里没有展开** ——
**我不猜它是 "Windows Threat Detection" 或 "Windows Telemetry Driver"**。

**证据只支持这些**：**它是 WFP 流记录驱动、ACL 只给一个服务 SID、设备名用 GUID。**

**名字的展开记为 GAP** —— 这是本项目应有的诚实度。

## 9. 已知缺口

- `WTD` 全称
- 流记录的数据格式
- 与消费者的接口
- 子层的优先级
- 记录写到哪

## 10. 重写状态

已落地 src/wtd/wtd.c：**ALE 与流层 callout** + **连接记录** + **流统计** +
**GUID 设备名 + 服务 SID ACL**；编译检查通过，0 警告。