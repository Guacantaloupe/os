# DBT 既有池 backing 第二 VA 别名包装函数报告（后续阶段接口准备，未启用）

- 分支：`kimi/dbt-backing-alias-wrappers`（worktree `C:\Users\scree\Desktop\os-kimi-dbt-alias`）
- 基线：`6e5eb91703ac7b733979f861163df1184eba69dd`（`windows-integration-r2` @ R14 合并后，与 MDL 阶段一 `92588675` 解耦，可独立审阅/合并）
- 上游依据：deepseek `023` 第 2 节“原则批准 DBT alias wrappers（后续阶段，非即时启用）”
- **非即时启用保证**：两个新公开函数**在 `kernel/` 生产代码中没有任何调用方**（仅 `driver_compat_dbt.h` 声明、`driver_compat_dbt.c` 实现与 `tests/driver_compat_dbt_host_test.c` 单元测试引用）。本分支未修改 `driver_compat_windows_shims.c`、runner、module 或任何调用点，因此现有 MDL fail-closed 语义、非缓冲 I/O 关闭状态以及所有驱动加载/执行行为与基线 `6e5eb917` 完全一致。
- **全程 QEMU 静默**：未运行任何 QEMU；W3/Wine/SteamSetup 结果不作为本报告证据；`10.0.26100.9974` PDB 仍为 `UNVERIFIED`。

## 1. 改动范围（纯增量，0 删除行）

`git diff --stat`（不含本报告）：
- `kernel/user/driver_compat_dbt.c`：**+44 行，0 删除行**（仅新增 2 个函数定义）。
- `kernel/user/driver_compat_dbt.h`：**+20 行，0 删除行**（仅新增注释与 2 个原型声明；无任何 `struct`/`typedef` 改动，`sizeof(driver_compat_x64_instance_t)` 不变）。
- `tests/driver_compat_dbt_host_test.c`：新增 2 个 Host 单元测试函数与 `main` 中的 2 行调用。

未改动任何既有函数（包括静态 `guest_heap_alias_install`/`guest_heap_alias_remove` 与 `guest_heap_free_for_state`）、结构体、函数签名、`alias_ever_mapped` 或 native/JIT 禁用逻辑；未改 `kernel/src/`、W3/共享 Linux 文件或 Wire RPC。

## 2. 两个包装函数的精确契约与校验

### `driver_compat_x64_guest_backing_alias_install`

签名：
```c
int driver_compat_x64_guest_backing_alias_install(
    const driver_compat_x64_instance_t *instance, uint32_t backing_offset,
    uint64_t guest_base, uint32_t size, uint8_t permissions);
```

行为（纯校验 + 委托既有 `guest_heap_alias_install`）：
1. 包装层显式前置校验：
   - `instance` 非空，`size != 0`；
   - `guest_base` **4096 页对齐**（`guest_base & (DRIVER_COMPAT_X64_MMIO_PAGE_SIZE - 1) == 0`）且 `guest_base > UINT32_MAX`；
   - `instance->state` 必须为 `DRIVER_COMPAT_X64_SERVICING_HOSTCALL` 或 `DRIVER_COMPAT_X64_HALTED`；
   - `heap_allocation_count` 未超上限，且存在 `allocation->guest_offset == backing_offset` 的 **live** `heap_allocations` 项（精确基址匹配，排除内部偏移 `backing+8`、伪造地址与已释放池块），且 **`size <= allocation->size`**（不允许超长跨块）。
2. 然后调用既有静态 `guest_heap_alias_install`，复用其原有检查：
   - `state` 复核、alias 表容量上限、`guest_base >= guest_memory_size`、`guest_base + size` 不溢出；
   - `permissions` 必须含 READ 且只能由 `MEMORY_READ | MEMORY_WRITE` 组成；
   - `guest_base` 与末尾字节必须 x64 canonical；
   - 不与 MMIO、DMA、已有 alias 重叠；
   - 找到对应 live backing 后仅向 `alias_regions` 追加 `{guest_base, size, backing_offset, permissions}`（`shared_host_base = 0`）并置 `alias_ever_mapped = 1`。
   - 任何失败返回 `-1` 且不修改 `alias_regions`、不设置 `alias_ever_mapped`、不改动 `heap_allocations` 或 backing 内容。

