# basicrender.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\basicrender.sys（76 KB，"Microsoft Basic Render Driver"）
导入：ntoskrnl / **HAL**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Microsoft Basic Render Driver** |
| 导入 | 2 DLL：ntoskrnl + **HAL** |
| 串表 | **`\Device\DxgKrnl`**、**`WarpSupportHybridDiscrete`**、**`WarpOverrideWDDMVersion`**、`TdrDelay`、`3DNode%02X`、`GraphicsDrivers` |

## 2. 它就是 **WARP** 的内核入口

**WARP（Windows Advanced Rasterization Platform）** 是微软的**软件光栅化器**：
当没有可用的 GPU（虚拟机、远程桌面、驱动崩溃后的恢复场景），
D3D 的绘制由 **CPU 完成**。

**`WarpSupportHybridDiscrete` / `WarpOverrideWDDMVersion`** 这两个串直接点出了 WARP。

`basicrender` 是 **D3D 的"最后一道防线"**：
- GPU 驱动没装 → 用 WARP 渲染；
- 远程桌面会话 → 用 WARP（GPU 不在会话里）；
- 虚拟机 → 用 WARP（虚拟 GPU 可能不支持全部特性）。

## 3. 它与 `dxgkrnl` 的关系

`\Device\DxgKrnl` 这个串说明它**与 DXGI 内核（`dxgkrnl.sys`）通信**：
`dxgkrnl` 是图形子系统的核心（适配器枚举、内存分配、调度），
`basicrender` 作为**一个"显示适配器"注册到 `dxgkrnl`**。

**所以它伪装成一个 GPU 适配器**——只不过这个"GPU"是 CPU 模拟的。
这与 `swenum`（伪装成总线）、`tsusbhub`（伪装成 USB 集线器）是**同一类手法**：
**用一个软件实体冒充硬件实体，让上层框架不加修改地工作。**

## 4. 串表其余

| 串 | 含义 |
|---|---|
| `GraphicsDrivers` | 图形驱动的注册表根 |
| `TdrDelay` | **TDR（超时检测与恢复）** 的延迟 |
| `3DNode%02X` | 引擎节点命名（D3D 的 node 概念，多引擎/多 GPU） |
| `\...\Services\DXGKrnl` | DXGI 内核服务路径 |

**`TdrDelay` 出现在这里很有意义**：即使渲染在 CPU 上，**TDR 依然适用**。
WARP 卡住（比如死循环的着色器）同样会触发 TDR 恢复，因为恢复机制在 `dxgkrnl` 层，
不属于 GPU 驱动。

## 5. 判断

**基础渲染驱动（basicrender）**：

1. 作为 **WARP 的内核适配器**注册到 `\Device\DxgKrnl`；
2. 实现 D3D 的**软件光栅化**（顶点处理、光栅化、像素着色全部在 CPU）；
3. 支持 WDDM 的适配器接口（内存分配、命令提交、同步）；
4. 遵循 `TdrDelay` 的超时语义（尽管不涉及真实硬件）；
5. **作用域**：无 GPU 时的降级、远程会话、虚拟机、GPU 驱动崩溃后的恢复。

**本驱动的价值在于"保证图形永远可用"**：
即使所有 GPU 驱动都失效，Windows 桌面仍然能画出来（只是慢）。

## 6. 已知缺口

- WARP 的光栅化实现（这是庞大的软件）
- 与 `dxgkrnl` 的适配器接口细节
- WDDM 版本覆盖（`WarpOverrideWDDMVersion`）
- 节点/引擎的调度
- 性能相关的降级策略

## 7. 重写状态

已落地 src/basicrender/basicrender.c：**软件适配器注册** + **引擎节点模型（3DNode）** +
**光栅化管线骨架（顶点→光栅→像素）** + **TDR 语义** + WARP 覆盖选项；编译检查通过，0 警告。