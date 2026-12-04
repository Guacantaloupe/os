# KSecPkg.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ksecpkg.sys（235 KB，"Kernel Security Support Provider Interface Packages"）
导入：ntoskrnl / **Kerb3961Kernel** / **cng** / **ksecdd**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Kernel Security Support Provider Interface Packages** |
| 导入 | 4 DLL：ntoskrnl + **Kerb3961Kernel** + **cng** + **ksecdd** |
| 串表 | **一整套 SSP 名称与描述**（见下） |

## 2. 串表列出的是**安全包（Security Package）清单**

| 串 | 安全包 |
|---|---|
| **`Microsoft Kerberos V1.0`** | **Kerberos** |
| **`NTLM Security Package`** | **NTLM** |
| **`Digest Authentication for Windows`** | **Digest** |
| **`Schannel`** | **TLS/SSL** |
| **`WDigest`** | **Digest（旧版，已弃用）** |
| **`NegoExtender`** | **协商扩展** |
| **`Microsoft Unified Security Protocol Provider`** | **统一协议（Negotiate 的前身）** |
| **`Microsoft Primitive Provider`** | **原语提供者** |

**这些就是 `SSPI`（Security Support Provider Interface）的内核侧实现** ——
**`ksecpkg.sys` 是"内核里的安全包集合"。**

## 3. 它导入 `Kerb3961Kernel` 是个重要细节

**`Kerb3961`** —— **3961** 很可能是**内部代号**（可能与某个 Kerberos 修订相关）。

**为什么 Kerberos 被拆出去**：
**Kerberos 是最大最复杂的安全包**（PKINIT、委派、票据、FAST…），
**把它独立成驱动**便于**单独更新**（Kerberos 的漏洞修复频率高）。

**所以 `ksecpkg` 提供框架与其他包，`Kerb3961Kernel` 提供 Kerberos 本体。**

**这是"大组件拆分"的明显例子** ——
**与 `cng`→`symcryptk` 的拆分（算法独立）同族。**

## 4. 与本项目 `ksecdd`/`cng`/`ci` 的关系

**本项目已建立密码学栈的层次**：

```
应用/协议（SMB、RPC、HTTP）
     ↓
ksecpkg（本轮：SSPI 包：Kerberos/NTLM/Schannel）
     ↓
ksecdd（内核安全支持：证书、哈希、密钥存储）
     ↓
cng（密码学 API 框架）
     ↓
symcryptk（算法实现）
```

**`ksecpkg` 是这条链的最上层** ——
**它实现"协议级"的安全（认证协议），而下面都是"原语级"。**

**而 `ci`（代码完整性）是旁支**：**用密码学验证签名，但不参与认证协议。**

## 5. 判断

**内核 SSPI 包集合（ksecpkg）**：

1. 实现 **SSPI 的内核侧**，向内核组件（`mup`/`rdbss`/`tdx`/SMB）提供认证；
2. 内置 **NTLM / Digest / Schannel / Negotiator** 等包；
3. **Kerberos 由 `Kerb3961Kernel` 单独提供**；
4. 用 **`ksecdd`** 做证书与密钥操作；
5. 用 **`cng`** 做密码学原语；
6. 从注册表读参数（如 `MaxTokenSize`）。

## 6. `MaxTokenSize` 这条串暴露了一个经典运维问题

```
\Registry\Machine\System\CurrentControlSet\Control\Lsa\Kerberos\Parameters
MaxTokenSize
```

**`MaxTokenSize`** 是 **Kerberos 票据/令牌的最大大小**（默认 48000 字节）。

**为什么需要调它**：
**用户属于大量安全组时，Kerberos 令牌会超过 48 KB** ——
**然后认证失败（"票据太大"）。**

**这是 Windows 域环境里最经典的故障之一**，
**微软的知识库里有专门文章教人把它改成 65535。**

**而 `ksecpkg` 是那个读它的组件** ——
**所以这个"著名的注册表调整"最终落在本驱动里。**

**这是"一个注册表值影响整个域认证"的极端例子** ——
**与 `iai2c` 的 `ExpectedLengthMin`、`bthmini` 的长度校验同族：
都是"小参数决定大行为"。**

## 7. `WDigest` 的安全史

**`WDigest`** 是 Digest 认证的旧实现。

**2012 年的著名事件**：
**Mimikatz 发现 `WDigest` 会把**明文密码**缓存在 LSASS 内存里** ——
**于是攻击者 dump LSASS 就能拿到明文（而不是哈希）。**

**微软在 KB2871997 与后续版本中默认禁用它**。

**而 `ksecpkg` 里还留着 `WDigest` 这个串** ——
**说明代码仍在，只是默认不加载。**

**这是本项目"弃养/禁用组件仍在代码里"的又一例** ——
**但这次的后果是**凭据泄露**，比 `bowser` 的过时严重得多。**

## 8. 一个"安全包"的架构观察

**SSPI 的设计是"可插拔的安全机制"**：

**应用只说"我要认证"，由 SSPI 选择机制**（Negotiate 会优先 Kerberos，失败回退 NTLM）。

**好处**：**应用不需要知道用的是哪种认证。**
**代价**：**"协商"本身成了攻击面** ——
**降级攻击（downgrade）就是强迫协商选 NTLM 而非 Kerberos。**

**所以 `ksecpkg` 的 `NegoExtender` 与 `Microsoft Unified Security Protocol Provider` 这些"协商器"的存在，
既是便利也是风险。**

**这是"抽象层的安全代价"的典型例子** ——
**本项目里 `l2bridge` 的桥接、`ndproxy` 的翻译都是同类抽象。**

## 9. 已知缺口

- SSPI 的内核接口定义
- 各安全包的实现边界
- Kerberos 与 Kerb3961 的分工
- 令牌大小的处理
- 与 LSA 的关系

## 10. 重写状态

已落地 src/ksecpkg/ksecpkg.c：**SSPI 包注册** + **协商与包选择** +
**令牌大小限制** + **各包能力声明** + ksecdd/cng 协作；编译检查通过，0 警告。