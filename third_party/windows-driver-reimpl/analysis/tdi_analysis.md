# tdi.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\tdi.sys（"TDI Wrapper" 10.0.26100.9818）
无 Group。导入：ntoskrnl + **NDIS.SYS**。串表几乎没有内容（只有 `\Linkage` 与 `Services\` 前缀）。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **TDI Wrapper** |
| 导入 | 2 个 DLL：ntoskrnl + **NDIS** |
| 串表 | `\Linkage`、`\Registry\Machine\System\CurrentControlSet\Services\`（**TDI 服务的标准注册表位置**） |

## 2. 它就是 TDI 的"实现库"

`tdi.sys` 不是设备驱动，而是**导出库**：本项目的三个驱动都导入它——
`netbios`（2 个：`TdiRegisterPnPHandlers`/`Deregister`）、
`tdx`（9 个：`TdiRegisterProvider`/`TdiRegisterDeviceObject`/`TdiRegisterNetAddress`/…）、
`afd`（TDI 请求构造）。

**一个驱动只需导入 `tdi.sys` 的几个函数，就能获得完整的 TDI 语义** —— 这正是"Wrapper"的含义。

## 3. 导入表 -> 它自己做的事

1. **把 TDI 请求映射到 NDIS**：这是唯一的下层依赖（NDIS），所以 TDI 的"传输"最终落到 NDIS 上；
2. **预留映射地址**（与 `lltdio` 同一套）：`MmAllocateMappingAddress`/`MmMapLockedPagesWithReservedMapping`/
   `MmUnmapReservedMapping`/`MmFreeMappingAddress` + `IoBuildPartialMdl`
   → 把分散的 MDL 映射到一段连续地址（TDI 请求的缓冲拼装）
3. **注册表**：按 `Services\<name>\Linkage` 找到服务的绑定（`\Linkage` 串）——
   这是 TDI 时代"协议绑定"的机制：服务通过 `Linkage` 键声明它绑定哪些适配器；
4. **32/64 位**：`IoIs32bitProcess` + `RtlxAnsiStringToUnicodeSize`（TDI 请求结构在老接口里含指针）
5. **错误日志**：`IoAllocateErrorLogEntry`/`IoWriteErrorLogEntry`
6. **工作项**：`ExQueueWorkItem`（TDI 某些操作要延迟到 PASSIVE_LEVEL）

## 4. 判断

**TDI 包装库（tdi.sys）**：

1. 导出 `TdiBuild*` 系列请求构造器与 `TdiRegister*` 注册器；
2. 内部把 TDI 请求转成 NDIS 操作（这是 TDI 能被 WFP 时代保留的原因：它最终仍走 NDIS）；
3. 用 `Linkage` 键解析服务绑定（TDI 的"绑定"是注册表驱动而非 API 驱动）；
4. 请求缓冲用预留映射地址拼装；
5. 处理 32/64 位调用方。

## 5. 已知缺口

- `TdiBuild*` 的完整导出清单与各自结构
- TDI 请求到 NDIS 的具体转换
- Linkage 键的解析与绑定状态机
- 预留映射的大小与复用
- 导出表内容（本轮只取了导入表）

## 6. 重写状态

已落地 src/tdi/tdi.c：**预留映射地址池（分配/映射 MDL/解映射/释放）** + **Linkage 键解析骨架** +
**32 位调用方处理** + **TDI 请求构造入口表** + 错误日志 + 工作项；编译检查通过，0 警告。