# 内核随机数子系统

本文记录 `kernel/src/rng.c` / `kernel/src/rng.h` 的随机数设计、x86-64 与
AArch64 硬件能力检测、失败处理、种子混合方式，以及 Linux `getrandom` 的暴露
边界。本文只描述当前源码事实；本次审查未执行构建或运行测试。`docs/design.md`
和 `docs/third-party-integration.md` 中关于 RNG 的旧摘要若与本文冲突，以本文
为准（本次未修改那两份文档）。

## 1. 结论摘要

- 内核对外提供的是 **ChaCha20 DRBG 的密码学伪随机输出**，不是原始硬件熵。
- `RDSEED` 是 x86 的硬件熵源；`RDRAND` 是硬件 DRBG 输出。
- AArch64 的 `RNDR` 和 `RNDRRS` 都是硬件 DRBG 输出：
  - `RNDRRS` 在每次使用时重新播种该 DRBG，因此优先作为种子材料；
  - `RNDR` 的重新播种间隔由实现定义，作为回退种子材料。
- Limine 提供的启动熵值只是 **受信任的启动输入**。内核只做结构性检查，
  不做统计熵测试，也不能证明其熵质量。
- 所有可用种子材料经带域分隔的 SHA-256 混合后作为 DRBG 密钥。SHA-256 是
  混合器，不是熵提取器；低熵输入不会因为经过 SHA-256 就变成高熵。
- 没有硬件种子源时，启动输入必须至少包含 **4 个非零 64 位字**；低于该下限
  时初始化失败并拒绝启动。这是输入长度下限，不是熵质量证明。
- 启动阶段没有任何可用种子材料时，初始化失败并拒绝启动。运行阶段 DRBG
  未就绪或计数器将回绕时，`kernel_rng_bytes()` 返回失败，不返回固定值。
- 运行期硬件重播种失败不会关闭 DRBG；DRBG 保留当前 256 位状态，并在下一个
  1 MiB 输出预算后重试。这是可用性取舍，不构成预测抵抗保证。

## 2. 威胁模型与保证边界

设计目标是：

1. 在启动早期为栈 canary、`AT_RANDOM`、lwIP 随机值和 `getrandom` 提供
   不可预测的字节。
2. 在没有任何种子材料时失败关闭，而不是使用固定值或可预测回退；在没有
   硬件源时，也拒绝把少于 4 个非零字的启动输入当作 256 位 DRBG 的种子。
3. 通过每 32 字节输出后的密钥替换，限制 DRBG 状态泄露后的回溯范围。
4. 在 SMP 上串行化密钥、计数器和重播种状态。
5. 明确区分“熵源”和“确定性/硬件 DRBG 输出”，不把后者计入熵质量。

不提供以下保证：

- 不提供预测抵抗。硬件重播种不可用时，DRBG 会继续使用当前状态。
- 不验证 CPU 微码、固件、虚拟化层或 bootloader 是否诚实。
- 不对硬件样本做统计熵测试；结构检查只能排除明显的卡死/全零模式。
- 不维护熵池或熵位计数，也没有基于熵估计的阻塞/解锁策略；4 字下限只限制
  输入长度，不能证明这 4 个字均匀、独立或不可预测。
- 不提供侧信道加固、每 CPU 独立 DRBG 或用户态可控的随机源选择。
- 不把 `RDRAND`、`RNDR`、`RNDRRS` 的输出宣称为“原始熵”。

## 3. 种子来源与语义

| 来源 | 架构 | 能力检测 | 语义 | 在内核中的角色 |
| --- | --- | --- | --- | --- |
| Limine entropy response | 两者 | Limine 协议响应非空 | bootloader 提供的启动输入，非内核测量 | 最多 8 个 64 位字参与初始化混合；无硬件源时至少需要 4 个非零字 |
| `RDSEED` | x86-64 | `CPUID.07H:EBX[18]` | 硬件熵源 | 初始化/重播种的熵种子 |
| `RDRAND` | x86-64 | `CPUID.01H:ECX[30]` | 硬件 DRBG 输出 | 种子材料/回退，不计为熵 |
| `RNDRRS` | AArch64 | `ID_AA64ISAR0_EL1.RNDR[63:60] != 0` | 每次使用重新播种的硬件 DRBG 输出 | 首选的 Arm 种子材料 |
| `RNDR` | AArch64 | 同上 | 重新播种间隔由实现定义的硬件 DRBG 输出 | 回退种子材料 |

`ID_AA64ISAR0_EL1.RNDR` 为 0 表示 `RNDR`/`RNDRRS` 均未实现；非 0 表示该
Random Number Generation 特性存在。内核不使用单独的 `RNDRRS` 能力位，因为
Arm 架构用同一个字段描述这组指令。

