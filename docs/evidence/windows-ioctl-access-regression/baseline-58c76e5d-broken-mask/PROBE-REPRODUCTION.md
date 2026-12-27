# 基线（未修正 `58c76e5d` 掩码）两类失败模式的 OS 内复现证明

本文件说明如何在 QEMU 内、由**未修改 `58c76e5d` 打包出的 broken-mask runner** 复现 deepseek 要求保留的两类失败（不是只靠文字推断）：

1. 合法的 `METHOD_BUFFERED + FILE_READ_ACCESS` IOCTL 被拒；
2. 非 `METHOD_BUFFERED`（`IN_DIRECT`/`OUT_DIRECT`/`NEITHER`）且 `Access = FILE_ANY_ACCESS(0)` 的 IOCTL 被放行并**真正进入 guest 回调**。

## 来源与隔离保证

- broken-mask runner 直接取自未修改 `58c76e5d` 基线运行 `build/windows-ioctl-access-qemu/20261225-060508-792/esp/ioctl-access-runner.elf`，并与该次基线 `build-evidence.txt` 中记录的哈希逐项核对一致：
  - runner SHA-256：`9c90bbcb1e8a8a3eebeddb601b889ce29fea5c4e5f8b9ed2a6f8fc7170dcb61f`（哈希来自 `shims.c` 宏 `(0x03U << 14U)` + `runner.c` `(control_code & (3U << 14U))` 未修改的状态）。
  - fixture `.sys` SHA-256：`d7015cc642fe25e73c13cf3c0da724fac99f00f62dabce5e9621e5378ebb8626`。
  - 驱动 manifest `ioctl-access.manifest` 和模块镜像 tag 原样沿用基线运行。
- 探针客户端源码：`tests/fixtures/windows_ioctl_access_baseline_probe_client.c`（独立文件，**不进任何正常测试脚本**，正常严格门禁客户端 `kernel/user/windows_ioctl_access_client.c` 完全未变）。
- 探针运行使用私有 ESP 拷贝并运行 `scripts/make-limine-config.js` 重算全部 **41 个**启动路径的 BLAKE2b-512 哈希；使用干净 `kernel.elf`（SHA-256 `ec639a29be0a431e7f5d828c3740d8202aa90eff1670789cc6075f1c278b1688`），QEMU 参数与正式脚本相同（`q35`、1024 MB、4 vCPU、TCG、OVMF、`-no-reboot -no-shutdown`）。
- 探针 ELF SHA-256：`bbf06ee1cd89effb2a1685bf2b2e1f3e68b0b41667a5a5f362854f9008ed4070`。
- 探针完整串口文件：`nonbuffered-dispatched-probe-serial.log`（SHA-256 `17b7946b38ed390da326bd3842bca9005abada0f7b48de96723685ba179b115d`）。

## OS 内实际串口输出（本次实测原文）

```text
M9-OK
M10 driver isolation active
[user:win-ioctl-acc] windows IOCTL access baseline probe: starting
[user:WdmIoctlAccess] windows-driver-compat: DriverEntry completed; guest isolated
[user:WdmIoctlAccess] windows-driver-compat: endpoint request service active
[user:win-ioctl-acc] baseline probe positive buffered read access status = 3221225485
[user:win-ioctl-acc] baseline probe guest unexpected method count before = 0
[user:win-ioctl-acc] baseline probe guest unexpected method count after = 3
[user:win-ioctl-acc] baseline probe non-buffered guest reply status 0 = 3221225488
[user:win-ioctl-acc] baseline probe non-buffered guest reply status 1 = 3221225488
[user:win-ioctl-acc] baseline probe non-buffered guest reply status 2 = 3221225488
[user:win-ioctl-acc] baseline probe: positive FILE_READ_ACCESS buffered rejected confirmed
[user:win-ioctl-acc] baseline probe: non-buffered Access=0 dispatched into guest confirmed
[user:win-ioctl-acc] baseline probe: BOTH broken mask failure modes reproduced
```

## 两条证据各自证明了什么

- 第一条：`positive buffered read access status = 3221225485`（`0xC000000D` `STATUS_INVALID_PARAMETER`）出现在 runner 回复中，对应合法 buffered 读访问 IOCTL 被错误的 Access 掩码拒绝。
- 第二条：三个非 `METHOD_BUFFERED` 且 `Access=0` 的请求返回的是 **`3221225488`（`0xC0000010`）**，这是 fixture **guest 内部非缓冲保护分支**返回的状态（runner 预入口拒绝返回的是 `0xC000000D`）；同时 guest 内部 `UnexpectedMethodCount` 从 **`0` 增至 `3`**。两者同时成立，证明这三个非缓冲 IRP 确实穿过 runner 和 `prepare_dispatch_irp` **进入了 guest 的 `MajorFunction[IRP_MJ_DEVICE_CONTROL]` 回调**（fixture 的保护分支拒绝对其 SystemBuffer 解引用，避免了缓冲/直接 I/O 类型混淆造成更坏后果，但回调被错误派发这一事实已被计数器证实）。

修正掩码后（`0x03`）由默认严格客户端验证相反的正确行为：正向 3 个访问位 IOCTL 全部通过、6 个非缓冲码（含 Access=0）全部被 runner 以 `0xC000000D` 拒绝且 guest 计数不变（见 `../fixed-ioctl-access/`）。
