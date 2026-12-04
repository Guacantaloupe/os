# AppvStrm.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\AppvStrm.sys（173 KB，"Microsoft Application Virtualization Streaming Driver"）
导入：ntoskrnl / **FLTMGR**。

## 1. 形态：**本项目串表最丰富的驱动**

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Application Virtualization Streaming Driver** |
| 导入 | 2 DLL：ntoskrnl + **FLTMGR** |
| 串表 | **约 100+ 条完整的诊断消息**（函数名 + 参数 + 错误码） |

**这是本项目见过的**最详细的日志**——每条消息都带函数名与状态码**：
```
StrmGlobalData::LoadFilter() - Filter driver is loaded.
Streaming::StrmPreCreate() - Failed in pre-create operation for file %s, error code 0x%08X.
CsqCompleteCanceledIo() - Stream fault was canceled. File name: %s, Offset: %lld, Length %ld, Status 0x%08X.
```

**为什么这么详细**：**App-V 是"企业级虚拟化"产品，必须能被 IT 部门排障。**
**而它涉及文件系统拦截——出错就是应用起不来。**

## 2. App-V 的原理：**"按需流式加载应用"**

**App-V（Application Virtualization）** 把应用打包成一个**虚拟包**，
**应用的文件不在本地，而是"按需从服务器流下来"。**

**`AppvStrm` 就是那个"按需"的实现**：
1. 应用启动，尝试打开某个文件；
2. **文件不在本地** → **触发 `StrmPreCreate`**；
3. **驱动向用户态服务请求**（`\StrmFltCommunicationClientServerPort`）；
4. **服务从服务器下载该文件块**；
5. **驱动让 I/O 继续**。

**这叫 "stream fault"（流式缺页）** ——
**与虚拟内存的"缺页"完全同构**：**访问不存在的数据 → 触发填充 → 重试**。

**串表里的 `Stream fault was canceled` 印证了这个比喻。**

## 3. 那个通信端口是关键

```
\StrmFltCommunicationClientServerPort
\StrmFltCommunicationServerClientPort
```

**两个端口名**（client→server 与 server→client）说明**双向通信**：
- **驱动 → 服务**："我要这个文件的这段数据"；
- **服务 → 驱动**："数据到了"或"失败了"。

**而 `\StrmFltCommunicationClientServerPort` 用 `\` 前缀**（不是 `\Device\`）——
**这是 `\BaseNamedObjects` 式的命名或过滤器管理器端口。**

**这是本项目"内核↔用户态协作"的又一例** ——
**与 `WdNisDrv`（285）的重注入、`dam`（282）的回调同族：
内核做拦截，用户态做决策。**

**但这里更彻底**：**内核完全依赖用户态才能完成 I/O** ——
**如果服务挂了，所有 App-V 应用都会挂起。**

## 4. 串表揭示了一个重要的设计约束

```
StrmInstanceSetup() - Could not attach to volume. The volume is not a local NTFS disk.
StrmInstanceSetup() - Streaming filter does not attach automatically to volumes you have to call attach volume.
```

**两条串说明了"手动挂载"策略**：

| 串 | 含义 |
|---|---|
| **"not a local NTFS disk"** | **只挂本地 NTFS**（不挂网络盘/可移动盘） |
| **"does not attach automatically"** | **不自动挂载，必须显式调用** |

**为什么要手动挂载**：
**App-V 的拦截代价高**（每次文件打开都要检查）。
**如果自动挂到所有卷，整机性能都会受影响** ——
**所以只在需要时挂载，且只挂本地 NTFS。**

**这是"性能代价必须按需支付"的设计** ——
**与 `storqosflt`（268）"只把可疑流交给用户态"同一思路。**

## 5. `DACLSetter::SetDirectoryDACL()` —— 安全设计

```
DACLSetter::SetDirectoryDACL() - Streaming Filter failed to set directory DACL to '%s'.
```

**说明驱动会**设置目录的 DACL**。**

**为什么**：**App-V 的虚拟包目录不能被普通用户直接修改** ——
**否则用户可以篡改虚拟应用的文件（植入恶意代码）。**

**所以驱动设置严格的 DACL，只允许服务写。**

**这是"虚拟化层同时是安全边界"的例子** ——
**与 `msseccore`（本项目已做）的路径保护同族。**

## 6. 其他有价值的串

| 串 | 揭示 |
|---|---|
| `StrmInstanceQueryTeardown() - cannot detach. there might be a few files still opened. Please reboot` | **过滤器卸载需要重启**（有文件占用） |
| `PackageLoader::CreateStreamableFile() - Could not set short name %s` | **需要设置 8.3 短名**（兼容老应用） |
| `GetReparseData()` | **用重解析点**（reparse point）标记虚拟文件 |

**"需要设置短名"这条特别有意思**：
**虚拟包里的文件名可能超过 8.3 格式，但老应用需要短名** ——
**所以驱动要伪造短名。**

**这是"兼容老应用"在文件系统层的体现** ——
**与 `bthmodem` 的波特率谎言、`circlass` 的红外兼容同族。**

## 7. 判断

**App-V 流式驱动（AppvStrm）**：

1. 作为 **minifilter**，拦截虚拟包目录的文件打开；
2. **按需流式加载**（stream fault）：文件不在本地时向用户态服务请求；
3. 用**双向通信端口**与服务交互；
4. **只挂本地 NTFS**，且**必须显式挂载**（不自动）；
5. **设置目录 DACL** 防止篡改虚拟包；
6. 用**重解析点**标记虚拟文件；
7. 伪造 **8.3 短名**兼容老应用；
8. 提供**约 100 条诊断消息**供 IT 排障。

## 8. 一个"虚拟化三兄弟"的完整图谱

**本项目已做三个应用/文件虚拟化驱动**：

| 驱动 | 虚拟化什么 | 机制 |
|---|---|---|
| `luafv` | **写入**（重定向到 VirtualStore） | minifilter |
| `wcifs` | **容器层**（多容器共享文件） | minifilter |
| **`AppvStrm`** | **应用文件**（按需下载） | **minifilter + 用户态服务** |

**三者都是 minifilter，都用重解析点，但目标不同**：
**`luafv` 保护系统目录，`wcifs` 合并容器层，`AppvStrm` 延迟加载。**

**这是本项目"minifilter 家族的完整分类"** ——
**七个 minifilter 各有明确分工。**

## 9. 已知缺口

- stream fault 的具体流程
- 通信端口的协议
- 重解析点的格式
- 包的定位与校验
- 与 App-V 服务的接口

## 10. 重写状态

已落地 src/appvstrm/appvstrm.c：**stream fault 拦截** + **双向通信端口** +
**显式挂载（仅本地 NTFS）** + **目录 DACL 保护** + **重解析点与短名** + 诊断消息；编译检查通过，0 警告。