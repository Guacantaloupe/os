# IOCTL Method/Access 掩码回归证据（集成基线 `58c76e5d` 上验证）

> 本目录全部是可审查的文本日志与哈希清单，不含微软 PDB 或任何宿主内核/驱动二进制。

## 1. CTL_CODE 事实依据

微软官方头文件三处一致（`um/winioctl.h:269-271`、`shared/devioctl.h:133-135`、官方 WDK `km/wdm.h:7190-7192`）：

```c
CTL_CODE(DeviceType, Function, Method, Access) =
    ((DeviceType) << 16) | ((Access) << 14) | ((Function) << 2) | (Method)
```

- `METHOD_BUFFERED=0`、`METHOD_IN_DIRECT=1`、`METHOD_OUT_DIRECT=2`、`METHOD_NEITHER=3`：Method 在 **bits 0..1**，掩码 `0x03`。
- `FILE_ANY_ACCESS=0`、`FILE_READ_ACCESS=1`、`FILE_WRITE_ACCESS=2`：Access 在 **bits 14..15**，掩码 `0xC000`。

因此集成提交 `58c76e5d` 把 `shims.c` 的 `WINDOWS_IOCTL_METHOD_MASK` 设为 `(0x03U << 14U)` 并把 `runner.c` 检查设为 `(control_code & (3U << 14U))`，实际检查的是 Access 位而非 Method 位。本分支的修复是把二者恢复为 Method 掩码 `0x03U`（并附上官方公式注释）。

## 2. 结果总表

| 阶段 | 分支状态 / 命令 | 结果 | 关键证据 |
|---|---|---|---|
| 未修改 `58c76e5d` Host 模型测试 | 新增测试代码、未改 `shims.c`/`runner.c`；运行 `scripts/test-windows-ioctl-access-host.ps1` | 预期失败（exit 1）：`FAIL line 194: prc == 0`（`method=0` buffered + `access=1` 被错误掩码拒） | `baseline-58c76e5d-broken-mask/host-test-failure.log` |
| 未修改 `58c76e5d` OS QEMU | 用干净 `kernel.elf`（见第 4 节）+ 未改 mask 的 runner/fixture/client：`scripts/test-windows-ioctl-access-qemu.ps1 -BaseEsp ... -Firmware ... -KernelImage ... -SkipHostPreflight` | 预期失败（exit 1）：驱动加载成功，但合法 `FILE_READ_ACCESS` buffered IOCTL（code `2255876`=`0x226C04`）被 runner 拒绝为 `3221225485`（`0xC000000D`），客户端报 `FAIL`、`stage = 10` | `baseline-58c76e5d-broken-mask/serial.log`（SHA-256 `28d09fc9ac7d6ee90c027ce2e9ff5142bad3811ae3658e1b047655638b785df4`） |
| 修正掩码后 Host 模型测试 | 同一分支将两处恢复为 `0x03` 后运行 host 脚本 | PASS：`4x4 Method/Access prepare_dispatch_irp matrix` + guest counter delta `4` | `fixed-ioctl-access/host-model.log` |
| 修正掩码后 OS QEMU（IOCTL 访问位回归） | `scripts/test-windows-ioctl-access-qemu.ps1`（带 `-KernelImage`、含 host 预检） | **PASS**（exit 0，输出 `Windows IOCTL access QEMU PASS`，门禁 `bad=False missing=0 orderErr=`） | `fixed-ioctl-access/serial.log`（SHA-256 `0a201343b2407fa4cfe64186c2e287d6d48ef75731398b9a134077e2781ca828`）、`run.log`、`build-evidence.txt` |
| 修正掩码后 OS QEMU（Round 1 生命周期回归） | 同分支运行 `scripts/test-windows-wdm-lifecycle-qemu.ps1`（带 `-KernelImage`） | **PASS**（exit 0，输出 `Windows WDM lifecycle QEMU PASS`，卸载/exit 0/重启 IOCTL PASS） | `fixed-lifecycle-regression/serial.log`（SHA-256 `0787b70ae6c6ff55798ed2b16d6a6577f777ffc779b6aef4a6482b7a1ee05c13`）、`run.log` |

## 3. 修正后 OS 内关键串口摘录

