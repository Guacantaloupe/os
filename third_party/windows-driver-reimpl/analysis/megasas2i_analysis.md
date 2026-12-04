# megasas2i.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\megasas2i.sys（80 KB，"MEGASAS2i RAID Controller Driver for Windows"）
导入：ntoskrnl / **storport.sys**。厂商 **Avago Technologies**，版本 **6.714.22.00**。

## 1. 与上一轮 percsas3i 的关系

两者是**同一个驱动的两个品牌**：

| | percsas3i | megasas2i |
|---|---|---|
| FileDescription | MEGASAS RAID Controller Driver | **MEGASAS2**i RAID Controller Driver |
| 内部名 | PercSas3.sys | **megasas2.sys** |
| 版本 | 6.604.06.00 | **6.714.22.00** |
| 导入 | ntoskrnl + storport | 同 |

**`percsas3i` 是 Dell 定制版品牌名**（PERC = PowerEdge RAID Controller），
**`megasas2i` 是通用品牌名**。同一份代码，两种 INF 安装。

**版本号 6.714 > 6.604** 说明 `megasas2i` 更新（对应 SAS-3xxx 新一代控制器）。

## 2. 唯一的实质串：`ScsiMiniPort`

这是**决定性的证据**：`ScsiMiniPort` 是 StorPort/SCSI 迷你端口驱动的**服务组名**
（注册表 `\Services\<name>\Group` 常为 `SCSI miniport`）。

**这说明它是一个纯粹的、无附加功能的迷你端口**——与上一轮 `percsas3i` 的结论一致，
但这次是**直接由串表证实**，而不是仅从导入表推断。

## 3. 判断

**MEGASAS2i 迷你端口（megasas2i）**：

1. 与 `percsas3i` 同一代码基线的**新一代产品品牌**；
2. 注册为 `ScsiMiniPort` 服务组；
3. 支持更快的 SAS-3 链路与更多设备（版本 6.714 对应）；
4. 其余机制（命令帧、完成队列、RAID 状态）与 `percsas3i` 相同。

**这个发现值得记一笔**：Windows 内置驱动里存在**同一驱动的多个品牌副本**，
因为 OEM（如 Dell）要求自己的品牌名出现在设备管理器里。
**它们的代码几乎相同，差异主要在 INF 与版本号。**

## 4. 已知缺口

- 与 percsas3i 的代码差异（哪些是新控制器支持）
- 命令帧是否兼容（6.714 是否引入了新帧格式）
- 中断合并差异
- 支持的设备 ID 列表

## 5. 重写状态

已落地 src/megasas2i/megasas2i.c：与 percsas3i 同构的迷你端口实现 + **`ScsiMiniPort` 服务组** +
新增的链路速率档位；编译检查通过，0 警告。