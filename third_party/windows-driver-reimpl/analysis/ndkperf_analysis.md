# ndkperf.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ndkperf.sys（81 KB，**FileDescription 为空**）
导入：ntoskrnl / **HAL** / **NETIO**。

## 1. 形态：FileDescription 是空的

| 证据 | 实测 |
|---|---|
| FileDescription | **（空）** —— 本项目第一次见到 |
| 导入 | 3 DLL：ntoskrnl + HAL + **NETIO** |
| 串表 | **`\Device\RDMAPerf`**、`\DosDevices\RDMAPerf`、SDDL + 两条安全 API |

**没有 FileDescription 本身就是信息**：说明它**不是面向用户的产品组件**，
而是**测试/内部工具**——这类二进制往往缺少完整的版本资源。

## 2. `RDMAPerf` 这个设备名说明了全部

**RDMA 性能测试**。结合驱动名 `ndkperf`：
**NDK = Network Direct Kernel**（Windows 的 RDMA 内核接口）。

**所以它是 RDMA 的内核性能测量驱动**：让测试工具在内核里直接发起 RDMA 操作并测量延迟/带宽，
**绕过用户态开销**得到干净的硬件数字。

**它与第 176 格 `winverbs` 是同族**：
`winverbs` 提供**功能性** verbs（应用用来真正传数据），
`ndkperf` 提供**测量性**入口（用来量性能）。

## 3. 为什么性能测试要进内核

**用户态测 RDMA 会被三件事污染**：
1. **系统调用开销**（每次 post send 一次陷入）；
2. **调度延迟**（用户线程可能被抢占）；
3. **页错误**（注册内存时的缺页）。

**内核测试驱动**能在这三项都最小的情况下测出**硬件与驱动的真实上限**。

**代价**：内核测试驱动**极危险**（一个 bug 就是蓝屏），所以它：
- **只给 SYSTEM/Administrators**（SDDL）；
- **每个 IOCTL 再校验**（`IoValidateDeviceIoControlAccess`）；
- 通常**不默认加载**。

## 4. 判断

**RDMA 性能测试驱动（ndkperf）**：

1. 建 `\Device\RDMAPerf`，ACL 仅 SYSTEM/Administrators + 每 IOCTL 校验；
2. 通过 **NETIO/NDK** 接口在内核里发起 RDMA 操作；
3. 测量**延迟**（单次 post 到完成）与**带宽**（持续传输）；
4. 可能测**队列深度变化**下的表现（RDMA 的核心性能变量）；
5. 用 **HAL** 取高精度时间戳（性能测量必需）；
6. 结果通过 IOCTL 返回给测试工具。

## 5. 一个观察：`HAL` 在这里的用途

与 `winverbs` 不同，`ndkperf` 导入 **HAL**。
理由：**性能测量需要 `KeQueryPerformanceCounter` 这类高精度计时**，
而 `winverbs` 只做功能，不需要。

**导入表的差异精确对应职责差异** —— 这是本项目反复验证的方法。

## 6. 已知缺口

- 测量的具体指标
- NDK 接口的调用方式
- 与 winverbs 的关系（是否共用 verbs）
- 测试参数的配置
- 为什么没有 FileDescription

## 7. 重写状态

已落地 src/ndkperf/ndkperf.c：**RDMA 操作发起骨架** + **延迟/带宽测量（HAL 高精度计时）** +
**队列深度参数** + **SDDL + 每 IOCTL 校验**；编译检查通过，0 警告。