```text
driver-manager: accepted boot manifest manifest:driver:windows-ioctl-access (id 65040)
driver-manager: accepted boot manifest manifest:driver:windows-ioctl-access-client (id 65041)
M9-OK
M10 driver isolation active
[user:win-ioctl-acc] windows IOCTL access test: starting
[user:WdmIoctlAccess] windows-driver-compat: DriverEntry completed; guest isolated
[user:WdmIoctlAccess] windows-driver-compat: endpoint request service active
[user:win-ioctl-acc] windows IOCTL access test baseline non-stats count = 0
[user:win-ioctl-acc] windows IOCTL access test: FILE_READ_ACCESS buffered IOCTL PASS
[user:win-ioctl-acc] windows IOCTL access test: FILE_WRITE_ACCESS buffered IOCTL PASS
[user:win-ioctl-acc] windows IOCTL access test: FILE_READ_WRITE_ACCESS buffered IOCTL PASS
[user:win-ioctl-acc] windows IOCTL access test guest unknown buffered status = 3221225488
[user:win-ioctl-acc] windows IOCTL access test: guest-reached unknown buffered IOCTL PASS
[user:win-ioctl-acc] windows IOCTL access test non-stats count before rejects = 4
[user:win-ioctl-acc] windows IOCTL access test non-buffered rejected status = 3221225485
[user:win-ioctl-acc] windows IOCTL access test non-buffered rejected count = 6
[user:win-ioctl-acc] windows IOCTL access test: METHOD_IN_DIRECT negative PASS
[user:win-ioctl-acc] windows IOCTL access test: METHOD_OUT_DIRECT negative PASS
[user:win-ioctl-acc] windows IOCTL access test: METHOD_NEITHER negative PASS
[user:win-ioctl-acc] windows IOCTL access test non-stats count after rejects = 4
[user:win-ioctl-acc] windows IOCTL access test: guest callback not entered on non-buffered PASS
[user:win-ioctl-acc] windows IOCTL access test: PASS
```

计数解释：guest 驱动只在**非 `GET_STATS` 的 buffered IOCTL 真正进入回调**时递增 `NonStatsCount`。三个访问位正路径（3 次）+ 一个访问位非零的未知 buffered 函数码（1 次，guest 返回 `0xC0000010`）使计数从 0 变 4；随后 6 个非缓冲方法码全部被 runner 以 `0xC000000D` 拒绝，计数在前后两次 `GET_STATS` 中均保持 `4`，证明这 6 个请求**一次也没有进入 guest 的 dispatch 回调**。

## 4. 内核镜像来源与环境干扰说明（诚实披露）

- 测试时直接执行 `build-x86_64-kernel-isolated.ps1 -LibraryDirectory C:\Users\scree\Desktop\os\build\x86_64` 两次都在到达驱动测试前遇到内核自带 Win32 冒烟 panic（`main.c:1954`，结果 `0x2307ffffbf` 缺 `0x40` 位）。
- 经核对原因：主工作区共享库 **`build/x86_64/lwext4.a` 在 `2026-12-25 00:56:48`** 被另一成员的 WIP 工作重编（对应团队所述 lwext4 VFS symlink 在途改动），而 Round 1 在 `00:20` 构建的 `kernel.elf` 链接的是重编前的 `lwext4.a`。磁盘上已不存在 00:56 前的 `lwext4.a` 归档。
- `kernel/src/` 与 `kernel/include/` 在 `e13bc3c2` 和 `58c76e5d` 之间 `git diff` 为**空**（`git diff --stat e13bc3c2 58c76e5d` 只含 `docs/targets/kimi-windows-handoff.md` 和 `kernel/user/driver_compat_windows_shims.c`）。shim 和 runner 都在用户态 runner ELF（由 packager 从本分支源码现编），不链进 `kernel.elf`；测试客户端是独立 ELF，fixture 是独立 `.sys`。
- 因此上述 QEMU 使用了 Round 1 已验证干净启动的 `kernel.elf`（SHA-256 `ec639a29be0a431e7f5d828c3740d8202aa90eff1670789cc6075f1c278b1688`）作为 `-KernelImage` 输入（脚本会先复制为本次私有副本再重算 Limine BLAKE2b 哈希），每次 QEMU 内均实测通过 Win32 冒烟、`M9-OK`、`M10`。
- 干扰失败的串口日志保留在 `environment-notes/fresh-kernel-linked-wip-lwext4-serial.log`，不隐瞒也不计入驱动通过证据。待 `lwext4.a` 稳定后，去掉 `-KernelImage` 参数重新跑全新隔离内核构建即可作为后续复验。

## 5. 产物与哈希（修正后通过运行）

fixture `ioctl_access.sys`（MinGW-w64 GCC 15.1.0 DDK + `lld-link` PE32+/Native，3 个导入全部注册）：
- SHA-256：`d7015cc642fe25e73c13cf3c0da724fac99f00f62dabce5e9621e5378ebb8626`（修正前后 fixture 未改动，哈希一致）
- 详细编译命令、版本、PE 头与 import 审计见 `fixed-ioctl-access/fixture-build.log`
- 其他 ELF/manifest 哈希见 `fixed-ioctl-access/build-evidence.txt` 和 `fixed-lifecycle-regression/build-evidence.txt`

**运行位置声明**：`.sys` 在本 OS QEMU 客户机内的 Ring 3 DBT runner 中由 DBT 解释器执行（沙箱隔离），不在宿主 Windows 内核运行，也不是 OS Ring 0 内核态执行。Host 测试明确标注为模型测试而非 OS 证据。
