# pciide.sys 逆向分析记录（符号优先）

目标文件：`C:\Windows\system32\drivers\pciide.sys`（63.3 KB，"Generic PCI IDE Bus Driver" 10.0.26100.9974）
`.text` 仅 2679 字节；公开 PDB 只给出 **6 个真函数**。

## 一、身份与导入

**PciIdeX 迷你端口**：为 `pciidex.sys`（IDE 控制器总线驱动）提供一个"通用控制器"实现。

导入表**只有 2 个函数，且都来自 `PCIIDEX.SYS`**：

```
PciIdeXGetBusData   (hint 0x3c)   —— 读控制器 PCI 配置/总线数据
PciIdeXInitialize   (hint 0x3d)   —— 注册迷你端口回调集
```

## 二、全部函数（PDB）

| 符号 | 地址 | 推测职责（由名字直接给出） |
|---|---|---|
| DriverEntry | 0x1020 | 填回调表并调 `PciIdeXInitialize` |
| GenericIdeChannelEnabled | 0x1050 | 该 IDE 通道是否存在/使能 |
| GenericIdeGetControllerProperties | 0x1130 | 控制器能力（时序/模式/端口地址） |
| GenericIdeUdmaModesSupported | 0x12b0 | 支持的 UDMA 模式位图 |
| GenericIdeUseDma | 0x1300 | 是否对该通道启用 DMA |
| （其余） | 0x1310+ | `_GSHandlerCheck`、CFG 蹦床、`memset` 变体等编译器产物 |

另有全局 `_isa_info`(0x4040)、`_uma_functions`(0x6020)、`HotPatchSpareGlobals`(0x4080)。

## 三、契约

这是一个**四回调迷你端口**：

```c
BOOLEAN ChannelEnabled(controller, channel);
VOID    GetControllerProperties(controller, channel, properties);
ULONG   UdmaModesSupported(controller, channel);
BOOLEAN UseDma(controller, channel);
```

`DriverEntry` 把它们装进 PciIdeX 的接口结构并调用 `PciIdeXInitialize(DriverObject, RegistryPath, interface)`；
`PciIdeXGetBusData` 用于在 `GetControllerProperties` 里读 PCI 配置空间（例如 IDE 主/次通道的
command block / control block 基址、subclass 判断）。

## 四、已知缺口

- `PciIdeXInitialize` 的接口结构字段布局（PciIdeX 私有头 `pciidex.h` 未随 MinGW DDK 提供）
- `GenericIdeGetControllerProperties` 里对 PCI 配置寄存器的具体读取偏移（0x08 revision、0x09 prog-if、0x10/0x14 BAR 等）未逐条读
- `_isa_info` / `_uma_functions` 两个全局的用途
- UDMA 模式表的取值

## 五、重写状态

已落地 `src/pciide/pciide.c`：四回调 + `DriverEntry` 注册 + 本地声明的 PciIdeX 接口；编译检查通过，0 警告。

## 迷你端口回调地址（PDB 实证，第 57 轮补录）

| 分组 | 符号 | RVA |
|---|---|---|
| 迷你端口回调 | GenericIdeChannelEnabled | 00000001`40001050 |
| 迷你端口回调 | GenericIdeGetControllerProperties | 00000001`40001130 |
| 迷你端口回调 | GenericIdeUdmaModesSupported | 00000001`400012b0 |
| 迷你端口回调 | GenericIdeUseDma | 00000001`40001300 |
| Driver/端口 | DriverEntry | 00000001`40001020 |
| Driver/端口 | _imp_PciIdeXGetBusData | 00000001`40006000 |
| Driver/端口 | _imp_PciIdeXInitialize | 00000001`40006008 |
| Driver/端口 | PCIIDEX_NULL_THUNK_DATA | 00000001`40006010 |
| Driver/端口 | _IMPORT_DESCRIPTOR_PCIIDEX | 00000001`400061a0 |
| Driver/端口 | GsDriverEntry | 00000001`40007010 |