无硬件源时的 4 字下限只统计非零字；`words_are_plausible()` 已拒绝重复字，
因此这些字彼此不同。它是 256 位 DRBG 密钥的输入长度下限，不是“已获得
256 位熵”的声明。

当前未接入 ACPI/设备树中的其他 TRNG，也未使用 Arm SMCCC TRNG 服务。这些
路径需要平台代码或新的 arch 文件，超出本次只修改 RNG 独立文件的范围。

## 4. 能力检测与采样

### 4.1 x86-64

`x86_collect_source()` 先读取 `CPUID` 最大基本 leaf，再按来源查询：

- `RDSEED`：要求最大 leaf 至少为 7，读取 subleaf 0 的 `EBX[18]`。
- `RDRAND`：要求最大 leaf 至少为 1，读取 `ECX[30]`。

能力位存在后，最多采样 `HW_SAMPLE_WORDS`（4）个 64 位字。每个字最多重试
`HW_RETRIES`（16）次；失败时执行 `pause`。`RDSEED`/`RDRAND` 用 `CF` 表示
本次是否有值，内联汇编以 `setc` 读取并声明 `"cc"` clobber。

### 4.2 AArch64

`arm_has_rng()` 读取 `ID_AA64ISAR0_EL1`，检查 `[63:60]`。采样时：

- `RNDR` 使用 `MRS Xt, S3_3_C2_C4_0`；
- `RNDRRS` 使用 `MRS Xt, S3_3_C2_C4_1`；
- 两条指令在无可用值时把 `PSTATE.NZCV.Z` 置 1；内联汇编读取 `NZCV` 并声明
  `"cc"` clobber，因为该读取会改变条件标志；
- 每个字最多重试 16 次，失败时执行 `yield`。

采样顺序是 `RNDRRS` 优先、`RNDR` 回退。两者分别独立尝试；其中一个失败不会
抹掉另一个已成功的样本。若 hypervisor 选择 trap 这些指令，则属于平台异常
处理策略，不在本文件内模拟或吞掉。

### 4.3 结构性健康检查

`words_are_plausible()` 对硬件样本和启动熵值执行同一项检查：

- 拒绝全零样本；
- 拒绝任意两个位置出现相同字（两两比较），因此也拒绝 `{a, b, a, b}` 这种
  相邻比较无法发现的卡死模式；
- 该检查只排除明显故障模式，**不是**熵估计，也不能证明样本不可预测。

## 5. 混合与 DRBG 构造

### 5.1 初始化

`kernel_rng_init()` 只允许成功一次，并且必须在 SMP 和栈 canary 安装之前调用。
初始化转录为：

```text
SHA-256(
    "OS kernel RNG seed v1" (含结尾 NUL)
    [ "LIMINEv1" || count_le64 || word_le64... ]
    [ "RDSEEDv1" || count_le64 || sample_le64... ]
    [ "ARM RNDRRS" || count_le64 || sample_le64... ]
    [ "RDRANDv1" || count_le64 || sample_le64... ]
    [ "ARM RNDR" || count_le64 || sample_le64... ]
)
```

每个标签按实际长度哈希，而不是固定 8 字节；这样 `ARM RNDR` 与
`ARM RNDRRS` 不会在转录中发生前缀碰撞。哈希结果就是 32 字节 DRBG 初始密钥。

初始化成功需要满足以下之一：

- 至少一个硬件种子源被接受（`RDSEED`、`RDRAND`、`RNDRRS` 或 `RNDR`）；
- 没有硬件源时，启动输入通过结构检查，且至少包含 4 个非零 64 位字。

`have_boot_entropy` 只表示启动输入通过了结构检查；`have_hardware_seed` 只表示
有硬件源参与了混合。两者都不表示“已获得 256 位熵”。只有 1 个（或 2、3 个）
非零启动字且没有硬件源时，密钥清零、`rng_ready` 保持 0，函数返回 `-1`。
所有来源都不可用时同样失败关闭。

### 5.2 输出

`kernel_rng_bytes()` 在全局 `rng_lock` 下执行：

1. 检查 `rng_ready`；未就绪直接失败。
2. 用当前密钥和 64 位计数器生成一个 ChaCha20 块。
3. 把前 `min(32, 剩余请求长度)` 字节返回给调用者。
4. 用后 32 字节替换当前密钥（fast key erasure），计数器递增。
5. 清零块缓冲区和 DRBG 内部状态副本。

这样每个输出块之后旧密钥即被替换；攻击者即使后来读到当前密钥，也不能直接
重放更早的输出。计数器回绕前会失败关闭并清零密钥，而不是重复使用计数器。

单次请求上限为 1 MiB；更大请求直接失败。零长度请求成功且不消耗状态。

### 5.3 重播种

