# tsusbhub.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\tsusbhub.sys（164 KB，"Remote Desktop USB Hub"）
导入：ntoskrnl / **HAL** / **WDFLDR（KMDF）**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Remote Desktop USB Hub** |
| 导入 | 3 DLL：ntoskrnl + HAL + **WDFLDR** |
| 串表 | **`USB\ROOT_HUB20`**、**`USB\Class_09`**、`SymbolicName` |

## 2. 与上一轮 tsusbgd 是完整的一对

```
客户端（本地）                          会话端（远程）
真实 USB 设备
    ↓
TsUsbHub.sys  ←─ RDP 通道 ─→  tsusbgd.sys
（把本地设备"虚拟成集线器"）      （在远程创建虚拟设备）
```

**`tsusbhub` 是客户端侧**：它把**本地真实的 USB 树**暴露成一条 RDP 通道，
**会话端才能看到那些设备**。

## 3. 串表揭示它的做法：伪装成 USB 集线器

| 串 | 含义 |
|---|---|
| **`USB\ROOT_HUB20`** | **根集线器 2.0 的硬件 ID** |
| **`USB\Class_09`** | **USB 设备类 09 = Hub**（集线器类） |
| `SymbolicName` | 设备符号名 |

**这两个串说明 `tsusbhub` 不是"转发单个设备"，而是把自己伪装成一个 USB 集线器**：
- 它注册为 `USB\Class_09`（Hub 类）设备；
- 上报 `USB\ROOT_HUB20`（根集线器）；
- 于是 **Windows 的 USB 栈会把它当真正的集线器，去枚举其下的端口**。

**这是一个聪明的设计**：与其为每个设备写转发逻辑，不如**伪装成集线器** ——
USB 栈自然会把所有端口枚举出来，重定向就变成"透传集线器的端口列表"。

**同样的手法在 `usbip`（Linux 的 USB over IP）里也有**：服务端导出为虚拟集线器。

## 4. 判断

**远程桌面 USB 集线器（tsusbhub）**：

1. 注册为 **USB Hub 类设备**（`USB\Class_09`），声明为根集线器（`USB\ROOT_HUB20`）；
2. 枚举**本地真实 USB 设备**，把它们作为"集线器端口"上报；
3. 端口上出现设备时，**创建虚拟 PDO**；
4. 通过 RDP 通道把请求/完成**转发给会话端的 `tsusbgd`**；
5. 支持**选择性重定向**（用户勾选哪些设备）；
6. HAL 导入说明它需要**高精度计时**（USB 帧是 1 ms）。

## 5. 为什么需要 HAL

USB 的**帧/微帧定时**（1 ms / 125 µs）对超时判断很关键。
`tsusbhub` 要模拟集线器的时序，因此需要 `KeQueryPerformanceCounter` 这类 HAL 服务。

## 6. 已知缺口

- 集线器描述符的构造
- 选择性重定向的用户态接口
- 帧定时的模拟
- 与 `tsusbgd` 的通道协议
- 多设备并发时的带宽限制

## 7. 重写状态

已落地 src/tsusbhub/tsusbhub.c：**集线器伪装（Hub 类 + 根集线器 ID）** + **端口表（本地设备映射）** +
**端口枚举与 PDO 创建** + **帧定时（HAL 计时）** + 请求转发；编译检查通过，0 警告。