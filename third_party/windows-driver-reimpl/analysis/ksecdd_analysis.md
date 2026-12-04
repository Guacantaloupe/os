# ksecdd.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ksecdd.sys（"Kernel Security Support Provider Interface"）
导入：ntoskrnl / HAL / **msrpc**。串表：`\Device\KsecDD`、`\Device\CNG`、`lsasspirpc`、`Negotiate`、
`RSAPUBLICBLOB`、`ECCPUBLICBLOB`、`SHA256`、`TELASSERT`。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Kernel Security Support Provider Interface** |
| 导入 | 3 个：ntoskrnl + HAL + **msrpc** |
| 串表 | 两个设备名 + **算法与 BLOB 名** + RPC 端点 |

## 2. 它是本项目出现次数最多的依赖

`ksecdd` 在本项目已被**至少 8 个驱动导入**，而且**导入数直接反映了那个驱动的职责**：

| 驱动 | ksecdd 导入数 | 用于 |
|---|---|---|
| **storport** | **17**（含 SecretAgreement/DeriveKey/GenerateKeyPair） | 自加密盘的**密钥协商** |
| **tcpip** | 7（SSPI：AcceptSecurityContext/InitializeSecurityContextW） | IPsec |
| **filecrypt** | 若干 | MSIX 数据加密 |
| **wof** | 8（BCrypt 哈希） | 压缩数据完整性 |
| **classpnp** | **4**（只哈希） | 完整性 |
| **rdbss** | 9（SspiCompareAuthIdentities） | 身份比较 |
| **dfsc** | 5（SspiEncodeAuthIdentity） | 引用查询凭据 |
| **hidbth** | 7 | HID 报告哈希 |

**同一份 ksecdd，8 个驱动各取一勺** —— 这是"导入集即职责"最清晰的例子。

## 3. 串表说明它的两个设备

| 串 | 含义 |
|---|---|
| **`\Device\KsecDD`** | 内核 SSPI 设备：内核组件通过它做**认证**（不是加密） |
| **`\Device\CNG`** | **Cryptography Next Generation** 设备：算法提供方（BCrypt 的入口） |
| `lsasspirpc` | RPC 端点：转发到用户态 **LSASS** 做真正的 SSPI 工作 |
| `Negotiate` | 默认协商包（Negotiate = Kerberos 优先，回退 NTLM） |

**`lsasspirpc` 是关键**：内核不能自己实现 Kerberos/NTLM，所以 `ksecdd` 把 SSPI 调用
**通过 RPC 转发给用户态的 lsass.exe**。而**纯哈希/加密（BCrypt）在内核内完成**，不走 RPC。

这解释了为什么导入 `msrpc`：**认证要过进程边界，加密不用**。

## 4. 串表里的算法与 BLOB

```
RSAPUBLICBLOB   ECCPUBLICBLOB    SHA256
```
这些是 **CNG 的算法标识与密钥 BLOB 格式名**（BCryptImportKeyPair 用的类型）。
`TELASSERT` 是 TEL（Trusted Execution Log？）的断言字符串，用于验证内核是否被篡改。

## 5. 判断

**内核 SSPI（ksecdd）**：

1. 建 `\Device\KsecDD`（认证）与 `\Device\CNG`（密码算法）两个设备；
2. **认证**：SSPI 调用（`AcquireCredentialsHandle`/`AcceptSecurityContext`）经 `lsasspirpc`
   RPC 转发到用户态 LSASS，因为 Kerberos/NTLM 的实现在那里；
3. **加密/哈希**：BCrypt 算法（SHA256、RSA、ECC）在**内核内**直接完成，供各驱动调用；
4. 管理算法提供方与密钥 BLOB 格式（`*PUBLICBLOB`）；
5. 参与内核完整性断言（`TELASSERT`）。

## 6. 已知缺口

- SSPI → RPC 的消息格式与安全上下文句柄
- BCrypt 算法提供方的注册表
- 密钥 BLOB 的具体布局
- TELASSERT 的验证机制
- 与 CNG 用户态 KSP 的关系

## 7. 重写状态

已落地 src/ksecdd/ksecdd.c：**双设备模型（KsecDD 认证 / CNG 算法）** + **RPC 转发骨架（认证过进程边界）** +
**内核内 BCrypt 路径（哈希/非对称，不过边界）** + **算法与 BLOB 标识表**；编译检查通过，0 警告。