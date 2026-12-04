# condrv.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\condrv.sys（"Console Driver"）

## 1. 形态

- FileDescription：Console Driver
- 导入：**只有 1 个 DLL** —— ntoskrnl.exe
- 串表（**全是设备名**，这就是整个驱动的接口面）：
  `\Connect`、`\KernelConnect`、`\Reference`、`\Input`、`\Output`、`\Server`、
  `\Console`、`\CurrentIn`、`\CurrentOut`、`\ScreenBuffer`、`\Broker`、`\Display`

## 2. 导入表 -> 机制

1. **设备命名空间**：这些串全部是 `\Device\ConDrv\` 下的子设备名（每次连接创建一对）
2. **容器感知**：`PsGetCurrentServerSilo`、`PsIsSystemProcess`、`PsGetProcessWow64Process`
   → 控制台按 **silo（容器）** 隔离，且要处理 32 位（Wow64）请求方
3. **进程上下文**：`KeStackAttachProcess`/`KeUnstackDetachProcess`、`IoGetRequestorProcess`、
   `PsGetCurrentProcess`、`PsInitialSystemProcess`
   → 控制台 I/O 必须在**目标进程地址空间**里操作（屏幕缓冲是用户态内存）
4. **用户缓冲**：`MmUserProbeAddress`、`ExGetPreviousMode`、`MmProbeAndLockPages`、
   `IoAllocateMdl`/`MmBuildMdlForNonPagedPool`/`MmUnlockPages`、`ExRaiseDatatypeMisalignment`
   → 读写直接锁用户页，不做拷贝
5. **权限**：`SePrivilegeCheck` + `SeExports`（`\KernelConnect` 需要特权）
6. **锁**：pushlock 共享/独占（连接表）
7. **系统全局数据**：**`RtlSetSystemGlobalData`**——设置全局共享的控制台状态（如会话隔离标志）
8. 特性门与诊断：Rtl*Feature* 七件套

## 3. 判断

控制台驱动（condrv）：

1. 建 `\Device\ConDrv`，每次客户端连接创建 **`\Connect`** 子设备（句柄对：Input/Output）；
2. `\KernelConnect` 供内核/特权组件使用，需 `SePrivilegeCheck`；
3. `\Server` 是 **conhost** 侧；`\Reference`、`\Broker`、`\Display` 是三者分离架构的三条通道
   （conhost 进程、broker 进程、显示驱动）；
4. `\ScreenBuffer`/`\CurrentIn`/`\CurrentOut` 是句柄继承与激活的入口；
5. 控制台按 **silo** 隔离（`PsGetCurrentServerSilo`），所以容器里的控制台互不可见；
6. 屏幕缓冲是用户态内存，驱动用 MDL 锁页直接访问，并用 `KeStackAttachProcess` 切到目标进程。

这解释了 Windows 控制台的三进程架构：**客户端进程 ↔ conhost ↔ OpenConsole/显示**，
全部通过 condrv 的子设备通道通信。

## 4. 已知缺口

- 各子设备的 IOCTL 集合（`\Connect` 的输入/输出模式协商）
- 屏幕缓冲的共享内存布局
- Broker 通道协议（窗口消息转发）
- Wow64 请求的转换细节
- silo 隔离的具体判定

## 5. 重写状态

已落地 src/condrv/condrv.c：`\Device\ConDrv` + **12 个子设备名** + 连接对象（输入/输出句柄对）+
silo 感知 + **MDL 锁用户页** + `KeStackAttachProcess` 上下文切换 + 特权检查 + pushlock；
编译检查通过，0 警告。