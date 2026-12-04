# npfs.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\npfs.sys（117 KB，"NPFS Driver" 10.0.26100.4202）
.text **5815 字节**（更小），PAGE 段 0xb93c。无 INF（inbox；服务组 "File system"，Start=1）。

## 1. 形态

- FileDescription：NPFS Driver
- 导入：**只有 1 个 DLL** —— ntoskrnl(**110 个函数**)
- 串表只有 19 条宽字符，**无人类可读错误文本**

## 2. 导入表 -> 机制

1. 命名空间：Unicode 前缀表四件套 + RtlUpcaseUnicodeString/Char + FsRtlIsNameInExpression +
   RtlPrefixUnicodeString
2. 安全（本项目最完整的一套之一）：SeQueryInformationToken / SeAccessCheck / SeAssignSecurity /
   SeAppendPrivileges / SeSinglePrivilegeCheck / SeOpenObjectAuditAlarm / SeCreateAccessState /
   SeDeleteAccessState / **SeCreateClientSecurity / SeImpersonateClientEx / SeDeleteClientSecurity** /
   SeQuery|SetSecurityDescriptorInfo / RtlConvertSidToUnicodeString / RtlSubAuthoritySid
3. **容器与 AppContainer**：PsGetCurrentSilo / PsGetJobSilo / PsIsHostSilo / PsAttachSiloToCurrentThread /
   PsCreateSiloContext / PsInsertPermanentSiloContext / PsAllocSiloContextSlot +
   **RtlGetAppContainerSidType / RtlGetAppContainerParent**
4. 令牌：PsReferencePrimaryToken / PsReferenceImpersonationToken（引用计数配对）
5. I/O：IoAllocateMdl + MmProbeAndLockPages + MmMapLockedPagesSpecifyCache（管道缓冲）
6. 事件：ExEventObjectType（管道用事件对象做同步）

## 3. 串表

```
\Device\NamedPipe   NamedPipe   LOCAL\
Npfs\Aliases        Npfs\Parameters      CompatFlags
%wZ\%lu-%lu-%lu-%lu
Sessions\%ld\BaseNamedObjects\%wZ\%wZ
Sessions\%ld\AppContainerNamedObjects\%wZ\%wZ\%wZ
```

`Sessions\...\BaseNamedObjects` 与 `AppContainerNamedObjects` 说明**命名管道按会话与 AppContainer 分区**：
AppContainer 里的进程只能看到自己容器内的管道。`%wZ\%lu-%lu-%lu-%lu` 是管道名+四段数字的内部标识。

## 4. 判断

命名管道文件系统驱动：

1. 建 \Device\NamedPipe，管道名进 Unicode 前缀表（大小写不敏感）；
2. **按会话与 AppContainer 分区命名空间**——这是现代 Windows 的隔离基础；
3. 每个管道带安全描述符，服务端用客户端令牌校验，支持模拟；
4. 实例（instance）机制由四段数字标识；
5. 兼容标志 CompatFlags 在 Npfs\Parameters 下，用于修正老应用行为。

## 5. 已知缺口

- 管道对象头与实例结构
- 读写状态机与消息模式/字节模式的差异
- 模拟的确切发生点
- AppContainer 分区的具体判定
- CompatFlags 各位的含义

## 6. 重写状态

已落地 src/npfs/npfs.c：\Device\NamedPipe + Unicode 前缀表 + 对象/实例表 + 客户端令牌检查桩 +
silo/AppContainer 上下文 + 兼容标志；编译检查通过，0 警告。