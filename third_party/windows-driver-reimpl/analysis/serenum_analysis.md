# serenum.sys 逆向分析记录

目标文件：`C:\Windows\system32\drivers\serenum.sys`（64 KB）`.text` 6839 字节。

## 1. 形态（先定形态，再谈机制）

| 证据 | 实测 | 结论 |
|---|---|---|
| `VS_VERSION_INFO.FileDescription` | **"Serial Port Enumerator"** | 串口**枚举器** |
| INF `Class` | 未在本机定位到 serenum.inf | — |
| 串表 | `Serenum`、`Serial Number`、`PnPRev`、`\Serial\`、`PortName`、`Identifier`、`DebugLevel` | 用 **Serenum 协议**在串口上认设备 |

## 2. 导入表 → 机制

| 类别 | 导入 | 使能了什么 |
|---|---|---|
| 设备栈 | `IoCreateDevice`、`IoAttachDeviceToDeviceStack`、`IoDeleteDevice` | 挂在串口端口设备之上 |
| **设备接口** | **`IoRegisterDeviceInterface`** | 把枚举器自身作为接口发布（供 serenum 客户端发现） |
| **串行化** | **`KeInitializeSemaphore`** + `KeInitializeEvent` | **串口是独占资源**：一次只能有一个探测在手，信号量做互斥；事件等待应答 |
| 子设备表 | `KeInitializeSpinLock` | 子 PDO 链表 |
| 配置 | `RtlQueryRegistryValuesEx`（动态） | 读 `DebugLevel` 等 |

## 3. 结构判断

**串口枚举器**：在串口端口设备之上做上层过滤，向端口发 Serenum 探测序列（拉低 DTR/RTS、
等待设备回 ID），识别出挂在串口上的 PnP 设备（典型的串口鼠标、串口触摸屏），
再为每个识别到的设备创建子 PDO 并响应 `IRP_MN_QUERY_DEVICE_RELATIONS`。

- **信号量**是这里最有信息量的导入：串口一旦被占用，其他探测必须排队，所以它是
  "一次一个探测"的严格互斥，而不是自旋锁能解决的问题（会阻塞等待应答）；
- `IoRegisterDeviceInterface` 说明它同时**作为接口提供者**存在，客户端通过接口找到枚举器；
- `Serenum` 这个串本身既是协议名也是注册表键名。

## 4. 已知缺口

- Serenum 探测序列的时序与波特率
- `Identifier` / `Serial Number` / `PnPRev` 三个注册表值的格式与用途
- 子 PDO 的硬件 ID 构成
- 设备接口 GUID
- 探测失败后的重试/退避策略

## 5. 重写状态

已落地 `src/serenum/serenum.c`：过滤设备 + 设备接口注册 + 信号量互斥的串口探测序列骨架 + 自旋锁子设备表 +
`QUERY_DEVICE_RELATIONS` 组包；编译检查通过，0 警告。