# msfs.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\msfs.sys（95 KB，"Mailslot driver" 10.0.26100.9974）
.text **6775 字节**（本项目最小之一），PAGE 段 0x4927。无 INF（inbox，服务名 Mailslot）。

## 1. 形态

- FileDescription：Mailslot driver
- 导入：**只有 1 个 DLL** —— ntoskrnl(**84 个函数**)
- 串表极少：Mailslot / \Device\Mailslot / MSFS / MSFS.SYS / SubC
  —— **没有人类可读的错误文本，只有状态码**，这正是命名空间驱动的样子

## 2. 导入表 -> 机制

1. 命名空间：**Unicode 前缀表**（RtlInitializeUnicodePrefix / Insert / Find / Remove）+
   RtlUpcaseUnicodeString（**大小写不敏感查找**）+ FsRtlIsNameInExpression（通配）
2. 安全：完整手工描述符（RtlCreateSecurityDescriptor/Acl/AddAccessAllowedAce/SetOwner/SetDacl/
   AbsoluteToSelfRelativeSD/LengthSid）+ **Se 系列全套**（AccessCheck/AssignSecurity/QueryInformationToken/
   OpenObjectAuditAlarm/SinglePrivilegeCheck）+ **模拟组**（SeCreateClientSecurity/SeImpersonateClientEx/
   SeDeleteClientSecurity）→ 服务端操作按**客户端令牌**授权
3. 容器：PsCreateSiloContext / PsInsertPermanentSiloContext（**每个 silo 一个 mailslot 命名空间**）
4. 锁：Ex*PushLock*（命名空间锁）+ KeEnterCriticalRegion
5. 对象：ObReference/DereferenceSecurityDescriptor、ObReferenceObjectByHandle(WithTag)
6. 内存：MmPageEntireDriver / MmResetDriverPaging（**整驱动换页**——极小驱动可整体移出内存）
7. 用户缓冲：MmUserProbeAddress / ProbeForWrite / ExRaiseDatatypeMisalignment

## 3. 判断

邮件槽（mailslot）文件系统驱动：

1. 建 \Device\Mailslot，整个命名空间挂在它下面；
2. 名字在 Unicode 前缀表里查（先转大写），支持通配；
3. 每个 mailslot 带安全描述符，服务端操作用客户端令牌校验；
4. 每个容器（silo）有独立命名空间；
5. 数据是**单向广播式数据报**，写方不等待读方。

## 4. 已知缺口

- mailslot 对象头布局
- 读语义（数据报边界、广播复制给多个读方）
- 模拟的确切发生点
- 整驱动换页的触发条件

## 5. 重写状态

已落地 src/msfs/msfs.c：\Device\Mailslot + **Unicode 前缀表（真实插入/查找）** + 对象表 +
按客户端令牌的访问检查桩 + silo 上下文 + 整驱动换页记录；编译检查通过，0 警告。