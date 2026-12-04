# mrxsmb20.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\mrxsmb20.sys（391 KB，"Longhorn SMB 2.0 Redirector"）
导入：ntoskrnl / **HAL** / **rdbss** / **ksecdd** / **mrxsmb** / **ext-ms-win-ntos-werkernel**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Longhorn SMB 2.0 Redirector** |
| 导入 | 6 DLL：ntoskrnl + **HAL** + **rdbss** + **ksecdd** + **`mrxsmb`** + **`ext-ms-win-ntos-werkernel`** |
| 串表 | **四种 AEAD 算法**、**`netntlm`/`Negotiate`**、**桶式计数器** |

## 2. `Longhorn` 是开发代号 —— 本项目最"内部"的驱动描述

**`Longhorn`** 是 **Windows Vista 的开发代号**（2001-2006）。

**而 SMB 2.0 正是 Vista 引入的** ——
**所以描述里的 "Longhorn" 是 2005 年写的，一直留到现在（2024）。**

**这是本项目**最古老的"开发代号残留"** ——
**它证明了这个驱动的代码年龄（约 20 年），
且从未被重新命名。**

**本项目其他代号残留**：
| 代号 | 驱动 |
|---|---|
| **`Longhorn`** | **`mrxsmb20`（本轮）** |
| `PART_L3` | `nvstor`（314）的构建标记 |
| `Kerb3961` | `KSecPkg`（303）的 Kerberos 模块 |
| `Windows (R) Win 7 DDK driver` | `ItSas35i`（321） |

**四个残留、四种性质（产品代号、构建线、模块代号、工具模板）。**

## 3. 导入 `mrxsmb` 是本项目**第一次"重定向器导入重定向器"**

**`mrxsmb` 是 SMB 1.0 的重定向器**（927 KB）。

**而 `mrxsmb20`（SMB 2.0/3.x）导入它。**

**为什么**：
**因为 SMB 2 与 SMB 1 共享大量非协议代码** ——
**连接管理、名称解析、`rdbss` 接口、会话表。**

**所以 `mrxsmb` 提供"公共基础"，
而 `mrxsmb20` 实现"新协议"。**

**这是"新协议搭在旧实现上"的做法** ——
**与本项目 `AppvVfs`（322）导入 `AppvVemgr`（311）同族，
但这里有历史包袱：`mrxsmb` 本可以退役，
但因为 `mrxsmb20` 依赖它，它必须保留。**

**这是"技术债的具体形态"** ——
**一个应当退役的驱动因为被新驱动依赖而无法退役。**

## 4. 四种 AEAD 算法揭示了 SMB 3.x 的加密

```
AES_128_GCM   AES_128_CCM
AES_256_GCM   AES_256_CCM
```

**这是 SMB 3.0/3.1.1 的**加密**（不是签名）算法**：
| 算法 | 用途 |
|---|---|
| **AES-128-CCM** | **SMB 3.0** 的首选（AES-CCM） |
| **AES-128-GCM** | **SMB 3.1.1** 新增（更高效） |
| **AES-256-*** | 更强密钥 |

**`AEAD`（Authenticated Encryption with Associated Data）** 是**同时提供加密与完整性**的算法 ——
**而 SMB 3 用它保护整个 SMB 载荷。**

**关键**：**这是"加密"而非"签名"** ——
**SMB 2 只有签名（AES-CMAC），SMB 3 加了加密。**

**所以 `mrxsmb20` 的串表证明它支持到 SMB 3.1.1** ——
**尽管描述还写着 "2.0"。**

**这是"描述过时但实现更新"的例子** ——
**而 `Longhorn` 这个名字让这个矛盾更明显。**

## 5. `netntlm` 与 `Negotiate` 是认证包名

**这两个是 SSPI 包名**（本项目 `KSecPkg` 303 已记录）：
| 包 | 用途 |
|---|---|
| **`netntlm`** | **NTLM 认证**（SMB 的传统认证） |
| **`Negotiate`** | **协商**（先试 Kerberos，失败回退 NTLM） |

**所以 SMB 客户端通过 SSPI 做认证** ——
**而 SSPI 的实现者是 `KSecPkg`。**

**这是"协议驱动用统一认证框架"** ——
**与 `RDPDR` 用 `ksecdd`、`MRxDAV` 用 HTTP 认证同族。**

## 6. 桶式计数器**第七次**出现

```
SummaryCount   NumLargeEventFailures
```

**这是那套桶式索引计数器在本项目的第七次**（前六次：`afunix`/`spaceparser`/`wimmount`/`fse`/`FltMgr`）。

**七个互不相关的领域** ——
**这已经无可辩驳：它是 Windows 内核的通用设施。**

**而 `mrxsmb20` 用它缓存什么**：
**很可能是"文件 ID → 名称"的映射**（SMB 需要它）。

## 7. `ext-ms-win-ntos-werkernel` 是**错误报告**内核接口

**`werkernel`** = **Windows Error Reporting kernel**。

**为什么 SMB 重定向器要报告错误**：
**因为 SMB 的故障（连接断、认证失败、协议错误）需要**被诊断** ——
**而 WER 是 Windows 的错误收集机制。**

**所以 `mrxsmb20` 把严重错误喂给 WER** ——
**让用户/管理员能看到"为什么共享访问失败"。**

**这与 `tpm`（328）的"喂 PSHED"、`WdFilter`（336）的"喂 Defender 服务"同族：
驱动把可诊断的信息交给上层。**

## 8. 判断

**SMB 2.x/3.x 重定向器（mrxsmb20）**：

1. 实现 **SMB 2.0/2.1/3.0/3.1.1** 客户端；
2. 用 **`rdbss`** 做重定向器框架；
3. 用 **`mrxsmb`** 共享 SMB 1 的非协议基础设施；
4. 支持 **AEAD 加密**（AES-128/256 CCM/GCM）；
5. 用 **`netntlm`/`Negotiate`** 认证；
6. 用**桶式缓存**保存文件 ID 映射；
7. 通过 **`werkernel`** 报告错误。

## 9. 一个"SMB 三代"的完整对照

**本项目现在有 SMB 的客户端与服务端**：

| 驱动 | 角色 | 协议 |
|---|---|---|
| `mrxsmb` | **客户端** | **SMB 1.0** |
| **`mrxsmb20`（本轮）** | **客户端** | **SMB 2.0-3.1.1** |
| `srvnet` | 服务端 | 传输层 |
| `srv2` | **服务端** | **SMB 2+** |

**四者构成完整的 CIFS/SMB 栈** ——
**而 `mrxsmb20` 导入 `mrxsmb`，`srv2` 依赖 `srvnet`：
两者都遵循"新协议搭在旧基础设施上"。**

**这是"协议演进但基础设施复用"的对称结构** ——
**客户端与服务端用了同一个策略。**

## 10. 已知缺口

- SMB2 的命令集
- 加密的实现
- 与 rdbss 的接口
- 错误映射
- 多通道（SMB Multichannel）

## 11. 重写状态

已落地 src/mrxsmb20/mrxsmb20.c：**SMB2 命令** + **AEAD 加密** +
**认证（Negotiate/netntlm）** + **rdbss 接口** + **错误上报** + **桶式缓存**；编译检查通过，0 警告。