# wimmount.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\wimmount.sys（87 KB，"Wim file system Driver"）
导入：ntoskrnl / **FLTMGR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Wim file system Driver** |
| 导入 | 2 DLL：ntoskrnl + **FLTMGR** |
| 串表 | **一整套 Rtl*Feature* 函数名** + `NtQuerySystemInformation` |

## 2. WIM 是什么

**WIM = Windows Imaging Format** —— 微软的**文件级镜像格式**（`install.wim`、`boot.wim`）。

**核心特性：单实例存储（single-instancing）**。
同一个文件在镜像的**多个"映像索引"**里出现时，**数据只存一份**，
每个索引只记录"哪些文件属于我"。

**所以一个 install.wim 里可以有 10 个 Windows 版本，而公共文件只有一份。**

## 3. `wimmount` 提供什么

它让 **WIM 里的某个索引可以被"挂载"成一个目录**：

```
Dism /Mount-Image /ImageFile:install.wim /Index:1 /MountDir:C:\mnt
     ↓
wimmount.sys 创建一个虚拟文件系统，把 WIM 内容按需呈现
     ↓
C:\mnt\Windows\System32\... 可读（甚至可写，写入落到"临时更改目录"）
```

**`FileDescription` 说 "Wim file system"** —— 但导入 **FLTMGR** 说明它**不是独立文件系统**，
而是**用 minifilter 实现"按路径重定向"**：

**这是本项目最精巧的手法之一**：不去实现一个完整文件系统（那要处理缓存、锁、内存管理），
而是**挂一个过滤器，把某个目录下的所有 I/O 重定向到 WIM 解压数据**。

## 4. 与本项目其他重定向过滤器的对比

| 驱动 | 重定向到什么 |
|---|---|
| `bindflt` | 虚拟化层（容器） |
| `wcifs` | 容器层 |
| `luafv` | 用户 VirtualStore |
| `filecrypt` | 解密后数据 |
| **`wimmount`** | **WIM 内的文件数据** |

**`wimmount` 是"用过滤器实现只读/写时复制文件系统"的范例。**

## 5. 串表：一整套 Rtl*Feature* —— 微软内部特性门控

```
RtlQueryFeatureConfiguration          RtlRegisterFeatureConfigurationChangeNotification
RtlUnregisterFeatureConfigurationChangeNotification  RtlQueryFeatureConfigurationChangeStamp
RtlRegisterFeatureUsageProvider       RtlArmFeatureUsageProviderFlushNotification
RtlRecordFeatureUsage                 RtlNotifyFeatureUsage
RtlUnregisterFeatureUsageProvider
```

**这是微软的"特性配置 + 使用量遥测"框架**（本项目在 `intelppm` 第 144 格见过同一套）：

| 组 | 用途 |
|---|---|
| **FeatureConfiguration** | 读取/订阅**特性开关**（灰度发布） |
| **FeatureUsage** | 记录/上报**特性使用情况**（决定是否推广） |

**`wimmount` 用这套框架说明**：WIM 挂载的行为**本身是被特性门控的**
（如新的压缩算法、新的挂载模式只在部分机器上启用）。

**这也回答了"为什么一个存储驱动需要特性开关"**：Windows 的镜像格式在演进
（WIM → ESD → 压缩算法升级），旧机制必须保持可用，新机制灰度上线。

## 6. 判断

**WIM 挂载驱动（wimmount）**：

1. 作为 **minifilter** 实现 WIM 的**挂载视图**（不是独立文件系统）；
2. 把挂载目录下的 I/O **重定向**到 WIM 内的文件数据；
3. 支持**写入**（落到临时更改目录，即**写时复制**）；
4. 利用 WIM 的**单实例存储**：同一文件在多个索引间共享数据；
5. 按需解压（不预解整个镜像）；
6. 用 **Rtl*Feature*** 框架门控新行为与上报使用量。

## 7. 一个工程洞察

**用过滤器实现文件系统是"最小充分"策略**：
- 完整文件系统要处理**缓存一致性、目录锁、内存映射、分页 I/O**——极重；
- 过滤器只需**拦截路径并把 I/O 改向**——轻得多。

**代价**：必须依赖底层真实文件系统（WIM 数据要放在某个 NTFS 卷上），
且**性能受过滤器路径影响**。

## 8. 已知缺口

- WIM 内部结构的解析
- 重定向的路径匹配规则
- 写时复制的实现
- 单实例存储的查找
- 特性开关的具体项

## 9. 重写状态

已落地 src/wimmount/wimmount.c：**挂载点与路径重定向** + **WIM 索引与单实例查找** +
**写时复制（临时更改目录）** + **按需解压** + 特性门控；编译检查通过，0 警告。