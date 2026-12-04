# filecrypt.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\filecrypt.sys（"Windows sandboxing and encryption filter"）
导入 DLL：ntoskrnl / **FLTMGR** / **ksecdd** / **tbs.sys**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Windows sandboxing and encryption filter** |
| 导入 | 4 个：ntoskrnl + FLTMGR + **ksecdd** + **tbs.sys** |
| 串表 | **MSIX/打包应用的身份字段 + 一条极长的 SDDL** |

## 2. 它是什么：MSIX 应用容器的文件级加密过滤

**`tbs.sys`（TPM Base Services）** 这个导入是决定性线索：它能访问 TPM。
配合 `ksecdd`（密钥/证书），它对**打包应用（MSIX / Store 应用）**的文件做**加密保护**——
这就是 Windows 的"应用容器数据保护"。

串表里的 XML 片段说明它处理的输入是**应用身份文档**：

```xml
<User>  <PackageFamilyName>  <PackageFullName>  <ProductId>
<PackageFullNameRedirected>  PackageSid  TargetNtPath  AppxPackageSidRef
```

- `PackageFamilyName` / `PackageFullName` / `ProductId` —— 打包应用的三级标识；
- **`PackageSid`** —— 应用的**包 SID**（AppContainer 身份）；
- **`TargetNtPath`** —— 目标文件的 NT 路径（要保护的对象）；
- **`AppxPackageSidRef`** + 注册表键 `...\Appx\PackageSidRef` —— **包 SID 引用计数**：
  多个应用共享同一个包 SID 时，删除应用不能立即删数据。

## 3. 那条 SDDL 极有信息量

```
D:AI(A;OICI;0x1200a9;;;BU)
  (A;ID;FA;;;S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464)
  (A;CIIOID;FA;;;S-1-5-80-...)
  (A;ID;FA;;;SY)(A;OICIIOID;FA;;;SY)
  (A;OICIID;0x1200a9;;;BA)(A;OICIID;0x1200a9;;;LS)(A;OICIID;0x1200a9;;;NS)
```

- **`AI`** = ACL 从父容器继承；**`OICI`** = 对象继承 + 容器继承（目录与文件都适用）；
- **`BU`（Users）** 只有 `0x1200a9` = `FILE_GENERIC_READ|EXECUTE`（读+执行，**无写**）；
- **`SY`（SYSTEM）** 有 `FA`（完全控制），且 `OICIIOID` 表示**仅继承、不适用于本对象**；
- **`BA`/`LS`/`NS`**（Administrators / LocalService / NetworkService）同样只有 `0x1200a9`；
- 那个长 `S-1-5-80-...` 是 **NT SERVICE 类型的服务 SID**（S-1-5-80 = NT SERVICE 前缀 CID），
  拿到 `FA` 完全控制 —— 这是**运行加密服务的那个专用账户**。

**关键设计**：普通用户与管理员对受保护文件**只有读权限**，写入必须经过服务。
这就是沙箱加密的核心：**即使管理员也不能直接改加密数据**。

## 4. 判断

**MSIX 沙箱加密过滤器（filecrypt）**：

1. 作为 minifilter，识别**打包应用**（按 PackageSid / PackageFullName）的私有数据路径；
2. 用 **TBS（TPM）+ ksecdd** 派生/保护密钥，对文件加密；
3. 只允许**特定服务 SID** 完全控制，Users/Administrators 仅读执行；
4. 用 `AppxPackageSidRef` 做**包 SID 引用计数**，保证共享 SID 的应用删除时数据不被误删；
5. 重定向场景（`PackageFullNameRedirected`）处理应用改名/迁移。

## 5. 已知缺口

- 加密算法与密钥派生链（TPM 的具体用法）
- 受保护路径的判定规则
- XML 身份文档的完整解析
- 包 SID 引用计数的持久化
- 与 AppContainer 隔离的协同

## 6. 重写状态

已落地 src/filecrypt/filecrypt.c：**应用身份结构（PackageFamily/FullName/Sid）** + **XML 片段解析骨架** +
**目标路径判定** + **SDDL 权限模型（用户只读、服务完全控制）** + **包 SID 引用计数** + minifilter 注册骨架；
编译检查通过，0 警告。