### `driver_compat_x64_guest_backing_alias_remove`

签名：
```c
int driver_compat_x64_guest_backing_alias_remove(
    const driver_compat_x64_instance_t *instance, uint64_t guest_base);
```

行为（纯查找 + 委托既有 `guest_heap_alias_remove`）：
1. 校验 `instance` 非空、`guest_base > UINT32_MAX`、`state` 为 `SERVICING_HOSTCALL` 或 `HALTED`、`alias_region_count` 合法。
2. 在 `alias_regions` 中查找 **`region->guest_base == guest_base` 且 `!region->shared_host_base`** 的精确项，调用既有 `guest_heap_alias_remove(instance, index)` 从 `alias_regions` 数组中移除该一项（紧凑移位，其余 alias 项保留）；找不到则返回 `-1`。
3. **绝不清零 backing 字节、绝不释放 backing 池块、绝不从 `heap_allocations` 删除记录、绝不复位 `alias_ever_mapped`**。
4. 移除后，旧 `guest_base` VA 不再被 `alias_region_for_access`/`guest_memory_range_ok` 命中：宿主 `guest_range_accessible`/`guest_copy_*` 返回不可访问/错误，guest CPU 指令访问旧 VA 由既有 `guest_memory_read/write` 路径触发 `DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS` guest 内存异常（Host 测试断言了精确 fault 类型与 `debug_memory_fault_address`）。
5. 生命周期配对约束（已写入 `driver_compat_dbt.h` 注释）：`backing_alias_remove` 只与 `backing_alias_install` 配对使用；不要对 `guest_heap_alloc_alias*` 创建的别名调用它（那些别名拥有 backing，其生命周期由 `free_alias` 管理）。

## 3. Host 测试覆盖（`tests/driver_compat_dbt_host_test.c` 新增两个测试函数）

### 3.1 `test_backing_alias_wrappers`（`PASS backing-alias-install-remove-wrappers`）

- **伪造/偏移/超长/已释放 backing 拒绝**：`backing+8` 内部偏移、已用 `guest_heap_free_tagged` 释放的池块偏移、`backing_offset=0` 全部返回非 0。
- **尺寸与对齐拒绝**：`size=0`、`size=4097`（>4096 块）、对 64B 块请求 `size=65`（超长）均拒绝；`guest_base` 非 4096 对齐（`+8`、`+0x100`）、低地址（`0x40000000` ≤ 4GB）、非 canonical（`0x8000000000000000`）均拒绝。
- **权限与状态拒绝**：`permissions` 为 `0`（无权限）、`2`（仅 WRITE 无 READ）、`7`（含非法位）均拒绝；`state == READY` 时 install 与 remove 均拒绝。
- **失败无副作用**：所有失败 install 后 `alias_region_count == 0` 且 `alias_ever_mapped == 0`（失败不置位）。
- **HALTED 状态支持**：在 `HALTED` 下 install 再 remove 成功，backing2 完好、旧 VA 不可访问。
- **重叠拒绝**：已安装 4096B alias 后，同地址重复 install、`ALIAS_VA+0x800` 半重叠 install、跨越已有 alias 且长度 8192 的超长 install 全部拒绝，且 `alias_region_count` 不变。
- **别名期间 backing 防释放**：安装后调用 `guest_heap_free_tagged` 释放 backing 被拒，backing 仍可读。
- **guest CPU 指令级共享 backing（非拷贝）**：在 DBT 解释器中执行真实 guest 机器码 `mov [rcx], rax`（`RCX=高 VA ALIAS_VA+0x40`）写入 `0x1122334455667788`，再执行 `mov rax, [rcx]`（`RCX=原低地址 backing+0x40`）读回同一值；证明两条 VA 别名指向同一池块 backing。
- **READ-only 别名权限**：仅 READ 权限安装的第二别名 `range_accessible` READ 为真、WRITE 为假。
- **remove 校验与索引紧凑**：不存在 VA、`<=UINT32_MAX` 的 VA、READY 状态下 remove 均拒绝；移除排在第 1 位的 alias 后 `alias_region_count` 从 2 变 1，剩余 `backing2` 别名经 guest 指令读取验证仍然可用。
- **remove 后 backing 存活且旧 VA guest fault**：remove 后 backing 池块仍在 `heap_allocations`、原低地址 guest 指令读取内容未清零；`range_accessible`/`copy_from` 访问旧 alias VA 失败；**guest 指令 `mov rax,[rcx]` 读取旧 alias VA 产生 fault**，返回 `STEP_FAULTED`、`fault == DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS` 且 `debug_memory_fault_address == 旧 VA`。
- **重新安装与后续释放**：remove 后在原 `ALIAS_TEST_VA` 重新 install 成功；最终 remove 全部 alias 后 `guest_heap_free_tagged` 正常释放 backing 成功，释放后再 install 该 `backing_offset` 被拒（free 后不得再安装）。

