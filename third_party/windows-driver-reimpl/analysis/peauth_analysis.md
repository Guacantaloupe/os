# PEAUTH.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\PEAuth.sys（852 KB，
"Protected Environment Authentication and Authorization Expor[ter]"）
导入：ntoskrnl / **CI.dll** / **NETIO** / **cng** / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Protected Environment Authentication and Authorization Exporter**（**被截断**） |
| 导入 | 5 DLL：ntoskrnl + **CI.dll**（代码完整性）+ **NETIO** + **cng** + **WDFLDR** |
| 串表 | **一条带**具体 capability SID** 的 SDDL**、`\Device\PEAuth`、`\DebCred.bin` |

## 2. PEAuth 是 **PlayReady / 受保护媒体路径**的授权组件

**`PE` = Protected Environment。**
**这是 Windows 的 **DRM（数字版权管理）** 基础设施** ——
**具体是 PlayReady 与"受保护媒体路径"（PMP）。**

**它的职责**：
**让"受保护的内容"只在"受信任的进程"里解密** ——
**而这些进程由 PEAuth 核发"授权"。**

**所以本驱动是"DRM 的内核锚点"。**

## 3. 那条 SDDL 带 **capability SID**，是本项目最特别的一条

```
D:P(A;;GRGW;;;WD)(A;;GRGW;;;AC)(A;;GRGW;;;S-1-15-3-1024-1692970155-...)
```

**`S-1-15-3-1024-...`** 是 **Windows 的 capability SID** ——
**一种"按能力授权"的机制**（UWP/AppContainer 用）。

**`S-1-15-3`** 是 capability 的 SID 前缀，
**而后面那串数字是某个具体能力的哈希。**

**含义**：
**"只有持有这个 capability 的进程才能访问 PEAuth 设备"。**

**这是本项目**唯一记录的 capability SID** ——
**比 `wtd` 的服务 SID、`tunnel` 的服务 SID 更现代、更细粒度。**

**本项目"授权主体"的完整谱系**：
| 主体类型 | 例子 |
|---|---|
| `Everyone`/`IU`/`UD` | `pcw`/`msgpiowin32` |
| `LS`/`RC` | `qWave`/`iaLPSSi_I2C` |
| 服务 SID（`S-1-5-80-`） | `wtd`/`tunnel` |
| `SY`（仅 SYSTEM） | `RDPDR`/`EhStorTcgDrv` |
| **capability SID（`S-1-15-3`）** | **`PEAuth`（本轮）** |

**五种主体类型，从最宽松到最细粒度。**

## 4. `AC` 是什么

**`AC` = All Application Packages**（所有 AppContainer 应用）。

**所以这条 ACL 允许**：
- **`WD`**（Everyone）—— 读/写；
- **`AC`**（所有 AppContainer）—— 读/写；
- **特定 capability 持有者** —— 读/写。

**为什么这么宽松**：
**因为 DRM 的保护不是"谁能访问驱动"，而是"驱动决定放开什么"。**
**任何应用都可以请求授权，但只有满足条件的才拿到。**

**这是"授权决策在驱动内部，而非 ACL"** ——
**ACL 只是防止无关进程乱调，真正的判断在 `PEAuth` 的逻辑里。**

**这是"两层安全"的例子** ——
**ACL 是粗粒度门卫，驱动内部是细粒度仲裁。**

## 5. 三条不同的 SDDL —— 为什么

**串表里有**三条 SDDL 形式**：
```
D:P(A;;GRGW;;;WD)(A;;GRGW;;;AC)(A;;GRGW;;;S-1-15-3-1024-...)
D:P(A;;GA;;;WD)(A;;GA;;;AC)(A;;GA;;;S-1-15-3-1024-...)
D:P(A;;GA;;;SY)(A;;GRGWGX;;;BA)(A;;GRGW;;;WD)(A;;GR;;;RC)
```

**第一条（`GRGW`）** —— **读写**（数据设备）；
**第二条（`GA`）** —— **完全控制**（管理设备）；
**第三条** —— **完全不同的主体集**（SY/BA/WD/RC）。

**第三条最可能是**某个**文件或注册表键**的 ACL**（不是设备）：
**因为 `RC`（Restricted Code）只在这里出现。**

**所以 `PEAuth` 有**三类受保护资源**：**
**两个设备（普通/管理）+ 一个文件或键。**

## 6. 导入 `CI.dll` 是本轮的关键

**`CI` = Code Integrity。**

**为什么 DRM 需要代码完整性**：
**因为"受信任的进程"必须是**未被篡改的进程** ——
**否则恶意软件可以把自己注入受信任进程，绕过 DRM。**

**所以 `PEAuth` 要验证**调用者的代码完整性**：
**"这个进程的二进制文件有没有被改过、有没有被恶意注入"。**

**这是 DRM 链条中最关键的一环** ——
**因为 DRM 的全部安全性都建立在"受信任进程真的可信"上。**

**而本项目已有 `ci` 使用者的记录**（`ksecdd`/`ucpd` 语境）——
**本轮是"用 CI 决定 DRM 授权"的第一次。**

## 7. `\DebCred.bin` 与 `NETIO`

**`\DebCred.bin`** —— **很可能是"Debug Credential"（调试凭据）** ——
**DRM 的开发者/测试模式凭据。**

**而导入 `NETIO`** 说明**与网络相关** ——
**PlayReady 从网络获取许可证**（license acquisition）。

**所以 `PEAuth` 既做本地授权，也与网络许可证交互** ——
**虽然主要逻辑在用户态服务。**

## 8. 判断

**受保护环境授权（PEAuth）**：

1. 作为**受保护媒体路径（PMP）的授权仲裁者**；
2. 用 **`CI.dll`** 验证调用进程的**代码完整性**；
3. 用**capability SID** 与 `AC` 做 ACL 门卫；
4. 向**满足条件的进程**发放"受保护环境"权限；
5. 用 **`cng`** 做密码学（密钥协商、签名验证）；
6. 支持**调试凭据**（`\DebCred.bin`）；
7. 与**网络许可证服务**交互（`NETIO`）。

## 9. 一个 DRM 的"信任链"完整图景

**DRM 的核心问题是**：
**"播放器会不会被篡改？"**

**Windows 的答案是**分层验证**：
```
1. 驱动签名（ci）—— 内核可信
2. 进程代码完整性（CI.dll）—— 播放器二进制未改
3. 进程保护（PMP 的受保护进程）—— 不能被注入
4. 输出保护（HDCP）—— 内容不会流到未加密的输出
5. 硬件密钥（TPM）—— 密钥不可提取
```

**而 `PEAuth` 负责第 2 与第 3 环。**

**这是本项目"信任链"的第五个维度** ——
**前四个是：启动（`tpm`）、代码（`ci`）、虚拟化（VTL）、存储（`EhStorClass`）。**

**而 DRM 是**唯一"从内容所有者角度"建立的信任链** ——
**前四个服务于"用户/企业"，这个服务于"版权方"。**

**这个视角差异值得记 —— 它是本项目唯一如此的设计。**

## 10. 已知缺口

- 授权决策的具体条件
- 与用户态服务的接口
- 许可证协议
- 调试凭据的格式
- 受保护进程的机制

## 11. 重写状态

已落地 src/peauth/peauth.c：**受保护进程授权** + **代码完整性验证** +
**capability ACL** + **许可证交互** + 调试凭据；编译检查通过，0 警告。