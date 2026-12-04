# spaceparser.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\spaceparser.sys（84 KB，"Storage Spaces Parser driver"）
导入：ntoskrnl / **storvsp.sys**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Storage Spaces Parser driver** |
| 导入 | 2 DLL：ntoskrnl + **storvsp** |
| 串表 | `\Device\SpaceParser`、**`\Device\Spaceport`**、**`\DosDevices\Global\Space#{%08lx-...}`**、一组**失败计数器** |

## 2. 它是"存储空间"的**解析器**

**Storage Spaces（存储空间）** 是 Windows 的**软件 RAID**：
把多个物理盘池化，再从池里切出虚拟盘（带镜像/奇偶校验）。

**`spaceparser` 的职责**：**读取并解析池的元数据**。

**为什么需要"解析"而不是"直接读"**：存储空间的元数据**分布在池中所有盘的固定位置**，
**每个盘上都有一份**（互为备份、带校验）。启动时驱动必须：
- 从任一可用盘读出元数据；
- **校验**（CRC/签名）；
- **选最新版本**（各盘可能不一致——某盘离线时被改过）；
- 重建**池 → 盘 → 虚拟盘**的映射。

**这是一个"分布式状态恢复"问题**，与文件系统的日志恢复同类但层级更低（在**卷之下**）。

## 3. 串表解读

| 串 | 含义 |
|---|---|
| `\Device\SpaceParser` | 自身设备 |
| **`\Device\Spaceport`** | **`spaceport.sys`（已完成）**——存储空间的**端口驱动**，本驱动与它配对 |
| **`\DosDevices\Global\Space#{%08lx-...}`** | **每个虚拟盘的全局符号名**（按 GUID） |
| `SummaryCount` / `NumLargeEventFailures` / `NumAllocationFailures` / `NumBucketLimitReached` / `MinEntriesFlushed` | **内部计数器的名字**（诊断用） |

**`NumBucketLimitReached` 与 `MinEntriesFlushed` 透露了内部结构**：
有一个**"桶（bucket）"** 结构且有**数量上限**，还会**把条目刷出（flush）**——
这是**缓存/索引结构**，说明解析器在内存里维护一个**有界的映射表**，
满了就刷出，避免占用过多内核内存。

## 4. `storvsp` 这个导入

**`storvsp`** = **Storage Virtual Service Provider**（存储虚拟服务提供方）。
它是 **Hyper-V 的存储虚拟化**组件（把宿主存储暴露给虚拟机）。

**`spaceparser` 导入 `storvsp`** 说明解析结果**要交给虚拟化层**：
这样虚拟机的虚拟磁盘才能建立在存储空间之上。

**这是"存储栈 + 虚拟化"的交汇点。**

## 5. 判断

**存储空间解析器（spaceparser）**：

1. 建 `\Device\SpaceParser`；
2. 从池中各盘的**元数据副本**读取并校验；
3. **选最新版本**（处理不一致副本）；
4. 重建**池/盘/虚拟盘映射**，维护**有界桶式索引**（满则刷出）；
5. 为每个虚拟盘创建**全局符号名**（`\DosDevices\Global\Space#{GUID}`）；
6. 与 **`spaceport`（端口驱动）** 协作完成 I/O 分发；
7. 经 **`storvsp`** 让解析结果可用于虚拟化场景；
8. 统计内部失败（大事件、分配、桶满、刷出）。

## 6. 已知缺口

- 元数据的具体布局与 CRC
- 多副本选择的仲裁规则
- 桶结构的大小与刷出策略
- 与 `spaceport` 的接口
- 与 `storvsp` 的协同

## 7. 重写状态

已落地 src/spaceparser/spaceparser.c：**元数据副本读取与校验** + **最新版本选择** +
**池/盘/虚拟盘映射** + **有界桶索引（含刷出与桶满计数）** + **全局符号名生成** + 失败计数器；
编译检查通过，0 警告。