### 3.2 `test_backing_alias_native_flag_unchanged`（`PASS backing-alias-native-disable-unchanged`，x86_64）

- 在可 native 编译的测试代码块实例上：未安装 alias 时 `driver_compat_x64_compile_block` **成功**；
- 安装 backing alias 后 `alias_ever_mapped == 1`，`compile_block` **失败**；
- 执行 `backing_alias_remove` 后 `alias_ever_mapped` **仍为 1**，`compile_block` **仍然失败**。
- 证明包装函数未改变既有 `alias_ever_mapped` / native/JIT 禁用语义。此副作用意味着未来在 MDL 映射中首次使用高 VA alias 后，该镜像代的 native 块加速将保持关闭（解释器执行），性能影响在后续 MDL 启用评审时需单独评估。

## 4. 回归测试结果（纯 Host，零 QEMU）

- **DBT 专用 Host 套件**：`scripts/test-driver-compat-dbt-host.ps1` **`exit=0`**（wall 4s）——原有全部 DBT 测试（含 `native-dbt-block-execution`、共享内存/原子操作/CMXCHG16B 等）与新增 `PASS backing-alias-install-remove-wrappers`、`PASS backing-alias-native-disable-unchanged` 全部通过，末尾输出 `DBT host validation passed`（完整日志归档 `dbt-host.log`）。
- **Windows 全量 Host 套件**：`6e5eb917` 基线上的 **16/16** 个 `scripts/test-windows-*-host.ps1` **全部 `exit=0`**（`ALIAS_HOST_FAIL_COUNT=0`，整个回归脚本总 wall 187s；含 `driver-compat`、全部 work item 套件、`ioctl-access`、`wdm-lifecycle` 等）。逐套件日志在 `windows-host/`。
- **证据目录**：`docs/evidence/dbt-backing-alias-wrappers/`（**20 个纯文本 `.log`/`.txt`/`.json` 文件**，无二进制），逐文件字节数与 SHA-256 在 `evidence-summary.json`（该文件自身 SHA-256 为 `9317c2b924e43d910f2415ef27a99a67c66ecc7fdaafa496baf96995a63d5262`）。

## 5. 未验证与边界

- 未在 OS QEMU 中运行（QEMU 静默，且本接口本轮未接入任何 OS runner/shim）；无 OS 内运行证据。
- 通用 `MmMapLockedPagesSpecifyCache`/`MmUnmapLockedPages` 在 MDL 分支仍为严格 fail-closed；本分支基于 `6e5eb917`，未改动 `shims.c`。非缓冲 IRP、UserMode 映射、池 NonPaged/Paged 类型元数据、`MmProbeAndLockPages` 继续保持原状/未启用。
- 未测量引入 alias 后解释器执行模式的性能下降幅度（仅记录并验证了 native block 禁用行为未变）。
