# bindflt.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\bindflt.sys（203 KB，"Windows Bind Filter Driver" 10.0.26100.9974）
.text 21751 字节，**PAGE 段 96002**（可分页代码是主段的 4 倍——minifilter 的路径处理多在 PASSIVE_LEVEL）。
无 INF；服务元数据：Group=**FSFilter Top**，DependOnService=FltMgr，Start=demand。

## 1. 形态

- FileDescription：Windows Bind Filter Driver
- 导入：3 个 DLL / 178 个函数 —— ntoskrnl(109) + **FLTMGR(62)** + WppRecorder(7)

## 2. 串表把功能直接写成了句子

```
Binds filesystem namespaces to different locations and hides this remapping from the user
Bypass not supported on virtualized file
\BindFltPort
\??\UNC
Microsoft-Windows-Containers-BindFlt / Operational / Debug
```

第一条就是这个驱动的**自我描述**：把文件系统命名空间**绑定/重定向**到别处，并**对用户隐藏**这个重映射。
这是 Windows 容器（尤其 Hyper-V 隔离容器与 AppContainer）能看到同一路径却落到不同宿主机目录的机制。

## 3. 导入表 -> 机制

1. **minifilter 全套（62 个 Flt*）**：FltRegisterFilter/FltStartFiltering、FltCreateCommunicationPort/`\BindFltPort`
   （用户态代理）、FltAllocateContext/Set/Get（实例/流/流句柄三层上下文）、
   **FltCreateFileEx2 + FltFsControlFile**（向目标卷发起自己的 I/O）、
   **FltAdjustDeviceStackSizeForIoRedirection + FltIsIoRedirectionAllowed**（**I/O 重定向**需要调整栈深）、
   **FltVetoBypassIo**（否决 bypass IO —— 虚拟化文件不能让应用绕过过滤）、
   FltQueryInformationByName/FltPerformSynchronousIo/FltDoCompletionProcessingWhenSafe
2. **ECP（额外创建参数）**：FsRtlInsertExtraCreateParameter、FltAllocateExtraCreateParameter(List)、
   Find/Remove/SetEcpListIntoCallbackData、FltIsEcpAcknowledged
   → 在**创建请求本身**上携带重定向指令，而不是在完成后改
3. **silo 全套**：PsGetCurrentSilo/PsGetParentSilo/PsGetJobSilo/PsGetHostSilo/PsIsHostSilo、
   PsAllocSiloContextSlot/PsCreateSiloContext/PsInsertSiloContext/PsGetSiloContext、
   **IoGetSilo**、PsGetProcessPeb/PsGetThreadTeb（看请求方是不是容器内进程）
4. **安全/模拟**：SeCaptureSubjectContext、**SeCreateClientSecurityFromSubjectContext**、
   SeImpersonateClientEx、PsImpersonateClient/PsRevertToSelf、SeTokenIsAdmin、
   SeQueryAuthenticationIdToken、RtlQueryPackageIdentity（**查包身份**——判断是不是 UWP/打包应用）
5. **名称操作**：IoReplaceFileObjectName（**改写 FileObject 的名字**）、FsRtlIsNameInExpression、
   FsRtlDoesNameContainWildCards、FltBuildDefaultSecurityDescriptor
6. **索引结构**：**RtlAvlInsertNodeEx + RtlRbInsertNodeEx/RbRemoveNode**（AVL 与红黑树都在用——
   一个存绑定规则，一个存活动流）
7. **其它**：IoSetShadowFileInformation（影子文件）、IoIsFileObjectIgnoringSharing、
   IoGetTransactionParameterBlock（事务）、lookaside（NPaged+Paged 双套）、rundown、fast mutex

## 4. 判断

**绑定过滤器（bindflt）**：容器/沙箱的路径重定向 minifilter。

1. 在 FSFilter Top 高度挂载（**在大多数过滤器之上**），所以能看到最终路径；
2. 创建请求带 ECP 进来时，读 ECP 里的重定向指令，把目标换成宿主侧真实位置；
3. 用 `IoReplaceFileObjectName` 改写文件对象名，使**上层看不到重定向**；
4. 用 silo 上下文判断请求方属于哪个容器，不同容器映射不同；
5. 用 `RtlQueryPackageIdentity` + 令牌查询判断是否为打包应用，决定是否允许重定向；
6. **`FltVetoBypassIo`**：虚拟化文件禁止 bypass IO（否则应用绕过过滤直接读原始数据）；
7. 通过 `\BindFltPort` 与用户态服务通信，接收绑定规则。

## 5. 已知缺口

- 绑定规则的表示与匹配顺序（AVL 键）
- ECP 的 GUID 与结构
- 重定向到 UNC（`\??\UNC`）的路径构造细节
- bypass IO 否决的判定条件
- 与容器运行时的通信协议

## 6. 重写状态

已落地 src/bindflt/bindflt.c：minifilter 注册骨架（Flt* 原型本地声明）+ **绑定规则表（AVL/RB 二选一的链表实现）** +
**ECP 携带重定向指令** + 文件对象改名 + silo 上下文 + 包身份/令牌判定 + **bypass IO 否决** +
通信端口；编译检查通过，0 警告。