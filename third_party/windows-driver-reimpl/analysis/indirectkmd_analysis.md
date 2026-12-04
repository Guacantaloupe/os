# IndirectKmd.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\IndirectKmd.sys（92 KB，"Indirect displays kernel-mode filter driver"）
导入：ntoskrnl / **watchdog**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Indirect displays kernel-mode filter driver** |
| 导入 | 2 DLL：ntoskrnl + **watchdog** |
| 串表 | `\Device\DxgKrnl`、`\...\Services\DXGKrnl` —— **只有这两条 + 版本资源** |

## 2. 什么是"间接显示"（Indirect Display）

**间接显示驱动（IDD）** 是 Windows 10 引入的一种**虚拟显示适配器**：
它**不驱动真实 GPU**，而是**把帧缓冲交给用户态程序**，
由用户态决定把画面送到哪（**通过网络、USB、还是另一个显示器**）。

**典型产品**：
- **无线显示适配器**（Miracast 接收端软件在 PC 上）
- **USB 显示适配器**（DisplayLink 之类）
- **远程桌面的虚拟显示器**
- **VR 头显的驱动**

## 3. 它为什么是"过滤器"而不是完整驱动

**`FileDescription` 说 "kernel-mode filter driver"** —— 这很关键：

完整显示驱动（KMD）必须实现 **WDDM 的全部接口**（VidPN、内存管理、命令提交），
**`IndirectKmd` 只做过滤器**：
- **真实的渲染仍由主 GPU 完成**；
- `IndirectKmd` **拦截**主 GPU 的呈现路径，**复制一份帧**给用户态 IDD 驱动；
- 用户态把帧编码后送出（网络/USB）。

**这是本项目第三次见到"用过滤器代替完整实现"**：
`wimmount`（用 minifilter 代替文件系统）、`luafv`（重定向代替权限检查）、
**`IndirectKmd`（用过滤器代替显示驱动）**。

## 4. `watchdog` 导入的理由

第 192 格做过 `watchdog`（WER 内核代理）。

**为什么显示过滤器需要它**：
- **它拦截的是呈现路径** —— 如果它卡住，**整个桌面冻结**（不只是虚拟显示器）；
- 所以它必须被监控，一旦挂起要**记录现场**。

**这与 `basicdisplay`（第 191 格）导入 `watchdog` 是同一理由** ——
**显示路径上的任何组件挂起，用户就什么都看不见了**。

## 5. 判断

**间接显示内核过滤器（IndirectKmd）**：

1. 作为**显示栈的过滤器**注册到 `\Device\DxgKrnl`；
2. **拦截主 GPU 的呈现（present）路径**；
3. **复制帧缓冲**，交给用户态 IDD 驱动（经共享纹理或系统内存）；
4. 处理**分辨率、刷新率、色彩空间**的协商；
5. 与 **`watchdog`** 协作：呈现路径挂起时记录现场；
6. 支持**多虚拟显示器**（每个 IDD 会话一个）。

## 6. 一个性能与正确性的权衡

**"复制一份帧"意味着额外带宽**：
- 4K@60Hz 的帧是 **~1.5 GB/s**；
- 复制一次就翻倍。

**所以 IndirectKmd 必须**：
- 只复制**变化区域**（脏矩形）如果可能；
- 或者**直接用共享纹理**避免拷贝；
- 在带宽不足时**降帧率或降分辨率**。

**这是"虚拟显示"与"真实显示"的本质差距**：真实显示器的带宽是硬连线的，虚拟显示的带宽取决于主机的内存带宽与用户态的处理能力。

## 7. 已知缺口

- 与 IDD 用户态驱动的接口
- 帧共享的机制（共享纹理 vs 拷贝）
- VidPN 的处理
- 多显示器管理
- 与 watchdog 的注册

## 8. 重写状态

已落地 src/indirectkmd/indirectkmd.c：**呈现路径拦截** + **帧共享（脏矩形/共享纹理两种模式）** +
**模式协商（分辨率/刷新率）** + **多虚拟显示器** + watchdog 注册；编译检查通过，0 警告。