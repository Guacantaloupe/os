# intelide.sys 逆向分析记录（符号优先 / 姊妹复用）

目标文件：`C:\Windows\system32\drivers\intelide.sys`（67.4 KB，"Intel PCI IDE Driver" 10.0.26100.9974）
`.text` 5943 字节。

## 与 pciide.sys 的关系

同属 **PciIdeX 迷你端口**族，但多出两个 PCIIDEX.SYS 入口：

| 导入 | pciide | intelide |
|---|---|---|
| `PciIdeXInitialize` (hint 0x3d) | ✔ | ✔ |
| `PciIdeXGetBusData` (0x3c) | ✔ | ✔ |
| `PciIdeXSetBusData` (0x3e) | — | **✔** |
| `PciIdexGetBusLocation` (0x3f) | — | **✔** |

多出的两个说明了差异点：**Intel 控制器需要自己写 PCI 配置空间**（时序/预取寄存器，`SetBusData`），
并且要知道自己在总线上的位置（`GetBusLocation`，用于区分主/从通道与设备槽）。

## 契约

与 pciide 相同的四回调迷你端口（`ChannelEnabled` / `GetControllerProperties` /
`UdmaModesSupported` / `UseDma`），差异在 `GetControllerProperties`：除读 BAR 外还会用
`PciIdeXSetBusData` 写时序寄存器。

## 已知缺口

- Intel 特有的 PCI 配置偏移（timing register、prefetch/Postable 位）未逐条读
- `PciIdexGetBusLocation` 的返回值用法
- UDMA 模式表与 pciide 的差异
- PDB 未在本轮缓存中（结论基于导入表 + 同族推断，标为"姊妹复用"而非逐指令实证）

## 重写状态

已落地 `src/intelide/intelide.c`（由 pciide.c 派生，补齐两个 PciIdeX 入口声明）；编译检查通过，0 警告。
## 迷你端口回调地址（PDB 实证，第 57 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| 迷你端口回调 | PiixIdeChannelEnabled | 00000001`40001050 |
| 迷你端口回调 | PiixIdeGetControllerProperties | 00000001`400010f0 |
| 迷你端口回调 | PiixIdeUseDma | 00000001`40001640 |
| 迷你端口回调 | PiixIdeUdmaModesSupported | 00000001`400019d0 |
| 迷你端口回调 | PiixSpecialTiming | 00000001`40005010 |
| Driver/端口 | DriverEntry | 00000001`40001020 |
| Driver/端口 | _imp_PciIdeXInitialize | 00000001`40007000 |
| Driver/端口 | _imp_PciIdeXGetBusData | 00000001`40007008 |
| Driver/端口 | _imp_PciIdeXSetBusData | 00000001`40007010 |
| Driver/端口 | _imp_PciIdexGetBusLocation | 00000001`40007018 |
| Driver/端口 | PCIIDEX_NULL_THUNK_DATA | 00000001`40007020 |
| Driver/端口 | _IMPORT_DESCRIPTOR_PCIIDEX | 00000001`400071b0 |
| Driver/端口 | GsDriverEntry | 00000001`40008010 |
