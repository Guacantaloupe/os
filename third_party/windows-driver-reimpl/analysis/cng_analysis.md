# cng.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\cng.sys（960 KB，"Kernel Cryptography, Next Generation"）
导入：ntoskrnl / HAL / **symcryptk.dll**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Kernel Cryptography, Next Generation** |
| 导入 | 3 个：ntoskrnl + HAL + **symcryptk.dll** |
| 串表 | **算法名、BLOB 类型、OID、FIPS 策略** |

## 2. 它就是 `BCrypt*` 的实现

上一轮 `ksecdd` 暴露 `\Device\CNG`，而**真正的算法在 `cng.sys` 里**。
本项目里所有调用 `BCryptOpenAlgorithmProvider`/`BCryptCreateHash`/`BCryptEncrypt` 的驱动
（storport、tcpip、wof、classpnp、hidbth、filecrypt…）最终都落到这里。

**`symcryptk.dll` 这个导入是本驱动最关键的一点**：SymCrypt 是微软自研的**密码学原语库**
（形式化验证过的常数时间实现）。**算法实现不在 cng.sys 里，而在 SymCrypt 里** ——
所以 cng.sys 的 960 KB 主要是**算法提供方框架、BLOB 解析、策略**，而不是数学。

## 3. 串表：三类信息

**① 算法与链模式**
```
AES-CMAC        ChainingModeGCM      ← AES 的分组链与 GCM 模式
```
GCM 是 AEAD 模式（带认证的加密），说明支持现代 AEAD。

**② BLOB 与对象类型**
```
OpaqueKeyBlob   KeyDataBlob        ObjectLength   MultiObjectLength
```
这些是 **BCrypt 的密钥 BLOB 格式名**与对象尺寸参数。`OpaqueKeyBlob` 表示
"不透明的提供方私有密钥"（KSP 自己解释，CNG 不解析）。

**③ 策略（最关键）**
```
\...\Control\Lsa\FipsAlgorithmPolicy          ← FIPS 140 模式开关
\...\Control\Cryptography\Configuration
\...\Cryptography\Configuration\Local
\...\Cryptography\Configuration\Domain        ← 组策略下发的算法配置
HashOIDList        AlgorithmName
```

**`FipsAlgorithmPolicy`**：打开后只允许 FIPS 认证的算法（如 SHA-256 而非 MD5）。
**`Configuration\Local` 与 `\Domain`** 两级：本地配置可被**域策略覆盖** —— 企业能强制全网算法套件。

## 4. 判断

**内核 CNG（cng.sys）**：

1. 实现 `BCrypt*` 与 `NCrypt*` 的内核侧；
2. **算法原语来自 SymCrypt**（`symcryptk.dll`），本驱动负责**提供方框架**：
   算法注册、BLOB 解析、句柄管理；
3. 支持多种链模式（含 **GCM** 这类 AEAD）；
4. 按 **FIPS 策略**过滤可用算法；
5. 按 **本地/域两级配置**决定算法套件（域策略优先）；
6. 处理不透明密钥 BLOB（提供方私有格式）；
7. 为内核与用户态提供方提供统一接口。

## 5. 已知缺口

- 算法提供方注册表结构
- BLOB 的逐字节布局
- SymCrypt 的调用边界（哪些在 dll、哪些在驱动）
- FIPS 过滤的具体算法白名单
- 域策略的解析与优先级

## 6. 重写状态

已落地 src/cng/cng.c：**算法提供方表（含链模式）** + **BLOB 类型表** +
**FIPS 策略判定** + **本地/域两级配置读取** + **SymCrypt 调用边界记录**；编译检查通过，0 警告。