# Windows 内核布局核验报告（脚本自动生成）

- worktree HEAD：`627bdd76320837a7335af1fb7d427bb84549ff86`
- 自测：`SELF_TEST_PASS`（正身份匹配、错 GUID 拒绝、年龄规则、COFF 探针对照）
- `10.0.26100.9974` PDB 核验状态：**UNVERIFIED_NO_TARGET_RSDS_SUPPLIED**
- IOCTL method mask 当前分支 HEAD 值：`0x3`（官方 CTL_CODE 的 Method 在 bits 0..1，正确掩码 `0x3`；若显示 `0xc000` 则误检了 Access 位）

## 头文件层（LAYER A：官方 WDK 头 / MinGW DDK 头）

| 头来源 | 状态 | 匹配数 | 不匹配数 | 布局缺失数 |
|---|---|---:|---:|---:|
| `mingw-w64-ddk` | `MISMATCH_FAIL` | 42 | 1 | 0 |
| `msys2-mingw64-ddk` | `MISMATCH_FAIL` | 42 | 1 | 0 |
| `microsoft-official-wdk-nuget-headers` | `HEADER_FULL_SHIM_SET_VERIFIED` | 43 | 0 | 0 |

## PDB 层（LAYER B）

| PDB | 绑定 PE FileVersion | GUID 匹配 | 状态 | 匹配数 | 不匹配数 | 布局缺失数 |
|---|---|---|---|---:|---:|---:|
| `ntkrnlmp.pdb` | `10.0.26100.10248` | True | `PDB_LAYOUT_PARTIAL_VERIFIED` | 42 | 0 | 1 |
  - 身份说明：public stripped PDB internal Age 6 > PE RSDS Age 1 (symbol-server post-processing increments internal Age); GUID matches
  - `_IRP` 条件编译子集字段（各定义偏移不冲突，仅部分模块定义包含）：`AllocationProcessorNumber`, `Reserved1`, `Reserved2`, `Tail.Overlay.IrpExtension`

## 跨工具链头文件分歧（MinGW vs 微软官方 WDK）

MinGW wdm.h omits DECLSPEC_ALIGN(MEMORY_ALLOCATION_ALIGNMENT) on _DEVICE_OBJECT (MS WDK km/wdm.h:31922) and _IRP (MS WDK km/wdm.h:32272). Field offsets are unchanged; MinGW alignof=8 rounds sizeof(DEVICE_OBJECT) to 0x148 instead of MS 0x150 and gives alignof(IRP)=8 instead of MS 0x10 (sizeof(IRP)=0xD0 in both). shim uses MS 0x150/0xD0 sizes and MS field offsets, so shim stays authoritative; drivers compiled with MinGW must not embed these structs by value using MinGW alignment/sizeof assumptions.

| 字段/属性 | 微软官方 WDK 头 | MinGW DDK 头 |
|---|---:|---:|
| `DEVICE_OBJECT.alignof` | `0x10` | `0x8` |
| `DEVICE_OBJECT.sizeof` | `0x150` | `0x148` |
| `IRP.alignof` | `0x10` | `0x8` |

### 差异明细（如为 MinGW 行则属上述对齐分歧）：`mingw-w64-ddk`

| 项 | shim 值 | 布局值 | 查询路径 |
|---|---:|---:|---|
| `DEVICE_OBJECT size` (`WINDOWS_DEVICE_OBJECT_SIZE`) | `0x150` | `0x148` | `DEVICE_OBJECT.sizeof` |

### 差异明细（如为 MinGW 行则属上述对齐分歧）：`msys2-mingw64-ddk`

| 项 | shim 值 | 布局值 | 查询路径 |
|---|---:|---:|---|
| `DEVICE_OBJECT size` (`WINDOWS_DEVICE_OBJECT_SIZE`) | `0x150` | `0x148` | `DEVICE_OBJECT.sizeof` |