每输出 1 MiB 后尝试重播种。若有任一硬件样本可用：

```text
new_key = SHA-256("OS kernel RNG reseed v1" || old_key || samples...)
counter = 0
```

若没有硬件样本：

- 保留当前密钥和计数器；
- 仍把字节预算清零，等待下一个 1 MiB 周期再试；
- 不把“重播种失败”转换成可预测输出，也不因此永久关闭 DRBG。

因此重播种是 **机会性的**，不是预测抵抗。若需要保证每次重播种都成功，必须在
平台层提供可靠 TRNG，并在策略上选择失败关闭；当前实现选择保持可用性。

## 6. 失败处理与闭锁边界

| 场景 | 行为 |
| --- | --- |
| 启动时无 boot entropy 且无硬件样本 | `kernel_rng_init()` 返回 `-1`；两个启动路径都拒绝启动 |
| 无硬件源且非零启动熵字少于 4 个 | 初始化失败关闭；两个启动路径都拒绝启动 |
| 启动熵值达到 4 字下限但质量未知 | 接受并混合；只做结构检查，不宣称熵质量 |
| 重复初始化 | 已就绪时返回 `-1`，不重置密钥 |
| 某一种硬件源不可用/采样失败 | 该来源标记为不可用；其他来源仍可参与 |
| 硬件样本全零或出现重复字 | 丢弃该来源的整组样本 |
| 运行期 DRBG 未就绪 | `kernel_rng_bytes()` 返回 `-1` |
| 请求超过 1 MiB | 返回 `-1`，不产生部分输出 |
| 计数器回绕 | 清零密钥、清除就绪标志并返回 `-1` |
| 运行期重播种失败 | 保留 DRBG 状态，1 MiB 后重试；不关闭、不回退到固定值 |

启动路径在 `kernel/src/main.c` 和 `kernel/src/main_aarch64.c` 中把初始化失败
转换为 `kpanic("no boot or hardware entropy source; refusing insecure boot")`。
本文件没有修改这两个调用点。

## 7. syscall 暴露（只读审查）

Linux 兼容层在两个架构上暴露 `getrandom`：

- x86-64：syscall 318；
- AArch64：syscall 278。

实际行为（`kernel/src/syscall/syscall.c`，本次未修改）：

- 允许的标志位为 `GRND_NONBLOCK(1) | GRND_RANDOM(2) | GRND_INSECURE(4)`，
  其他位返回 `EINVAL`；
- 单次最多填充 4 KiB，内部按 256 字节分块调用 `kernel_rng_bytes()`；
- 逐块 `copy_to_user()`；若复制失败，已复制的部分作为短读返回，否则返回
  `EFAULT`；
- DRBG 失败时，若尚未返回任何字节则返回 `EIO`，否则返回短读；
- `GRND_NONBLOCK`、`GRND_RANDOM`、`GRND_INSECURE` 目前都映射到同一个
  密码学 DRBG，没有“非加密随机”回退，也没有阻塞等待新熵的语义；
- 没有暴露 `getentropy` 或 Linux `RND*` ioctl。

这意味着：

- 安全方向上，`GRND_INSECURE` 不会绕过 DRBG 就绪检查，属于失败关闭；
- 兼容性方向上，它与 Linux 对 `GRND_RANDOM`/`GRND_INSECURE` 的区分不一致。
  修正这些语义需要修改 `kernel/src/syscall/syscall.c`，不在本次允许范围内，
  因此只记录为已知差异。

其他内核内消费者：

- 栈 canary：`stack_guard_init()` 在 DRBG 就绪后取 8 字节并清除低 8 位；
- x86-64/AArch64 ELF 加载器：用 16 字节填充 `AT_RANDOM`，失败则拒绝加载；
- lwIP `sys_arch.c`：用 `kernel_rng_bytes()` 生成随机值。

## 8. 本次发现与最小修复

### 8.1 已修复

以下第 1–5 项是前轮已落地的修复；第 6 项是本轮新增的最小修复。

1. **AArch64 只使用 RNDR，未覆盖 RNDRRS。**
   `RNDR` 是重新播种间隔由实现定义的硬件 DRBG；`RNDRRS` 每次使用会重新
   播种。只把 `RNDR` 当作种子材料，安全性弱于使用 `RNDRRS`。现在先采样
   `RNDRRS`，再采样 `RNDR`，两者独立参与混合。

2. **相邻重复检查会接受 `{a, b, a, b}`。**
   原实现对硬件样本和启动熵值只比较 `words[i] == words[i-1]`。一个双周期
   卡死源可以通过检查。现在改为两两比较，拒绝任意重复字。

3. **固定 8 字节标签存在域分隔碰撞风险。**
   原 `sha256_add_words()` 固定哈希 8 字节标签。加入 `ARM RNDRRS` 后，
   它会被截断成与 `ARM RNDR` 相同的前缀。现在按实际标签长度哈希。

