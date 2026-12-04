# wof.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\wof.sys（295 KB，"Windows Overlay Filter" 10.0.26100.9974）
.text 72359 字节，PAGE 段 0x1ce26。无 INF；服务 Group = **FSFilter Compression**，Start=0（boot），DependOnService=FltMgr。

## 1. 形态

- FileDescription：Windows Overlay Filter
- 导入：**3 个 DLL** —— ntoskrnl(**168**) + FLTMGR(**79**) + **cng(8：SHA-256)**

## 2. 导入表 -> 机制

1. **压缩引擎来自 Rtl**：`RtlCompressBuffer`、**`RtlDecompressBufferEx`**、**`RtlDecompressFragment`**、
   `RtlGetCompressionWorkSpaceSize` —— Windows 自带压缩格式（XPRESS/LZX 族），
   **`RtlDecompressFragment` 支持部分解压**（读文件中间一段时不必解全部）
2. **完整性**：cng 的 `BCryptCreateHash/HashData/FinishHash/GetProperty`（**SHA-256**）+
   `WimOverlay.dat`/`.new`/`.backup` + `...\WOF\Providers\WIM\IntegrityFiles`
   → 压缩数据带哈希校验，**WIM 提供方**维护完整性文件清单
3. **minifilter 全套（79 个 Flt*）**：FltAttachVolume/FltOpenVolume（**主动打开卷**）、
   实例/流/流句柄/文件/事务五层上下文、FltReadFile/FltWriteFile/FltQueryInformationFile、
   **FltVetoBypassIo**（"Bypass not supported on WOF compressed file"）、
   **FltAddOpenReparseEntry**（重解析点）、事务（FltEnlistInTransaction）
4. **数据映射**：ZwCreateSection + **MmMapViewOfSection/UnmapViewOfSection**、
   MmMapLockedPagesSpecifyCache → 解压数据可直接映射给用户
5. **索引**：AVL 通用表 + 位图（`RtlSetBit`/`RtlTestBit`/`RtlFindNextForwardRunClear`）→ 已压缩块位图
6. **其它**：`ZwUpdateWnfStateData`（状态发布）、`IoGetSiloParameters`（容器感知）、
   `KeExpandKernelStackAndCalloutEx`、Wil 七件套、ETW + WMI

## 3. 串表

```
WimOverlay.dat   WimOverlay.new   WimOverlay.backup
:WofCompressedData                          ← NTFS 备用数据流
Bypass not supported on WOF compressed file
Bypass not supported due to failing to find or create file/stream context
\REGISTRY\...\SERVICES\WOF\Providers\WIM\IntegrityFiles
CI\WIMIntegrity\DisableKdBreak
$Extend\$Reparse:$R:$INDEX_ALLOCATION
\Device\CNG          \Device\BitLocker\%s
\Device\Ramdisk{d9b257fc-684e-4dcb-ab79-03cfa2f6b750}
SHA256               \System Volume Information\
```

## 4. 判断

**WOF（Windows Overlay Filter）**：文件级透明压缩。

1. 挂载在 **FSFilter Compression** 高度（boot 启动，最早可用之一）；
2. 文件被压缩后，压缩数据放在 **`:WofCompressedData` 命名流**里，**文件本体仍是逻辑大小**
   （所以 `dir` 显示原大小，但磁盘占用小）；
3. 读取时：从命名流读压缩块 → `RtlDecompressBufferEx` 解压；
   **读中间片段**时用 `RtlDecompressFragment` 只解需要的部分；
4. 压缩状态用**位图**记录哪些块已压缩，AVL 表按文件索引；
5. **SHA-256 完整性**：`WimOverlay.dat` 与 `IntegrityFiles` 清单保证压缩数据未被篡改；
6. **禁止 bypass IO**（否则应用绕过过滤读到压缩原始字节，得到乱码）；
7. 与 BitLocker/CNG 交互（`\Device\CNG`、`\Device\BitLocker\%s`）；
8. 支持事务（FltEnlistInTransaction），压缩操作可回滚。

## 5. 已知缺口

- WIM 提供方的压缩格式细节（块大小、头结构）
- 位图与 AVL 表的条目布局
- IntegrityFiles 的清单格式
- 与 BitLocker 的交互点
- FltAddOpenReparseEntry 的用途（重解析点与压缩共存）

## 6. 重写状态

已落地 src/wof/wof.c：minifilter 注册 + **压缩状态位图** + **Rtl 压缩/解压调用（含片段解压）** +
**SHA-256 完整性校验** + **`:WofCompressedData` 流名** + **bypass IO 否决** + WIM 完整性清单骨架；
编译检查通过，0 警告。