4. **AArch64 NZCV 读取缺少 `"cc"` clobber。**
   `RNDR`/`RNDRRS` 会改变 `PSTATE.NZCV`；编译器若在汇编前后复用条件标志，
   可能错误编译。已在两条读取路径上声明 `"cc"`。

5. **注释和 API 曾把所有硬件源统称为 entropy source。**
   已改为“seed material”，并明确 `RDRAND`、`RNDR`、`RNDRRS` 是硬件 DRBG
   输出，只有 `RDSEED` 是 x86 熵源；Limine 值只是受信任启动输入。

6. **本轮：无硬件源时仍接受单个启动熵字，构成可证明的熵输入缺口。**
   原策略只要求“至少一个可用种子材料”。在没有 `RDSEED`/`RDRAND`/`RNDRRS`/
   `RNDR` 时，一个 64 位启动字是 256 位 DRBG 密钥的唯一输入，密钥的不确定性
   上限只有 64 位（即使假设该字均匀），与 256 位 DRBG 的声明不符。现在增加
   `BOOT_ENTROPY_MIN_WORDS = 4`：没有硬件种子源时，启动输入必须至少包含
   4 个非零、互不重复的 64 位字，否则 `kernel_rng_init()` 失败关闭。硬件种子
   源（包括硬件 DRBG 输出）存在时，不要求启动输入达到 4 字。该下限是输入
   长度约束，不是熵估计，也不能证明 4 个字的质量。这会收紧纯启动输入的
   兼容性：没有硬件源且 bootloader 提供少于 4 个非零字的平台现在会拒绝启动，
   必须由 bootloader 补足输入或增加硬件源。

### 8.2 记录但未修复

1. **启动熵质量不可验证。**
   Limine 值可能来自固件 RNG，也可能是可预测的；内核只做非零/重复检查和
   4 字输入下限。在恶意或缺陷 bootloader 面前，启动安全性无法由内核单方面
   保证；4 字下限只排除了最明显的输入长度不足。

2. **运行期重播种失败不闭锁。**
   这是有意的可用性取舍。DRBG 仍有 256 位状态，但失去预测抵抗；若策略要求
   “重播种失败即停机”，需要平台提供可靠 TRNG 并修改调用方策略。

3. **`getrandom` 标志语义不完整。**
   `GRND_RANDOM`/`GRND_INSECURE` 未区分，且没有阻塞/非阻塞差异。修复需要
   修改 `kernel/src/syscall/syscall.c`；按要求未修改，先在此报告。

4. **未接入 SMCCC TRNG / ACPI TRNG。**
   这需要平台发现代码（`platform.c` 或新的 arch 文件），不在本次最小改动内。

## 9. 验证状态

- 本次只做源码审查和静态推理；**未构建、未运行 QEMU、未执行测试**，符合任务
  约束。
- 修改文件：
  - `kernel/src/rng.c`（新增无硬件源时的启动输入下限）
  - `kernel/src/rng.h`（更新初始化契约注释）
  - `docs/randomness.md`（本文件；前轮创建，本轮更新）
- 未修改：
  - `kernel/src/syscall/syscall.c`
  - `kernel/src/arch/aarch64/platform.c`
  - 其他领域文件

后续若允许构建/测试，建议至少覆盖：

- x86-64：仅有 `RDRAND`、仅有 `RDSEED`、两者皆无、`RDSEED` 瞬时失败后
  `RDRAND` 回退；
- AArch64：`RNDRRS` 成功、`RNDRRS` 失败后 `RNDR` 回退、特性位为 0；
- 启动：Limine 熵值全零、重复、正常、完全缺失，以及“无硬件源 + 仅 1/3/4 个
  非零字”的边界（少于 4 字必须失败关闭，4 字通过但不得宣称熵质量）；
- syscall：`getrandom` 的 0 长度、4 KiB 上限、非法标志、短读和 `EIO` 路径；
- 重播种：1 MiB 边界和硬件不可用时的状态保持。

## 10. 参考资料

- Arm `ID_AA64ISAR0_EL1` 寄存器说明：
  <https://developer.arm.com/documentation/ddi0595/2021-09/AArch64-Registers/ID-AA64ISAR0-EL1--AArch64-Instruction-Set-Attribute-Register-0>
- Linux arm64 `archrandom.h`（RNDR/RNDRRS 语义与 `"cc"` 用法）：
  <https://lore.kernel.org/linux-arm-kernel/20220113131239.1610455-1-ardb@kernel.org/>
- Linux arm64 `archrandom.h` 当前实现（RNDRRS 作为 seed 回退）：
  <https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/arch/arm64/include/asm/archrandom.h>
