# 内核设计合同（v0.2）

本文件是设计讨论的固化结论。写代码时任何"这个要不要放进内核"的争论，
以本文档的判定规则为准。

## 0. 语言决定：C（兼容性 max 优先）

实现语言为 **C11**（用户态服务以后可选 C++）。理由：
任何 ISA 都有成熟 C 工具链（跨 ISA 是硬目标）；工具链几十年稳定；
固件接口（UEFI/ACPI）和待移植生态原生为 C；内核 ABI 即 C ABI。
工具链：clang + lld（原生交叉编译，Windows 友好）。
Limine 协议头为本仓库自带的 `kernel/limine.h`（协议子集，魔数经 QEMU 验证）。

## 1. 内核定义

> 内核是唯一运行在特权态的软件。它只做两件事：管理用户态无法安全自管的
> 硬件资源；在互不信任的实体之间强制执行隔离。其余一切都是内核之上的
> 普通程序。

内核提供机制（mechanism），不制定策略（policy）。

### 判定规则（三问过滤器）

任何功能进内核前必须回答：
1. 它是否必须触碰特权硬件（页表、中断控制器、特权指令）？否 → 出内核。
2. 它能否仅用内核已有机制在用户态实现？能 → 必须出内核。
3. 它放进内核后出错是否会摧毁所有隔离？会且可避免 → 出内核。

### 内核的七项职责（下限也是上限）

1. 物理内存分配（页帧）
2. 地址空间管理（页表）
3. 线程与调度（上下文切换）
4. IPC（同步消息 + 共享内存授权）
5. 能力（capability）与安全域
6. 中断/异常入口与分发（转成消息投递给用户态驱动）
7. 启动（加载 root task 后使命结束）

### 明确不进内核

文件系统、网络协议栈、"进程"概念（由地址空间+线程在用户态拼装）、
应用级 exec/动态 ELF 加载、Linux syscall ABI、设备驱动、fork。内核只保留
启动阶段所需的受限静态 ELF64 root-task 装载器；它不提供通用应用 exec 服务。

## 2. 内核 ABI：对象 + 能力

十种内核对象：

| 对象 | 含义 |
|---|---|
| AddressSpace | 一页表树的句柄 |
| Thread | 可调度实体 |
| Endpoint | IPC 通道端点 |
| MemoryObject | 一段物理页帧，可映射进任意地址空间 |
| Irq | 硬件中断 → Endpoint 消息 的绑定 |
| Device | 总线设备，绑定独立 IOMMU DMA 域 |
| MemoryBroker | 授权创建 MemoryObject 的管理能力 |
| DriverManager | 仅供启动监督器调用的受限驱动重启入口 |
| MMIORegion | 由可信内核管理器签发的、物理范围固定的设备寄存器映射能力 |
| BlockSnapshot | 由驱动清单显式授权、绑定单一设备 ID 的只读块快照注册能力 |

块设备注册表将设备 ID 限定为 `[0, BLOCK_DEVICE_MAX)` 并拒绝重复 ID；启动卷占用 0/1，
驱动快照只能使用清单分配的其余 ID。这个范围在注册 API 本身再次校验，避免后续后端
绕过 manifest 检查。

授权模型：持有能力即授权。无全局命名、无 UID。`CAP_DMA` 是仅用于 Device 对象的
独立授权；拥有 `CAP_WRITE` 不自动获得 DMA 或 Bus Master 权限。
授权的唯一传递方式：IPC 消息中携带能力。
IPC 复制会把新句柄挂为源能力的派生子节点；移动会在派生树中替换源节点，
因此撤销父能力时，跨线程转交的后代能力仍会一并撤销。

当前原型已分配 75 个系统调用号（0–74；部分平台调用仅在 x86-64 实现）：
内核和 freestanding 用户程序共用 `kernel/include/abi/syscall.h` 中的编号及调用入口，
避免各镜像维护重复的 syscall 常量和寄存器封送代码。

```
debug_log / debug_u64 / irq_ack / yield / thread_exit
ep_send / ep_recv / ep_call / ep_reply  # IPC 可派生与移动能力
cap_revoke
memobj_create(broker_cap, pages) / memobj_map / memobj_unmap / memobj_get_pages
addrspace_create / addrspace_map / addrspace_unmap  # 映射支持 NX 数据页或只读可执行页
mmio_map / mmio_unmap / irq_bind / irq_ack / irq_unbind
dma_map / dma_unmap                  # 仅通过 Device cap + MemoryObject cap；DMA 只映射对象子区间
device_bus_master                    # 仅通过已授权 Device cap；需活动 VT-d 域
block_register_memobj_snapshot       # 仅通过清单授权的 BlockSnapshot cap 注册不可变只读副本
driver_restart                       # 仅可请求预登记且 IRQ 已隔离的驱动 manifest
driver_restart_irq                   # 按唯一隔离 IRQ 查找预登记 manifest 并重启
clock_ticks                          # 只读单调内核时钟 tick
thread_create / thread_cap_transfer / thread_start / thread_stop
thread_id_self / group_memobj_revoke  # 同一线程组可撤销兄弟线程持有的 MemoryObject；不能读取或取得其句柄
thread_io_grant                      # 仅在首次启动前给直接子线程转交已持有的端口范围
```

当前能力实现会在 Endpoint、MemoryObject、IRQ 操作时校验 READ/WRITE 权限；
capability 检查和 IPC、内存映射、DMA 硬件更新与撤销通过调度锁串行化，避免
SMP 上检查后撤销的竞态。App Manager 只在调度锁内解析请求携带的 MemoryObject
capability、复制页数/物理基址等快照并持有对象引用，随后才释放锁执行 VFS、ELF
装载或 IPC；因此发送方并发撤销父 capability 不会在 App Manager 读取期间释放
对象或页帧。App Manager 的所有 cap_revoke/cap_transfer 同样只在调度锁内调用，
Endpoint 撤权对等待队列的修改与 IPC 阻塞/唤醒处于同一串行域；
安装用户确认的程序时，App Manager 对源 MemoryObject 获取只读内容租约：租约要求不存在写 CPU 映射或 DMA 映射，固定对象页帧并阻止新写映射/DMA；安装器直接从租约保护的对象验证并写入暂存文件，完成后释放租约，避免为最大 16 MiB 载荷再分配同等大小的内核堆缓冲区。
IPC ABI 1.23 的 `ipc_msg_t` 在交付时附带内核写入的 `sender_group_id`，值为
发送线程所属的 capability group；硬件/内核异步通知的来源 ID 为 0。内核在每次
交付时覆盖用户提供的同名输入，不能通过伪造消息字段冒充其他进程。该元数据供
用户态 broker 按调用方隔离设备会话；ABI feature bit `IPC_SENDER_GROUP` 可用于探测。
`SYS_MEMOBJ_GET_PAGES` 只向持有对象 `CAP_READ` 的调用方返回该 MemoryObject 的页数，
用于在映射共享 IPC 缓冲区前验证其实际边界；它不暴露物理地址。
面向用户态的串口调试 syscall 和未知 syscall 日志每线程最多 8 条/秒，所有线程
合计最多 256 条/秒；调试日志也限制字符串长度，避免失控服务刷日志持续占用串口
和内核执行时间，同时避免单个服务耗尽其他服务的日志额度。
两种架构的串口发送等待和 AP 核上线等待都有界；AP 启动超时、x86 APIC IPI 投递
超时和 PIT 定时器校准超时都会进入内核致命处理，不会无限占用 CPU 等待失灵硬件。
IPC 消息可携带一个能力，只有带 GRANT 权限的持有者能转出权限子集，也可移动完整句柄。
有超时的同步 RPC 会拒绝移动能力和授予接收方 `CAP_GRANT` 的请求；这样被交付的能力始终留在被跟踪的接收句柄上，超时可以可靠撤销它。
Syscall capability 句柄必须处于 ABI 定义的 `0..CAP_HANDLE_LIMIT-1` 范围，拒绝截断后别名到有效句柄的参数。
用户态未处理的异常会终止整个线程组并撤销其能力；内核态异常仍按致命错误处理。
Capability 句柄是线程表内的索引，不是跨线程的全局对象 ID。DMA 区域可能由一个
驱动线程分配、另一个线程释放，因此 ABI 1.31 提供 `SYS_THREAD_ID_SELF` 与
`SYS_GROUP_MEMOBJ_REVOKE`：后者只接受同一线程组中活线程持有的 MemoryObject capability，
并通过原始 capability 执行撤权，使其 CPU 映射和 DMA/IOMMU lease 按常规撤权路径清理；
它不会把该句柄或对象访问权交给调用线程。
x86-64 已为常见同步处理器异常安装对应入口（包括 TSS/段/栈错误、#CP、#VC、#SX），
并将 x87 #MF 正确绑定到向量 16、SIMD #XM 绑定到向量 19；用户态异常会终止整个线程组，
避免共享地址空间的兄弟线程在故障后继续运行；#MC 与内核态异常保持致命处理。NMI 使用每 CPU 独立 IST 栈，处理路径不取锁，
不访问 GS 或任何 per-CPU 状态后返回，避免 SWAPGS 窗口中的 NMI 读取错误基址，
也避免空 IDT 门导致异常升级和整机复位。
用户可设置的 x86 方向标志 DF 与访问控制标志 AC 会在 syscall、异常、LAPIC 和
设备 IRQ 的汇编入口清除后再进入 C 代码；硬件保存的用户 RFLAGS 不变，返回用户态
时由 IRET/SYSRET 恢复。
x86 CPU 支持时逐核启用 SMEP 与 SMAP，AArch64 逐核启用 WXN，并在支持时启用 PAN；用户指针只在
scheduler lock 保护下预检，再通过短暂 STAC/CLAC 或 PAN 区段复制到内核缓冲区，
IPC 阻塞期间不开放用户页访问。
x86 BSP/AP 启动时都将 FS base 清零；首次进入用户态前显式装载用户数据段选择子，
不继承固件遗留的 FS/GS 段状态。FSGSBASE 保持关闭，当前 ABI 不提供用户设置 FS/GS base 的入口。
系统调用返回时会重新检查用户指令地址可执行、用户栈可写且线程未被终止；x86 在 `SYSRET` 前检查，AArch64 在 `ERET` 前检查，阻止共享地址空间中的并发撤映射留下无效返回上下文，也阻止已被并发隔离/终止的驱动线程返回用户态。
PMM 只释放被 Limine 可用内存区间完整覆盖的整页；启动时验证内存图排序、可用区域页对齐且不与其他类型重叠。即使遇到非页对齐范围也会保留边缘页；帧位图放在页对齐且完全位于可用区的区域，并验证 HHDM 加法不溢出。
分配给用户态或驱动的物理页由 PMM 在返回前统一清零，覆盖代码、栈、MemoryObject、用户页表和 VT-d 页表，避免复用的内核或其他驱动数据泄漏。
RPC 调度捐赠最多连续强制一次切换，随后恢复轮转调度，避免请求方与服务端
通过重复 `ep_call`/`ep_reply` 饿死其他就绪线程。线程切出所有 CPU 后会销毁
其内核栈和线程私有地址空间；共享地址空间则在最后一个线程与 capability 引用释放后销毁。
MemoryObject 映射是借用页，只解除映射，不由地址空间回收器释放底层帧。
Limine RGB32 framebuffer 可由内核包装成外部页 MemoryObject 并仅授予选定用户线程；
SYS_DISPLAY_INFO 返回尺寸、pitch、通道 mask 与页内偏移，常规 SYS_MEMOBJ_MAP 按
capability rights 建立 RW/NX 映射。外部 framebuffer 页不进入 PMM RAM 回收，也被 DMA
映射拒绝。`kernel/user/display_surface.h` 在用户态封装带范围校验的映射、RGB 通道打包、
像素/矩形绘制与解绑，x86-64 root smoke 使用该接口。该 ABI 仍只提供线性像素表面，尚无
显示服务器、输入/呈现同步、EGL/WSI 或 Mesa；AArch64 的页尾不能完整分类时，内核仅映射
给内核并通过 Linux DISPLAY_PRESENT syscall 逐行复制可见像素，不把页尾暴露给用户进程。
SDL3 使用直接映射或此呈现回退；AArch64 通过行呈现回退完成 QEMU framebuffer 绘制与 present 验收，见 `scripts/run-aarch64-sdl3-qemu.ps1`。

Framebuffer 还提供 generation 绑定的写入 quiesce：begin 同时关闭已知内核写入口、Linux `DISPLAY_PRESENT` 和新的用户映射；status 只报告在途 writer 是否排空；task-context complete 撤销由 Linux `DISPLAY_MAP`、`SYS_MEMOBJ_MAP` 与 addrspace mapping 建立的登记映射，并执行 VMM TLB shootdown。只有 complete 成功且登记映射计数归零后才能 resume；部分失败保持关闭。该机制不阻止内核绕过接口直接写 raw `surface.pixels`，也不证明固件 display engine 已停止 scanout，因此不代表 GPU 显示所有权已移交。
调度器按线程组累计所有 CPU 上的实际运行 tick，优先选择累计运行量较少的就绪组，
组内再按线程轮转；因此一个驱动增加工作线程不会按线程数放大 CPU 份额。
用户映像代码页只读且可执行；栈和普通 MemoryObject 映射不可执行。
地址空间映射可显式请求 `ADDRSPACE_MAP_EXEC`，只读 MemoryObject 才能映射为可执行；
同一 MemoryObject 的可写 CPU 映射、可写 DMA 映射与可执行映射在全系统互斥，防止通过跨地址空间
或设备 DMA 的别名修改正在执行的代码。x86-64 启动时
要求每个 CPU 支持 NX，并启用各自的 EFER.NXE；AArch64 在发布可执行页表项前清理数据缓存到 PoU，
并向内共享域广播指令缓存失效。共享页表在 AP 启动前为 BSP、
在 AP 进入调度前逐核配置。
所有用户地址空间（包括根表及各级用户页表）共用 4096 页总预算；代码和栈的自有页共用
8192 页总预算。超限时地址空间创建或映射会失败，避免驱动用稀疏映射或大镜像消耗过多物理内存。
用户请求的页表分配失败会回滚该次映射；
清除映射并完成 TLB 失效后才回收空页表。AArch64
更新页表后执行 inner-shareable TLBI 和屏障，避免其他核继续使用旧译址。
MemoryObject 映射反向关联到授予它的 capability；撤销 READ 会删除该句柄创建的
所有映射，撤销 WRITE 会删除其可写映射。x86-64 在页表更新后向在线 CPU 发同步
TLB shootdown NMI（普通中断关闭期间仍可处理），确认目标 CR3 上的旧译址均已失效后才释放对象引用；AArch64
使用 inner-shareable TLBI 广播。两种架构都会等失效确认后才回收空页表页，避免远端 CPU
页表遍历期间读到已复用的页表帧。x86 等待确认有轮询上限；超时会停止内核，绝不把
尚未确认失效的页表或对象内存交还分配器。移动 MemoryObject capability 前会先解除源句柄映射。
TLB shootdown 使用 NMI 是因为 syscall 路径可能持有 `sched_lock` 且 IF 关闭；普通 IPI
无法打断正在等该锁的远端 CPU，会与同步 shootdown 形成死锁。NMI handler 不访问 GS、
不取锁，只按 LAPIC ID 找到请求、刷新本地 CR3 对应译址并发布确认。
MMIORegion capability 只能由可信内核管理器签发，并作为 Device capability 的派生子能力，
这样撤销设备权限会沿派生树撤销寄存器访问。范围必须页对齐且完全落在固件
标记为 reserved/mapped-reserved 的区域内；用户态只能映射 capability
覆盖的子区间。x86 使用 UC 页属性，AArch64 使用 Device 属性；映射始终不可执行，
并按 capability 的 READ/WRITE 权限配置。两种架构的 MMIO 映射入口都会在页对齐前
检查长度加法溢出、物理地址是否超出页表可编码范围，以及内核虚拟映射游标是否溢出；
越界时停止启动而不生成截断后的映射。x86-64 驱动 manifest 在签发前拒绝重叠的
MMIO_REGION，并在 BAR 区间解析为实际物理地址后拒绝与同一 manifest 其他 MMIO 授权
重叠。撤权、移动和线程退出都会解除对应映射。
每段 VT-d DMA 映射也持有独立 MemoryObject 引用；VT-d 二级页表的读/写位按请求分别编码，设备写入内存的权限不会自动附带读取权限；部分 `dma_unmap` 会拆分追踪区间，
只有 VT-d context/IOTLB 失效完成后才释放相应引用。DMA unmap 前先关闭 PCI
Bus Master；撤销 Device 写权时也先清除 Bus Master 位，再禁用并排空整个域，最后
释放域内 DMA pin，确保设备不能继续访问已回收帧。驱动只有至少有一个已授权 DMA
映射时才可重新开启 Bus Master。
上述新撤权、跨核 TLB shootdown、MMIO capability 与 DMA pin 路径已通过
x86-64/AArch64 构建；仍需
QEMU 多核运行验证，尤其覆盖远端 CPU 正在执行被撤权线程时的映射撤销，以及 DMA
部分 unmap、最后一份 MemoryObject capability 先于 DMA 完成撤销的时序。
MemoryObject 页池全局限制为 8192 页（32 MiB），单个对象上限为 4096 页；
每个 Memory Broker capability 默认最多分配 1024 页（4 MiB），可信驱动清单可为单个
Broker 配置最多 4096 页（16 MiB），避免一个驱动耗尽全局池；配额在对象最后一份引用释放后归还。
单线程最多固定 64 个映射、总计 4096 页。capability 和地址空间映射分别 pin 对象，
最后一个 capability 与映射释放后归还帧。`memobj_unmap` 只撤销调用线程中由同一
MemoryObject capability 建立的整段映射；线程退出时也会在销毁页表后释放映射引用。
每 CPU 启用 CR0.WP 使只读 PTE 同样约束 supervisor 写入；若 CPU 支持 SMEP，
也会逐核启用，以阻止内核从用户页取指。
内核 C 代码以 `-fstack-protector-strong` 编译。启动时内核随机服务混合最多 8 个 Limine
熵值，并在支持的平台采集 x86 RDSEED/RDRAND 或 AArch64 RNDR；SHA-256 用于种子混合，
ChaCha20 DRBG 按块重新密钥，并每输出 1 MiB 尝试用可用硬件源重播种。Limine 熵是
best-effort，不能保证硬件级熵；DRBG 的安全强度仍受启动熵源质量限制。所有熵源都缺失时
内核拒绝启动，不使用固定栈 canary 或可预测随机回退。栈 canary 在 DRBG 就绪后生成，
检测到覆盖后立即进入内核致命处理，避免损坏的调用帧继续使用。每个调度器线程使用独立的 supervisor-only
内核栈，栈底下方保留未映射 guard page；x86 在线程切出且仍不可被其他 CPU 认领时，
由切出 CPU 本地失效其栈 TLB，AArch64 在释放映射时广播 TLBI 后才回收帧。x86 使用专用
IST 栈，AArch64 使用 per-CPU EL1 同步异常栈；两者都能在安全栈上识别并报告调度器线程的
guard fault。由于异常可能发生在持锁的内核临界区，目前仍按致命错误停机，不能安全地在
异常处理器内直接回收驱动资源。VMM 就绪后，每 CPU 的 idle 栈以及 x86 双故障/NMI/页故障栈、
AArch64 同步异常栈也迁移到 guard 映射；Limine 提供的早期 BSP 启动栈仍作为过渡栈使用。
任何用户态同步异常或非法系统调用返回都会终止整个线程组，而不是只结束触发异常的工作线程；
这样共享地址空间和设备权限的同组线程不会在驱动状态可能已损坏时继续操作硬件。普通线程主动退出
仍按原有子树清理规则处理。x86 终止运行中的驱动线程时，先清除对应 CPU 的 TSS I/O 位图授权，
再执行 capability、IRQ 和 DMA teardown，缩短远端线程还能直接访问端口的窗口。内核态异常仍按致命错误处理。
这些机制不能替代对未签名驱动镜像的认证。
`SYS_CAP_REVOKE` 会沿派生树级联收回对应权限；线程退出时也会撤销其持有的能力。
派生树可跨线程 IPC 转交，因此内核用有全局 cap-slot 上界的迭代遍历撤权，避免深链
递归耗尽固定大小的内核栈。
IRQ capability 只发给驱动线程组根线程，不授予 `CAP_GRANT`，且 bind/ack 要求调用线程仍是内核记录的线路 owner；
这样 IRQ 风暴和超时策略隔离的线程与实际控制中断的线程保持一致。
MemoryObject 创建必须持有内核启动时授予的 Memory Broker capability，普通驱动
不能自行分配页帧；映射按请求权限检查 capability，并预检整段范围与映射冲突；
原生 `SYS_MEMOBJ_MAP` 支持互斥的可写或只读可执行映射；可执行映射要求 capability
已撤销 `CAP_WRITE`，MemoryObject 全局映射租约阻止其他可写 CPU/DMA alias。
`addrspace_create/map/unmap` 为用户管理独立页表提供 capability syscall；映射受每地址空间
64 段、4096 页上限约束；同一地址空间内由多个共享线程创建的 MemoryObject/MMIO 映射也计入
同一总配额，防止线程数放大页表资源上限。撤销 MemoryObject 或地址空间的 WRITE authority
都会同步卸载对应映射。
用户创建的地址空间 capability 记录创建者线程组；能力只能在同一线程组内转交，映射、撤映射
和基于该地址空间创建线程时也会复核组归属，避免一个驱动通过 IPC 获得另一个驱动的可写页表，
改写其代码、数据或映射。
每个线程组最多保留 8 个用户创建的独立地址空间；配额在地址空间最后一份引用释放后归还，
限制单个驱动通过堆积页表根和映射占满全局页表预算。
除各子系统配额外，用户态与驱动可触发的 PMM 分配共用全局保留线：保留启动初始化后空闲页数
的八分之一，保留值最高为 4096 页（16 MiB）；当剩余页数触及保留线时，
用户页表、用户映像、Broker 内存对象和设备 DMA 域页表分配失败。内核自身分配仍可使用保留页，
以便调度、清理和错误处理继续运行。该保留线在启动时固定，不随运行期释放而上调。
`SYS_THREAD_CREATE` 只接受调用者持有 WRITE 权限的地址空间，并创建一个初始阻塞的用户线程；
入口必须位于 EL0/Ring 3 可执行页，栈顶必须 16 字节对齐且位于用户可写页。线程与父线程共享
该地址空间，但 capability 表独立且默认为空；父线程必须用 `SYS_THREAD_CAP_TRANSFER` 显式转交
能力，且只能在首次启动前转交；转交仍受 `CAP_GRANT`、权限子集和派生撤权规则约束。
Driver Manager 为 Device/MMIO 能力授予内核管理的 `CAP_GRANT`，允许驱动显式把设备权委派给同组工作线程；外部 manifest 不能申请该权限，能力转交和实际设备入口都会校验所属驱动组。
线程创建不会自动继承 TSS I/O 位图授权；父线程可在子线程首次启动前，用 `SYS_THREAD_IO_GRANT(child_tid, first_port, port_count)` 显式授予自己已获授权范围的子集。只允许直接子线程且范围必须完全包含在父线程的连续端口授权内；`port_count=0` 清除子线程授权。AArch64 不支持此系统调用。
只有直接创建者能通过 `SYS_THREAD_START/STOP` 管理子线程；`SYS_THREAD_START` 只能启动尚未
运行过的初始阻塞线程一次，并在转为 READY 前重新验证入口和栈页，避免误唤醒 IPC 等待线程或
启动已失效的初始上下文；
`SYS_THREAD_STOP` 停止子线程并走统一线程退出清理路径。线程退出或被隔离时，
所有后代用户线程也会被终止；重启许可和监督器故障通知会等待整组线程在所有 CPU 上静止，
避免旧工作线程与重启实例并行执行。每个线程持有地址空间引用，
最后一个线程和 capability 引用释放后才销毁页表。每个用户线程组最多 16 个活跃线程，
全局用户线程表最多占 56 个槽位，为内核线程预留 8 个槽位，避免用户驱动耗尽全局线程表。
线程 ID 不复用。ABI 版本 1 的系统调用号不复用、不改义，新调用只追加；
`SYS_ABI_INFO` 返回 ABI 主/次版本、目标 ISA 和编译期能力位，用户态不得把编译期
能力位误认为当前机器上的设备可用性。固定宽度 ABI 结构体保留 `size` 和零值保留字段，
只允许尾部追加字段；调用方按容量读取已知前缀，未知标志必须拒绝而非猜测。
ABI 1.1 增加 x86-64 `SYS_DEVICE_INFO`：驱动持有可读 PCI Device capability 时，
可以查询该设备的身份、类别码、BDF 和六个 BAR 的缓存描述；BAR 在驱动启动前由内核
关闭 I/O/内存 decode 后探测并恢复，查询时不会再写 PCI 配置空间。内核会重新验证设备仍
位于已验证拓扑且身份未变。描述信息本身不授予 MMIO 映射权；任意 PCI 配置访问、设备枚举
与 capability 分发仍受可信驱动管理器控制。
`SYS_MEMOBJ_CREATE` 和 `SYS_ADDRSPACE_CREATE` 返回的创建者 capability 带有 `CAP_GRANT`，
允许其显式向子线程转交权限子集；Memory Broker 仍不授予 `CAP_GRANT`，线程不能擅自转移
内核配置的物理内存配额。调用约定为 `THREAD_CREATE(as_handle, entry, stack_top) → tid`、
`THREAD_CAP_TRANSFER(source_handle, child_tid, rights, move) → child_handle`，
`THREAD_START/STOP(child_tid) → 0/-1`；失败统一返回全 1（`-1`）。
ABI 1.21 新增 `MEMOBJ_MAP_EXEC` 和 `EXECUTABLE_MEMOBJ_MAP` 能力位；它只适用于
原生 `SYS_MEMOBJ_MAP`，Linux personality 的 MemoryObject 映射仍拒绝执行标志。
ABI 1.5 新增 x86-64 `SYS_DMA_MAP_AUTO(device, memobj, offset_pages, pages,
permissions, address_bits)`：内核在该 Device capability 的已租赁 IOVA 区间中选取
页对齐空洞并映射 MemoryObject 子区间，`address_bits` 可设为 32 以服务受限 DMA 控制器；
成功返回 IOVA，失败返回 `UINT64_MAX`。映射仍受设备默认拒绝 VT-d 域、设备 DMA 页配额、
MemoryObject capability 权限和已有撤销/失效流程约束；AArch64 未实现此能力。
`kernel/user/driver_dma.h` 提供用户态小型封装，统一 broker 分配、CPU 映射、DMA 映射和
撤销回收；驱动必须先停止控制器 DMA 再销毁缓冲区。
ABI 1.6 新增 `SYS_DEVICE_PCI_CONFIG_READ(device, offset, width, value_ptr)`，仅能通过
调用线程组持有的 Device capability 只读该 PCI function 的 8/16/32 位配置字段；读取前后
复核设备身份，配置写入和任意 BDF 扫描仍由可信内核/管理器保留。`kernel/user/driver_pci.h`
提供设备信息与只读配置读取封装，供用户态 PCI 驱动发现 capability 链。
用户线程进入 READY 前，内核验证入口位于用户可执行页、初始栈顶下方位于用户可写页，
并拒绝使用内核地址空间；检查与映射 syscall 由同一调度锁串行化。该检查在 x86-64
同时尊重 NX 位，在 AArch64 检查 EL0 执行权限。
x86-64 用户态与内核态通过 `SWAPGS` 分离 GS base，所有用户来源的异常/中断在运行 C
处理器前切入 per-CPU GS；syscall 入口也先切换 GS。用户态不能改写 FSGSBASE 指令可用位，
因为线程上下文尚未保存 FS/GS base；NMI 处理器不依赖 GS，以覆盖不可屏蔽中断落在切换窗口的情况。
x86-64 中断返回用户态前还会验证保存的 RIP/RSP 与 CS/SS，并确保 RIP 可执行、RSP 可写；
非法中断返回上下文会终止该线程，避免 `IRETQ` 在 ring 0 因用户控制的坏栈触发致命异常。
x86-64 的 syscall 返回在执行 `SYSRET` 前再次验证用户下一条 RIP 仍是低半区可执行页，
且保存的用户 RSP 位于可写页；无效返回上下文会终止该线程，避免用户控制的非规范 RIP
令 `SYSRET` 在 ring 0 触发致命异常。
ABI 仍在原型阶段，但系统调用编号与 ABI 信息前缀已采用可扩展的版本化规则；
在发布稳定用户态 SDK 前，还需逐项核定每个 syscall 的参数、权限和错误语义。

ABI 的目标是与 ISA 无关，硬件差异封在 arch 层；当前仅有 x86-64 和 AArch64
实现。RISC-V 尚无启动、页表、中断、上下文切换或系统调用入口，不能视为受支持目标。

## 3. Linux 与 Windows 应用兼容路线

### OS 原生应用包、可执行文件与 ISA

OS 需要分别支持 OS 原生应用包、Windows PE `.exe`/`.dll` 和 Linux ELF 用户程序；这三者属于安装包与用户程序 ABI 的范围。驱动包和驱动 ABI 独立设计，不能把普通应用加载器当作驱动加载器。

OS 原生应用包先采用 ZIP 容器，包含版本化 manifest、应用 ID、入口、源码或可移植构建输入、依赖、请求的 capability、构建目标与签名信息。v1 的可审查格式见 [OS 应用包 v1 规格](app-package-v1.md) 和 [`os-app-package-v1.schema.json`](../config/os-app-package-v1.schema.json)。包格式负责分发和安装；它本身不是运行时可执行文件。LLVM 由 OS 管理并在无特权构建域中按本机 target triple 编译应用源码，再链接到有版本的 OS 用户态 ABI。安装器把产物按源码、依赖、编译器版本、目标 ISA 和 ABI 版本做缓存键，避免把错误架构或旧 ABI 的产物当成可运行程序。若包只包含某个 ISA 的原生机器码，就只能在兼容目标上运行；LLVM 不会把任意既有二进制转换成另一 ISA。

安装器和编译器以无特权构建域运行。manifest 只能声明应用需要的权限，不能自行授予权限；实际 capability 由 Permission Broker 按用户确认和系统策略发放。第三方应用包的签名验证、依赖解析、可复现构建和撤销机制是包管理器必须提供的边界。

运行层按 ABI 人格分流：OS 原生程序使用 OS 用户态 ABI；Linux ELF 进入 Linux syscall/运行库人格；Windows PE 进入 PE 装载器和 Win32/NT 用户态兼容层。文件格式识别只负责解析映像，不代表相应 API、系统调用或运行时已兼容。为降低工具链负担，OS 原生机器码可先使用带 OS ABI 标识的 ELF64；ZIP 应用包仍是独立格式，不必另造一套机器码容器。

内核和原生驱动按每个受支持 ISA/平台分别交叉编译，例如 x86-64 与 AArch64。原生驱动使用 OS 自己版本化、签名且受 capability/IOMMU 限制的驱动接口。Linux `.ko` 绑定特定 Linux 内核 ABI、配置与符号版本，Windows `.sys` 绑定特定 NT/WDM/KMDF ABI；支持 Linux ELF 应用或 Windows PE 应用不会自动获得这两类驱动的兼容性。

**选定的二进制驱动兼容架构：每驱动一个兼容小虚拟机 + 动态二进制翻译（DBT）+ 软件沙箱。** 每个 `.sys` 或 `.ko` 在独立的兼容 VM 中观察到目标 Windows NT 或 Linux 内核 ABI；这里的“小虚拟机”是单驱动 guest 的 ABI、CPU 状态、私有内存和资源边界，不是把宿主 OS 整体移入 VMX root/EL2。DBT 在 guest 内解释或翻译受支持的源 ISA 指令（当前驱动 guest 以 x86-64 为主；AArch64 宿主使用受检解释器，x86-64 原生块缓存仅在受限场景启用），并实施指令、控制流和 guest 内存访问检查；软件沙箱拒绝未授权的特权操作，并把已建模的内核调用、中断和 I/O 交给版本化 ABI shim 与 capability 检查的宿主 Broker。驱动不能直接进入宿主 ring 0/EL1，也不能直接触碰其他驱动或宿主内存。DMA 由 IOMMU 限定到该驱动的独立域；虚拟中断、定时器、内核对象和内存管理也由相应 ABI 人格模拟。当前原型已支持 Linux ELF 未定义函数导入重定向到合成 guest thunk；DBT 可暂停 guest，并由绑定 profile 的可信 shim dispatcher 执行已注册 helper；未知 shim 会拒绝。Linux registry profile/dispatch 框架已内置受 guest 边界检查的内存/字符串 helper、strcmp/strncmp/strchr/strrchr、kmemdup/kstrdup/kstrndup、kcalloc/kmalloc_array/kfree_sensitive，以及 2 MiB guest heap 的 kmalloc/kzalloc/__kmalloc/kfree（最多 128 项、分配和释放时清零、DMA zone 不可用）；Windows 侧现有绑定目标 NT build 的有限设备对象与同步 IRP 路径，并由 Ring 3 runner 通过 capability endpoint 提供 guest 内设备枚举、会话、buffered device-control、SystemBuffer READ/WRITE 以及 QUERY_INFORMATION；x86-64 Ring 3 客户端已通过该 endpoint 对 Null.sys 做 OPEN/WRITE/READ/QUERY_INFORMATION/CLOSE 验证；这还不是主机硬件设备 broker。更广泛的 Linux shim、Linux 设备事件和通用设备 broker 仍未实现；Windows PE 加载和 DriverEntry/Unload 生命周期也仍是受控原型。

Linux 驱动 shim registry ABI v5 现在将 `printk`/`_printk` 导入重定向到限长、限速的 OS 用户日志接口。它在 guest 内解析常见 x86-64 SysV 整数/字符串格式，拒绝未知和内核扩展格式，不暴露宿主地址；x86-64 与 AArch64-host 严格对象编译通过，尚无真实 guest 的格式运行时验收。
Linux 驱动 shim registry ABI v6 增加 `strscpy`/`sized_strscpy` guest-bounded hostcall：完整验证目的容量，只读取有界 guest 源，截断/零容量按 Linux 语义返回 `-E2BIG`，容量上限 16 MiB；两个架构的对象均严格 freestanding 编译并更新静态归档，尚无真实 `.ko` guest 验收。

项目不把整个宿主内核搬到 VMX root/EL2。那会让整个内核都成为更高特权层的一部分，并扩大需要信任和验证的代码范围；中断、设备与 DMA 管理也必须按 hypervisor 的边界重新组织。当前选择把高权限留在宿主内核，只让逐个驱动通过 DBT 在独立 guest 中运行，再由窄化的 hostcall 与设备 broker 提供权限。

`.sys` 与 `.ko` 使用不同的 ABI 人格、内核版本/配置模型和设备服务适配器；DBT 只解决指令集与安全执行问题，不会凭空实现 Windows/Linux 内核语义。未建模的导出符号、私有扩展或硬件行为必须拒绝加载或保持隔离，不能放宽成宿主特权访问。因此“任意驱动”是长期兼容目标，实际覆盖取决于 ABI 实现和驱动依赖；安全边界由宿主 capability、VM 内存隔离、DBT/SFI 校验、IOMMU 与可撤销设备会话共同保证。原生 OS 驱动仍使用原生 ring 3 驱动 ABI。

不能把普通 KMDF/WDM `.sys` 当成 PE 用户程序直接启动：它依赖 `DriverEntry`、I/O 请求、PnP、电源管理、内核对象和内存/中断接口。x86-64 PE 用户程序加载器现在只接受 Windows GUI/CUI 根可执行映像，并在映像映射前拒绝 Native 子系统入口；这可防止把 Native 驱动入口误当普通应用启动。原始驱动路径仍有受限 x86-64 DBT/SFI 微操作解释器、W^X 原生块缓存，以及只处理精确 `vermagic`、有限 section 和有限 RELA 的 `.ko` 输入原型。Windows 路径新增了 `pe_format.c` 纯 PE 格式解析器和 `.sys` 映像准备器：仅接受 AMD64 Native 子系统可执行映像，并校验可执行映像标志、入口点和基址重定位目录，要求有基址重定位目录，把 DIR64 指针调整到 guest RVA 空间，逐节生成代码区间与读写执行权限，并要求导入经 NT ABI allowlist 映射为 shim ID；`driver_compat_windows_pe_load` 可把准备后的映像装入 DBT guest，留下 `DriverEntry` RVA 和 READY 状态。DBT 启动接口可按 Windows x64 ABI 设置 RCX/RDX/R8/R9 并预留 32 字节 shadow space；新增的 `driver_compat_windows_pe_start_driver_entry` 会按 guest 偏移构造最小 `DRIVER_OBJECT`、`DRIVER_EXTENSION`、`UNICODE_STRING` 和服务路径，再调用入口。`driver_compat_windows_pe_collect_driver_entry` 只在 guest HALTED 后读取 NTSTATUS 和已安装的回调表，并要求所有非空回调指向经过 DBT 解码的 guest 指令边界。新增 `driver_compat_windows_module_t` 将映像加载、DriverEntry、逐 DBT block step、绑定 profile 的 hostcall、DriverUnload 和销毁连接成用户态生命周期状态机；DriverEntry 仅在 NT_SUCCESS 时激活，失败时不会调用 Unload。`scripts/package-windows-driver-compat.py` 为外置原始 `.sys` 生成独立 Ring 3 runner、manifest 与 staging 描述；内核验证启动 tag 的 SHA-256 后，只向 runner 提供只读且不可执行的驱动映像 capability，PE 加载完成后 runner 立即解除映射。runner 使用首个 Memory Broker capability 分块映射按 `SizeOfImage` 计算的 guest 存储，映射为 RW/NX，然后逐块驱动生命周期状态机。AArch64 允许只授予一个 Memory Broker 的软件 guest manifest。新增的 Windows shim ABI v1 提供按 profile ID 绑定的 fail-closed 导入解析/hostcall 分发，目前只允许受支持的 `ntoskrnl` 模块名与 `RtlInitUnicodeString`、`RtlInitUnicodeStringEx`、`RtlCopyUnicodeString`、`RtlAppendUnicodeStringToString`；未知模块、符号和 ordinal 导入均拒绝。字符串缓冲区的 guest span 会先按读/写权限整体验证，Unicode 扫描和分块复制有固定上限；`RtlCopyUnicodeString` 的长度截断及 `RtlAppendUnicodeStringToString` 空间不足行为依照 [Microsoft 的 RtlCopyUnicodeString 文档](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-rtlcopyunicodestring) 和 [RtlAppendUnicodeStringToString 文档](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-rtlappendunicodestringtostring)。它尚未模拟 `DriverSection`、默认无效请求分派例程、完整 NT 内核调用、PnP power 与通用 PnP 分派、中断、DMA 或设备代理；目前有受限同步 START_DEVICE/REMOVE_DEVICE；x86 manager 通过显式 SYS_DRIVER_STOP 关闭服务 endpoint，并在 runner 关闭会话、PnP remove、DriverUnload 和销毁 guest 后等旧线程组静默，随后才允许重开 endpoint（该 x86 路径现已在 QEMU 中由 Ring 3 driver-control service 测试客户端验证 volume.sys 的 orderly stop/PnP remove/DriverUnload，runner exit 0，并验证旧组 quiesce 后经 OP_START 重启及第二次 DriverEntry/endpoint active）；AArch64 的常驻 user:supervisor 持有 OBJ_DRIVER_MANAGER capability，处理 IRQ 故障并调用 capability-gated SYS_DRIVER_STOP/SYS_DRIVER_START；受限 AArch64 driver-control service 同样持有 manager capability 并通过 app manager 向设置端提供枚举/start/stop，PL031 的 orderly stop/restart 已在 QEMU 中验证，并连续 3 轮通过。kernel manager 仍未提供完整 NT callback/设备 broker 语义。该阶段目前限 64 MiB guest 映像、16 MiB runner ELF 文件和 DBT 指令子集；不支持代码会被拒绝。因此它是受限的映像装载、入口/卸载生命周期、回调发现和少量 Rtl 调用原型，不代表普通或任意 `.sys` 已能运行；Linux ABI shim 仍不完整。稀疏映像继续禁用原生 JIT。微软文档说明 `DRIVER_OBJECT` 由 I/O 管理器创建并传给 `DriverEntry`，并列出其主要字段；本原型在 guest 中生成的是有限 ABI 对象，不是完整的 NT I/O 管理器（[DRIVER_OBJECT 结构](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/ns-wdm-_driver_object)）。微软也明确区分用户态与内核态驱动：内核态代码共享内核地址空间，错误写入可能破坏系统；UMDF 通过用户态 host 和内核 reflector 转发 I/O，且部分驱动功能仍要求 KMDF（[Windows 驱动运行模式](https://learn.microsoft.com/en-us/windows-hardware/drivers/gettingstarted/user-mode-and-kernel-mode)、[UMDF 架构](https://learn.microsoft.com/en-us/windows-hardware/drivers/wdf/detailed-view-of-the-umdf-architecture)、[UMDF/KMDF 适用性](https://learn.microsoft.com/en-us/windows-hardware/drivers/wdf/user-mode-driver-framework-frequently-asked-questions)）。

Windows NT 10.0.26100.9974 的 build-pinned shim profile v2 增加了受限的 `KeInitializeDpc`、`KeInsertQueueDpc`、`KeRemoveQueueDpc`，并用每驱动可信队列在 guest ISR 返回后串行执行 `DISPATCH_LEVEL` 回调。它仍是单虚拟 CPU 模型；DPC timers、threaded DPC、目标处理器和 SMP 并行未实现，也未通过真实 guest 或硬件中断验收。细节与限制见[驱动二进制沙箱设计](driver-binary-sandbox.md)。

**当前状态**：仓库已有 x86-64 与 AArch64 内核/镜像构建，也有 Linux ELF 与 Windows PE 的有限加载和 ABI 原型；新用户线程第一次进入用户态时，两种 ISA 的通用寄存器现在都会清零，避免把创建线程时残留的内核寄存器值带给应用。OS 原生应用 ABI 预览已有两种 ISA 的 C 启动桩、C 头文件和 ELF 链接模板，约定 `main(argc, argv)` 从初始 ELF 栈取参；`main` 返回时通过 ABI 1.32 的 `SYS_THREAD_EXIT_GROUP` 结束同一进程组，复用调度器的线程、能力和地址空间回收路径，并把 signed 32-bit 返回值交给 App Manager。App Manager 有界保存最近 64 个完成实例的退出状态，并提供按不透明 instance ID 查询的 IPC 操作。该状态 API 已通过 Desktop Session 的只读 GET_LAST_APP_STATUS 操作供受信任的 Settings 查询，Apps 页面显示最近一次经 Desktop Session 启动的应用及其运行或退出结果；该 UI 路径尚无 QEMU 运行验收。两种构建脚本现在先打包 Hello 源码，再通过主机端固定 LLVM 配方从 ZIP 构建 ELF，内核通过现有 ELF 加载器和原生 syscall 人格启动它；该启动路径不是 ZIP 应用安装。ZIP 原生应用包 v1 已有规格、JSON Schema、最小源码示例和主机端打包、校验、单 ISA 构建及 `build-all` 矩阵构建命令 [`osapp_package.py`](../scripts/osapp_package.py)。`build-all` 只把公开 ABI 头文件放入暂存 SDK，并为输出写入未签名的包/ABI/工具/ELF 哈希溯源记录。Hello 包已由同一个 ZIP 生成 x86-64 与 AArch64 ELF，并经 ELF 头检查确认机器类型；这只是主机端打包/构建证据，不是 OS 内安装。OS 内安装器、LLVM 隔离编译服务、签名验证器、权限审批流程、稳定的 OS 原生用户态 ABI 或通用 Linux/Windows 应用兼容仍未实现。LLVM 工具链可用于多 ISA 代码生成，但不能单独证明“完美兼容”。

进程组退出通知现在由调度器在最后一个已终止线程完成切出、全组 quiesce 时再次发送。App Manager 每次通知只做一次有界清理并回到 endpoint 阻塞等待，不再通过 `sched_yield()` 轮询远端 CPU 的切换完成。

目标是在 x86-64 上运行 Linux ELF 程序和 Windows PE `.exe` / `.dll`，并逐步扩大
实际应用兼容范围。`.dll` 是进程内的动态库，支持 PE 文件装载本身不等于支持 Windows
应用；应用还依赖 Windows API、DLL 导出/导入与运行时约定。每个格式和 API 兼容层都必须
在用户态演进，内核只提供稳定、与应用人格无关的隔离和资源原语。

```text
Linux ELF ───────────────→ Linux ABI 人格 / 系统服务 ──┐
                                                       ├→ 微内核机制与驱动服务
Windows PE EXE + DLL ───→ Wine 类 Windows API 层 ──────┘
```

Linux 路径的工作不是只实现少量 POSIX 调用：需提供 Linux syscall ABI、ELF 装载与动态链接、
进程/线程、虚拟内存、文件描述符、信号、等待/IPC、时间与同步原语，再由用户态 VFS 和设备
服务接入。系统调用接口需按目标 ISA 精确实现，并保持已发布语义兼容；ABI 规划参考
[Linux syscall ABI 文档](https://docs.kernel.org/admin-guide/abi-stable.html)。


当前 x86-64 与 AArch64 都可装载并运行一部分 Linux ELF64 用户程序，内核按 ISA 提供 Linux syscall ABI 人格。两种架构的 QEMU 运行记录包括动态链接 mlibc 程序的 TLS 与 pthread 创建/加入、Linux 文件系统 syscall smoke、AF_UNIX/IPv4 网络子集，以及基于真实 libwayland 客户端的 Wayland 显示路径；Mesa EGL softpipe 的图形 smoke 也已在两种架构运行。x86-64 另有 e1000 网络、SDL3 framebuffer 和更多 Wayland 指针交互验收。动态 ELF 解释器、受限 `execve`、mmap/mprotect、线程同步、文件描述符、计时、轮询与部分 socket/IPC 已经实现，但每项语义和 ISA 覆盖仍不相同；具体边界和运行证据见 [第三方组件集成记录](third-party-integration.md)。

2026-12-24 Linux `stat`/`statx`/`fstat` 时间戳：x86-64 `stat`/`fstat`、AArch64 `stat`/`fstat` 从 `vfs_node_info_t` 填充 `st_atime`/`st_mtime`/`st_ctime`（秒级，nsec 为 0）；`statx` 同步填充 atime/mtime/ctime/btime，并且仅当对应值为非零时设置 `STATX_ATIME`/`MTIME`/`CTIME`/`BTIME` mask bit。FAT 的路径 stat 通过 `fatfs_stat`、FAT `fstat` 通过打开时保存的 drive 路径/时间戳提供时间，其他未提供时间戳的后端返回 0；这使 Linux 用户态可观察到 lwext4 时间戳，也支撑 File Manager 的 `Date 0-1`/`Date 1-0` 修改时间排序。2026-12-24 AArch64 `linux_aarch64_smoke.S` 在 lwext4 写入/fsync 后通过 `newfstatat`（79）验证 AArch64 `struct stat` 的 atime/mtime/ctime 偏移 72/88/104 非零，并通过 `statx`（291）验证 mask 的 ATIME/MTIME/CTIME 位（0xE0）和对应偏移 64/112/96 非零；测试脚本新增 `-KernelImage` 以换入当前 AArch64 内核，并加入 stat marker。2026-12-24 AArch64 `fstat` 时间戳验收：`lwext4_file_t` 保存打开文件的 VFS 相对路径和打开时节点快照，`lwext4_fstat` 先经 `lwext4_stat_path` 刷新时间，路径失败或时间全零时回退快照；写/创建/截断/追加打开记录内核 RTC 时间，若打开时 stat 尚看不到刚设置的 inode 时间则填入该值。`linux_aarch64_smoke.S` 在 fsync 后、close 前调用 `fstat`（80），验证同一 struct stat 偏移的三个时间非零并输出 `AArch64 Linux fstat timestamps: PASS`；测试脚本增加 fstat marker/`fstat_seen`。重建 x86_64/AArch64 `lwext4.a`（isolated kernel 链接该预构建归档）后重建内核，两次 AArch64 QEMU 运行通过并保持既有 markers，x86-64 内核编译通过。限制为秒级精度、无时区/闰秒/亚秒语义；AArch64 测试仅覆盖单个 lwext4 文件且不断言精确时间值；fstat 在改名/删除后只能回退打开时快照，x86-64 Linux fstat 未单独运行时断言，FAT fstat 时间仍为 0。

这属于能运行一组经过验证的 Linux 应用和运行库的兼容层切片，不等于通用 Linux ABI 完成。`fork`、真实信号分发、完整进程间共享语义、大量 syscall、普遍的 libc 行为、完整 Wayland 协议以及普通文件的共享映射写回仍不完整；外部网络应用、完整发行版和任意 Linux 桌面程序不能据此视为兼容。尚未实现的 syscall 会返回 `-ENOSYS`，内存/定时器等接口也有明确上限。

Windows 路径优先采用用户态兼容层：建立 PE/COFF 装载器和 DLL 解析/装载基础，再实现
Windows API 到本系统服务的适配层。Wine 的架构说明其作为兼容层将 Windows API 调用转换为
POSIX 系统调用；本系统的对应目标是转换到自己的 Linux 人格/用户态服务，而不是在内核中
复制 NT 内核或 Win32。[Wine 项目说明](https://www.winehq.org/about)
当前新增的 `pe64_inspect_image` 验证 AMD64 PE32+ 文件/节结构、边界和 W^X 属性，
`pe64_visit_imports` 可有界遍历 DLL 名、按名/序号导入和 IAT RVA，
`pe64_lookup_export` 可按名/序号查找导出并识别转发导出，
`pe64_parse_forwarder` 可有界解析 `MODULE.symbol` 与 `MODULE.#ordinal` 并拒绝溢出序号；
`pe64_resolve_export` 通过调用方提供的已映射模块解析器递归解析转发导出，最多跟随 16 层，
同时拒绝未知模块、格式错误和超深循环链。新增的 `pe64_load_executable` 从 EXE 开始，
通过调用方的 DLL 源查找和基址分配回调递归装入导入模块；模块缓存先登记正在映射的映像，
因此循环导入复用同一地址和记录，最多保存 64 个模块，依赖嵌套最多 8 层；映射校验元数据和
失败回滚范围分配在内核堆上，避免递归映像映射耗尽 16 KiB 线程栈。x86-64 QEMU 启动自检使用合成导出表
覆盖按名称转发、按序号转发及循环链深度限制，也检查溢出序号、非法字符和缺失 NUL 终止符；
PE 映射自检已改为从 EXE 开始并验证加载器自动装入其 DLL 和填充 IAT
(`build/qemu-x86-windows-pe-forwarder.log`)。实际 Windows DLL 搜索规则、完整映像生命周期、
PEB loader lists 由线程入口初始化；实际 DLL 搜索规则、完整映像生命周期和一般 Windows API
运行时仍未实现。
`pe64_visit_relocations` 校验并枚举 x64 DIR64 重定位目标。`pe64_map_image` 现在可将一个
AMD64 PE32+ 镜像映射到现有用户地址空间，复制头和节、应用 DIR64 重定位、通过调用方提供的
解析回调填充导入 IAT，并按节属性收紧 W^X 页权限。`pe64_load_executable` 已用于 x86-64
启动自检和 ring-3 执行自检：测试使用 LLVM 构建的 PE32+ EXE 与 DLL，EXE 含强制 DIR64
重定位的函数指针，并从同一 DLL 按名称导入两个函数、按序号导入一个函数；加载器从 EXE
开始，查找并映射 DLL 一次后，为三个导入分别填充 IAT。自检计数确认 DLL 查找和基址分配都只发生一次，核对三个 IAT
都指向对应的可执行导出页，并检查重定位结果、入口权限和地址空间回收。
PE 导入表还用一个最小合成映像验证了 ordinal 0 被作为按序号导入交给解析器，而不是误判为无效符号。
QEMU 自检将这两个样例装入用户线程并实际进入 ring 3：
Win64 专用线程入口建立 `RSP == 8 (mod 16)`、返回槽和 32 字节 shadow space，精简 EXE
调用 DLL 的两个命名导出和一个序号导出，
将返回值 43 写入
导出标记后自旋；内核观察到标记后终止线程组并等待地址空间回收。日志
`build/qemu-x86-windows-pe-forwarder.log` 记录
`Windows PE EXE->DLL ring3 call/result/reclaim PASS`。这证明特制样例的 PE 指令、导入跳板、
IAT 和一个 DLL 调用能在 ring 3 运行。

另一个 x86-64 QEMU ring-3 样例从普通 PE EXE 导入打包的 `msvcrt.dll`，加载器再递归装入
`kernel32.dll`；样例实际调用 `malloc`、`free`、`_strdup`、`strlen`、`strcmp`、`qsort`、
`bsearch`、`strtol`，检查结果标记并通过
`ExitProcess` 退出。启动日志记录 `Windows PE -> msvcrt -> kernel32 malloc/free/string ABI PASS`。
这些入口来自 vendored `msvcrt.c`，`qsort`/`bsearch` 通过导出别名连接其实现；这只验证由
调用方 allowlist 指定的一个 DLL 依赖链及有限 CRT/heap ABI；仍没有通用 DLL 搜索、
完整 C 运行库或一般 Windows 应用兼容性。

Win64 启动现在映射最小 TEB、PEB 和 `RTL_USER_PROCESS_PARAMETERS`。GS 指向 TEB；内核切换
线程时保存其用户 GS base。PEB 提供映像基址和进程参数指针，进程参数包含 ASCII 映像路径、
无参数命令行、空环境块和标准句柄；`ProcessHeap` 使用该 shim 约定的句柄 1。TEB 包含
自指针、初始栈界限、进程/线程 ID 与
LastErrorValue，`GetLastError`/`SetLastError` 和文件 API 错误码同步到该字段。PEB loader lists
现在记录启动时已映射的 EXE/DLL；内核生成 W^X 启动跳板，按装载记录的反向顺序调用
PE 装载器记录依赖完成后序，内核据此生成初始化顺序链表，并在 EXE 入口前按依赖优先次序调用
各 DLL 的 `DllMain(DLL_PROCESS_ATTACH)`；回调失败时通过 Win32 退出系统调用终止进程，成功后
跳转到 EXE 入口。此路径目前只有 x86-64 构建证据，尚无 QEMU ring-3 运行验证；AArch64 构建
仅确认该 x86-64 专用代码不会影响该目标。真实命令行/环境传入、TLS/FLS 和多线程独立
TEB 尚未实现。

另一个 PE32+ 样例的导入表真实命名 `kernel32.dll`，并按名导入 `GetStdHandle`、`WriteFile`、
`ExitProcess`、`GetLastError`、`SetLastError`、`GetCurrentThreadId`、`GetCurrentProcessId`、
`GetFileAttributesW`、`CreateFileW`、`ReadFile` 与 `CloseHandle`；
构建时打包了只含有限样例导出的 `kernel32.dll` shim。Win64 personality 可请求 stdout/stderr
伪句柄，通过受限 syscall 写入最多 255 字节的文本、退出当前进程组、维护线程级 LastError，
并返回非零线程和进程 ID；写入拒绝嵌入 NUL 的数据。QEMU 日志记录
`Win32 GetFileAttributesW/CreateFileW/ReadFile/CloseHandle bridge PASS`，样例还检查 LastError 往返值、
ID 返回值及 Win64 syscall 白名单。`GetFileAttributesW`、`CreateFileW` 将有界 UTF-16 ASCII
绝对路径转换为 VFS 路径，并只在内核显式授予线程 `THREAD_WINDOWS_VFS_READ` 或
`THREAD_WINDOWS_VFS_WRITE` 后访问。`CreateFileW` 支持 `GENERIC_READ`/`GENERIC_WRITE` 组合与
`CREATE_NEW`、`CREATE_ALWAYS`、`OPEN_EXISTING`、`OPEN_ALWAYS`、`TRUNCATE_EXISTING`，拒绝非零
共享模式、安全描述符和模板；每个线程最多持有 16 个句柄，句柄记录独立的读写权限。
同步 `ReadFile`/文件句柄 `WriteFile` 每次最多 64 KiB；标准输出/错误仍只接受最多 255 字节
的不含 NUL 文本。`CloseHandle` 关闭句柄，线程退出会回收剩余句柄。现增加
`GetFileSizeEx` 与 `SetFilePointerEx`：前者查询打开句柄的大小，后者支持 `FILE_BEGIN`、
`FILE_CURRENT`、`FILE_END` 的有符号偏移，拒绝移到文件开头之前并允许定位到 EOF 之后；
二者沿用线程级 VFS 授权与句柄。新定位语义已有 x86-64 编译证据，尚无 ring-3 运行覆盖。
普通文件的读写权限分别绑定到内核设置的 VFS 根目录。启动 PE 自测获准读取 ``/ext``，其 ``/ext`` 写打开仍被拒绝；另以独立 `THREAD_WINDOWS_DEVICE_NULL` 设备权显式授予 `\\.\NUL`，映射到 `/dev/null`，并验证写入丢弃、字符类型、`ERROR_HANDLE_EOF`/零字节读取和关闭。该设备授权不放宽普通文件路径根目录。`DeleteFileW`
已导出并连接到受写根目录授权保护的 VFS 删除操作；它拒绝删除目录，错误码写入线程级
LastError，并拒绝删除仍被 Win32 句柄打开的路径。`MoveFileW` 支持同一 VFS 挂载内移动
文件或目录，拒绝覆盖目标、仍被打开的路径并返回跨挂载错误。句柄槽仍按线程保存；共享的
打开路径登记在 VFS 锁下拒绝其他 Win32 线程对独占文件进行冲突操作。两项接口目前只有
x86-64 构建证据，启动样例没有写权限，也无 ring-3 运行验证。
新文件写入路径目前只有 x86-64 编译证据，尚未授予任何启动样例写权限，也没有 QEMU ring-3
写入验证。QEMU ring-3
测试验证 ``/ext`/README.TXT` 的 archive 属性、读出 `This`、关闭句柄，以及拒绝写打开并返回
`ERROR_ACCESS_DENIED`。shim 另导出 `GetProcessHeap`、`HeapAlloc`、`HeapFree`、`HeapReAlloc` 和
`HeapSize`；它们共享一个 DLL 内锁保护的 4 MiB 首次适配堆，支持块拆分/合并及零初始化，
但尚未加入运行回归。另有 `GetCurrentProcess`/`GetCurrentThread` 伪句柄和 `GetFileType`
（识别标准字符句柄及 VFS 磁盘文件句柄）。`kernel/include/abi/win32_subset.h` 提供 shim API
的导入声明与常量。shim 总共导出 127 个 Win32 API，包括基于 100 Hz 调度 tick 的 `Sleep`
（毫秒向上取整，零延迟让出 CPU）、单调启动时间 `GetTickCount64`、固定 1000 Hz 并复用
毫秒 tick 的 `QueryPerformanceFrequency`/`QueryPerformanceCounter`、基于内核实时时钟的
`GetSystemTimeAsFileTime`/`GetSystemTimePreciseAsFileTime`、通过 TEB/PEB 读取的
`GetCommandLineW` 和 `GetEnvironmentStringsW`，以及校验静态空环境块的
`FreeEnvironmentStringsW`，查询已映射模块的 `GetModuleHandleW`/`GetModuleFileNameW`，以及基于 PE 导出表的
`GetProcAddress`（按名称/序号查找并递归解析有界转发导出）。`GetModuleHandleA`/`GetModuleFileNameA` 支持 ASCII 名称/路径；`LoadLibraryA/W` 仅获取启动时已装载 DLL 并原子增加 `load_count`，`FreeLibrary` 原子减引用且保留启动基准引用直到进程退出，动态文件装载和即时卸载仍未实现。内核从 PE 装载器记录
生成有界的 PEB loader load-order/memory-order lists，模块项及 Unicode 名称映射在进程地址空间；
初始化顺序链表按依赖完成后序生成。TEB/PEB/进程参数的 Win64 前缀布局已集中定义在
`kernel/include/abi/win64_process.h`，内核和 shim 共用编译期偏移/尺寸断言。当前命令行只含映像路径，环境包含最小 `PATH=/ext`、`TEMP=/ext`、`TMP=/ext`、`USERPROFILE=/ext` 变量；路径仅支持 ASCII，重叠 I/O、共享模式、
路径范围授权、文件共享/重叠 I/O、`ExitProcess` 退出码保存和一般 `kernel32.dll` 调用集合仍不支持。

新增的 kernel32 用户态导出包括 32/64 位 `InterlockedIncrement`/`InterlockedDecrement`/`InterlockedExchange`/`InterlockedExchangeAdd`/`InterlockedCompareExchange`、`InterlockedExchangePointer`/`InterlockedCompareExchangePointer`、`GetTickCount`、`AreFileApisANSI`、`IsDebuggerPresent`，以及 `lstrlenA/W`、`lstrcpyA/W`、`lstrcatA/W`、`lstrcmpA/W`、`lstrcmpiA/W`。还提供支持 `CP_UTF8` 与 7-bit ASCII `CP_ACP` 的 `MultiByteToWideChar`/`WideCharToMultiByte`，覆盖长度查询、缓冲区不足、surrogate pair、默认字符和非法字符错误路径，但不实现 best-fit、预组合/分解或其他代码页；以及 `InitializeCriticalSection`/`InitializeCriticalSectionAndSpinCount`/`InitializeCriticalSectionEx`/`SetCriticalSectionSpinCount`/`EnterCriticalSection`/`TryEnterCriticalSection`/`LeaveCriticalSection`/`DeleteCriticalSection`，使用 40 字节 x64 opaque 存储和 guest 原子指令实现递归锁，spin count 只保存、不参与调度，等待使用 `Sleep(0)`；另提供 `TlsAlloc`/`TlsFree`/`TlsGetValue`/`TlsSetValue` 和 `SetUnhandledExceptionFilter`，TLS 是 64 槽进程级表（当前没有 Win32 线程创建 API），异常过滤器只保存并返回旧值，不派发异常。Interlocked 操作使用 guest CPU 的原子指令；字符串函数按 NUL 终止语义实现，`lstrcmpiA/W` 只做 ASCII A–Z 大小写折叠；编码转换也不进行 best-fit 或其他代码页映射。这些接口不新增内核 syscall，也不改变既有 Win32 smoke 的结果掩码；完整 x86-64 QEMU 启动中 smoke 会输出 `Win32 atomic and string API bridge PASS`、`Win32 UTF-8/ANSI conversion API bridge PASS`、`Win32 critical-section API bridge PASS` 和 `Win32 TLS and exception-filter API bridge PASS`。

kernel32 进一步提供 UTC 时间转换：`GetSystemTime`、`GetLocalTime`、`FileTimeToSystemTime`、`SystemTimeToFileTime`、`FileTimeToLocalFileTime`、`LocalFileTimeToFileTime` 和 `GetTimeZoneInformation`。它们复用既有 `GetSystemTimeAsFileTime` 的实时时钟路径，不新增内核 syscall；本地时间等于 UTC，local file time 转换是恒等映射，`GetTimeZoneInformation` 返回 Bias 0、`UTC` 名称和 `TIME_ZONE_ID_UNKNOWN`。转换支持 1601–30827 年（含闰年、day-of-week 和毫秒精度），并在非法输入或空指针时失败；不支持时区数据库、DST、`GetDynamicTimeZoneInformation`/`SystemTimeToTzSpecificLocalTime` 等。Win32 smoke 的 `win32_time_conversion_test` 验证 SYSTEMTIME/FILETIME/TIME_ZONE_INFORMATION 布局、当前时间与 1970 纪元往返、闰日、本地恒等转换、时区字段、非法输入和空指针，成功输出 `Win32 time conversion API bridge PASS`；两次完整 x86-64 QEMU 运行通过既有 UCRT/Win32 markers 和该 marker，无 mismatch 或 panic。

x86-64 Win32 文件层新增受限目录枚举：系统调用 110（`SYS_WIN32_ENUM_DIRECTORY_W`）按索引枚举绝对 ASCII UTF-16 目录，返回 UTF-8 名称、目录/普通属性、文件大小和三个 FILETIME（创建/访问/写入），跳过 `.`/`..`；只对 Win32 x64 白名单开放。kernel32 导出 `FindFirstFileW/A`、`FindNextFileW/A` 和 `FindClose`（当前导出总数 113），用 8 个固定搜索上下文保存目录和模式，支持主路径拆分、大小写不敏感的 ASCII `*`/`?` 匹配及 `*.*` 全匹配，A 版本复用 W 搜索。FindNext 结束后返回 `ERROR_NO_MORE_FILES`，非法句柄、空模式和输出缓冲区不足按 Win32 错误返回。Win32 smoke 的 `win32_find_file_test` 验证 592/320/296 字节布局、`*.*`、`*.txt`、精确文件名、无匹配、A 版本、`.`/`..` 过滤、文件大小、非零文件时间、目录属性和非法句柄，输出 `Win32 FindFirstFile/FindNextFile/FindClose bridge PASS`；两次完整 x86-64 QEMU 运行通过。限制：绝对 ASCII 路径（最多 260 宽字符）、固定 8 个搜索句柄、目录/普通/只读属性（只读由子项 `vfs_stat` 的 `mode & 0222 == 0` 推导，HIDDEN/SYSTEM/ARCHIVE 不映射）和从 VFS 取得的时间戳（其他未实现时间戳的后端为 0）、无相对路径/盘符/UNC/重解析点/8.3 名称；内核按索引重开目录，大目录效率有限。Win32 smoke 自检栈从 1 页扩到 16 页（64 KiB）以容纳新的调用链，其他 Windows 进程栈策略未改变；AArch64 Win32 personality 仍未实现。

kernel32 另导出 `GetCurrentDirectoryW/A` 和 `SetCurrentDirectoryW/A`（导出总数 117），并在 `GetFileAttributesW`、`CreateFileW`、`DeleteFileW`、`MoveFileW`、`CreateDirectoryW`、`RemoveDirectoryW` 和 `FindFirstFileW` 的 VFS syscall 前统一解析路径。当前目录是 kernel32 DLL 内静态状态，默认 `/ext`；相对路径按当前目录补全并只做词法 `.`/`..` 折叠，分隔符规范为 `/`，路径上限 260 宽字符；以双分隔符开头的设备/UNC 形状路径仍交回内核原本的有界处理（保留 `\\.\NUL`），盘符冒号路径被拒绝，A 版本复用 W 实现。Win32 smoke 的 `win32_current_directory_test` 检查初始 `/ext`、`GetCurrentDirectory` 的查询/不足缓冲区语义、成功与失败的 `SetCurrentDirectory`、相对文件/目录/查找/移动/删除操作、`..` 和 A 版本，输出 `Win32 current-directory and relative path bridge PASS`；两次完整 QEMU 运行通过。限制：无 Win32 线程，因此没有每线程 cwd 或并发保护；默认 `/ext` 且不继承内核/父进程 cwd；不实现盘符、UNC/`\\?\`、符号链接/重解析点，只做词法解析；不改变 Linux/OS 原生 cwd，且不是完整 Windows 路径语义。

kernel32 另导出 `GetSystemInfo` 和 `GetNativeSystemInfo`（导出总数 119）。`kernel/include/abi/win32_system.h` 定义 AMD64 48 字节 `SYSTEM_INFO`；实现通过被加入 Win32 x64 白名单的 `SYS_CPU_INFO` 取得在线 CPU 数，用 CPUID leaf 1 的 family/model/stepping 生成处理器 level/revision，并报告 AMD64 架构（9）、4096 页大小、`0x10000` 最小应用地址、`0x7FFFFFFEFFFF` 最大应用地址、由 CPU 数推导的活动处理器掩码、处理器类型 8664 与 `0x10000` 分配粒度；`GetNativeSystemInfo` 与它共用实现。Win32 smoke 的 `win32_system_info_test` 检查布局、字段、CPU 数/掩码一致性和 Native 版本字段，输出 `Win32 system-information API bridge PASS`；两次完整 QEMU 运行通过。限制：仅 x86-64，无 WoW64/AArch64 Win32；掩码最多覆盖 64 个处理器，未实现 processor group、逻辑处理器拓扑、缓存/NUMA 或内存状态 API；地址范围和分配粒度为固定 x64 常量；level/revision 仅来自 CPUID leaf 1。

kernel32 另导出 `GetFullPathNameW/A` 和 `GetTempPathW/A`（导出总数 123）。`GetFullPathName` 复用当前目录/相对路径解析器，进行词法路径补全、`.`/`..` 折叠、绝对路径规范化和 `lpFilePart` 计算，并在缓冲区不足或为空时返回所需长度；A 版本通过 ASCII/CP_ACP 转换复用 W 实现。`GetTempPath` 按 `TMP`、`TEMP`、`USERPROFILE` 顺序读取环境值并保证末尾 `/`，无可用值时回退 `/ext/`。Win32 smoke 的 `win32_fullpath_temp_test` 验证相对/绝对路径、点段、文件部分指针、缓冲区不足查询、A 版本和临时路径，输出 `Win32 full-path and temp-path API bridge PASS`；两次完整 QEMU 运行通过。限制：使用 OS 原生 `/` 分隔符而非 Windows 反斜杠，`GetTempPath` 以 `/` 结尾；不规范化盘符/UNC/`\\?\`（普通盘符路径被拒绝）、不解析符号链接或网络路径；路径上限 260 宽字符；A 版本限 ASCII 输入并按 CP_ACP 转换；未实现 `GetTempFileName`、`GetLongPathName`/`GetShortPathName` 或卷相关临时目录。

kernel32 另导出 `GetDiskFreeSpaceExW/A`（导出总数 127），对应 x86-64 Win32 系统调用 111。内核验证路径属于读根目录并用 `vfs_stat` 确认存在，再读取 `vfs_statfs`，用饱和乘法换算总字节/free/available 字节，并把 free/available 限制在 total 以内；路径不存在返回 `ERROR_FILE_NOT_FOUND`。kernel32 复用相对路径解析器，允许输出指针为空，A 版本经 ASCII/CP_ACP 转换后复用 W 实现。Win32 smoke 的 `win32_disk_space_test` 验证非零总量、字节关系、相对路径一致性、A 版本、空输出指针和不存在路径失败，输出 `Win32 disk-space API bridge PASS`；两次完整 QEMU 运行通过。限制：仅 Ex 版本；未实现旧版 `GetDiskFreeSpace`、卷信息、配额、卷标、簇大小或每用户可用空间；available/free 当前相同且来自 VFS statfs；不验证网络/远程文件系统。

kernel32 另导出 `GetFileAttributesExW/A`（导出总数 127）。`win32_find.h` 定义 AMD64 36 字节 `win32_file_attribute_data_t`（一个 `DWORD` 属性字段、三个 `FILETIME` 和两个 `DWORD` 大小字段）；实现复用有界 `FindFirstFileW`，复制属性、创建/访问/写入时间和 64 位文件大小后关闭搜索句柄。仅接受 `GetFileExInfoStandard`，空参数或非法 info level 返回 `ERROR_INVALID_PARAMETER`，缺失路径沿用 `ERROR_FILE_NOT_FOUND`；A 版本经现有 ASCII/CP_ACP 转换复用 W。Win32 smoke 的 `win32_find_file_test` 检查布局、文件/目录属性、大小与非零文件时间、A 版本、缺失路径、非法 info level 和空指针，输出 `Win32 GetFileAttributesEx bridge PASS`；两次完整 QEMU 运行通过，保留 UCRT/Win32 markers 和 M10。限制：只支持标准 info level；依赖现有 8 个搜索句柄、ASCII 路径和 `FindFirstFileW` 的时间戳语义（当前来自 VFS，未实现时间戳的后端为 0）；未实现 ACL/安全描述符、访问失败细分类或 AArch64 Win32；不新增内核 syscall，既有 smoke 结果掩码不变。

kernel32 另导出旧式 `GetFileSize` 与 `SetFilePointer`（该步导出总数 129）。`GetFileSize` 调用 `GetFileSizeEx`，可选写回高 32 位并返回低 32 位；`SetFilePointer` 从低/高 32 位重建有符号 64 位偏移（无高指针时符号扩展低 32 位），调用 `SetFilePointerEx`，成功后按需写回高 32 位并返回低 32 位，失败返回 `0xFFFFFFFF` 并沿用 Ex 的 last error。Win32 smoke 的 `win32_legacy_file_test` 创建六字节文件，验证高/空 high 指针的 `GetFileSize`、BEGIN/END 定位与 high 指针回写、读回字节、非法 move method 和非法句柄，输出 `Win32 GetFileSize/SetFilePointer bridge PASS`；两次完整 QEMU 运行通过，保留 UCRT/Win32 markers 和 M10，无 mismatch 或 panic。限制：仅实现 Ex 的旧式包装，未实现 `GetFileTime`/`SetFileTime`；未验证大于 4GB 文件或真实高 32 位偏移；未增加内核 syscall，smoke 结果掩码不变；无 AArch64 Win32。

x86-64 Win32 系统调用 112（`SYS_WIN32_GET_FILE_INFORMATION`）支持 `GetFileInformationByHandle`（kernel32 导出总数 141）。内核校验 personality、读权限、文件句柄和 52 字节可写输出缓冲区后读取 VFS `fstat`，填充 `win32_file_information_t`：属性按目录/可写文件/只读映射，64 位大小拆为高/低 DWORD，VFS inode 拆为文件索引高/低 DWORD，`nNumberOfLinks` 固定 1，卷序列号为 0；内核另对已注册句柄路径执行 `vfs_stat`，把 VFS Unix 秒时间戳转换为 FILETIME（创建时间优先 birthtime、否则回退 ctime，访问时间取 atime，写入时间取 mtime）。Win32 smoke 的 `win32_file_information_test` 验证 52 字节布局、属性/大小/非零时间/卷序列号/link/非零 inode 索引、空输出指针和非法句柄，输出 `Win32 GetFileInformationByHandle bridge PASS`；两次完整 QEMU 运行使用新内核、新 `kernel32.dll` 和 smoke，保留 UCRT-multibyte/Win32 markers、`M9-OK` 和 `M10`，无 mismatch 或 panic。限制：FILETIME 来自 lwext4/FAT 的 inode 时间（其他后端为 0）；时间只在写/创建/截断/追加 open 时更新，不是每次 write/close 或读取时更新；创建时间在 birthtime 为 0 时回退 ctime；32 位 Unix 秒、无亚秒/时区/闰秒处理；句柄时间通过路径 stat 获取，重命名后可能丢失；SetFileTime 见下段；卷序列号和 link count 为固定值 0/1，FAT 的 inode 可能为 0；未实现 ACL/安全描述符、重解析点；未验证文件索引高 32 位非零或大于 4GB 文件；仅 x86-64 Win32，未新增 system call，既有 smoke 结果掩码不变。

x86-64 Win32 系统调用 113/114（`SYS_WIN32_FLUSH_FILE`/`SYS_WIN32_SET_END_OF_FILE`）分别支持 `FlushFileBuffers` 与 `SetEndOfFile`（kernel32 导出总数 132）。FlushFileBuffers 校验全局写权限和句柄写访问后在 VFS 锁内调用 `vfs_sync(file, 0)`；SetEndOfFile 校验写权限，读取当前 `vfs_tell` 位置并在 VFS 锁内调用 `vfs_truncate` 截断到该位置。非法句柄返回 `ERROR_INVALID_HANDLE`，只读句柄返回 `ERROR_ACCESS_DENIED`，后端失败返回错误 30，成功后清除 last error。Win32 smoke 的 `win32_flush_end_of_file_test` 创建并写入 5 字节文件，验证 FlushFileBuffers、定位到 2 后 SetEndOfFile 截断为 2，以及只读句柄/非法句柄失败路径，输出 `Win32 FlushFileBuffers/SetEndOfFile bridge PASS`；两次完整 QEMU 运行使用新内核、新 kernel32 和 smoke，通过既有 UCRT/Win32 markers、`M9-OK`、`M10`，无 mismatch 或 panic。限制：刷新仅映射到 VFS backend sync，未验证真实介质持久性和目录/卷设备刷新；SetEndOfFile 仅截断到当前指针位置，无任意长度参数；未实现 GetFileTime/SetFileTime、文件锁或重叠 I/O；仅 x86-64 Win32，既有 smoke 结果掩码不变。

x86-64 Win32 系统调用 115（`SYS_WIN32_GET_FILE_PATH`）支持 `GetFinalPathNameByHandleW/A`（kernel32 导出总数 134）。内核校验 Win32 personality 和句柄，在 VFS 锁内从该句柄登记的规范路径复制到 512 字节有界本地缓冲；仅当调用者容量足以容纳 NUL 时写回完整路径。W 版本按 ASCII 逐字符转换为 UTF-16，A 版本复制字节。缓冲为空或空间不足时返回包含 NUL 的所需长度，成功返回不含 NUL 的路径长度；flags 当前忽略，非法句柄/过长路径由内核设置 last error。Win32 smoke 的 `win32_final_path_test` 验证 W/A 路径、过小缓冲与空缓冲长度查询、非法句柄，输出 `Win32 GetFinalPathNameByHandle bridge PASS`；两次完整 QEMU 运行使用新内核、新 kernel32 和 smoke，保留既有 UCRT/Win32 markers、`M9-OK`、`M10`，无 mismatch 或 panic。限制：返回 OS 原生 `/ext/...` 路径，不转换为 `\\?\C:\...`；flags 未实现；Win32 路径当前仅 ASCII 绝对路径，未覆盖非 ASCII/UTF-16 或长路径；未实现卷/网络路径规范化；仅 x86-64 Win32，既有 smoke 结果掩码不变。

VFS 时间戳与 Win32 文件时间：`vfs_node_info_t` 新增 `atime`/`mtime`/`ctime`/`birthtime`（Unix 秒）。lwext4 路径 stat 从 inode time getter 填充；lwext4 打开写/创建/截断/追加句柄时以 `kernel_clock_get_realtime(apic_ticks())` 取当前时间并设置 atime/mtime/ctime，打开前探测存在性，仅新建文件时设置 crtime。Win32 系统调用 112 通过注册路径的 `vfs_stat` 读取时间并转换为 FILETIME；kernel32 新增 `GetFileTime`（导出总数 141），经 `GetFileInformationByHandle` 填充三个可选输出指针，支持 NULL。Win32 smoke 更新 `win32_file_information_test` 为非零时间断言，并新增 `win32_get_file_time_test` 验证三个时间非零、与句柄信息一致、空指针成功和非法句柄错误，输出 `Win32 GetFileTime bridge PASS`；两次完整 QEMU 运行（重建 x86_64 lwext4.a、内核和 kernel32）通过新 marker、既有 Win32/UCRT markers、M9/M10，无 panic 或 result mismatch；另重建 AArch64 lwext4.a 并编译 AArch64 内核通过。限制：lwext4 与 FAT 提供时间，其他后端为 0；时间更新在写/创建/截断/追加 open 时而非每次 write/close 或读取时；创建时间在 birthtime 为 0 时回退 ctime；32 位 Unix 秒、无亚秒/时区/闰秒；句柄时间经路径 stat 获取，重命名后可能丢失；`GetFileInformationByHandleEx` Basic 的 ChangeTime 仍为 0；目录创建（mkdir）未更新时间戳；SetFileTime 见下段；无读取时 atime 更新或时间戳校验；AArch64 Win32 未构建。

VFS 时间写入与 Win32 SetFileTime：VFS backend 新增 `set_times`，公共接口为 `vfs_set_times`；lwext4 实现 atime/mtime/ctime 写入（`ext4_*_set`），crtime 设置失败时忽略（ext2 风格 inode 无 crtime）。x86-64 Win32 系统调用 117（`SYS_WIN32_SET_FILE_TIME`，加入 x64 白名单）校验 personality、写权限、写根、句柄和注册路径，读取可选 creation/access/write FILETIME 用户指针并转换为 Unix 秒，合并到当前 VFS 时间后调用 setter。creation 同时写 birthtime 和 ctime；ext4 有 crtime 时 GetFileTime 读取 birthtime，ext2 无 crtime 时回退 ctime，因此 creation 仍可读回。只设置 access/write 时保留 ctime；FILETIME 早于 Unix epoch 返回 `ERROR_INVALID_PARAMETER`，FILETIME 0 映射为 VFS 0。kernel32 新增 `SetFileTime`（导出总数 141），将三个可选指针传入 syscall 117。Win32 smoke 的 `win32_set_file_time_test` 验证三个时间设置为基准值分别减 3/2/1 秒后读回完全一致、只设置 write 时 creation/access 保持、非法句柄返回 `ERROR_INVALID_HANDLE`，输出 `Win32 SetFileTime bridge PASS`；两次完整 QEMU 运行通过新 marker、既有 GetFileTime/时间传播/Win32/UCRT markers、M9/M10，无 panic 或 result mismatch；另重建 AArch64 lwext4.a 并编译 AArch64 内核通过。限制：lwext4 与 FAT 支持 set_times（FAT 仅 mtime/2 秒粒度），其他后端失败；ext2 creation 使用 ctime 别名且 crtime 写入失败被忽略；普通 write-open 更新 ctime 可能改变依赖 ctime 回退的 creation；SetFileTime 不单独推进 ctime（仅 creation 设置时写 ctime）；仅检查进程写权限/写根，不检查句柄粒度写属性；无亚秒/时区/ACL；仅 x86-64 Win32，AArch64 Win32 未构建。

`GetFileInformationByHandleEx`（kernel32 导出总数 141）复用 `GetFileInformationByHandle` 和 `GetFinalPathNameByHandleW`，不新增内核 syscall，支持 `FileBasicInfo`（40 字节）、`FileStandardInfo`（24 字节）、`FileAttributeTagInfo`（8 字节）、`FileNameInfo`（变长）和 `FileIdInfo`（24 字节）。Basic 返回属性并把 CreationTime/LastAccessTime/LastWriteTime 填入来自 `GetFileInformationByHandle` 的时间，ChangeTime 仍为 0；Standard 的 AllocationSize/EndOfFile 等于文件大小、NumberOfLinks 为 1、DeletePending 为 0、Directory 按属性设置；AttributeTagInfo 返回属性和固定 ReparseTag 0；Id 的卷序列号为 0、前 8 字节写入 inode 高低位。FileNameInfo 复用系统调用 115 取得 OS 原生路径，返回 4 字节 `FileNameLength` 加 UTF-16 路径（长度不含 NUL）；缓冲足以容纳路径时成功，至少 4 字节但不足时写回所需长度并以 `ERROR_MORE_DATA`（234）失败，缓冲为空或小于 4 字节返回 `ERROR_BAD_LENGTH`（24）。固定类缓冲为空或过小时返回 `ERROR_BAD_LENGTH`，不支持的类返回 `ERROR_INVALID_PARAMETER`，非法句柄沿用底层错误。Win32 smoke 的 `win32_file_information_ex_test` 验证五类布局/字段、FileNameInfo 路径与长度、过小缓冲的 `ERROR_MORE_DATA`、3 字节/空缓冲、不支持类与非法句柄，输出 `Win32 GetFileInformationByHandleEx bridge PASS` 和 `Win32 GetFileInformationByHandleEx FileNameInfo/AttributeTag PASS`；两次完整 QEMU 运行使用支持系统调用 112/115 的内核，通过既有 UCRT/Win32 markers、`M9-OK`、`M10`，无 mismatch 或 panic。限制：FileNameInfo 返回 `/ext/...` 原生路径，不做 `\\?\C:\...` 或卷名规范化，长度不含 NUL；未实现 FileStreamInfo、FileCompressionInfo、FileRenameInfo 等类；AttributeTagInfo 的 ReparseTag 固定为 0；未验证目录句柄、长路径/非 ASCII、大于 4GB 文件或真实高 64 位文件 ID；仅 x86-64 Win32，不新增内核 syscall，既有 smoke 结果掩码不变。

`SetFileAttributesW/A`（导出总数 141）新增 Win32 系统调用 116（`SYS_WIN32_SET_FILE_ATTRIBUTES_W`，x64 白名单）：内核校验 Win32 personality、写权限、路径和写入根，解析 VFS 路径后用 `vfs_chmod` 修改模式；`FILE_ATTRIBUTE_READONLY` 清除 0222，其他属性值添加 owner 写位 0200，其余 HIDDEN/SYSTEM/ARCHIVE/DIRECTORY 等属性位不持久化。缺失路径返回 `ERROR_FILE_NOT_FOUND`，权限/路径根/chmod 失败返回 `ERROR_ACCESS_DENIED`，无效路径返回 `ERROR_INVALID_PARAMETER`，成功后清除 last error。Win32 smoke 新增 `win32_set_attributes_test`，验证 W 设置只读、GetFileAttributesW 观察只读、A 版本恢复正常/观察可写以及缺失路径错误，输出 `Win32 SetFileAttributes bridge PASS`；两次完整 QEMU 运行使用新内核和 kernel32，通过既有 UCRT/Win32 markers、M9/M10，无 panic 或 result mismatch。限制：只读属性仅映射到 VFS 模式，恢复时只添加 owner 写位 0200，不恢复原有组/其他写位或 ACL；其他属性位不持久化；目录只读、真实只读打开/写入拒绝未验证（FAT chmod 已由内核启动自检和 Win32 FAT 元数据测试覆盖）；仅 x86-64 Win32，既有 smoke 结果掩码不变。

FAT VFS 元数据：启用 FatFs `FF_USE_CHMOD=1`、`FF_FS_NORTC=0` 并重建 x86_64/AArch64 `fatfs.a` 后，`fatfs_stat` 将 `FILINFO.fdate/ftime`（1980–2107，2 秒精度）转换为 Unix 秒并填 atime/mtime/ctime，`AM_RDO` 映射到只读 mode；`fatfs_file_t` 保存打开时的 drive 路径和 `f_stat` 时间戳，`fatfs_fstat` 通过重新 `f_stat` 刷新时间/属性并在失败或时间为零时回退打开时时间戳，目录项也填充时间字段，`fatfs_chmod` 调用 `f_chmod`，`fatfs_set_times` 调用 `f_utime`（仅修改时间可写）；`fatfs_vfs.c` 提供 `get_fattime`，使用内核 RTC 返回当前 UTC 时间。`lwext4_read_dir` 与 `module_vfs` stat/fstat 仍显式清零时间字段；lwext4 fstat 的时间由独立路径 stat/快照逻辑提供。内核启动自检 `verify_fatfs_vfs_metadata` 在根 FAT12 卷创建 `/fatfs-metadata-test.txt` 后先断言初始 mtime > 1700000000，再设置 mtime=1700000000、路径 `vfs_stat` 回读、重新打开后 `vfs_fstat` 断言 mtime 一致、切换只读/恢复写位并删除，输出 `storage: FatFs VFS timestamp/attribute PASS`；x86-64 启动还把同一 boot FAT（drive 0）额外挂载到 `/ext/fat`，使 scope `/ext` 的 Win32 smoke 可访问 FAT。Win32 smoke 新增 `win32_fat_metadata_test`：创建 `/ext/fat/win32-fat-metadata.txt`、检查初始 GetFileTime 非零、仅用 LastWrite 写入 FILETIME 133444736000000000（Unix 1700000000）并回读、设置只读并通过 GetFileAttributesW 观察 0x1，随后用 `FindFirstFileW` 验证只读位和 LastWrite 时间；恢复 NORMAL 后再次验证 FindFirst 返回 `WIN32_FILE_ATTRIBUTE_NORMAL`（0x80）且时间保持，删除并输出 `Win32 FAT metadata bridge PASS`。两次完整 QEMU 运行通过该 marker、boot FAT 挂载 marker、既有 UCRT/Win32 markers、M9/M10；AArch64 内核编译通过。限制：`get_fattime` 使用固定 UTC、RTC 不可用时返回 0；FAT 时间仅 2 秒粒度、atime/ctime 派生自 mtime、birthtime 为 0；FAT fstat 在路径消失后回退打开时时间戳；`f_utime` 只写 mtime；Win32 只验证写时间、只读属性与 FindFirst 只读/写时间，HIDDEN/SYSTEM/ARCHIVE 与目录时间未覆盖；FindFirst 普通文件使用 0x80 而 GetFileAttributes 可写文件使用 0x20，为既有语义差异；`/ext/fat` 是嵌套挂载，不在 lwext4 `/ext` 枚举中显示；AArch64 FAT 时间仅编译，未运行测试，且无 AArch64 Win32 人格。

`FindFirstFileExW/A`（kernel32 导出总数 141）作为受限包装复用 `FindFirstFileW/A`：接受 `FindExInfoStandard`/`FindExInfoBasic`、`FindExSearchNameMatch` 和空 search filter；接受 CASE_SENSITIVE/LARGE_FETCH/ON_DISK 标志位但忽略其效果；其他级别、LimitToDirectories/LimitToDevices、非空 filter 或未知标志返回 `ERROR_INVALID_PARAMETER`。Win32 smoke 的 `win32_find_ex_test` 验证 Standard、Basic、A 版本、空 filter、已知标志与非法参数，输出 `Win32 FindFirstFileEx bridge PASS`；两次完整 QEMU 运行通过并保留既有 UCRT/Win32 markers、`M9-OK` 和 `M10`。限制：仅 Standard/Basic、NameMatch 与空 filter；三个附加标志不改变行为；Basic 不改变字段布局或截断 alternate name；继续使用固定 8 个搜索句柄、ASCII 路径和从 VFS 枚举取得的时间戳（未实现时间戳的后端为 0）；无新内核 syscall；仅 x86-64 Win32。

`VirtualQuery` 和 `VirtualProtect` 通过新的 x86-64 Win32 系统调用 106/107 访问当前线程页表：前者枚举用户映射区域并返回 48 字节 AMD64 `MEMORY_BASIC_INFORMATION`，后者按页取整并修改页表权限。支持 `PAGE_NOACCESS`、`PAGE_READONLY`、`PAGE_READWRITE`、`PAGE_EXECUTE_READ` 和 `PAGE_EXECUTE_READWRITE`；不支持仅执行、写时复制及 guard/cache 修饰，非法参数返回 `ERROR_INVALID_PARAMETER`，未映射范围返回 `ERROR_NOACCESS`。为兼容 Windows，VirtualProtect 允许 `PAGE_EXECUTE_READWRITE`，这是限定在 Win32 personality 的例外；普通 PE 映像装载仍拒绝 W+X section。VirtualQuery 的 `AllocationBase`/`AllocationProtect` 以当前页表区域近似，已提交区域统一报告 `MEM_PRIVATE`，不区分 `MEM_IMAGE`/`MEM_MAPPED`，空闲区域按页表映射间隙计算、不按 64 KiB 粒度对齐，并要求完整的 48 字节输出缓冲区。smoke 覆盖 RW 数据页、RX 代码页、空闲区域、READONLY/NOACCESS/RWX/RW 往返及旧保护值、非对齐取整和非法参数，输出 `Win32 VirtualProtect/VirtualQuery API bridge PASS`；完整 x86-64 QEMU 启动使用重建的隔离内核并到达 M10，无 mismatch 或 panic。AArch64 Win32 内存人格仍未实现。

`VirtualAlloc` 和 `VirtualFree` 通过新的 x86-64 Win32 系统调用 108/109 提供受限的一次性保留+提交和整块释放：分配从 4 GiB 起的空闲用户虚拟区间按 64 KiB 粒度选择，每次最多 128 MiB，内核使用零填充连续页、owned 映射和与 VirtualProtect 相同的保护集合；kernel32 在每个进程内跟踪最多 128 个活动分配，VirtualFree 使用记录的页取整大小解除整个分配。非空地址提示不空闲时失败；不支持单独 `MEM_RESERVE`/`MEM_COMMIT`、`MEM_DECOMMIT`、部分释放、`MEM_TOP_DOWN` 或超过 128 MiB 的分配。smoke 覆盖零填充、对齐、VirtualQuery/VirtualProtect 互操作、提示地址复用与冲突、非法参数/分配类型/保护/大小/释放类型、PAGE_NOACCESS 分配释放以及未知基址，输出 `Win32 VirtualAlloc/VirtualFree API bridge PASS`；连续两次 x86-64 QEMU 启动使用重建的隔离内核到达 M10，无 mismatch 或 panic。

Win32 用户态兼容层新增受限 UCRT 和 API-set 转发层。`ucrtbase.dll` 当前导出 185 个函数：工作单 hello 导入面列出的 38 个，加上 `fflush`、`setvbuf`、`_initterm_e`、`_configthreadlocale`，以及 `memmove`、`memset`、`memcmp`、`memchr`、`strcmp`、`strcpy`、`strncpy`、`strcat`、`strncat`、`strchr`、`strrchr`、`strstr`、`strnlen`、`puts`、`__stdio_common_vsprintf`、`__stdio_common_vswprintf`、`swprintf`、`vswprintf`、`_snwprintf`、`_vsnwprintf`、`__stdio_common_vfwprintf`、`fwprintf`、`vfwprintf`、`vwprintf`、`wprintf`、`printf`、`vprintf`、`fprintf`、`vfprintf`、`sprintf`、`vsprintf`、`snprintf`、`vsnprintf`、`fputwc`、`fputws`、`putchar`、`putwc`、`putwchar`、`fgetwc`、`fgetws`、`getc`、`getchar`、`getwc`、`getwchar`、`strspn`、`strcspn`、`strpbrk`、`strtok`、`strerror`、`perror`、`fgetpos`、`fsetpos`、`remove`、`rename`、`_time64`、`time`、`clock`、`getenv`、`setlocale`、`_difftime64`、`_gmtime64`、`_localtime64`、`_mktime64`、`difftime`、`gmtime`、`localtime`、`mktime`、`asctime`、`_ctime64`、`ctime`、`strftime`、`realloc`、`rand`、`srand`、`_strdup`、`strdup`，以及文件流函数 `fopen`、`fclose`、`fputs`、`fgets`、`fread`、`fgetc`、`fputc`、`feof`、`ferror`、`fseek`、`ftell`、`rewind`、`clearerr`、`qsort`、`bsearch`、`atoi`、`atol`、`atoll`、`strtol`、`strtoul`、`strtoll`、`strtoull`、`strtod`、`strtof`、`atof`、`_errno`、`_get_errno`、`_set_errno`，以及宽字符字符串/内存函数 `_wcsicmp`、`_wcsnicmp`、`wcscat`、`wcschr`、`wcscmp`、`wcscpy`、`wcscspn`、`wcslen`、`wcsncat`、`wcsncmp`、`wcsncpy`、`wcsnlen`、`wcsrchr`、`wcsspn`、`wcsstr`、`wmemchr`、`wmemcmp`、`wmemcpy`、`wmemmove`、`wmemset`、`wcstod`、`wcstof`、`wcstol`、`wcstoll`、`wcstoul`、`wcstoull`、`___lc_codepage_func`、`___mb_cur_max_func`、`_wtof`、`_wtoi`、`_wtoi64`、`_wtol`、`_wcsdup`、`wcsdup`、`_wcslwr`、`_wcsupr`、`mbtowc`、`mbstowcs`、`wctomb`、`wcstombs`：命令行和环境访问、`malloc`/`calloc`/`free`、`memcpy`/`strlen`/`strncmp`、`_initterm`/`_initterm_e`、atexit/exit、窄 stdio、有界 printf、`__stdio_common_vsprintf` 和 `__C_specific_handler` 存根；有界格式化器支持常用整数、字符串、字符和指针格式以及宽度/精度，并支持 double 的 `f`/`F`/`e`/`E`/`g`/`G` 浮点格式（`%a`/`%A` 仍占位，`%f` 和浮点精度有界，详见下段）；`__stdio_common_vsprintf` 复用同一格式化器并支持 sprintf/snprintf 的缓冲区截断、NUL 结尾和所需长度返回，`__stdio_common_vfwprintf` 和公开宽流输出函数均已实现（见下段）；宽 argv/环境和 locale/timezone 仍为占位语义。十二个 `api-ms-win-crt-*` DLL 只包含指向 `ucrtbase.dll` 的转发导出；内存/字符串函数同时由 private 和 string 两个 API-set 转发，以兼容不同 import-lib 归属。PE 依赖解析白名单新增这些 boot 模块；新增的 `windows_pe_ucrt_selftest` 在镜像提供 `windows:ucrt-hello` 时加载真实 UCRT CUI hello、12 个被其导入的 API-set DLL、`ucrtbase.dll` 和 `kernel32.dll`（共 15 个模块），启动进程并等待静默。x86-64 QEMU 输出 `Windows UCRT hello loaded 15 modules`、`hello from ucrt: argc=1 argv0=hello.exe` 和 `Windows UCRT hello process completed`，其余 Win32/PE/msvcrt 检查及 M10 继续通过。扩充后的测试程序在 `-fno-builtin` 下还会调用 puts/fwrite、`snprintf`/`sprintf`、calloc 和上述字符串/内存函数，并通过 `_Thread_local` 变量验证静态 TLS 读写、验证自定义 TLS 回调已以 process-attach 参数执行，并在 `/ext/ucrt-io.txt` 上验证文件流写入/追加/读取/定位，全部成功后依次输出 `ucrt features: snprintf`、`ucrt features: tls`、`ucrt features: tls callback`、`ucrt features: file io`、`ucrt features: file seek`、`ucrt features: qsort`、`ucrt features: float`、`ucrt features: convert`、`ucrt features: errno`、`ucrt features: strtod` 和 `ucrt features: PASS`；新增宽字符串测试在窄字符串检查之后、`snprintf` 之前输出 `ucrt features: wide strings`，直接导入的 15 个 wide string 符号在 QEMU 中执行，`wmem*` 调用被当前 clang64 头/编译内联或降低而未形成独立导入。宽字符功能当前覆盖字符串/内存、数值转换、辅助、缓冲格式化与宽流输出子集；宽 argv/环境和 locale 排序仍为占位。hello 由 MSYS2 clang64 从 `tests/windows_ucrt_hello.c` 构建，`ucrtbase.dll`/API-set 由 `scripts/build-windows-ucrtbase-dlls.ps1` 构建；该路径是受限单线程 UCRT 子集，TLS 数据/index 由下述 UCRT 自检启动代码准备，但 TLS 回调的每 DLL 精确时机、LoadConfig/CFG、线程、SEH、动态 DLL 和完整 locale 仍未处理，且测试的不是工作单原有的 MinGW GCC hello 二进制。目前这组模块只 staging 在专门测试镜像中，尚未进入默认完整构建配置。

浮点 printf 由共享格式化器处理：double 先按 IEEE 位分类 inf/NaN，`%f` 以整数部分和逐位小数生成，`%e`/`%g` 先归一化为有效数字并采用半数到偶逐位舍入，再选择指数或固定格式；支持宽度、精度、`-`、`+`、空格、`0`、`#` 和 `F`/`E`/`G` 大写。`%a`/`%A` 仍输出占位，`%f` 仅支持 `|x| < 2^64`，越界输出 `<float>`；浮点精度上限 128；`%Lf`/long double 未支持。测试以 22 个 `snprintf` 校验（含 inf/nan）验证并输出 `ucrt features: float`。

新增的 `api-ms-win-crt-convert-l1-1-0.dll` 将整数和浮点字符串转换函数转发到 ucrtbase：`atoi`/`atol`/`atoll`/`strtol`/`strtoul`/`strtoll`/`strtoull` 支持前导空白、正负号、base 0 自动识别（`0x` 十六进制/前导 `0` 八进制）和 2..36 进制，`endptr` 指向首个未解析字符，正负溢出让 32/64 位类型饱和；溢出设置 `ERANGE`、非法 base 设置 `EINVAL`（详见下段）；宽字符转换已实现（见下段）。

宽字符转换由 convert API-set 转发：`wcstod`、`wcstof`、`wcstol`、`wcstoll`、`wcstoul`、`wcstoull`。实现把宽输入按相同位置转为 ASCII 缓冲（非 ASCII 字符成为无效分隔符），调用既有窄 `strtod`/`strtof`/`strtol`/`strtoul`/`strtoll`/`strtoull` 解析器，再按窄 `endptr` 偏移写回宽输入，因此复用窄实现的空白、符号、base 0、溢出和 `errno` 语义。locale API-set 另外导出 `___lc_codepage_func`（返回 0）和 `___mb_cur_max_func`（返回 1），供真实 UCRT 头的宽转换路径导入。`ucrtbase.dll` 导出总数为 113（加入宽字符辅助、多字节转换、宽格式化、宽流输出、公共 stdio 包装和输出辅助、宽输入和字符串工具后为 185）。UCRT hello 的 `ucrt_wide_numeric_check` 验证 32/64 位有/无符号、base 0 八进制/十六进制、double/float、`endptr` 和非 ASCII 终止，输出 `ucrt features: wide numeric`；两次完整 QEMU 运行通过并保留 `ucrt features: wide strings`/`ucrt features: PASS`/`Windows UCRT hello process completed`/M10。限制：ASCII-only 转换，无 locale 数字/分组；使用 `malloc` 构造转换缓冲；未实现 `wcstold`、宽 argv/环境或完整 locale（宽流输出已另行实现）；locale helper 仅为常量实现；UCRT 模块仍是测试镜像 staging。

宽字符辅助导出新增 `_wtoi`、`_wtol`、`_wtoi64`、`_wtof`（复用 base 10 宽数值解析）及 `_wcsdup`、`wcsdup`、`_wcslwr`、`_wcsupr`（`malloc` 复制或 ASCII 原地大小写转换）；该步后 `ucrtbase.dll` 导出 121 项。convert API-set 转发 `_wto*`，string API-set 转发 `_wcsdup`/`wcsdup`/`_wcslwr`/`_wcsupr`。UCRT hello 的 `ucrt_wide_helper_check` 验证这些函数并输出 `ucrt features: wide helpers`；hello 从 convert 导入 4 个 `_wto*`、从 string 导入 `_wcsdup`/`_wcslwr`/`_wcsupr`（`wcsdup` 是弱别名，未形成独立导入，导出与转发由构建校验覆盖）。两次完整 QEMU 运行通过并保留既有宽字符串、宽数值、PASS 和 M10 检查。限制：`_wto*` 仅 base 10；大小写转换仅 ASCII；无 `_l`/`_s` 变体；UCRT 仍为测试镜像 staging，AArch64 Win32/UCRT 未构建。

多字节转换新增 `mbtowc`、`mbstowcs`、`wctomb`、`wcstombs`，当前 `ucrtbase.dll` 导出 185 项，convert API-set 转发四者。实现为无状态 C-locale ASCII：单字节或宽字符超过 0x7F 时返回 -1 并设置 errno=42（EILSEQ）；`mbstowcs`/`wcstombs` 支持 `dst=NULL` 长度查询、写入上限和空间足够时的 NUL 结尾；`mbtowc`/`wctomb` 支持重置调用。UCRT hello 的 `ucrt_multibyte_check` 验证这些路径并输出 `ucrt features: multibyte`；hello 实际从 convert 导入四者，两次完整 QEMU 运行通过并保留既有 markers。限制：仅 ASCII C locale、无状态；无 `_l`/`_s` 变体；不支持 DBCS/UTF-8 locale、`mbstate`、安全字符串或完整 locale；UCRT 仍为测试镜像 staging，AArch64 Win32/UCRT 未构建。

宽格式化输出新增 `swprintf`、`vswprintf`、`_snwprintf`、`_vsnwprintf` 和 `__stdio_common_vswprintf`，stdio API-set 转发五项；宽流输出、公共 stdio 包装和输出辅助扩展后当前 `ucrtbase.dll` 导出 185 项。`ucrt_writer_t` 增加 16 位宽缓冲模式和 `ucrt_writer_write_wide`；独立的 `ucrt_wide_format` 解析宽格式串并复用既有整数、浮点、字符串 helpers。宽函数中 `%s`/`%c` 按 MSVC UCRT 语义读取宽参数，`%S`/`%C` 读取窄参数，`%ls`/`%hs` 分别为宽/窄；支持宽度、精度、标志、常用整数/指针/浮点和字符串/字符转换及 `%n`（`%n` 已实现但未测试）。缓冲区保留 NUL 槽；截断时写入 `count-1` 个宽单元并返回所需宽字符数，`swprintf` 与 `_snwprintf` 目前共享该行为。UCRT hello 的 `ucrt_wide_format_check` 验证 `%s/%S/%c/%C`、整数/十六进制、宽度、`vswprintf`、`_snwprintf` 和 `_vsnwprintf`，输出 `ucrt features: wide format`；hello 从 stdio API-set 导入 `__stdio_common_vswprintf`。两次完整 QEMU 运行通过新 marker、既有 UCRT markers 和 M9/M10，无失败 marker 或 panic。限制：缓冲区宽格式化子集已实现；`wprintf`/`fwprintf` 等宽流输出见下段；无 `_swprintf` 等旧式别名；窄字符串参数按字节一一扩为宽单元，不做 MBCS/UTF-8 转换；无 locale、宽 `%Lf` 或正确舍入；`%a`/`%A` 仍为占位；`swprintf` 截断行为可能与 MSVC 不同；低层函数忽略 options/locale；UCRT 仍为测试镜像 staging，AArch64 Win32/UCRT 未构建。

宽流输出新增 `wprintf`、`vwprintf`、`fwprintf`、`vfwprintf` 四个公开导出，并把 `__stdio_common_vfwprintf` 从占位改为真实实现；stdio API-set 转发四个公开包装，当前 `ucrtbase.dll` 导出 185 项。`ucrt_writer_t` 增加宽流模式（`wide_mode=2`）与 `ucrt_writer_init_wide_stream`：窄 helper 字节直接进入现有流 writer，宽单元按 ASCII 原样或非 ASCII 映射为 `?` 写入，复用分块 `WriteFile` 和错误路径；`ucrt_wide_format` 直接驱动该模式。UCRT hello 的 `ucrt_wide_stream_check` 依次调用四个函数，输出 `wide stream wprintf=42 ok`、`wide stream fwprintf=7`、`wide stream vwprintf=11`、`wide stream vfwprintf=13`，随后输出 `ucrt features: wide stream`；hello 实际导入 `__stdio_common_vfwprintf`，公开包装由导出/API-set 校验覆盖。两次完整 QEMU 运行通过新 marker、宽格式化和既有 UCRT markers 以及 M9/M10，无失败 marker 或 panic。限制：宽流输出仅 ASCII，非 ASCII 宽单元变为 `?`，不做 MBCS/UTF-8 转换；宽输入/`wscanf` 见下段；无宽 argv/环境；公开窄 stdio 包装见下段；hello 只导入低层格式化入口；无 `_swprintf` 等旧式别名；宽格式化截断语义、`%a`/`%A`、locale 和正确舍入限制不变；UCRT 仍为测试镜像 staging，AArch64 Win32/UCRT 未构建。

公开窄 stdio 包装新增 `printf`、`vprintf`、`fprintf`、`vfprintf`、`sprintf`、`vsprintf`、`snprintf`、`vsnprintf`，stdio API-set 转发八者，当前 `ucrtbase.dll` 导出 185 项。实现复用 `__stdio_common_vfprintf`/`__stdio_common_vsprintf`：`printf`/`vprintf` 使用 `__acrt_iob_func(1)` 的 stdout，`fprintf`/`vfprintf` 使用调用者流，`sprintf`/`vsprintf` 以 `SIZE_MAX` 容量格式化，`snprintf`/`vsnprintf` 传递调用者容量。新增 host 链接探针 `public_stdio_import_probe.exe`，显式 dllimport 八个函数并用生成的 stdio API-set import library 链接；导入表确认八者均来自 `api-ms-win-crt-stdio-l1-1-0.dll`。真实 hello 由 clang64 头降低为低层入口，两次完整 QEMU 回归通过既有宽格式、宽流、UCRT 和 M9/M10 markers，无失败 marker 或 panic。限制：真实 QEMU 路径未直接执行八个公开包装，仅由链接探针验证导入解析、构建校验覆盖导出/转发；`sprintf`/`vsprintf` 使用 `SIZE_MAX` 容量且不检查溢出；未实现 `_snprintf`/`_vsnprintf`、`scanf` 族或其他 public stdio 名称；既有格式化/locale 限制不变；UCRT 仍为测试镜像 staging，AArch64 Win32/UCRT 未构建。

输出辅助新增 `fputwc`、`fputws`、`putchar`、`putwc`、`putwchar`，stdio API-set 转发五者，当前 `ucrtbase.dll` 导出 185 项。`putchar` 调用既有 `fputc` 写 stdout；`fputwc`/`putwc`/`putwchar` 复用宽流 writer 输出单个宽单元，非 ASCII 单元映射为 `?`；`fputws` 遍历 NUL 结尾宽字符串并写入宽流；错误返回 `WEOF`（`0xFFFF`）。UCRT hello 的 `ucrt_output_helper_check` 输出 `A`、`wide fputws line`、`Z`、`Y`、`X`，随后输出 `ucrt features: output helpers`；hello 实际导入 `fputc`、`fputwc`、`fputws` 和 `putchar`，`putwc`/`putwchar` 在 clang64 头下未形成独立导入，由导出/API-set 校验覆盖。两次完整 QEMU 运行通过新 marker 和既有无失败 markers、M9/M10，无 panic 或 result mismatch。限制：宽字符输出仅 ASCII，非 ASCII 单元变为 `?`；宽输入见下段；无流方向/编码状态或 locale；`fputwc`/`putwc`/`putwchar` 只以 `WEOF` 表示错误；`putwc`/`putwchar` 未形成独立运行时导入；无 `_putws` 等旧式别名；UCRT 仍为测试镜像 staging，AArch64 Win32/UCRT 未构建。

宽输入新增 `fgetwc`、`fgetws`、`getwc`、`getwchar`、`getc`、`getchar`，stdio API-set 转发六者，当前 `ucrtbase.dll` 导出 185 项。`fgetwc` 复用既有 `fgetc`，EOF 返回 `WEOF`，字节 >0x7F 设置 EILSEQ 并返回 `WEOF`；`fgetws` 通过 `fgetwc` 读到换行或 `count-1` 并补 NUL；`getwc`/`getwchar` 复用宽读，`getc`/`getchar` 复用 `fgetc`。UCRT hello 的 `ucrt_wide_input_check` 写入 `/ext/ucrt-wide-input.txt`，验证 `fgetws` 两行/EOF 及 `rewind` 后 `fgetwc`/`getwc`/`getc`/`fgetc` 读取，输出 `ucrt features: wide input`；hello 实际导入 `fgetc`、`fgetwc`、`fgetws` 和 `getc`，其余由导出/API-set 校验覆盖。两次完整 QEMU 运行通过新 marker 和既有 UCRT/M9/M10 markers，无失败 marker 或 panic。限制：仅 ASCII C-locale 读取，>0x7F 返回 WEOF/EILSEQ；`fgetws` 按窄字节读入后扩为宽单元；`getchar`/`getwchar` 依赖 stdin 未做运行时验证；未实现 `ungetwc`/`ungetc`、`wscanf`/`fwscanf`、流方向/编码状态或 locale；UCRT 仍为测试镜像 staging，AArch64 Win32/UCRT 未构建。

字符串/工具/定位函数新增 `strspn`、`strcspn`、`strpbrk`、`strtok`、`strerror`、`perror`、`fgetpos`、`fsetpos`，当前 `ucrtbase.dll` 导出 185 项；string/private API-set 转发前五个字符串相关函数，stdio 转发 `perror`/`fgetpos`/`fsetpos`，runtime API-set 额外转发 `perror`/`strerror` 以匹配当前 clang64 头。`strtok` 使用静态游标，非重入；`strerror` 对当前 UCRT errno 集合返回固定英文串，未知值返回 `Unknown error`；`perror` 写 stderr；`fgetpos`/`fsetpos` 复用 `ftell`/`fseek`，受 32 位 `long` 范围限制。UCRT hello 的 `ucrt_utility_check` 验证 strspn/strcspn/strpbrk/strtok、strerror、perror 输出、fgetpos/fsetpos 文件往返以及 remove/rename 文件操作，输出 `ucrt features: utility`；hello 实际导入全部所需符号。两次完整 QEMU 运行通过新 marker 和既有 UCRT/M9/M10 markers，无失败 marker 或 panic。限制：`strtok` 非线程安全；`strerror` 仅覆盖当前 errno 集且文案可能与 Microsoft UCRT 不同；`perror` 仅写 stderr；`fgetpos`/`fsetpos` 受 32 位 `long` 范围限制；无 `_strerror`/`strerror_s` 变体；UCRT 仍为测试镜像 staging，AArch64 Win32/UCRT 未构建。

`api-ms-win-crt-filesystem-l1-1-0` 为第 12 个 UCRT API-set，只转发 `remove`/`rename`；`remove` 依次尝试 kernel32 `DeleteFileA`/`RemoveDirectoryA`，`rename` 调用 `MoveFileA`，失败时用 `GetLastError` 设置 errno。内核 boot 模块白名单新增 filesystem API-set；当前 UCRT hello 导入 12 个 API-set（含 filesystem 和 time），连同 hello/ucrtbase/kernel32 共 15 个模块。`ucrt_utility_check` 验证创建→rename→旧路径消失→新路径可打开→remove→新路径消失，hello 输出 `Windows UCRT hello loaded 15 modules`；两次完整 QEMU 运行通过。限制：仅 ANSI Win32 文件 API 与 OS VFS 路径，非 POSIX `rename` 覆盖语义（目标已存在时 `MoveFileA` 失败）；目录删除仅覆盖空目录；未验证非 ASCII/长路径/权限错误 errno；无 `_wremove`/`_unlink`/`_rmdir`；UCRT 仍为测试镜像 staging，AArch64 Win32/UCRT 未构建。

环境、locale 与时间新增 `getenv`、`setlocale`、`_time64`、`time`、`clock` 五个导出，当前 `ucrtbase.dll` 导出 185 项：environment API-set 转发 `getenv`，locale 转发 `setlocale`，time 转发后三者；构建脚本 requiredExports 同步扩展。`getenv` 扫描 UCRT 启动时由 `GetEnvironmentStringsA` 捕获的环境存储并返回值指针，缺失变量返回 NULL；`setlocale` 只接受类别 0–5 和 `C`/空 locale，返回 `"C"`，其他 locale 返回 NULL；`_time64`/`time` 用 kernel32 `GetSystemTimeAsFileTime` 转为自 Unix epoch 的秒数并支持可选输出指针；`clock` 将 `GetTickCount64` 截断为 `long`。UCRT hello 的 `ucrt_runtime_check` 验证 `TEMP=/ext`、缺失环境变量、locale 设置/查询/不支持值、`time > 1700000000` 和 `clock() >= 0`，输出 `ucrt features: env time locale`；hello 现导入 12 个 API-set，连同 hello/ucrtbase/kernel32 共 15 个模块。两次完整 QEMU 运行通过 `Windows UCRT hello loaded 15 modules`、新 marker、既有 UCRT markers、M9/M10，无 panic 或 result mismatch。限制：仅 UTC/C locale；`getenv` 是启动环境快照且没有 `setenv`/`putenv`/`_wgetenv`；`setlocale` 无完整 locale/线程 locale/POSIX 别名；日历时间函数见下段；`clock` 为 32 位截断毫秒 tick；UCRT 仍为测试镜像 staging，AArch64 Win32/UCRT 未构建。

日历时间新增 `_gmtime64`、`_localtime64`、`_mktime64`、`_difftime64` 及公开别名 `gmtime`、`localtime`、`mktime`、`difftime`，当前 `ucrtbase.dll` 导出 185 项，time API-set 转发八者。实现使用 kernel32 `FileTimeToSystemTime`/`SystemTimeToFileTime` 在 Unix 秒与 9-int MSVC `struct tm` 之间转换；`localtime` 固定等于 UTC 的 `gmtime`，`_gmtime64`/`_localtime64` 返回共享静态 `struct tm`；`_mktime64` 只接受合法字段范围，转换后回填 wday/yday/isdst；`_difftime64` 返回 double 差值。UCRT hello 的 `ucrt_runtime_check` 验证 epoch 1700000000 → 2023-11-14 22:13:20（wday=2/yday=317）、`mktime` 往返、`localtime` 及 `difftime=10`，并输出既有 `ucrt features: env time locale`；两次完整 QEMU 运行通过 loaded-15-modules、既有 UCRT markers、M9/M10，无 panic 或 result mismatch。限制：固定 UTC、无时区/夏令时/闰秒；共享静态 tm 非线程安全；`mktime` 不接受任意越界字段或做完整规范化；未实现 `gmtime_s`/`localtime_s`；时间格式化见下段；UCRT 仍为测试镜像 staging，AArch64 Win32/UCRT 未构建。

时间格式化新增 `strftime`、`asctime`、`_ctime64`、`ctime`，当前 `ucrtbase.dll` 导出 185 项，time API-set 转发四者。`strftime` 使用固定英文 C/UTC 名称实现 `%Y/%y/%m/%d/%e/%H/%I/%M/%S/%p/%a/%A/%b/%B/%j/%w/%u/%z/%Z/%%/%n/%t/%c/%D/%x/%F/%R/%T/%X`，未知说明符按 `%` 加字符原样输出，按容量边界返回 0 或写入长度；`asctime`/`_ctime64`/`ctime` 生成 `Www Mmm dd hh:mm:ss yyyy\n`，使用共享静态缓冲。UCRT hello 的 `ucrt_runtime_check` 验证 epoch 1700000000 的完整格式串、`%c`、小缓冲返回 0、asctime 与 ctime 文本；两次完整 QEMU 运行通过 loaded-15-modules、既有 UCRT markers、M9/M10，无 panic 或 result mismatch。限制：仅 C/UTC 英文名称，无 locale/时区/DST/闰秒；未知说明符原样输出，不支持标志、宽度/精度、`%s`、`%U/%V/%W` 或 ISO 周；asctime/ctime/strftime 共享静态缓冲和静态 tm，非线程安全；未实现 `_ctime64_s`/`asctime_s`/`strftime_l`；UCRT 仍为测试镜像 staging，AArch64 Win32/UCRT 未构建。

内存/随机/字符串复制新增 `realloc`、`rand`、`srand`、`_strdup`、`strdup`，当前 `ucrtbase.dll` 导出 185 项；heap API-set 转发 realloc，utility 转发 rand/srand，string/private 转发 _strdup/strdup。`realloc` 通过 kernel32 `HeapSize`/`HeapAlloc`/`HeapFree` 分配新块并复制 min(old,new) 字节，`realloc(NULL,n)` 调用 malloc，`realloc(ptr,0)` 释放并返回 NULL；`rand` 使用 MSVC 风格 LCG（默认 seed 1，srand 复位，0–32767），进程级状态；`_strdup`/`strdup` 用 malloc 复制字节串。UCRT hello 的 `ucrt_utility_check` 验证 realloc grow/shrink/zero/NULL、rand 范围与 srand 重复性、strdup/_strdup 内容；两次完整 QEMU 运行通过 loaded-15-modules、既有 UCRT markers、M9/M10，无 panic 或 result mismatch。限制：realloc 总是分配并复制，不做原地扩展；realloc(ptr,0) 的 MSVC errno/返回差异未完整模拟；rand 非线程安全且非密码学随机；无 `_recalloc`；`_strdup` 仅复制字节流，无编码处理；UCRT 仍为测试镜像 staging，AArch64 Win32/UCRT 未构建。

新增的 runtime API-set 转发 `_errno`/`_set_errno`/`_get_errno`，但当前 errno 是进程级状态而不是线程局部 TLS。`fopen`/读/写/定位/`fclose`、`malloc`/`calloc` 等失败路径通过 `GetLastError` 映射设置 errno（`ENOENT`/`EACCES`/`EBADF`/`ENOMEM`/`EEXIST`/`EXDEV`/`EROFS`/`ENOTDIR`/`EINVAL`/`ENOSPC`/`ENAMETOOLONG`/`ERANGE`/`EIO` 等，默认 `EIO`）；`strto*` 在溢出时设置 `ERANGE`、非法 base 设置 `EINVAL`。测试验证缺失文件 `fopen` 得到 ENOENT、非法模式 EINVAL、strtol 溢出 ERANGE、非法 base EINVAL、strtoul 溢出 ERANGE、strtoull 负号不置错以及 `_set_errno`/`_get_errno`。未实现 `_doserrno`/`_set_doserrno`，仅部分失败路径设置 errno，成功调用不主动清零。

浮点字符串转换由 convert API-set 转发：`strtod`/`strtof`/`atof` 支持前导空白、正负号、前导/尾随小数点、十进制指数、`inf`/`infinity`/`nan`/`nan(n-char-sequence)`（大小写不敏感）和 `endptr`；十进制有效数字最多累积 19 位，指数通过 10 的幂表缩放。double 溢出/下溢/次正规结果设置 `ERANGE`，`strtof` 另外检测 float 溢出/下溢并设置 `ERANGE`。测试用 `snprintf` 往返验证 3.14159/0.00123/2.5e-2/123.456，并覆盖无转换、`.5`/`5.`、不完整指数、inf/nan、1e400/1e-400 和 strtof 溢出/下溢。未实现十六进制浮点、locale 小数分隔符、正确舍入、`_strtod_l` 和 `strtold`。

新增的 `api-ms-win-crt-utility-l1-1-0.dll` 将 `qsort`/`bsearch` 转发到 ucrtbase。`qsort` 使用原地迭代 heapsort（按字节交换支持任意元素大小，非稳定、不递归）；`bsearch` 使用标准 key-first 比较。hello 测试验证 6 个 int 排序、bsearch 命中/缺失和 16 字节记录的 key 排序与 payload 完整性，输出 `ucrt features: qsort`。未实现 `qsort_s`/`bsearch_s`，比较函数不能依赖 SEH 或异常展开。

文件流 I/O 也已加入受限 UCRT：`ucrtbase.dll` 通过 kernel32 `CreateFileA`/`ReadFile`/`CloseHandle`/`SetFilePointerEx` 访问 VFS，`fopen` 返回带 magic/flags/handle 的 `FILE*`；支持 `r`/`w`/`a` 及 `+`/`b`/`t` 修饰，`w` 截断，`a`/`a+` 打开后定位到文件末尾。`stdout`/`stderr` 写入按 255 字节分块，文件写入按 65536 字节分块，`fread` 每块不超过 65536 字节。UCRT 自检进程被授予 `/ext` 读写 scope，测试在 `/ext/ucrt-io.txt` 上验证 `w+` 写入、`a` 追加、`r` 读取和 fputs/fputc/fprintf/fwrite/fgets/fread/fgetc/feof/ferror；fseek 支持 SEEK_SET/SEEK_CUR/SEEK_END，ftell 查询当前位置，rewind 回到开头，clearerr 清除 EOF/error 指示，定位成功后重新置位读取。当前流仍无缓冲；文件错误路径会通过 kernel32 `GetLastError` 映射设置 errno（详见下段）；文本/二进制模式相同；ftell 受 Windows 32 位 long 限制，未实现 fgetpos/fsetpos 和完整更新流读写切换语义；路径采用当前 OS VFS 命名空间，不是 Windows 盘符。

UCRT 自检路径的 Win64 启动还加入静态 TLS 数据/index 和 TLS 回调准备：模块加载完成后读取每个模块的 `IMAGE_DIRECTORY_ENTRY_TLS`，校验 TLS 目录和其中的地址范围，按模块建立零初始化 TLS 数据块并复制 raw 数据，写入 `AddressOfIndex`，建立一页 64 项 TLS 指针数组，最后把数组地址写入 TEB 的 `thread_local_storage`。同时读取 `AddressOfCallbacks`（必须位于模块映像内、以空指针结尾），收集最多 32 个回调；启动 thunk 在 DLL 入口之后、exe 入口之前以 `RCX=模块基址`、`RDX=1`、`R8=0` 调用。上限是每模块 raw+zero 64 KiB、TLS 总页数 256、最多 64 个 TLS 索引；地址空间内还额外暴露该指针数组和 TLS 块。测试 hello 的 `_Thread_local` 变量验证初值 40 和更新值 42，自定义 TLS 回调在参数有效时置位标志，内核输出 `Windows UCRT hello TLS modules 1`、`Windows UCRT hello TLS callbacks 3`，测试程序输出 `ucrt features: tls`、`ucrt features: tls callback`。当前只有这条 UCRT 自检启动路径调用该准备逻辑；回调顺序、线程 attach/detach、LoadConfig/CFG 和每线程 TLS 未实现。

仍没有通用 Windows 进程创建接口、动态 DLL 加载/卸载或大部分系统 API。DLL 附加初始化目前
仅覆盖启动时已装载模块的基本入口调用；UCRT 自检路径已调用 process-attach TLS 回调，
但异常展开或进程分离 (`DLL_PROCESS_DETACH`) 生命周期尚未实现。调用方
仍须提供实际 DLL 搜索策略和可用地址范围分配器；完整 Windows ABI 初始环境及进程/线程生命周期尚未实现，
所以当前仍不能运行一般 Windows EXE/DLL；本轮 UCRT hello 只覆盖受限控制台程序路径。
若未来要求不经兼容层、原生运行依赖 NT 内核接口的程序，应作为独立的 NT 人格项目评估，
不能把 PE 装载器或 API 子集宣传成完整 Windows 兼容。

开发顺序：先稳定微内核 syscall 与 capability ABI；然后实现 ELF/Linux ABI 的可启动用户态
基础和动态链接运行时；再实现 PE/DLL 装载及 Windows API 子集；每个阶段按明确的应用兼容
清单和回归套件验收。需要广泛兼容、但短期内无法补足的 Linux 软件可在受限 VM 中兜底，
不改变 Linux 与 Windows 兼容层位于用户态的长期边界。

### OS 统一交互与桌面 Shell

目标是由 OS 的桌面会话统一处理全局用户行为：输入路由、焦点、窗口布局、工作区、程序坞、
桌面和系统级提示由系统服务制定策略；应用提供自己的内容 surface、应用元数据、可调用操作和
数据提供接口。应用仍可绘制自己的窗口内容，但不能自行取得全局输入、抢占焦点、摆放其他窗口
或直接写物理 framebuffer。

初期可以把合成器、Window Manager 和 Shell 放在同一受信任用户态服务中，接口稳定后再拆分：

- **Compositor** 持有启动时授予的显示输出与输入路由能力，组合应用 surface，并只把事件发送给
  当前获准的 surface。应用只取得自己的 surface 与局部输入端点。
- **Window Manager** 管理窗口生命周期、焦点、层级、位置、工作区和应用切换。普通应用只能请求
  自身窗口的受限操作；全局窗口控制由 Window Manager 持有。
- **Shell / Dock** 是系统自带的桌面客户端，按权限读取可展示的应用清单和窗口摘要，并通过
  `AppLaunch`、`WindowActivate` 等受限接口启动或切换应用。Dock 不需要 framebuffer、任意键盘监听
  或直接访问内核对象的能力。
- **Permission Broker / OS Settings** 管理可见、可撤销、按对象和用途限定的授权，例如文件选择器
  返回的单个文件 capability、剪贴板、通知、全局快捷键和辅助功能接口。Settings 只能请求 Broker
  按用户确认和系统策略签发能力；界面上的开关不能直接修改内核权限。系统自带 Shell 的基础能力
  由受信任的启动清单授予，并记录审计事件。
- **应用接口** 通过清单声明应用 ID、显示名称、图标、可处理的数据类型与公开操作（例如打开、分享、
  搜索）。OS 可以统一提供启动器、Dock、任务切换和默认应用选择。应用之间传递的是被授权的数据
  capability 或有范围的请求，不是任意路径、全局事件流或裸进程句柄。

`Desktop Session v1` 的共享 IPC 消息布局、应用/窗口目录快照格式，以及查询、启动、激活、关闭和工作区操作定义在 [`desktop_session.h`](../kernel/include/abi/desktop_session.h)；内核与基础用户态 IPC 客户端共用 [`ipc.h`](../kernel/include/abi/ipc.h) 的固定 48 字节消息结构。ABI 1.20 增加 `SYS_EP_CREATE` 和 `os_app_endpoint_create()`，允许原生 OS 应用创建有界的私有 IPC endpoint；Linux ABI 进程有 OS 专用 endpoint 与 MemoryObject 扩展，定义在 [`linux_ipc.h`](../kernel/include/abi/linux_ipc.h)，只能操作进程已持有的 capability，不提供全局服务查找。Endpoint 对象最多同时存在 512 个，capability 撤销会取消依赖已撤销权限的阻塞操作，IRQ 与内核服务注册也会持有显式引用。RPC 只交付给持有 endpoint 读写权限的接收者。桌面 compositor 现在通过用户态 Desktop Session 服务提供应用目录、窗口目录只读快照、窗口激活/关闭/启动请求，以及工作区状态查询、切换和将指定窗口移到其下一个工作区；窗口快照也携带工作区编号。工作区变更请求校验窗口目录 generation。受信任的初始 Welcome shell 会校验目录快照并经独立 App Manager capability endpoint 启动应用。App Manager 当前从共同 boot catalog 启动四个内置映像；对它启动的 Linux ABI 应用，规范化后的 VFS 路径访问被限制在只读 `/lib` 运行库树内；其他根路径不能按路径名访问，除非 OS 通过有授权的文件描述符显式传入；该范围随 Linux `execve` 保留。x86-64 与 AArch64 的 `app_manager`、`sched`、`syscall` 内核对象严格 freestanding `-Werror` 编译通过，此次改动尚未做运行验收：Linux/Wayland Welcome（VFS 只读、Wayland CONNECT 与 DESKTOP_CONTROL）、OS-native Hello（不获 VFS、Wayland 或 Desktop Session capability）和受信任的 Settings（DRIVER_CONTROL 与 DESKTOP_CONTROL），以及无额外 capability 的 Linux/Wayland Clipboard Example（只获得标准 Wayland clipboard data-device 接口）。内核启动器只按不可变目录向声明 DESKTOP_CONTROL 的系统应用注入全局桌面端点；Welcome 与 Settings 可查询目录、启动应用和控制窗口。Settings 的 Desktop 页面提供工作区状态查询与切换，并可将所选窗口组移到下一个工作区；Apps 页面展示静态系统声明的权限，尚不支持修改或授予第三方权限。Welcome 子实例没有显示设备或原始输入权限，Wayland 输入仍由 compositor 路由。快照 capability 以 move 方式交付，接收端先移除 GRANT 再以只读权限映射，避免派生 capability 因源撤销而被级联撤权。应用目录目前是四个静态启动条目；OS-native Hello 的目录路径是 ``/ext`/system/apps/hello.elf`，App Manager 会在 VFS 序列化锁内读取并逐字节比对对应的只读启动模块后才装载，缺失、损坏或不匹配都会失败关闭。``/ext`` 仍是启动时注入的易失性 ext2 镜像；这不是持久化安装器，也没有通用清单、签名安装或 Settings 授权 broker。x86-64 与 AArch64 的端到端 QEMU 启动 smoke 均已通过。落地时继续通过带 capability 的 IPC 建立用户态服务，内核只保留对象隔离、显示/输入资源授权和撤销机制；不得为了 Dock 或 Window Manager 把桌面策略塞进内核。

**当前状态**：构建启动清单将常驻 Wayland compositor、协议 smoke 和独立欢迎应用分成不同模块入口；正常启动以 `--server` 启动 compositor，再加载另一个 Linux ABI 进程作为 Wayland 客户端。欢迎应用只获 VFS 只读权和 `CONNECT` 权，通过 `wl_shm` 提交自己的 surface；内核允许它扩容自己创建的匿名 memfd 共享缓冲，但仍保持路径文件系统只读；它可接收 compositor 路由给该 surface 的输入事件，没有 `BIND`、framebuffer 或原始输入权限。`/os-wayland-0` 的 bind/connect 分别要求内核授予 `BIND`/`CONNECT` 权限，Linux `execve` 会清除此权限。常驻 compositor 经 capability IPC 为受信任初始 Welcome shell 提供由共同 boot catalog 生成的四条应用目录、窗口目录只读 MemoryObject 快照，以及窗口激活/关闭/启动请求；Welcome 的 Launch 控件校验 generation 与 entry index 后请求独立 App Manager。App Manager 当前从共同 boot catalog 启动 Linux/Wayland Welcome（VFS 只读、CONNECT 与 DESKTOP_CONTROL）、OS-native Hello（无额外 capability）和 Settings（DRIVER_CONTROL 与 DESKTOP_CONTROL），以及无额外 capability 的 Clipboard Example；全局 Desktop Session endpoint 只授予目录中声明该权限的可信系统应用。Settings 的 Apps 页经 Permission Broker 管理清单声明的 network.connect 与 network.listen，Welcome 子实例没有显示设备或原始输入权限。OS 窗口操作菜单提供 Force Quit，通过 App Manager 的 TERMINATE_INSTANCE 结束其跟踪的应用进程组；App Manager 仅在调度器终止至少一个存活线程时回报成功。发起 Force Quit 前 compositor 遍历 Wayland display 客户端表，用内核 peer PID 经 App Manager 校验并快照该实例的活动连接（上限 64，对应 Linux 进程 fd 上限，超限则拒绝操作）；仅在 App Manager 成功终止线程组后才销毁快照连接，包括尚未创建窗口的连接，以触发 libwayland 标准析构并立即回收窗口。2026-12-03，x86-64 与 AArch64 的 -AppLaunchOnly -WaitSeconds 60 QEMU 验收均从 Dock 启动 Clipboard Example；样例保持两个独立 Wayland 连接，其中一个未创建窗口。Force Quit 被接受、两个连接均断开，且窗口 surface 被回收。此项验证覆盖双连接样例路径，不代表任意 Wayland 客户端行为或全部进程资源清理已普遍验证。普通 Close 仍发送 xdg_toplevel.close，资源也可由调度器退出路径清理。x86-64 与 AArch64 QEMU launch-smoke 均通过。应用目录仍是静态 boot catalog；系统安装器和签名安装尚未实现。应用实例现在通过 AF_UNIX `SO_PEERCRED` 对端 PID 与 App Manager 的 live-instance 表关联到 Wayland 窗口；客户端提供的 `xdg app_id` 只作显示元数据，不授予权限。x86-64 QEMU Wayland smoke 已验收鼠标点击/按钮/滚轮、键盘焦点与按键、剪贴板和拖放 FD 传输、弹窗抓取与关闭、子 surface、窗口移动/缩放、viewport 缩放及 surface 移除；最新运行通过了拖放 COPY、数据传输和 finish。 2026-12-02，x86-64 AppLaunchOnly 还启动了无额外 capability 的 Linux/Wayland Clipboard Example，验证它看不到特权 clipboard-control global，并在真实键盘输入 serial 后通过普通 wl_data_device 向 Settings 提供文本；Settings 经 ext_data_control_v1 收到并逐字节校验。Clipboard Example 的 wl_data_source 在读取后保持有效，直到显式清除或被其他 selection 替换，使多个读取方可依次获取同一数据。AArch64 的 `-AppLaunchOnly` profile 已跑通程序启动、工作区、键盘布局、Settings 驱动的指针速度和内部剪贴板清理。 2026-12-04，四 CPU AArch64 `-AppLaunchOnly -WaitSeconds 185 -CpuCount 4` QEMU 验收通过：4 个 CPU 在线，Clipboard Example 经标准 `wl_data_device` 向 Settings 传输并由 `ext_data_control_v1` 校验；工作区、键盘布局、125% 指针速度、Dock 再启动，以及 Force Quit 后两条 Wayland 连接和应用 surface 回收均通过。Regular/primary selection 现在校验提交客户端在 10 秒内收到的输入 serial，不要求请求处理瞬间仍持有键盘焦点；需要当前焦点的其他操作仍保留原检查。2026-12-03 的一次真实辅助 PL011 鼠标验收记录了 125% 设置下光标从 (0,0) 移动到 (5,5)。2026-12-03 后续定位并修复了跨客户端剪贴板间歇失败：mlibc 使用相对 clock_nanosleep(CLOCK_REALTIME) 时内核曾返回 EINVAL；内核现已修正两种 ISA 的 realtime deadline 处理，动态 mlibc nanosleep smoke 以及 AArch64 两次、x86-64 一次 AppLaunchOnly 剪贴板验收均通过。compositor 为 `Alt+Tab`/`Meta+Tab` 绘制 OS 自有窗口切换浮层，显示非最小化窗口并高亮当前焦点；按住对应修饰键可继续切换，释放最后一个 Alt/Meta 键后收起。x86-64 QMP 验收已覆盖三次 Alt+Tab 加一次 Meta+Tab 循环及两种释放收起；Meta+Tab 复用既有窗口列表浮层而非缩略图 Task View，AArch64 的 Meta+Tab 与物理键盘仍未验收。2026-11-30，x86-64 `-AltF4Only` QEMU 验收通过：QMP 注入 Alt+F4 后，副窗口客户端记录收到 xdg_toplevel close 请求并退出；compositor 销毁该 surface，并将键盘焦点交给剩余最高层级的未最小化窗口；主窗口收到新的 `wl_keyboard.enter`，Desktop Session 窗口目录只剩一个窗口。该 profile 和硬件路径尚未在 AArch64 或实体键盘上验收。AArch64 的 Wayland QEMU smoke 已通过基础 compositor/client、surface 合成、viewport、popup teardown 和 buffer/frame 生命周期。`-RequireInput` 通过 PL011 串口 socket 注入 `A`，验证 Wayland 键盘映射、焦点、按下和释放。2026-11-30，`-RequirePointer` 通过 socket 连接的第二 PL011 注入 Microsoft 串口鼠标包，guest 记录收到输入字节，Wayland 客户端验收 `wl_pointer.enter`、motion、左键按下和抬起；这验证串口协议解析和软件输入路由，不是实体 USB/HID 驱动，也不等同于 QEMU `msmouse` 事件后端已验收。2026-12-03，AArch64 `-RequirePointer` 扩展验收真实串口输入到 Wayland relative-pointer 的数值：125% 速度下服务器绝对光标和 accelerated relative delta 均为 `5,-5`，unaccelerated relative delta 为 `4,-4`，同一 profile 还验证 locked-pointer 锁定时只发相对事件、销毁锁定对象后按已提交 hint 恢复绝对光标且不伪造相对事件；随后拖放、激活、普通剪贴板和主选择均通过。同一验收还覆盖 ``wl_pointer.set_cursor`` 的 enter serial、ARGB 缓冲渲染/release 与 hide/destroy；AArch64 普通桌面仍无 USB/virtio/HID 指针后端。两个架构的 Wayland ELF 已重建，主 ESP 与 AArch64 ESP 的 Limine 启动路径哈希分别校验了 31 和 25 项。常驻 compositor 会在屏幕底部显示 OS Dock，并用 xdg_toplevel 的 title/app_id 标记已打开的窗口；x86-64 鼠标点击 Dock 项可置顶并聚焦对应窗口，AArch64 普通启动仍只能显示 Dock；x86-64 常驻 compositor 在启动前获得 input 权限，内核 i8042 轮询处理 PS/2 键盘并尝试启用 PS/2 鼠标流，但当前缺少普通桌面会话中真实鼠标事件的独立端到端验收记录。标准协议 smoke 明确排除常驻 `--server` 入口；另有 2026-11-29 x86-64 与 AArch64 完整启动 QEMU 会话，日志确认常驻 compositor 和独立欢迎应用成功连接，截帧确认 Dock 显示 `Welcome to your OS` 标签。新的 x86-64 `-DockOnly` QEMU 验收会启动两个独立、低权限的 Welcome 客户端，读取当前聚焦项后点击另一个 Dock 项，并同时确认 compositor 激活处理和目标客户端收到 `wl_keyboard.enter`；双窗口间的真实焦点切换已通过。AArch64 QEMU 常规桌面接入可选第二 PL011 串口鼠标，但该输入路径的验收使用受控串口包注入。Dock 切换已打开窗口；Welcome 可在四个 boot catalog 条目间选择并经 App Manager 启动。可安装的通用应用清单服务和签名安装、完整 Window Manager，以及 授权持久化和网络权限之外的 Permission Broker 流程仍未实现。

OS 自有 Dock 现在提供 `APPS` 启动菜单，compositor 从同一份只读 boot catalog 绘制条目，并通过预先授予的 App Manager endpoint 请求启动，不把应用清单或启动策略塞入内核。桌面会话可用 `Super+Space` 或 `Alt+Space` 开关菜单、方向键选择、Enter 启动、Escape 关闭。x86-64 `-AppLaunchOnly` QEMU 验收已验证鼠标打开并启动，以及 `Super+Space`、方向键、Enter 和 Escape 键盘路径；AArch64 `-AppLaunchOnly` 通过 PL011 串口注入 `Alt+Space`、ANSI 下方向键、Enter 和 Escape，并成功启动应用。AArch64 结果验证的是串口转义序列解析与 compositor 键盘路由，不代表实体键盘/HID 后端已完成。应用目录仍只有固定 boot 条目，尚无安装包、签名校验或普通启动输入设备。 2026-12-02，AArch64 `-AppLaunchOnly` QEMU 验收确认 Dock 启动按 App Manager instance ID 排队激活；capability 为 0 的 Clipboard Example 映射后由 compositor 自动置顶并获得键盘焦点，应用仍看不到特权 clipboard-control global。

下一阶段为完善通用应用目录与签名安装，让常驻服务启动 OS 自带 shell，并通过 Wayland socket 接入独立 OS 应用；随后把可选第二 PL011 串口鼠标扩展为受隔离的通用 HID 输入后端，并实现系统设置的最小 capability 授权。

Wayland compositor 将 Print Screen 作为 OS 桌面动作拦截，并把当前合成画面保存为 24-bit BMP：`/ext/system/last-screenshot.bmp`。截图最大 64 MiB，输出包含当前合成的窗口、Dock 与光标；失败时删除不完整文件。当前 `/ext` 来自内存中的 ext2 镜像，截图在关机后不保留。应用不能通过普通 Wayland 输入请求伪造该 OS 动作。

2026-11-30：AArch64 输入新增可选的辅助 PL011。只有启动清单含精确的 `input:aux-pl011-mouse` 配置标记时，才映射 DTB 描述的第二个 `arm,pl011` 并轮询其 Microsoft 串口鼠标包；主 UART 继续处理键盘。`scripts/run-aarch64-wayland-qemu.ps1 -RequirePointer -WaitSeconds 60` 已通过受控串口包注入验收：guest 收到辅助 PL011 字节，Wayland 收到 enter/motion/左键按下/抬起。QEMU 的第二 UART 通过 socket chardev 注入包；此结果不证明 `msmouse` 事件后端或实体设备路径。该输入路径不使用 DMA，也不放宽 SMMU 策略；USB HID 目前只有可选 EHCI 驱动构建路径，默认桌面输入尚未接入；virtio 指针尚未实现。

2026-12-01：x86-64 内置 CherryUSB EHCI 服务已接入 USB HID Boot Keyboard/Mouse 报告解析，并通过新的 `CAP_INPUT` 权限把规范化事件送入现有内核输入队列。该权限目前只授给 `cherryusb-host` 清单中的 EHCI 精确 class match；内核再次核对 PCI 身份，并把注入批次限制为最多 32 个经校验的键盘、相对鼠标、按钮或滚轮事件。OSAL 只把设备 DMA、Memory Broker 与输入源能力一次性转交给 USB hub worker，其他定时 worker 不继承。获得 `CAP_INPUT` 的服务等同于可信物理输入源，可以代表用户发出按键和指针事件，因此不应授权给一般第三方驱动。x86-64 Ring 3 USB 服务链接、以及 x86-64/AArch64 修改后的内核对象均已编译；当时只覆盖 Boot 协议；后续报告协议支持见下段。2026-12-02，AArch64 capability 与驱动 manifest 路径也允许 `CAP_INPUT`，但只授给 PCI class `0x0C0320` 的 EHCI 控制器，并在每次注入时重新核对 PCI 身份。AArch64 驱动 manifest 现在可将 PCI INTx 映射成 GIC SPI：内核校验 live BDF/pin、PCI 桥 swizzle 与 DTB `interrupt-map`，只接受唯一的 level SPI 路由；PCI INTx 保持屏蔽，直到对应 IRQ capability 绑定 endpoint，撤销或异常时重新屏蔽。AArch64 Ring 3 CherryUSB EHCI 服务现在可独立构建；设置 OS_AARCH64_CHERRYUSB=1 会把 EHCI 驱动与 PCI/INTx manifest 加入启动清单，QEMU 启动脚本据此附加 EHCI、USB 键盘和鼠标。2026-12-02，OS_AARCH64_CHERRYUSB=1 的完整 AArch64 构建通过，Limine 校验 29 条启动路径。2026-12-02 首次 `-RequireUsbHid` QEMU 运行启动了 Ring 3 驱动并读取 EHCI 寄存器，但没有观察到 HID 接口枚举，Wayland 按键验收失败；根因尚未确认；回看 2026-12-02 22:33 的日志，USB 输出止于 HCCPARAMS，未见后续 EHCI 端口能力摘要，因此无法确认该次 HCD 初始化已经走完。

随后补入受限 HID Report Protocol 解析：Boot-capable 接口优先使用可解析的 Report Protocol（否则回退 Boot），并支持非 Boot 接口中的常见 Keyboard/Mouse Application collection、键盘 Variable/Array（含 ErrorRollOver）、Report ID、1–5 号鼠标按钮、相对 X/Y、垂直 Wheel 与 Consumer AC Pan 横向滚轮。解析器限制描述符 2 KiB、端点报告 64 字节、映射字段 96 个、单个 Local Usage 列表 32 项；畸形或超限描述符会拒绝启用该 HID 接口，绝对指针轴和未支持的 vendor/multitouch 布局不转为输入。修改后的 CherryUSB 服务及 x86-64/AArch64 Wayland compositor 均构建成功；AArch64 的首次 USB QEMU 运行未观察到 HID 接口枚举，Wayland 按键验收失败；实体设备尚未验证。本轮 EHCI 在启动后扫描挂起的根端口 CSC，并将多个端口变化合并后每轮最多唤醒 hub worker 一次；根 hub worker 在临界区读取并清空软件位图，避免旧位反复处理；16 位位图覆盖最多 15 个 EHCI 端口。x86-64/AArch64 驱动与全量镜像构建均通过，Limine 启动路径分别校验 34/29 项，本轮又改为单次快照读取 HCSPARAMS，校验 CAPLENGTH 与端口路由描述区长度及 32 位对齐，并为端口摘要日志传入明确的 unsigned int 参数，以消除可变参数类型不匹配。x86-64/AArch64 CherryUSB 驱动目标均编译通过，新 ELF 已分别暂存到 ESP；重新生成并校验 Limine 路径 34/29 项。现存 `build/qemu-aarch64-wayland-usbhid.log` 记录了虚拟 USB HID 键盘接口启动、Ring 3 键盘事件送达及 Wayland 键盘输入验收通过。该日志未记录 USB 鼠标接口或事件；后续 USB 鼠标门禁通过曾被报告，但引用的运行日志目前不可用，故 USB 鼠标运行状态仍未验证。较早的 `build/usb-acceptance-console.log` 则记录首个 GET_DESCRIPTOR 成功后 SET_ADDRESS 超时；源码审查尚未确认根因。AArch64 已有 SMMUv3 PCI DMA 隔离、`CAP_INPUT` 身份校验与 PCI INTx manifest 路由；实体 USB 硬件仍未验收。

2026-12-01 Wayland 补充：compositor 新增 zwp_relative_pointer_manager_v1 v1，要求创建相对指针对象时引用该客户端实际持有的 wl_pointer；总量上限 64、每客户端 8。当前设备输入未施加加速度，因此报告单调时钟微秒时间戳及输入相对增量，并在普通指针焦点、隐式按钮抓取和应用拖放期间交付；OS Dock/窗口菜单消费的移动不会发给应用。销毁 wl_pointer 会同时销毁其相对指针资源。

2026-12-01 Wayland 补充：compositor 新增 `wp_cursor_shape_manager_v1` v1。应用必须把自己的 `wl_pointer` 交给 shape manager；set_shape 只接受当前 pointer-enter serial 与焦点客户端匹配的请求。系统主题资源位于 `assets/cursors/Classic_Cursors`，包含 17 个 32×32 SVG 光标和热点元数据；`scripts/generate-classic-cursor-header.py` 将资源栅格化为 compositor 编译期位图，桌面帧缓冲合成时按热点绘制常用 Wayland shape，未映射的 shape 使用系统绘制回退。应用自定义 cursor surface 仍可通过 ``wl_pointer.set_cursor`` 使用，Dock/窗口菜单会显示 OS 箭头。全局最多 64 个 shape device、每客户端 8 个；销毁 pointer 会回收关联设备。主题目前编译期固定，没有设置页切换或动画，进度/等待图形为静态单帧；平板工具请求在没有 tablet 输入全局时失败关闭。x86-64 与 AArch64 compositor 构建通过；`build/qemu-x86-wayland.log` 记录了 x86-64 QEMU 的光标 hotspot/render 与 `wp_cursor_shape_v1` 运行验收通过，AArch64 运行验收尚无记录。

2026-12-04 OS-native 应用目录补充：启动镜像构建会先验证 `.osapp.zip`，再从包清单生成 `kernel/include/abi/os_app_catalog_generated.h`。Hello OS 的应用 ID、显示名、模块标记、镜像路径、execfn 和启动目录 ID 由清单派生；App Manager 与桌面目录使用同一条生成记录。生成器按目标 ISA 筛选包，派生的应用 ID 使用应用 ID 的 SHA-256 前 63 位，并拒绝保留值或目录内碰撞。包的 `requestedCapabilities` 会作为待审核说明写入 Desktop Session v2 的只读快照并由 Settings 校验、显示；它们不会设置 `capability_flags`，也不会授予应用访问权。应用声明的 `actions` 与 `dataTypes` 同样随 Desktop Session 目录发布，与系统授予的 capability flags 分离；OS 还没有按这些声明执行动作派发或授权。目录生成器按每个目标 ISA 核算 UTF-8 字节数和 ABI 记录大小，拒绝超出 4 KiB 快照或 64 个应用项的包集合，避免运行时才发现 Settings 目录不可用。当前 Hello OS 包没有声明权限申请，因此 Settings 显示无申请。此改动只生成随启动镜像内置的不可变目录，尚无运行时安装、卸载、签名信任 UI、权限审核/授权流程或动态目录；当前打包链仍只接入 Hello OS。

2026-12-04 多应用镜像构建：x86-64 与 AArch64 构建入口现在通过 `scripts/build-osapp-set.py` 自动打包 Hello 和 `applications/*/app.json` 项目，为每个目标 ISA 编译兼容 ELF，并生成共同目录和 app-set 清单。构建把 ELF 注册为带摘要的 Limine 启动模块，同时复制到 ext2 演示卷 `/system/apps/<slug>.elf`；Dock、Settings 与 App Manager 因此能使用同一份多应用启动目录。这个目录仍在构建时固定，`/ext` 还是易失演示卷；OS 内 `.osapp.zip` 安装、持久注册、签名信任、LLVM 隔离编译和动态卸载仍未实现。

2026-12-01 Wayland 补充：compositor 新增 `wp_fractional_scale_manager_v1` v1，与 `wp_viewporter` 配合。每个 surface 最多一个 scale object，全局最多 64 个、每客户端 8 个；surface 销毁时回收对象。当前 framebuffer 输出固定为 1x，因此创建对象时发送 `preferred_scale=120`；尚未支持非整数显示缩放或运行时协议验收。

2026-12-01 Wayland 补充：compositor 新增 `zwp_text_input_manager_v3` v1，按键盘焦点发送 enter/leave；启用的 text input 在固定 US 布局下收到 ASCII `commit_string`，退格收到 `delete_surrounding_text`，多行/终端回车提交换行。Shift/Caps Lock 生效，Ctrl/Alt/Super 组合留给快捷键。客户端 surrounding-text 字符串不保留，只记录退格所需的选区字节范围或前一 UTF-8 字符长度。当前没有预编辑/组合输入、候选窗、布局切换或非 ASCII 输入；x86-64 与 AArch64 compositor 构建通过，尚无运行时验收。

2026-12-02 Wayland 补充：Settings 的 Desktop 页面可在 US 与 US-Dvorak 键盘布局间切换；受信任的 Desktop Session endpoint 读取或更新会话布局。compositor 把新的 XKB keymap 发给现有 `wl_keyboard` 资源，并让 text-input-v3 按同一布局提交 ASCII 字符。为避免客户端看到布局切换前按下、切换后释放的错配，存在按下键时暂缓切换。设置目前只在本次桌面会话有效；任意 XKB 规则、额外布局、组合输入、IME 候选窗口和非 ASCII 文本仍未支持。两架构启动镜像均已重建，compositor 和 Settings ELF 与镜像文件一致，Limine 启动路径摘要已验证。2026-12-02 AArch64 `-KeyboardLayoutOnly` QEMU 验收通过：Settings 先收到 US keymap，释放 `L` 后 trusted IPC 将布局切换为 Dvorak，既有 `wl_keyboard` 收到第二次 keymap 事件；Settings clipboard-clear 回归也通过。x86-64 构建与启动镜像已验证，但此布局切换尚无 x86-64 QEMU 运行验收。

2026-12-01 Wayland 补充：compositor 新增 `zxdg_exporter_v2`/`zxdg_importer_v2`，为跨客户端瞬态窗口提供 128-bit 随机 handle。导出/导入资源分别最多全局 64 个、每客户端 8 个；撤销 handle 会发送 destroyed 并解除关联的跨客户端父子关系。关系接入现有窗口栈与父窗口回收，循环或过长父链请求被忽略。x86-64 与 AArch64 compositor 构建通过，尚无运行时协议验收。

2026-12-01 Wayland 补充：compositor 接入 `xdg_wm_dialog_v1`/`xdg_dialog_v1`。每个 xdg_toplevel 生命周期最多创建一个 dialog object；父窗口销毁后对象变为 inert。已映射且声明 modal 的 dialog 会将键盘焦点限制在其自身及后代，并抑制对直接父窗口子树中、dialog 子树之外的指针交付；模态激活时会取消该受限区域上的指针约束、隐式抓取、拖放及系统移动/缩放交互。策略只针对声明的直接父窗口子树，不阻止与之无关的窗口；协议本身仍要求客户端自行过滤父窗口事件。双 ISA 构建通过，尚未做 QEMU 协议运行验收。

Wayland 桌面加入四个虚拟工作区。`Ctrl+Alt+←/→` 切换工作区，`Ctrl+Alt+Shift+←/→` 将当前窗口组移到相邻工作区；Dock 显示当前编号，点击编号可前进到下一个桌面，点击其他桌面的窗口也会自动切换过去。每个工作区保存最近焦点窗口，切换时隐藏其他工作区窗口并撤销落在隐藏窗口上的指针抓取、约束、拖放和弹窗。工作区仅由用户态 compositor/Window Manager 管理，内核 ABI 不负责窗口策略。x86-64 与 AArch64 构建通过；尚未做键盘或 QEMU 运行验收。

随后新增 zwp_pointer_constraints_v1 v1 的 lock/confine：每个 surface 同时最多一个约束，总量 64、每客户端 8；约束要求同一客户端拥有对应 wl_surface 与 wl_pointer。激活区域按客户端约束区域、surface input region 和 surface 边界求交；locked 状态抑制 wl_pointer.motion 并继续发相对移动，confined 状态把指针夹紧在有效区域内。区域更新与 cursor-position hint 均在对应 wl_surface.commit 后生效；销毁 active locked object 时，若焦点仍有效则按已提交 hint 回位并更新焦点。焦点离开时发送 unlocked/unconfined，oneshot 随失活变为 defunct；Ctrl+Alt+Esc 可强制解除约束。2026-12-03 x86-64 `-WaylandOnly` QEMU 验收通过 lock、hint commit、unlock warp 和“不伪造 relative motion”；同一运行还在 125% 测试倍率下发送四次 1px 锁定指针移动，验证 accelerated 累计 5px、unaccelerated 累计 4px，以及小数余量累积。AArch64 `-RequirePointer` QEMU 验收通过 relative-pointer scaling 与 locked-pointer relative-motion/hint-warp；AArch64 confined 区域边界、oneshot 失活和相对移动数值尚未专门覆盖。

Wayland 随后新增 zwp_keyboard_shortcuts_inhibit_manager_v1 v1：每个 surface/seat 最多一个对象，总量 64、每客户端 8；surface 和 seat 必须来自同一客户端及本 compositor。键盘焦点位于关联 surface 时发送 active，焦点丢失时静默失活；active 期间 Alt+Tab、Alt+F4、Dock 和窗口管理快捷键随普通键事件交给应用。Ctrl+Alt+Esc 保留为强制恢复组合，会发送 inactive，并在焦点离开前阻止该对象自动重激活；在窗口菜单或 Dock 已打开时创建的 inhibitor 保持未激活。surface 或 seat 销毁会清理其 inhibitor。2026-12-03 x86-64 `-WaylandOnly` 和 AArch64 `-RequireInput` QEMU 运行验收通过：真实 Wayland 客户端验证 active/inactive、Meta+Space 转交、Ctrl+Alt+Esc 强制解除、Dock 快捷键恢复、焦点丢失静默失活及重新聚焦后再激活。

Wayland 另加入 xdg_toplevel_icon_manager_v1 v1：manager 告知首选 24/48/64 px 图标尺寸，支持 ARGB8888/XRGB8888 方形 wl_shm buffer 与 scale，按每 icon 8 个 buffer、每 buffer 最大 256×256、每 icon 65,536 像素和全局 64 icons/每客户端 8 限额。图像立即复制为 compositor 私有快照，仍监听源 wl_buffer 生命周期并在 icon 对象存续期间被提前销毁时按协议报错；set_icon 的快照在下一次 surface.commit 原子应用，并在 Dock 窗口项里缩放绘制。icon 在首次分配后不可变，释放 icon 对象不影响已分配 surface；空图标会恢复默认图标。set_name 可接收但当前未接入图标主题解析，名称图标没有像素 buffer 时回退默认图标。2026-12-03 x86-64 `-WaylandOnly` 和 AArch64 `-RequireInput` QEMU 验收均通过，真实客户端校验 preferred-size 事件、24×1/48×2 scale 变体选择、commit 前 pending/commit 后快照应用、icon 对象销毁后快照保留，以及 `set_icon(NULL)` 清除。Smoke 临时启用 Dock 并核对缩放后图标中心像素和实际 framebuffer 像素，验证 icon 销毁后仍显示、清除后不再显示；两个 ISA 的独立客户端还验证了非方形 buffer 的 `invalid_buffer` 和 buffer 提前销毁的 `no_buffer` 协议错误。

### 原始 `.ko` / `.sys` 二进制兼容方向

用户要求保持 Linux `.ko` 与 Windows `.sys` 原始文件，不移植、不重编译。曾考虑把整个 OS 内核放在硬件虚拟化层（如 VMX root/EL2）运行，现已否决：主机内核不承担 hypervisor 角色。项目保留“每驱动一个兼容小虚拟机”的隔离思路，由 DBT + SFI 软件沙箱承载，不依赖硬件虚拟机。x86-64 有一个受限 DBT 微操作原型：解释器覆盖部分 x86-64 指令、guest 访存检查、私有栈和控制流边界；代码区只读。原生块生成器只覆盖有限指令，其余支持的操作回退解释器；W^X 发布器尚无实际执行机器码的验收。Linux 侧已有精确 `vermagic`、符号 CRC/GPL-only/namespace 校验、有限 shim registry、受限 guest heap、模块 init/exit 状态机和 Ring 3 打包 runner，但尚未用真实 `.ko` 运行，也未接入通用设备事件、DMA 或驱动管理器生命周期。Windows 侧已有 AMD64 Native PE `.sys` 加载、导入重定位、有限 `DRIVER_OBJECT`、`DriverEntry`/`DriverUnload` 状态机、profile 绑定 hostcall 和 Ring 3 runner；可信代码中的只读 profile registry 现在提供五个 Rtl helper、五个 guest pool API、受限 `IoCreateDevice`/`IoDeleteDevice`、单层 `IoAttachDeviceToDeviceStack`/`IoDetachDevice`、受限同步 `IoCallDriver`/`IofCallDriver` 和 `IofCompleteRequest`。设备对象保存在 guest 私有堆、与 guest `DRIVER_OBJECT` 链接；`IoCreateDevice` 现在校验并接受非空 `DeviceName`，但不注册全局 NT 名称空间或创建符号链接；模块库与 runner 已接入受限的同步单层 IRP 服务，支持设备枚举、按调用 group 隔离的 create/cleanup/close 会话、缓冲式 device-control、SystemBuffer READ/WRITE 以及 QUERY_INFORMATION（class 5；runner endpoint 已暴露，并由 x86-64 Ring 3 客户端验证）。PnP 在每驱动 guest 内构造一个合成 bus PDO、调用经过验证的 `DriverExtension.AddDevice` 并附加一个 FDO；随后为有硬件 manifest 的单个 BAR 子区间或软件 manifest 的空资源列表构造资源列表并分派两栈 `IRP_MN_START_DEVICE`。`IoCallDriver`/`IofCallDriver` 与仅限该有界 start/remove 路径的 `IoForwardIrpSynchronously` 对该 PDO 返回一次同步成功，拒绝 completion routine 与 pending/异步路径；成功且 FDO 清除 `DO_DEVICE_INITIALIZING` 后才开放普通 I/O。PnP remove 现在有受限模块 API，要求下层同步返回、detach/DeleteDevice 完成、FDO 从设备链删除且 MMIO 映射清空；x86 manager 现可由 capability-gated SYS_DRIVER_STOP 触发受限卸载，并由 SYS_DRIVER_START 在旧线程组完全 quiesce 后重启；AArch64 驱动监督现在由常驻的 user:supervisor 用户态任务处理 IRQ 故障事件；内核只把 OBJ_DRIVER_MANAGER capability 授给该任务，SYS_DRIVER_START/STOP/RESTART_IRQ 都按此 capability 授权，重启仍要求旧线程组 quiesce。AArch64 driver-control service 也持有 OBJ_DRIVER_MANAGER capability，并通过 app manager 向设置端提供驱动枚举和 start/stop RPC；PL031 manifest 已声明有序停止并包含屏蔽 RTC 闹钟、解绑 IRQ、撤销 MMIO 的清理路径；AArch64 driver-control service 客户端现已在 QEMU 中验证 PL031 的 orderly stop/restart（停止后输出 orderly stop complete，重启后出现第二次 user driver started，客户端观测 RUNNING），并已连续 3 轮通过。仍无 power、资源重平衡、真实 bus dispatch、名称空间、通用 read/write、通用 DMA 或 WDM IRQ；Windows runner 对受跟踪会话支持同步 CLEANUP→CLOSE，但该会话路径尚无真实 `.sys` 验收。IRP 的 `RequestorMode` 偏移按本机 NT 10.0.26100.9974 PDB 记录为 0x40；x64 `DEVICE_OBJECT` 固定按 0x150 大小，而本机 MinGW DDK 头文件报告 0x148，ABI 仍须匹配目标 NT build。池分配严格限于每 guest 2 MiB guest heap、128 个 allocation、tag 记录与校验（tag=0 按未标记释放处理）和 NX 内存；没有宿主池、配额、分页或 DMA 语义。其打包器可以将原始 `.sys` 放入 runner ELF，并生成只授予 Memory Broker 的 manifest；已做 x86-64 与 AArch64-host 的源码构建/链接检查，本机 `Null.sys` 已在宿主 DBT 完成加载和 `DriverEntry`，设备链 finalization 清除了 `DO_DEVICE_INITIALIZING`，并经受限同步 IRP 服务完成 CREATE→WRITE→READ→QUERY_INFORMATION→CLOSE 的宿主分发（WRITE 成功且 Information=8，READ 返回 `STATUS_END_OF_FILE` 且 Information=0，查询 class 5 返回 Information=24）；它还在 x86-64 OS Ring 3 runner 的 QEMU 中由授权客户端经 endpoint 完成 OPEN→WRITE→READ→QUERY_INFORMATION→CLOSE（WRITE 成功且 Information=8，READ 返回 `STATUS_END_OF_FILE` 且 Information=0，查询 class 5 返回 Information=24）。本机 `volume.sys` 随后在宿主 DBT 完成 DriverEntry、AddDevice、无硬件资源 PnP START，以及软件 PnP REMOVE 和 DriverUnload，并在 x86-64 OS runner 的 QEMU 中输出 DriverEntry completed/endpoint active；volume.sys 的非 PnP 请求没有受支持的下层 IRP 路径。volume.sys 的 QEMU manager 请求有序停止/卸载及随后 start/restart 现已由 Ring 3 driver-control service 测试客户端验证，但尚无 volume.sys 的 OS endpoint 级设备控制或 AArch64-host runner 的验证证据，也仍缺完整 Windows 设备 I/O/命名空间语义（本轮验证的是 SystemBuffer READ/WRITE 与 QUERY_INFORMATION class 5 路径）。Windows 兼容仍缺少大量 NT 对象/同步 API、完整 I/O manager、通用及异步 IRP 路径、PnP power/资源重平衡、完整设备会话、通用 DMA/IRQ 和 WDM/WDF 运行时，因此远未达到任意 `.sys` 支持。Linux guest heap 不是 DMA 内存。主机 Ring 0 直接执行第三方驱动不作为安全方案；现有 capability 驱动管理器继续服务 OS 原生 Ring 3 驱动，两条路线职责不同。

2026-11-30 状态补充：Linux `.ko` 打包器现在可把 x86-64 ET_REL 文件和目标 profile 封装为普通 Ring 3 ELF，并由现有 manifest 启动；runner 仅执行受限的 `init_module`，成功后 yield，没有设备回调、worker、IRQ、DMA 或完整内核服务。x86-64 与 AArch64-host runner 通过合成 ET_REL 输入的构建/链接检查，但该输入不是有效 Linux 模块，runner 未运行。Windows `.sys` 路径现有独立的 Native PE runner 和四项 `Rtl*UnicodeString` shim，后续补充见下文。DBT 解释器新增 32/64 位寄存器 `SHL`/`SAL`/`SHR`/`SAR`、全部 16 种 `SETcc`，以及有限 8/16/32/64 位寄存器/受检内存 `CMP`、`TEST` 和立即数 ALU；支持寄存器/内存二元 `ADD`/`SUB`/`ADC`/`SBB`/`OR`/`AND`/`XOR`，以及选定 16 位 `MOV`。16 位还覆盖 `IMUL` 的 `0x69`、`0x6B`、`0F AF` 形式，32/64 位覆盖相同形式。解码器还识别 `66 90` 和 `0F 1F /0` 多字节 NOP，仅对 NOP 接受重复 `0x66`/`0x2E` 前缀，并跳过地址字节而不访问 guest 内存。guest 状态现包含 16 个 XMM 寄存器，并解释样本中出现的 `MOVD`、`MOVAPS`、`MOVUPS`、`MOVDQA`、`MOVDQU`、`PADD{D,Q}`、`PUNPCKLDQ`、`PUNPCKHDQ`、`PUNPCKLQDQ`、`PCMPEQD`、`PSRLD`、`PSRLDQ`、`PSHUFD`、`PXOR`、`POR`；向量访存经过 guest 边界与只读区检查，aligned forms 验证 16 字节对齐。未列出的 16 位操作、未列出的 SIMD、AVX、x87、SSE 浮点仍拒绝；DBT 增加 `XCHG`、`CMPXCHG`、`XADD` 的有限 8/16/32/64 位形式，`BT` 寄存器索引形式，以及 `BTS`/`BTR`/`BTC` 的寄存器与立即数形式；受限内存型 `LOCK` ALU/位修改也已加入，全部回退解释器。guest 内存写继续受范围和权限检查；同一 guest 的所有调用仍须串行，多线程并行尚未实现，不提供并行原子性保证。两个 host ISA 的 runner 构建/链接通过，但没有执行 guest 指令或进行运行时语义验收。

2026-11-30 Windows ABI registry 补充：Windows shim ABI v3 绑定到 runner 内的静态 profile 注册表，拒绝未注册 ID，并校验 profile 导出名、handler 与 shim ID 唯一；打包器 profile ID 引用 ABI 头文件定义，避免 ID 在脚本与运行时分叉。`NT_POOL_V1` 提供五个受限池 API；`NT_BASE_V1` 在此基础上增加 guest-bounded `RtlCompareMemory`；`NT_IO_DEVICE_10_0_26100_9974_V1` 再提供只接受未命名对象的 `IoCreateDevice`/`IoDeleteDevice` 和 guest `DRIVER_OBJECT.DeviceObject` 单链表，并显式绑定本机 NT `10.0.26100.9974` 的 PDB 结构布局。打包器要求明确指定 `--target-nt-version`，当前只接受这一版本；profile 和生成 runner 会对 NT major/minor/build/revision 作双重校验。该 PDB 的 `DEVICE_OBJECT` 大小为 0x150，而本机 MinGW DDK 头文件给出 0x148；其他 NT build 必须有独立 profile，不能直接复用。x86-64/AArch64-host 的 shim、DBT、module 和 runner 对象严格编译检查通过；尚无真实 `.sys` 的 guest 执行或硬件驱动验收。

2026-11-30 DBT 后续：根据 NT 模型对象静态反汇编，解释器新增寄存器/受检内存的二元 `ADD`/`SUB`/`ADC`/`SBB`/`OR`/`AND`/`XOR`，选定 16 位 `MOV`，16/32/64 位寄存器和内存位串 `BT`，16/32/64 位无符号 `DIV`，32/64 位寄存器 `ROL`，8/16/32/64 位 `NOT`/`NEG`，以及 `MOVQ` 的 XMM/GPR/m64 传输形式。内存形式 `BT` 对寄存器位偏移执行有符号位串寻址，并检查 guest 访存范围；`MOVQ` 写 XMM 时清零高 64 位，访存受边界与只读检查。`DIV` 除零或商溢出产生单独的 guest divide fault。JIT/访存复核新增显式内存操作数标记，避免无基址 SIB 绝对地址被解释成寄存器；JIT 对内存 ALU 和立即数 `TEST` 退回解释器。两个 host ISA runner 均构建/链接成功；仍只使用合成占位 `.ko`，未执行 guest 或做运行时语义验证。指令细目与支持边界见[驱动二进制沙箱记录](driver-binary-sandbox.md)。

DBT/SFI 只负责翻译指令并约束 CPU 侧内存和控制流，不能替代 Linux/NT 内核 ABI。实际支持仍要求版本化的 Linux 模块或 NT/WDM/WDF 运行时、设备 Broker、DMA 隔离和逐项拒绝未知导入。由于 Linux 模块没有跨版本稳定二进制 ABI，“任意”必须按已匹配的内核 build、ISA、导出表和设备模型支持；不匹配就拒绝加载。原始二进制兼容沙箱规范见[driver-binary-sandbox.md](driver-binary-sandbox.md)。DBT/SFI 前端、guest 内存保护和 ABI shim 都在项目 TCB 内，不能承诺恶意驱动绝对安全。

## 4. 驱动治理（反"无法无天"）

1. **DMA 必须经 IOMMU 隔离**：每设备一个 DMA 域，只映射被授权的 buffer。
   无 IOMMU 时拒绝任何 `CAP_DMA` Device capability；只申请控制/MMIO/PIO 权限的驱动仍可运行，
   但内核强制保持该设备 Bus Master 关闭。可信直通或 bounce buffer 尚未实现。
   x86 启动时清除 MCFG 声明的所有 PCI 函数（包括拓扑不可达和暂不支持的 segment）
   留下的 Bus Master、传统 INTx、MSI/MSI-X 使能状态，再对不可支持的拓扑拒绝启动；
   更早地，启动入口先关闭 CPU 可屏蔽中断并安装 BSP 的 GS/GDT/IDT，随后以不分配内存的
   传统配置端口扫描 segment 0 并关闭 Bus Master；发现设备却无法清除时立即停止启动。
   中断保持关闭，直到 APIC 和路由完成初始化。
   完成 PMM、BSP 异常表和 ACPI 最小初始化后，再以 MCFG/ECAM 对全部声明 segment
   执行完整的 DMA/中断静默（含 ATS/PRI/PASID）并启用默认拒绝的 IOMMU translation：按
   DMAR/IVRS 选择 VT-d 或受限 AMD-Vi 后端；一旦所选后端初始化失败就拒绝 DMA，不切换到
   另一个可能已被部分改写的硬件单元；早于完整内存映射
   串口输出和分配器自检；扩展功能同样覆盖拓扑不可达和暂不支持 segment 的设备。
   传统扫描只是尽早降低风险，ECAM 完整扫描才是启动是否继续的判据。
   未完成 PCI 设备到 IRQ endpoint 的受控路由前，PCI 函数的 INTx 保持禁用。中断能力链损坏或
   活动中断无法关闭时拒绝继续启动；未识别外部向量有默认 EOI 入口。
   在 AP 和用户任务
   启动前必须有默认拒绝的 IOMMU translation；VT-d 初始化会校验 48-bit 页表能力、硬件
   Domain-ID 上限和撤销所需的 DMA drain；Domain ID 只在旧 context/IOTLB 失效后释放复用，
   避免驱动重启累计耗尽有限的硬件 ID；VT-d 主版本 5 及以下使用寄存器式失效，
   主版本 6 及以上要求硬件支持队列式失效并通过完成状态确认，否则拒绝启用 DMA。
   PCI 驱动枚举、设备 capability 与 VT-d requester 域目前仅支持 segment 0；启动仍会按有效
   MCFG 扫描全部声明 segment 并清除已枚举设备的 Bus Master。ACPICA 可经验证的 MCFG/ECAM
   读取非零 segment 配置空间，但非零 segment 配置写入被拒绝，且不会发放驱动 capability。
   只接受一个覆盖整个 segment 0 的 DRHD；若 DMAR
   声明非零 segment，或为 segment 0 声明多个 remapping
   unit（包括 scoped unit），当前单单元实现会拒绝开放 PCI DMA。设置根表指针后先完成
   全局 cache 失效，再启用翻译。设备只在为该 requester 建立默认拒绝 context
   后才能由可信代码启用。PCI 匹配只搜索启动时验证可达的总线；发放 Device capability
   以及每次 BAR/PIO/DMA 授权前都会复核上游桥的 primary/secondary/subordinate 路径；
   同一上游桥下 sibling bridge 的 secondary..subordinate 窗口必须互不重叠，且子桥窗口必须
   包含在父桥窗口内，否则启动枚举失败。
   设备移出有效拓扑后拒绝继续授权。Device capability 固定 PCI Vendor/Device/Class 身份和初始 BAR 地址/类型/尺寸；每次设备复核都只读比较 BAR 分配并拒绝变更，MMIO/PIO 范围只按缓存尺寸授权；DMA、
   BAR/IO/DMA 解映射授权和启用 Bus Master 前复核身份。若打开 Bus Master 后发现身份变化，设备会被
   隔离并撤销 DMA context；解映射发现 BDF 身份/BAR 变化时也会隔离设备并拒绝对替换设备执行
   配置写入。每次开启 Bus Master 前也会强制关闭并复核 INTx、MSI/MSI-X；
   capability 链结构异常或设备拒绝关闭时拒绝启用 Bus Master，避免 DMA 驱动绕过内核 IRQ
   endpoint 路径直接触发消息或引脚中断。
   AHCI 在映射命令页前保持 Bus Master 关闭，并先停掉固件留下的命令/FIS 引擎。
2. **最小授权**：驱动只拿到自己设备的 Device cap、MMIO MemoryObject、
   IRQ、DMA 域。驱动不直接分配物理内存（Memory Broker 统一发放）。x86 用户线程
   IOPL 固定为 0；当前 UART 演示驱动通过 TSS I/O 位图仅获 COM2 的 8 个端口，
   不拥有全局端口访问权；单个连续端口授权最多 256 个端口，以限制每次线程切换
   更新 TSS I/O 位图的工作量。清单校验拒绝驱动访问 PIC、PIT、DMA、RTC、键盘控制器、
   PCI 配置端口和有效 FADT 中声明的 SMI/电源管理/复位/睡眠 System I/O 范围；缺少可用
   FADT 时，仅允许已知串口端口。其余端口必须属于已授权 PCI function 的 I/O BAR。IRQ 绑定要求持有指定中断线的 IRQ 能力；新线程先阻塞，
   Device 对象还绑定创建它的驱动线程组；DMA、Bus Master、BAR 和 I/O BAR 授权入口同时检查线程组所有权，即使内核误转交了句柄，也不能让其他组借用设备身份或继承隔离策略。
   通用 IPC 能力转交也会在转交前检查 Device 所有者；跨驱动组的转交被拒绝，避免外组长期持有设备租约或在故障时留下陈旧设备句柄。MMIO 能力创建、映射和 IPC 转交同样绑定到底层 Device 的所有者组。
   LAPIC 定时器固定用保留向量 `0xE0`，与用户 IRQ 向量 `0x30..0x47` 分离，并由编译期断言防止重叠。
   外部驱动清单不能申请 IRQ0、IRQ2 或映射到 PIT GSI 的别名线路，避免驱动接管系统计时中断。
   同一清单或不同清单中的 IRQ 资源按 ACPI 最终 GSI 去重，拒绝不同 ISA 号映射到同一线路的重复授权。
   路由按 MADT 的 IOAPIC GSI base 换算，并遵守 ISA 中断源覆盖的电平/边沿与高/低有效标志；
   保留或重复的覆盖项拒绝启动。当前只支持单个 IOAPIC，多控制器配置拒绝启动。
   ACPI RSDP/XSDT/MADT 校验长度、校验和与表项边界，并处理 MADT Local APIC 地址覆盖。
   映射到不存在或已被其他活动 IRQ 对象占用的 GSI 时，IRQ_BIND 返回错误并回滚绑定；
   路由改写前先写入并读回确认屏蔽位；路由字段写入后读回向量、极性、触发模式、
   屏蔽位和目标 APIC ID。若目标字段不匹配，内核会再次屏蔽并确认；无法确认屏蔽时
   致命停止，避免软件回滚后硬件仍向未绑定驱动投递中断。
   完成能力配置后再启动；带 IRQ 的驱动须在 5 秒内完成绑定，否则被终止并隔离 IRQ。
   IRQ 必须显式确认；未确认时合并事件并屏蔽线路，超时会
   到期立即终止未确认驱动所属的整个用户线程组、解除绑定并隔离 IRQ；超时、风暴和退出通知
   只在旧线程彻底切出所有 CPU 后交给监督器；未绑定 IRQ 的能力随失败
   启动回收时不会隔离线路。监督队列暂满时保留事件
   并重试通知，线路仍保持隔离，直到可信管理端重新发放 IRQ 能力。用户驱动异常退出
   或撤销 IRQ 能力也会隔离线路并排队通知监督器。撤销 IRQ 能力会解除绑定并唤醒等待线程。
   清单中有 Device 父资源的 IRQ capability 会作为该 Device capability 的派生子项安装；
   撤销设备写权限时，能力树会同步撤销 IRQ、解除绑定并隔离线路，避免设备控制权已收回而
   IRQ authority 仍留在驱动手中。无 Device 父资源的 COM2 legacy IRQ 继续走独立授权路径。
   IRQ 分发、看门狗、定时器调度和重调度 IPI 在 ISR 中使用 irqsave 锁，并恢复进入异常时的中断屏蔽状态，
   避免普通调度解锁路径在 `iret` 前无条件开启嵌套中断。
   若被终止的驱动仍运行在另一 CPU，x86_64 会发送 LAPIC
   重调度 IPI 请求该 CPU 立即切出。QEMU 启动自检创建一个无设备 capability、在 ring 3
   无限自旋的用户任务，确认它正运行在 AP 后由 BSP 终止其线程组，并要求目标 AP 的
   reschedule IPI 处理计数增加且整个组已 quiesce；`build/qemu-x86-windows-pe-execution.log`
   记录 `driver isolation remote kill/IPI-ack/quiesce PASS`。这是调度器跨 CPU 终止路径验证，
   不单独证明任意硬件设备撤权；PCI/DMA 撤权仍由 AHCI/VT-d 自检覆盖。
   x86-64 启动自检还会启动一个没有 I/O 位图授权的用户驱动，尝试对 COM2 执行 `OUT`；
   QEMU 验收同时要求 #GP 的故障 RIP 正好落在该指令、该组退出并出现隔离 PASS 标记。
   这验证 I/O 端口位图拒绝越权访问及故障组回收，不代表所有设备寄存器或驱动漏洞都已覆盖。
   Device cap、DMA 映射和受限 Bus Master 控制系统调用已接入；同一 PCI requester
   同时只允许一个独立 Device 对象持有租约，且同槽多功能设备只能交给同一个驱动 owner，
   避免不同驱动通过设备内部 peer 路径互相访问；显式转交 capability 时仍共享该 Device
   对象与 DMA 域。PCI 设备授权仍由可信
   内核侧管理器负责；授权 MMIO BAR 时开启 Memory Space 解码；撤销 Device 写权限会先关闭 PCI Bus Master、
   INTx/MSI/MSI-X 与 I/O/Memory decode，再摘除 IOMMU 上下文、完成 IOTLB 失效，最后回收该域页表。驱动故障、
   IRQ 超时/风暴、DMA fault 或 PCI 身份变化时也会关闭这些 PCI 功能，再隔离对应 VT-d 域
   并释放 DMA pin；普通只撤销 DMA 权限仍保留已授权的 MMIO 控制能力。
   开启 I/O/Memory decode 时，PCI 配置锁内会再次校验固定 Vendor/Device/Class 身份，
   写入并读回 decode 位后复核身份；发现热插拔替换时清除 decode 与 Bus Master、撤销
   原驱动全部 capability 并终止该线程，再隔离旧域。
   撤销或移动用于 `dma_map` 的 MemoryObject capability 时，内核也会先停用 Bus Master，
   批量撤掉该 capability 建立的 IOMMU 映射并完成一次失效/排空，然后才释放对应页帧引用；
   每次批处理只接受已排序且互不重叠的区间，避免撤权时逐映射重复刷新 IOTLB。
   x86 root、supervisor 与 UART 驱动，以及 AArch64 root 镜像均由 Limine 作为
   独立启动模块加载，内核按固定标识查找；镜像有大小上限并复制到独立用户地址空间。
   启动模块标识必须唯一，避免同名模块导致加载选择不确定；驱动管理器会预扫描所有
   `manifest:driver:` 模块名，存在重复时拒绝对应清单。
   x86 驱动管理器支持版本化 Limine 启动清单模块（`manifest:driver:`）；UART 演示策略也已迁为外部 JSON 配置并由构建脚本生成清单模块，新增驱动策略无需改内核源码。PCI MMIO 可按 BAR 槽与相对页偏移授权，内核启动时解析实际 BAR 地址。清单定义驱动镜像、
   端口、IRQ、Device、MMIO 和 Memory Broker 权限，内核校验长度、版本、资源顺序与权限后
   才自动启动。MMIO 必须完全落在对应 PCI function 的内存 BAR 内；内核控制台 COM1 不可委派，
   无 PCI 父资源的 legacy 串口授权仅限 COM2/IRQ3；其他 I/O 端口必须属于已授权 PCI function
   的 I/O BAR；不同已接受清单的 PIO 范围不得重叠，避免独立驱动共享
   同一端口；清单模块不能被引用为可执行镜像。BAR 探测期间先关闭
   I/O 与内存解码，结束后恢复原值；
   PCI 配置端口事务由自旋锁串行化。驱动 MMIO capability 还会拒绝与内核登记的
   LAPIC/IOAPIC、ECAM 配置空间和 VT-d 寄存器页重叠的范围，避免 BAR 地址冲突时用户驱动
   直接改写中断/IOMMU 控制器或 PCI ACS/命令寄存器；
   不同 Device capability 的活动 MMIO 区域也不能重叠，避免固件/BAR 冲突让一个驱动
   访问另一个 PCI function 的寄存器。
   清单格式见 `kernel/src/drivers/manifest.h`。
   当前启动配置包含 UART 驱动和一个按 AHCI class code 唯一匹配 function 的用户态驱动；该源码保留早期 512 字节 DMA 诊断，并新增 ATA IDENTIFY/LBA48 块服务，通过 capability-backed endpoint 为内核提供有界 read/write/flush，数据页按请求执行 32 位 IOVA 映射。启动流程在用户任务启动前拉起此驱动，将块设备只读挂载到 `/sata`，并在 x86-64 QEMU 中逐字节验证 ext 样例文件。每个块请求结束时，驱动先撤销临时 DMA 和进程映射，再按需重新开启 Bus Master；这遵循 DMA 撤销后默认保持关闭的设备权限策略。块服务写入、flush、热拔插与物理 AHCI 设备仍未验证。故意访问未映射 IOVA 会隔离控制器，需作为独立诊断操作。内核不再执行 AHCI 命令代码或直接映射控制器 BAR。清单是可信启动配置，
   UART 在 M7 阶段启动；PCI 探测清单延后到 M10 临时 DMA 域撤销后启动，避免同一 requester 被重复认领。
   构建脚本现为 Limine 配置中的 kernel/module 路径附加 BLAKE2b-512 摘要；Limine 只有在 UEFI
   Secure Boot 开启且配置摘要已嵌入已签名 EFI 启动器后，才强制执行该配置和模块摘要校验。
   仓库当前 EFI 启动器未签名，构建也未嵌入配置摘要或签名，因此认证启动链尚未激活；内核自身
   仍不校验启动镜像签名。监督器收到 IRQ
   超时后可请求重启预登记驱动；内核只允许对已隔离 IRQ 重启，并限制每分钟最多三次，
   超限后继续隔离；内核只在旧驱动线程已 DEAD 且完成所有 CPU 的切出后允许重启，
   避免新旧实例短暂同时持有设备 I/O 权限。新实例若在绑定 IRQ 前启动失败，线路恢复隔离，
   并排队退出通知以供监督器有限重试；重启在启动阶段失败也会排队通知，失败重试仍受
   manifest 次数上限约束。监督器按每条 IRQ 的连续故障次数分别做指数退避，稳定一分钟后重置。
   已授权 IRQ 每 10 ms 超过 128 次时会被屏蔽并隔离，内核终止该线路的用户态持有者，
   x86 watchdog 路径同步撤销该驱动持有的所有 PCI DMA 域后再通知监督器；硬中断处理只排队
   隔离请求，不在 ISR 中执行 IOMMU drain。x86 IRQ 超时、启动绑定超时及 IOMMU fault 也会先
   隔离该驱动的全部 PCI requester。两种架构的 IRQ 风暴限制均已实现但尚未运行验证，该阈值需
   随高吞吐设备的中断合并策略调整。
   VT-d 启动自检后由定时看门狗轮询 fault record ring，并按捕获的确切槽位确认记录，
   防止处理期间到达的新 fault 被误清；故障 requester 立即尝试关闭 PCI Bus Master，
   并无条件摘除其 VT-d 上下文、完成 IOTLB 失效后释放 DMA 页 pin；随后终止对应驱动线程、
   撤销其硬件能力，并把地址、requester ID 与原因排队通知监督器；
   fault ring 溢出导致 requester 身份丢失时，内核摘除全部 DMA 上下文、永久拒绝新 DMA 域，
   隔离现有设备并向监督器排队发送全局溢出事件；
   监督器队列满时保留记录；每个 10 ms tick 最多处理并投递 16 条 fault，限制故障风暴
   对定时器中断延迟的影响。
   VT-d 必须支持 48 位 IOVA 二级页表并报告 DMA 读写排空能力；MGAW 不足 48 位时拒绝
   启用 DMA。每次 IOTLB 失效都请求排空已翻译的读写，完成后才解 pin
   或回收页表。缺少任一排空能力时不开放 PCI DMA，所有设备保持 Bus Master 关闭。部分 DMA
   map 失败时先回滚页表并完成失效/排空；DMA unmap 完成失效/排空后回收空二级页表，避免设备
   缓存临时翻译后访问已解 pin 的帧，也避免驱动通过 map/unmap churn 持续消耗页表页。每个
   VT-d/AMD-Vi 设备域最多映射 32768 个 DMA 页（128 MiB）和 256 个活动二级页表页，所有设备域
   合计最多 4096 页（16 MiB）二级页表，阻止多个独立驱动累计耗尽内核物理页。驱动 DMA 租约按
   IOVA 排序，区间覆盖检查为线性扫描，避免在全局调度锁内对大量小映射执行二次查找；所有设备域
   的活动 DMA 映射总量另限 65536 页（256 MiB）。每个设备另限 4096 个 DMA 映射记录；解绑/撤销
   批处理数组和自动 IOVA 重试使用这一独立记录上限，不随 32768 页容量增长。
   PCI 已加入 segment-0 MCFG/ECAM 扩展配置空间读取，缺失或非法 MCFG 时 PCI DMA 关闭；开启
   发放 DMA capability 和开启 Bus Master 前都会沿扫描到的上游 PCI bridge 路径验证并启用
   ACS Source Validation、P2P Request/Completion Redirect 与 Upstream Forwarding，任一路径
   缺少支持或读回失败都拒绝 DMA。同槽多功能设备仍只能交给同一驱动 owner。bus 0 设备没有
   可枚举的上游 PCI bridge，且 Root Complex 内部/跨 hierarchy 的 P2P 路由取决于平台实现，
   因而当前一律不发放 DMA capability；未来只有增加可验证的平台隔离描述后才能开放。
   默认拒绝域只映射 PMM 分配的 MemoryObject RAM 页，不映射 PCI BAR/MMIO。驱动 MMIO
   仅接受 Limine `RESERVED` 区间；ACPI、模块、固件映射的 `RESERVED_MAPPED` 与其他
   保留子类型均不作为 BAR 后备页，防止地址冲突的 BAR 将固件数据页暴露给驱动。
   启动时清除
   ATS/PRI/PASID 使能位，开启 Bus Master 前再次复核；关闭 PRI 后等待其报告 Stopped，
   未在有界轮询内停止则保持 PCI DMA 关闭。当前未实现这些设备侧地址转换协议，任一相关
   配置无法清除或停止时保持 PCI DMA 关闭。
   AArch64 未实现 IOMMU DMA。
3. **驾照制度**：驱动清单 manifest 声明所需资源；Driver Manager 审查并
   颁发能力；Supervisor 看门狗监控，崩溃重启，T 秒内 N 次 → 吊销隔离。
4. **中断纪律**：中断 = 消息。驱动逾期未处理 → 内核屏蔽 IRQ 并通知重启。
5. **信任链底线**：内核、总线主控驱动、IOMMU 驱动在 TCB 内，最小化、
   Rust 实现、最严审查。
6. **拆层**：碰硬件的驱动不解析协议（USB 控制器 vs HID 类驱动分离）。

## 5. 性能纪律（预算即合同）

| 项目 | 目标预算 | 当前状态与设计 |
|---|---|---|
| IPC 往返 | < 1 µs（固定真机/时钟/负载后验收） | 已有 QEMU cycle 计时示例；尚无真机基线，不能据此声称达标 |
| 空 syscall（人格层） | < 5 µs | 缺稳定基线；批量提交接口须以调用分布和端到端延迟证明收益后再引入 |
| vDSO 命中（时钟等） | < 100 ns | 尚未实现 vDSO，也无测量 |
| 数据路径 | 大块数据零拷贝 | >4 KiB 优先共享 MemoryObject；复制和映射成本按实际负载比较 |
| PMM 分配 | 常见路径摊还 O(1)，最坏扫描可用物理范围 | 单帧按 64 位位图字扫描；单帧与连续多帧共用轮转起点，连续多帧仍逐页 first-fit |
| 驱动 IO | 按设备吞吐验收 | 中断/轮询、DMA 与缓存策略须按设备实测；不以“线速”作为未测量承诺 |

性能预算是目标，不是当前成绩。benchmark CI 和 >5% 退化告警尚未建立；正式门槛需固定
硬件/QEMU 版本、编译器选项、预热、样本统计方法和负载，并同时报告吞吐、尾延迟及 CPU 时间。
优先级反转：`ep_call` 必须有调度捐赠，无捐赠的 IPC 设计一票否决。
优先级反转：ep_call 必须有调度捐赠，无捐赠的 IPC 设计一票否决。

## 6. 已实现里程碑与验证状态

- M0 启动：Limine + 串口日志 + 内存图解析 ✅
- M1 内存：PMM 位图分配器（单帧按字扫描；单帧/连续多帧采用轮转起点）+
  kmalloc（按需扩展的多段 free-list 堆，最大 8 MiB）✅
- M2 中断：GDT/TSS/IDT/异常 + LAPIC + IOAPIC + PIT 校准定时器 ✅
- M3 对象与 IPC：cap 表 + 线程 + 调度器 + 会合式 Endpoint ✅
- M4 root task：ring3 用户进程 + syscall（寄存器全保存 ABI）+ IPC 往返计时 ✅
- M5 抢占式调度：timer 驱动的 round-robin，IO 临界区保护 ✅；线程组公平份额新实现，
  按所有 CPU 累计实际运行 tick，组内轮转，目前仅通过构建，仍需 SMP QEMU 验证。
- M6 MemoryObject（零拷贝共享内存）+ IRQ bind/ack/quiescent-unbind（中断转消息，
  含 MADT ISO：IRQ0→GSI2 覆盖处理）✅
- M7 用户态驱动：COM2 UART 独立地址空间 + TSS 端口位图授权 + IRQ 消息驱动 +
  syscall 延迟基准（TCG 下 ~476 周期）；受限 UART manifest 管理和 IRQ 故障/驱动退出后的重启
  已实现，尚待故障注入运行验证。
- M8 安全与 RPC：用户指针页表校验、ep_call/ep_reply + 调度捐赠、
  僵尸线程回收 ✅。VFS/套接字关闭由专用回收线程在调度器锁外执行，
  Futex 移除和共享 Linux 进程引用计数仍在锁内完成，避免锁反转；
  VFS 锁忙时回收延后重试；锁被 poison 时不再访问后端，故意放弃无法安全关闭的
  文件句柄、保留打开路径的 fail-closed 记录，并释放死线程地址空间，避免复用
  可能处于部分更新状态的文件系统。
- M9 SMP：Limine MP 启动 AP、per-CPU（GS 基址）、全局调度锁 +
  切换完成协议（on_cpu/wake_pending + 自愈）、每核 LAPIC 定时器、
  4 核验证 ✅。关键教训：syscall MSR 是 per-CPU 的；用户 rsp 必须存
  线程而非 per-CPU 暂存；zombie 只能在切换完成后标记。
- M10 IOMMU：Intel VT-d（DMAR 解析、root/context 表、默认全拒）、
  Device 域 + dma_map（二级页表）、fault 记录。AHCI 授权 DMA 自检现由用户态
  manifest 驱动执行：映射后命令路径应零 fault，并在结束后关闭 Bus Master
  与撤销映射；需在 QEMU/真实硬件重新验证迁移后的用户态路径。未映射 IOVA
  故障注入会隔离控制器，应作为独立诊断操作。运行期
  fault 隔离 requester、终止设备 capability 所有者并通知监督器的路径已实现，
  仍待 QEMU 故障注入验证。关键教训：
  QEMU context entry AW=2（4 级 SLPT）；
  CCMD 全局失效是 bit61 不是 bit59；失效会重放挂起 DMA，须批量后一次失效。
  DMAR RMRR 现在会检查保留内存范围和 PCI 设备路径，并阻止该范围进入用户态
  MMIO 映射；依赖 RMRR 的 requester 不会获得 MemoryObject-only DMA 域。
  单个 segment-0 DRHD 现可使用 include-all 或经 PCI 拓扑验证的 endpoint/bridge
  scopes；域只能分配给匹配该 DRHD scope 的 requester。VT-d 寄存器窗口可位于
  bootloader 未列出的 MMIO hole，但只接受与所有 RAM、ACPI、module 和 framebuffer
  条目均不重叠的范围，并立即登记为内核保护 MMIO。四核 QEMU 把 e1000e 放在
  ACS root port 后时，VT-d、收发帧和 DHCP lease 均已运行；内建 AHCI 仍因 bus 0
  无法证明 ACS 隔离而不授予 bus mastering。AHCI 单扇区命令与映射撤销路径已有 QEMU 证据；独立诊断脚本也验证了未映射 IOVA 触发 VT-d fault 后，watchdog 隔离 requester 并终止所属驱动组。该故障探针只编入诊断镜像，脚本结束会恢复普通启动镜像；物理控制器和更广泛的存储命令覆盖仍待验证。

  AMD-Vi 现在是按 IVRS 选择的窄 x86 后端：只接受单个 segment-0
  IVHD 0x11、零 flags、单一零 flags DEV_ALL、无 IVMD/未知路由且 EFR2=0；启动时还校验
  PCI capability 链、IVHD 与 PCI capability 编程的 MMIO base 完全匹配、EFR 与 ACPI 镜像一致，
  并拒绝任何已启用 translation、已编程表/队列或非空队列状态。后端映射标准 16KiB 寄存器窗口，
  预先写入 65,536 个 `V=1, TV=0` 的默认拒绝 DTE，再启动有界 512 项 command/event ring；
  每个 requester 使用独立 DID 和四级 SLPT，映射撤销通过 requester/DID invalidation 与
  completion-wait store 排空后才回收页表。Bus Master 无法确认关闭时会保持 DTE deny 并保留域、
  DID 与 backing。该 AMD-Vi 路径只完成 x86_64 编译和整核临时链接检查，没有 QEMU 或实体 AMD
  平台运行验证；它是 DMA 隔离后端，不是 AMDGPU 图形驱动或渲染支持。VT-d 仍优先，AMD-Vi
  不支持的拓扑/能力继续拒绝 DMA。

- M11 AArch64 基础移植：独立 Limine/ELF 构建；EL1 启动栈与异常向量；
  TTBR1 内核映射、TTBR0 用户地址空间；EL0 `svc` 系统调用；AAPCS64
  上下文切换；GICv2 + Generic Timer 抢占及 SPI IRQ→Endpoint 消息；
  复用页帧分配器、堆、对象、capability、IPC 与调度代码。
  `svc` 仅在异常来源确认为 EL0 时进入 syscall 分发，EL1 同步异常仍按内核故障处理。
  启动监督器获得 1024 页（4 MiB）的 Memory Broker 配额；Broker capability 不含 `CAP_GRANT`，监督器须创建具体 MemoryObject 后才能向子线程委派对象权限。
  QEMU `virt`/Cortex-A72 单核验证 EL0
  系统调用、隔离用户页、IPC 往返和定时器运行 ✅。

  AArch64 的 Limine AP 启动、per-CPU GIC 接口/定时器及 GIC 重调度 SGI 路径
  已实现并通过交叉编译，尚无多核 QEMU 运行验证；已验收基线仍是单核。
  AArch64 启动请求 Limine DTB，并以无分配、16 MiB blob、262144 个 token、4096 个
  reservation 项和 255 字节名称上限的解析层校验 header、结构块、节点深度、节点属性顺序及完整 compatible 字符串列表；
  上游 libfdt（BSD-2-Clause，固定 revision）完整构建为 freestanding 静态库，并由 `fdt_check_full` 做标准 DTB 完整性校验；
  本地策略层继续限制 FDT v17 与设备白名单，不把通用解析等同于设备授权；
  当前从根总线下唯一受支持的
  GICv2 compatible 节点读取 GICD/GICC `reg`、phandle 和 `#interrupt-cells`，拒绝重复的根总线 cell 声明或节点 `compatible` 属性，并只映射
  各自所需的最小 4 KiB 窗口；完整声明区间须小于等于 16 MiB、位于 Limine reserved 页面且彼此不重叠，防止设备树把 RAM/模块页伪装成控制器寄存器；完整区间也登记到 MMIO 拒绝映射表，防止用户态 MMIO capability 暴露中断控制寄存器。缺失、不支持或格式错误的 DTB 都会停止启动，不会访问猜测的
  GIC 地址。通用根总线 MMIO 查询器用于从唯一 `arm,pl011` 节点读取串口地址，不再使用固定物理地址；仅选取未声明 `status` 或标为 `okay` 的节点，忽略 `disabled`、`reserved` 与 `fail*` 状态。其完整寄存器窗口须保留、不与 GIC 重叠并登记为拒绝映射区间。该解析目前不支持非根总线 `ranges` 地址转换及 GICv3。
  根设备 IRQ 查询可按唯一 phandle 或 compatible 定位，只接受显式指向当前 GICv2、
  恰好一个三单元描述符的 SPI；phandle 在整棵树中必须唯一。当前只支持
  level-high（type=0、flags=4），并将 SPI ID 限定在 32..1019。IRQ capability 签发还须
  命中启动时从 DTB 验证后登记的 SPI 白名单（当前登记 PL011 线路），避免管理器错误地
  把任意有效 GIC 线路授权给驱动。GIC 初始化也会将共享 SPI
  的 ICFGR 触发方式统一设为 level-sensitive。GIC 按 `GICD_TYPER` 限定可签发的 SPI 范围，清除固件遗留的共享 SPI
  使能/pending 并等待 RWP 完成；绑定前读回验证目标 CPU、优先级和使能状态，运行时
  IRQ 的使能/屏蔽均读回确认，屏蔽失败时内核致命停止；每 CPU 清理本地 PPI 后只开启内核定时器。
  运行时到达未绑定 IRQ endpoint 的 PPI/SPI 会被屏蔽并 EOI，避免未认领的电平中断反复触发。
  单核自检完成后保持 IRQ 与调度器运行，进入 idle 等待后续服务和用户任务。
  x86-64 在每线程上下文切换中保存/恢复 x87、XMM0-XMM15 与 MXCSR，允许 EL0 使用 SSE2；
  OSXSAVE/AVX 仍关闭，直到扩展 XSAVE 状态纳入线程上下文。AArch64 已在每线程
  上下文切换中保存/恢复 Q0-Q31、FPCR 和 FPSR，并允许 EL0 使用 FP/NEON；SVE/SME 仍被
  CPACR_EL1 禁止，直到其可变长度向量/矩阵状态也纳入线程上下文。AArch64 未分类的
  FIQ/SError 若从 EL0 进入会终止对应线程组；EL1 未分类异常保持内核致命处理。
  AArch64 已有独立的启动清单驱动管理器：平台设备可按 DTB phandle 或受限 compatible selector 识别，IRQ 与 MMIO 窗口由内核从 DTB 解析。管理器拒绝控制台、GIC 重叠、设备/IRQ 冲突和未满足 requester 隔离检查的 PCI DMA，仅接受经审查的 `arm,pl011` UART 或 `arm,pl031` RTC 平台设备。PCI manifest 可对通过唯一 SMMUv3 StreamID、PCI bridge route 与 ACS 检查的 endpoint 显式授予 `CAP_DMA`；AArch64 DMA 按方向执行 D-cache clean/invalidate，MemoryObject lease 禁止对象在 DMA 存续期存在应用/驱动用户态映射；设备写内存时在交给设备前 clean+invalidate，Bus Master 关闭且 SMMU unmap 同步完成后 invalidate。SMMU coherent page-table walk 与设备数据 cache coherence 是独立机制；独立 SMMUv3 domain 约束 MemoryObject 映射，Bus Master 需要有效 domain 和映射，撤权先关闭 Bus Master 并同步撤销映射。意外 SMMU fault 暂时触发全局 DMA fail-closed 并保留 pins；单设备故障恢复、真实 DMA 硬件行为仍未验收。Memory Broker 每驱动最多 4096 页并受全局预算约束，配额跨重启保留。IRQ 作为 Device capability 的派生子项，设备权限撤销时会一并解除。驱动管理器验证 manifest、DTB 与镜像后启动用户态驱动，IRQ 故障送到独立 Ring 3 supervisor endpoint；清单可配置任意连续 6000 tick 内最多重启 3 次，只有旧线程组完全 quiesce 后才启动新实例，超限后 IRQ 保持隔离。平台 Device 只允许同一线程组转交，不同线程组的活动 MMIO 租约不能重叠。AArch64 启动配置包含 PL031 用户态 RTC 闹钟驱动；2026-11-30 的 Wayland QEMU 运行记录看到周期秒计数。PL031 orderly-stop endpoint 和 AArch64 driver-control service 已接入；Settings 可枚举驱动状态并请求 start/stop，相关的 PL031 orderly stop/restart 现已通过 AArch64 QEMU 运行时验收，并连续 3 轮通过（使用与 Settings 相同的 driver-control service RPC，尚未对 Settings GUI 做输入验收）。compositor 与普通应用不持有管理 authority。M7-M10 的 UART IRQ、
  SMP、VT-d 与 AHCI 验收仍由 x86-64 路径覆盖。构建：
  `powershell -ExecutionPolicy Bypass -File scripts/build-aarch64.ps1` 或
  `scripts/build-aarch64.sh`；两个入口都启用内核栈保护并包含 AP 启动代码。
  启动：`powershell -ExecutionPolicy Bypass -File scripts/run-aarch64.ps1`。

之后（内核之外的下一批工程）：完善每驱动兼容小虚拟机的 Linux/NT ABI、DBT 指令与设备框架，推进 SMMUv3/PCI DMA 的 QEMU 和硬件验收。


范围纪律：x86-64 + QEMU 是当前内核与 ABI 的主开发/验收基线；AArch64 已有启动、用户态、驱动框架和镜像构建路径，但尚未达到与 x86-64 同等的功能与硬件验证覆盖。原生应用包只能为已移植并经过验收的 ISA/ABI 生成安装产物，不能用 LLVM 代码生成替代内核、系统调用、运行时或驱动的架构移植。

2026-11-30 DBT 进展：增加解释执行 `CMPXCHG8B m64`，用 EDX:EAX 比较、ECX:EBX 替换，guest 内存失败路径也写回原值并更新 EDX:EAX，只更新 ZF，访存受 guest 写权限检查。虽然可解码 LOCK 前缀，guest 调用仍须串行，当前不保证并行 guest 线程原子性；REX.W 的 CMPXCHG16B 和寄存器目标拒绝。x86-64 与 AArch64-host freestanding 严格对象编译通过，没有 guest 运行时语义验收。

2026-11-30 DBT 进展：加入 `CPUID` 的保守合成响应，leaf 0 报告最高 basic leaf 0 和虚拟 vendor `OSDBT COMPAT`，其他 leaf 返回全零，以免把宿主 CPU 特性泄露或冒报为 guest 能力。指令回退解释器；它不代表实现完整 x86-64 ISA，尚无 guest 运行时语义验收。

2026-11-30 DBT 进展：只接受规范 `F3 90` `PAUSE` 编码并解释为 NOP；混杂/重复前缀仍拒绝。软件 guest 不获得真实处理器自旋提示的省电或微架构收益，尚无 guest 运行时语义验收。

2026-11-30 Windows ABI 进展：`NT_BASE_V1` 现在增加 `RtlCopyMemory`、`RtlMoveMemory`、`RtlFillMemory` 和 `RtlZeroMemory`。四项 shim 将单次 guest 内存操作限制为 16 MiB，先核验 guest span，再经受检 copy helper 分段读写；x86-64 与 AArch64-host 严格对象编译通过，未做运行时 hostcall 验收。

2026-11-30 Windows ABI 进展：NT `10.0.26100.9974` 设备 profile 新增 `RtlGetVersion`，只接受 0x114/0x11C 字节的 OSVERSIONINFO(W/EX) 布局，返回 profile 绑定的版本；EX 报告固定 workstation personality 和空 service pack 字段，不把宿主 OS 版本透传给 guest。尚无运行时 hostcall 验收。

2026-12-01 Linux 驱动 DMA 进展：可选的 x86-64 `.ko` profile 新增 coherent DMA 分配/释放、DMA mask、mapping-error 和受限 PCI Bus Master shim。它要求 manifest 明确授予同一驱动一个带 `CAP_DMA` 的 PCI Device capability 和 Memory Broker capability；DBT 把合成 guest 地址访问导向对应 MemoryObject 的 CPU 映射，IOMMU 把同一对象页映射到该设备，驱动停止时先关 Bus Master 再撤销映射。每实例最多 8 个、每个最多 512 页；`dma_alloc_attrs` 仅接受零 attrs，streaming/scatter-gather API 和 AArch64 SMMU 尚未实现。x86-64 完整构建以及启用 DMA profile 的 runner/shim 严格 freestanding 对象编译通过，尚无真实 `.ko` 或硬件 DMA 运行验证；完整状态和边界见[驱动二进制沙箱记录](driver-binary-sandbox.md)。

2026-12-02 Wayland 输入补充：Ring 3 CherryUSB 报告解析器现在识别 HID Consumer Control collection，将静音、音量增减、上一首/下一首、停止和播放/暂停按键转换为既有受控输入事件。Compositor 的 scan-to-evdev 映射与 US、Dvorak XKB keymap 加入对应多媒体按键和 XF86 keysyms。x86-64/AArch64 USB 服务与 compositor 均构建成功，新二进制已同步到启动 ESP，Limine 路径摘要重新生成并验证 34/29 项。此记录只有构建与启动包完整性证据；没有 QEMU 或实体 HID 运行验收，AArch64 USB HID 枚举缺口仍待处理。

2026-12-02 Wayland USB 诊断补充：EHCI 初始化现在分别记录控制器复位开始/完成、等待运行状态、控制器运行和根端口扫描完成阶段，便于下次 AArch64 USB 启动定位未返回的 HCD 阶段。资源清单检查确认 IRQ 的 0 基 `parent_resource` 会在序列化时转为内核使用的 1 基编号，与 AArch64 manager 一致。x86-64/AArch64 CherryUSB Ring 3 ELF 均重新构建并同步到 ESP；Limine 启动路径校验分别通过 34/29 项。本轮没有运行 QEMU 或实体设备，因此只证明构建和启动包摘要正确，尚未证明 USB 枚举成功。

2026-12-03 Wayland 桌面设置扩展：Desktop Session v1 受信任设置端点现提供键盘布局、按键重复和指针速度查询/更新。compositor 将 US/Dvorak 布局同步到 XKB keymap，将重复参数广播为 `wl_keyboard.repeat_info`，并在统一指针事件路径按 25%–300% 的有界倍率缩放绝对光标及相对指针增量；固定点余数累积避免低速档丢弃细小移动，切换倍率时清零余数。Settings 可切换布局、重复档位和 50/75/100/125/150/200% 指针倍率。compositor 用 ``/ext`/system/.desktop-settings-v4a` 和 `v4b` 两个带 generation 与校验值的轮换槽保存设置；已有有效设置时，中断写入会保留另一槽中的上一份记录。它继续导入单文件 desktop-settings v3、键盘设置 v2 和 repeat-only v1；损坏或越界设置回退到可用旧槽、旧格式或默认值。设置能跨 compositor 重启保留，但 ``/ext`` 是易失性 RAM 文件系统，重启 OS 后会丢失。2026-12-03 x86-64 `-PointerSpeedOnly` 与 AArch64 `-KeyboardLayoutOnly` QEMU 设置路径验收通过：两者都从默认值切换到 125%，并观察到 compositor 接收更新；AArch64 测试也覆盖 Dvorak keymap 更新。x86-64 `-AppLaunchOnly` 也通过应用启动、工作区/键盘布局、普通跨客户端剪贴板、主/普通选区清理和无特权 Dock 启动验收。x86-64 `-WaylandOnly` 完整 profile 已通过，包括 accelerated/raw relative-pointer 数值与余量 smoke；AArch64 `-RequirePointer` 串口鼠标、拖放、剪贴板、主选区和 activation profile 通过。2026-12-03，AArch64 AppLaunchOnly Settings 路径通过真实辅助 PL011 输入验证了用户设置驱动的绝对光标位移：125% 下 raw (4,4) 变为 (5,5)，光标从 (0,0) 到 (5,5)。该指针断言通过。此前跨客户端剪贴板偶发返回 0 字节的问题已于 2026-12-03 定位为相对 clock_nanosleep(CLOCK_REALTIME) 被内核错误拒绝并修复；动态 mlibc nanosleep smoke 及两 ISA AppLaunchOnly 剪贴板运行验收均通过。设置槽损坏恢复、OS 重启后的设置恢复和实体 USB/HID 输入仍未验证。两 ISA 的 UI 与 compositor 已构建，按键重复仍由 Wayland 客户端按协议参数处理。

2026-12-03 Linux DMA 补充：x86-64 runner profile 为可能导出的 `__dma_sync_single_for_cpu/device` 提供受限 bounce-buffer 同步；按 IOVA 子区间核验设备、方向和映射边界，支持公开 range inline 包装调整后的地址。该 profile 仍未实现 `dma_map_page_attrs`、scatter-gather 或非一致性 cache 维护，因此不能据此声称常见 Linux `dma_map_single` 路径可用；AArch64 DMA profile 仍关闭。本轮通过 x86-64 PCI+DMA runner 打包链接及 x86-64/AArch64-host shim `-Werror` 对象编译，没有运行 `.ko` 或硬件 DMA。


2026-12-04 Wayland 可访问性设置：Desktop Session v1 新增受信任桌面设置端点的系统指针尺寸查询/更新操作；Settings 可用鼠标和 C 键在 100%、150%、200%、300% 间切换。compositor 对其绘制的经典主题与回退指针按热点缩放至 32–96 像素，应用通过 `wl_pointer.set_cursor` 提交的自定义 surface 保持客户端尺寸。双槽配置升级到 v5，保留布局、按键重复和指针速度，并从 v4/v3/v2/旧格式迁移，旧配置的指针尺寸采用 100%；设置可跨 compositor 重启保留，`/ext` 重启 OS 后仍会清空。x86-64 与 AArch64 的 compositor、Settings 客户端均构建通过；本轮未做 QEMU/运行验收。

2026-12-04 Linux 进程内存额度：把原先只在 AArch64 生效的 512 MiB Linux `mmap`+`brk` 账面页数上限统一到 x86-64 与 AArch64，并在两种 ISA 的 `mremap` 原地扩张前执行同一额度检查。限额按已跟踪的 mmap 页和 brk 页求和，固定地址替换时先扣除被替换区间；超限 mmap/mremap 返回 `ENOMEM`，超限 `brk` 保持旧值。额度不代表总 RSS 限制，不计 ELF 初始映像/栈或其他内核对象。x86-64 正式镜像构建及 35 条 Limine 路径校验通过；AArch64 syscall 内核对象编译通过，并将更新对象与工作区现存内核对象及归档重新链接成功；未做 QEMU 运行验收或全量 AArch64 重构建。

2026-12-04 Linux 网络权限补充：Linux 进程对象新增默认零值的网络 capability；App Manager 仅按不可变应用目录的系统授予位签发。AF_INET socket 需要 `network.connect` 或 `network.listen`，IPv4 connect 只接受 `network.connect`，listen/accept 只接受 `network.listen`，bind 需要其中之一，带目的地址的 sendto/sendmsg 需要 `network.connect`；AF_UNIX IPC 不受影响。`execve` 保留同一进程的网络权限。x86-64 与 AArch64 内核自带的 mlibc 网络验收任务显式取得 connect/listen 权限，App Manager 普通应用默认无网络权限。Permission Broker 只允许可信 Settings 批准应用清单中 system-policy 范围的 network.connect/network.listen；App Manager 启动时再次核验声明，撤权会结束该应用的运行实例。权限状态写入 v6 双槽设置日志，按稳定应用 entry ID 保存；恢复时校验文件长度、generation、校验和、重复项、保留位及当前清单声明，未知应用或不再声明的权限不会恢复。授权能跨 compositor 重启保留，`/ext` 是 RAM 文件系统，完整重启 OS 后仍会清空。x86-64、AArch64 的 Wayland compositor 与客户端构建通过；固定 boot catalog 当前没有可用的 Linux 应用网络申请，因此真实用户授权及重启恢复路径仍缺少 QEMU 运行验收。

2026-12-04 硬件支持进展：Ring 3 CherryUSB 主机已加入 USB Printer Class 1.0 基础传输驱动，范围和限制见 [USB 打印状态](usb-printing.md)；x86-64/AArch64 构建链接通过，尚未连接打印机实测。桌面显示仍由 Limine framebuffer 提供，Mesa EGL 的 QEMU 路径为 softpipe 软件渲染；当前没有 DRM/KMS 或 virtio-gpu 协议驱动，GPU 加速尚未实现。

2026-12-05 图形输出基础：Wayland compositor 不再直接映射 framebuffer，而是把格式化后的整帧通过 `OS_LINUX_SYS_DISPLAY_PRESENT` 提交；内核仍逐行复制到 Limine framebuffer。x86-64 与 AArch64 compositor 构建通过，未做运行验收。x86-64 QEMU runner 新增 VirtIO-VGA 固件 framebuffer 尝试模式和独立 `virtio-gpu-pci` 开发设备模式，均尚未进行 guest 验收。新建的 x86-64 Ring 3 VirtIO-GPU 2D 服务源码已编译为 opt-in 镜像，包含现代 PCI capability、控制 virtqueue、DMA-backed 2D resource/transfer/flush；尚未加入 boot catalog，也未连接 Wayland frame-present endpoint。启动日志新增只读 PCI 显示设备盘点。Mesa x86-64 opt-in 构建已生成 Nouveau 与 RadeonSI 用户态驱动及 winsys 静态归档；Intel Iris 因缺少 native `mesa_clc` 和 `vtn_bindgen2` 被显式 gate，驱动归档未打包，缺少 DRM/KMS ABI 不能接入 GPU。当前没有 Intel/AMD/NVIDIA 原生内核驱动或 GPU 加速；参考来源与适配差异见[GPU upstream references](gpu-upstream.md)和[图形支持](graphics.md)。

2026-12-04 桌面数据处理：应用目录的 `actions`/`dataTypes` 现在能驱动一个受限的 `open`/`text/plain` 垂直路径。Welcome 可请求打开系统示例 `/ext/README.TXT`；Desktop Session 核验请求来自受信任 Welcome，读取不超过一页并创建 MemoryObject 快照，再按目录声明查找处理程序。App Manager 再次验证 `open` 与精确 MIME 声明，移除写入/委派权限后只把 `CAP_READ` 交给 Text Viewer；查看器保持 `/lib` 只读 VFS 根，读取后解除映射并撤销句柄。x86-64 与 AArch64 的 Wayland compositor/client 已编译链接，App Manager 内核对象两种目标均编译通过；x86-64 完整镜像流程在 Mesa 用户态依赖构建阶段中止，AArch64 全内核镜像未重建。当前不支持任意文件选择、默认程序选择、通用数据转交或运行时安装；仅完成这一条内置示例路径，尚未进行 QEMU 运行验收。

2026-12-04 系统应用与调度器基础：新增只读 File Manager catalog app，使用独立 `FILE_BROWSE` 策略，在 `/lib` 动态运行库访问之外增加 `/ext` 只读数据路径根，且额外根不能用于 `execve`；界面支持分页浏览最多 256 项/目录，并预览普通文件前 2 KiB。应用与 compositor/client 已通过 x86-64、AArch64 Wayland 构建；尚无 QEMU 运行验收。调度器的全局线程表此前从 64 项按需扩容至 1024 项，用户线程上限曾为 1016；该配置已由 2026-12-05 的 64 项硬上限更新取代。完整系统程序状态见 [`system-apps.md`](system-apps.md)。

2026-12-05 全局线程表上限：将调度器表的最大容量固定为 64 项，初始指针表直接使用完整容量，不再扩容；编译期断言锁定总上限、初始容量与 48 个用户线程槽加 16 个内核预留槽。内核线程、普通用户线程、Linux clone 与 Windows 用户线程共享该表及 reserve 检查；已退出线程由 reaper 在资源回收前移除表项。每 CPU idle context 嵌在 CPU 状态结构中，不占这 64 个调度器表项。x86-64 与 AArch64 调度器对象编译通过；未运行 QEMU 启动或压力验收。

2026-12-04 File Manager 数据卷访问：Linux 进程路径授权新增两个有界只读数据根；仅目录中的 `FILE_BROWSE` 系统应用可同时浏览 `/ext` 与 `/data`，读权限继续只限文件读取，`execve` 仍只使用主 `/lib` 根。`execve` 创建新 Linux 进程状态时会保留这些受限根。File Manager 在 `/data/system` 可用时默认打开 `/data`，并提供 `VOL` 控件切换 `/ext` 与 `/data`；无数据卷时继续打开 `/ext`。x86-64/AArch64 的 App Manager、调度器、Linux syscall 内核目标及 Wayland 系统应用均编译通过；尚无 QEMU 运行验收。

2026-12-04 Settings 存储页面：Desktop Session 增加只读 `GET_STORAGE_STATE` 操作，服务端只允许受信任的 Settings 查询 `/data` 持久卷与 `/ext` RAM 卷总量/可用量；只有 `/data` 的文件系统标识与根卷不同且容量字段有效时才报告为已挂载。Settings 不获得额外 VFS 路径权限，页面可手动刷新并区分未挂载的数据卷。x86-64 与 AArch64 的 Wayland compositor、Settings 客户端及输入法目标构建通过；未做 QEMU 运行验收。

2026-12-04 Settings 系统信息页：Desktop Session 新增仅授权给 Settings 的只读 `GET_DISPLAY_STATE` 操作，返回 compositor 已缓存的 framebuffer 尺寸；初版 Settings 使用 Linux `sysinfo` 读取内核 PMM 提供的 RAM 总量/可用量，并显示目标 ISA。产品版本尚未定义；CPU 型号和固件身份没有安全的统一来源。后续硬件信息 ABI 条目记录了替换 RAM/ISA 获取方式及补充在线 CPU 和 ABI 版本的实现。未做 QEMU 运行验收。

2026-12-04 Linux 系统硬件信息 ABI：新增 `OS_LINUX_SYS_SYSTEM_INFO` v1 固定布局只读查询，返回内核 ABI 版本、目标 ISA、在线 CPU 数和 PMM RAM 总量/可用量，不授予任何硬件对象能力。Linux ABI syscall handler 在 x86-64 与 AArch64 freestanding 对象构建通过；运行时验收待完成。

2026-12-04 Settings 类别目录：Settings UI 增加与 [system-settings.md](system-settings.md) 一致的 47 项类别目录，鼠标与键盘均可浏览、翻页、打开和返回。已有功能类别可继续进入对应控制页；其余类别明确显示为未实现。此目录不代表 47 类系统服务或控制功能已经完成。x86-64/AArch64 Wayland compositor 与 Settings 目标构建通过；未做 QEMU 运行验收。

2026-12-04 壁纸设置：Desktop Session 新增仅授权给 Settings 的壁纸预设查询/修改操作；compositor 以校验和、递增 generation 的双槽记录持久化四种内建渐变预设，并立即重绘桌面。Settings 提供预览与鼠标/左右方向键切换。自定义图像读取和裁剪仍未实现。x86-64/AArch64 compositor、Settings 和输入法目标构建通过；未做 QEMU 运行验收。

2026-12-05 用户壁纸导入：File Manager 可把选中的 `.bmp` 文件通过 `OS_DESKTOP_OP_IMPORT_WALLPAPER_BMP` 交给 Desktop Session；请求仅携带最多 8 MiB 的只读 MemoryObject，不传文件路径。服务仅接受有界、24 位、未压缩 BMP，校验尺寸与像素数量后解码，写入非活动壁纸槽，再更新既有双槽偏好记录；重启时按活动槽恢复图像。桌面以中心裁切覆盖屏幕，不含用户裁切或适配选择。App Manager 为 File Manager 的专用数据 broker 增至 2048 页，服务仍按实际对象页数和 8 MiB 上限验收。未运行构建或运行时验收；PNG/JPEG、缩略图和自定义裁剪待实现。

2026-12-04 通用数据处理入口：File Manager 获得数据交接 broker 和受限 Desktop Session 能力。点击受支持的文本文件后，客户端读取 1..4096 字节到 MemoryObject，并以只读/不可委派权限转交 Desktop Session；服务根据 MIME 类型查找清单中声明 `open` 与该类型的 handler，再由 App Manager 二次验证、剥离写入和委派权限，并只把内容能力传给 Text Viewer。File Manager 仍只有 `/ext` 与 `/data` 只读路径权限，Text Viewer 不获得文件路径。当前客户端 MIME 映射只有 `text/plain`；其他 MIME、默认应用选择和大文件打开仍待实现。App Manager 与 Wayland compositor/Settings x86-64、AArch64 目标构建通过；未做 QEMU 运行验收。

2026-12-04 Dock 设置：Settings 的 TASKBAR 类别现在提供受信任的显示/隐藏控制。Desktop Session 校验 Settings 身份后更新 Dock、刷新最大化窗口工作区尺寸，并把状态写入桌面设置双槽 journal。设置记录升至 v7，保留读取 v6 及更早格式；写入报告失败时会回滚当前会话中的 Dock 状态。隐藏 Dock 后 Meta+Space 仍可打开应用菜单。x86-64 与 AArch64 Wayland compositor、Settings 和输入法目标构建通过；尚未做运行验收。Dock 位置、自动隐藏与固定应用仍未实现。

2026-12-05 VirtIO-GPU 2D 路径增量：x86-64 Wayland session 可选启动 Ring 3 VirtIO-GPU 服务，通过限权私有 endpoint 向 compositor 提供查询和帧呈现 RPC；超时 IPC 会撤销服务侧派生能力，映射/呈现失败会撤销 compositor 帧缓冲能力。GPU 服务通过 manifest 的 `GPU_OUTPUT` 角色发现，不再由内核写死 VirtIO manifest ID 和模块名；该角色当前要求系统中恰有一个 provider，歧义时回退固件 framebuffer。`scripts/run-wayland-qemu.ps1 -VirtioGpu` 可选择加入该服务与 `virtio-gpu-pci`。x86-64 全量镜像构建、AArch64 compositor 目标构建通过；尚未做 QEMU guest 验收。此路径只提交 CPU 绘制的 2D 帧，不提供 Intel/NVIDIA 原生驱动或 3D 加速。

2026-12-05 GPU 上游核对：Intel i915/Xe、ROCm AMDGPU 和 NVIDIA open-gpu-kernel-modules 已列入 [GPU upstream references](gpu-upstream.md)。它们都是 Linux 驱动栈/回移源码，当前 OS 未实现相应 Linux DRM/KMS 与内存 ABI，不能直接作为本机驱动加载。该记录中的 Intel `8086:A7A8` 主机枚举信息已由 12-06 的复查纠正：当前 Windows `Win32_VideoController` 只列出 NVIDIA RTX 4060 Laptop PCI `10DE:28A0`，Intel/AMD 显卡不在当前枚举中。当前仍无 Intel/AMD/NVIDIA 原生绑定或硬件加速。

2026-12-05 PCI 设备信息 ABI 1.34：`SYS_DEVICE_INFO` 尾部增加 PCI 子系统厂商/设备 ID，并在 x86-64 与 AArch64 的设备 capability 中缓存和重验这些值；同设备/厂商 ID 但板卡子系统 ID 改变的热插拔替换不再继承旧 capability。通过 `KERNEL_ABI_FEATURE_PCI_DEVICE_SUBSYSTEM_IDS` 声明该字段；保留原 185 字节前缀，旧容量查询仍收到对应长度的新旧兼容前缀。BAR 仍由内核预先探测并由 capability 限权，驱动只读取身份元数据，不因此获得新的 MMIO 或 DMA 权限。运行验收尚待完成。

2026-12-05 PCI 驱动清单板卡匹配：新增 `pci_match_subsystem` 资源，要求精确 vendor/device/subsystem vendor/device 四元组，并且只接受唯一的 PCI type-0 函数。x86-64 在授予 capability 时重新解析并校验四元组；AArch64 在清单解析时缓存设备身份/BAR 快照，并在真正创建设备 capability 后重新读取身份和全部 BAR，再交付 IRQ/MMIO 子资源，避免设备在启动间隙被替换后继承旧 manifest。该选择器只增加设备选择精度，不增加 MMIO/DMA 权限；x86-64/AArch64 相关对象编译通过，尚未做 QEMU 或实体硬件运行验收。

2026-12-05 应用开发者侧载：Settings 增加固定路径 `/data/system/sideload.osbin` 的本机 ISA 预编译 ELF 安装、列表、启动和卸载操作；App Manager 在 Settings 确认后校验 capsule 与 ELF、重算 SHA-256、stage 后原子改名，并在恢复/启动时重新验证。它没有签名发布者认证，也不是通用 `.osapp.zip` 安装器。App Manager 与 Settings x86-64/AArch64 对象编译通过；完整 x86-64 镜像构建通过，尚未做运行时验收。开发者需从外部预置 capsule。

2026-12-05 AArch64 NVMe 数据卷：新增 Ring 3 NVMe block 服务与只匹配唯一受信 GPT GUID 的 `/data` ext4 挂载；只使用已存在且有效的分区，不格式化磁盘，未满足 NVMe、FLUSH、GPT 或 ext4 条件时不挂载 `/data`。新增 AArch64 QEMU 持久卷 profile 和 GPT 镜像生成器；只有数据镜像路径不存在时才创建带 128 MiB ext4 分区的 GPT 镜像，已存在的镜像会原样复用。内核对象、NVMe 服务 ELF 与启动 manifest 有构建证据；此轮未运行构建，也没有 QEMU NVMe 或实体硬件写入/flush/重启读回验收。

2026-12-05 VirtIO-GPU 故障隔离：控制 virtqueue 在通知、DMA 同步或完成项异常后永久进入故障态，服务停止复用描述符并关闭后续呈现。关停必须确认设备复位和内核 Bus Master 禁用成功后才能释放 DMA pool 与 MMIO；任一条件失败时保留映射并仅返回呈现错误。VirtIO-GPU Ring 3 服务构建通过；未做 QEMU 运行验收。

2026-12-05 GPU 输出 ABI v1：新增 vendor-neutral compositor/driver endpoint contract，协商 ABI 版本、尺寸、XRGB8888 格式与最大帧字节数；present 请求携带只读帧 MemoryObject 和序号。Wayland compositor 只持有输出 endpoint 与内存 broker，不接触 PCI/MMIO/DMA capability；VirtIO 传输仍封装在独立 Ring 3 driver。x86-64 VirtIO 驱动、x86-64/AArch64 compositor 全量构建通过；未做 QEMU/硬件运行验收，Intel/AMD/NVIDIA 原生驱动尚未实现该协议。

2026-12-05 GPU 输出 ABI v2 与 provider 枚举：保留 v1 wire contract，新增有界的输出/模式枚举、generation 校验和 SET_MODE 请求；驱动管理器按 manifest/resource 顺序最多枚举四个 GPU-output provider，x86-64 Wayland 启动时为每个 provider 单独安装 endpoint 与帧内存 broker，compositor 优先协商 v2 并回退 v1，逐 provider 查找与固件 framebuffer 尺寸匹配的可呈现输出；V2 在拓扑变化时会有限次重新枚举，优先选择 primary 输出。当前 VirtIO provider 只报告一个连接的 scanout 和当前模式，SET_MODE 仅对当前模式幂等成功；不实现真实模式切换、热插拔或多显示器合成。该扩展是 Intel/NVIDIA/AMD 后续接入的接口基础，不代表已经有原生驱动。x86-64、AArch64 全量镜像和 Wayland compositor 构建通过，opt-in VirtIO-GPU driver 构建通过；未做 QEMU 或实体 GPU 运行验收。
2026-12-05 驱动固件 capability：新增 `firmware_blob` manifest 资源，驱动只能收到显式声明的单个只读 MemoryObject；内核按固定模块标签查找固件，校验 ID、准确字节数和 SHA-256，并为每次启动复制到新页，避免驱动直接读取其他启动模块。为适配 GPU GSP 镜像，将单个 MemoryObject 与 firmware blob 上限扩到 64 MiB；系统 MemoryObject 总预算仍是 128 MiB，firmware runner 仍受 32768 页聚合布局估算限制。该 contiguous allocation 可能受物理内存碎片影响而失败。x86-64/AArch64 启动管理器在固件验证/ID 缓存查找前拒绝多个已接纳 manifest 复用同一 firmware ID，避免按 ID 的缓存把另一驱动的同大小 blob 当作目标固件；GPU packagers 分别保留 i915 `0x49xxxxxx`、NVIDIA `0x4exxxxxx` ID 空间，x86 构建也验证 base Limine 配置和两个 staged bundle 的全局唯一性。清单生成器和管理器均接入此资源，并缓存已验证的只读启动模块以避免多个 manifest 重复计算哈希。未进行固件加载运行或实体 GPU 测试；该机制提供受限交付和内容一致性检查，不等于 Secure Boot，也不表示 Intel/NVIDIA 原生驱动已经接入。

2026-12-05 Linux 驱动固件请求：每个 `.ko` runner 可通过打包参数把最多 16 个精确 Linux firmware 名称绑定到 manifest 只读 capability，合计 payload 上限扩到 64 MiB。runner 验证每个 capability 的页数后只读映射；`request_firmware`、`firmware_request_nowarn`、`request_firmware_direct`、`devm_request_firmware` 与 `release_firmware` 在 guest hostcall 中按精确名称分派，并将固件复制到驱动独有、按配置扩展的有界 guest heap；未知固件名返回 `-ENOENT`，guest 只收取私有、只读 direct-map alias。大 guest heap 使用显式授权的 Memory Broker capability 映射到 runner 外部存储，不增加 runner ELF 静态映像尺寸；`devm_request_firmware` 的未释放分配在有序卸载后清理。异步 request、文件系统回退和未实现 API 不会导出，继续失败关闭。这里映射的是人工配置名称与 capability 槽位，尚未自动从 Intel/NVIDIA 源码派生配置；未用真实 `.ko` 或硬件验证，也不代表 GPU 驱动可运行。

2026-12-05 Intel/NVIDIA PCI 探针增量：复用只读 `driver_pci_find_capability()` 与 `driver_pci_find_extended_capability()`，在已匹配的 GPU 函数上记录 PM、MSI、PCIe、MSI-X、AER 和 Resizable BAR capability 的存在与配置空间偏移；再只读 PM/MSI/MSI-X control、MSI-X table/PBA BIR/offset、PCIe link maximum/current speed/width。两个探针 manifest 仍只授 `CAP_READ`，没有 PCI 写、MMIO、IRQ 或 DMA。启用 `OS_GPU_PCI_PROBES=1` 的 x86-64 镜像构建成功并包含两个探针；Limine 验证 39 个启动路径。此增量验证只读 PCI 配置空间路径，不是 GPU 寄存器探测、显示驱动或加速支持；尚无实体硬件启动日志。

2026-12-05 Linux PCI registration 基础：保留精确 `vmlinux`/BTF digest 绑定的布局校验，新增 `__pci_register_driver`/`pci_unregister_driver` shim。runner 只匹配 manifest 授权的单台 PCI 设备，合成 guest-only `pci_dev`、`pci_bus` 与 BAR resources，并且只暴露完整落在该驱动 MMIO capability 内的 memory BAR；有界扫描 `pci_device_id` 表后，在私有 64 KiB stack、固定 fuel budget 中同步调用 verified `probe/remove`。DMA 入口只接受该 synthetic `pci_dev` 或其内嵌 `device` 指针，并归一到同一已授权设备。无精确 PCI layout 的 profile 无法导入注册 shim。x86-64 default profile 与启用 MMIO/DMA/firmware 的 shim 配置、DBT 源文件通过 clang 语法检查；未使用真实目标 BTF、真实 `.ko`、QEMU 或实体 GPU 验收。内嵌 `struct device` 仍未初始化完整 Linux device-core 状态，Linux API/IRQ/DMA/firmware 仍不完整，因此这只是驱动加载基础，Intel/NVIDIA/AMD 原生驱动尚不可用。

2026-12-05 Linux BTF PCI 布局提取：新增 `scripts/linux_btf_pci_layout.py`，可读取 x86-64 ELF `vmlinux` 的 `.BTF` section 或原始 BTF，解析基础/扩展 BTF kinds、修饰符、成员、指针和数组，核验 PCI 注册路径所需的目标结构、字段类型与大小，并输出 profile generator 接受的 digest-bound JSON。解析拒绝非 x86-64 ELF、非 little-endian、冲突 struct 定义、bitfield 关键字段、非法资源数组和不完整 BTF。修正 `pci_dev.devfn` 为上游实际的 32-bit `unsigned int`，同步更新 schema/合成器。Python AST/CLI 帮助和启用 MMIO/DMA/firmware 的 x86-64 shim 编译检查通过；当前没有目标 `vmlinux` BTF 供真实布局提取/交叉核验，也没有真实 `.ko` 或 GPU 运行验收。

2026-12-05 VirtIO-GPU EDID 与分辨率切换：Ring 3 2D provider 在设备提供时协商 EDID，校验头、块数、每个 128 字节块校验和及 CTA 数据边界；有界解析渐进式 base/CTA 分辨率，并拒绝超出 DMA 帧预算的模式。`SET_MODE` 为新尺寸创建独立 host resource、复用驱动私有的大帧 DMA backing、清屏并上传，在 fenced `SET_SCANOUT` 完成后才更新活动模式和 output generation，再释放旧 resource；所有 control queue 请求现在使用唯一 fence ID 并核对响应回显，模糊完成会关闭 provider 并走设备复位/Bus Master 关闭路径。EDID 不可用或无效时只暴露当前分辨率；刷新率仍未知，compositor 和 Settings 尚未连接分辨率选择，且无多显示器、热插拔、QEMU guest 或实体设备运行验收。此能力属于 VirtIO 2D 输出，不是 Intel/AMD/NVIDIA 原生驱动或 3D 加速。

2026-12-06 Intel i915 FORCEWAKE 权限收紧：撤销 A7A8 Ring 3 服务对 BAR0 页 10 的可写映射，新增 ABI 1.36 `SYS_I915_FORCEWAKE_UPDATE`，内核只接受已绑定 `8086:A7A8` 显示设备 BAR0+`0xA278` 上的 bit 0 或 bit 15 掩码写。释放失败时服务保留 ACK/status 映射及 PCI 解码状态，并在收到后续状态或停止请求时重试清理。服务和 manifest 构建通过，x86-64 内核源码编译与链接通过；完整镜像构建随后在 Mesa 配置阶段因主机 Python 缺少 PyYAML 中断。没有实体 Intel GPU 运行验收；此改动只收紧并加固 forcewake 状态探针，不提供 GPU 加速、显示或命令提交。

2026-12-06 framebuffer 映射撤销与写入静默：generation 绑定的 quiesce 关闭已登记 writer 和新用户映射；task-context complete 使用反向映射表撤销 Linux `DISPLAY_MAP`、native MemoryObject 和 addrspace 映射，并等待 VMM TLB shootdown。部分撤销失败保持关闭；只有登记映射和计数归零后才可 resume。x86-64 与 AArch64 全量内核源码编译、链接通过；未做 QEMU 或实体 GPU 验收。内核绕过写入口直接访问 raw `surface.pixels` 仍不受管理，Limine handoff 也未证明 scanout 所有权，因此该切片只是 GPU 执行前置安全原语，不构成 Intel GPU 支持。

2026-12-06 MemoryObject 单调写封存：新增 ABI 1.38 `SYS_MEMOBJ_SEAL_WRITES` 与 feature bit，在 `memobj_lock` 下仅允许 broker-backed、非 external 对象在调用组拥有活动 DMA lease 且 `writable_mappings == 0` 时封存。封存位不可清除；后续任何 capability 的 writable CPU mapping 和 device-write DMA mapping 都失败，read-only CPU alias、`DMA_DEVICE_READ` lease 与显式 unmap 不受影响。NVIDIA GSP staging 的五个 payload 与 Radix3 表在去除可写 alias 后先封存，再做最终 DMA sync，避免别的 capability 在 sync 与 seal 之间写入。x86-64/AArch64 各 12 个受影响内核对象编译通过，620.85.02 v12 service 编译、链接和转换通过；完整 x86 镜像构建因耗时被中止，未运行测试套件、QEMU 或 GPU。

2026-12-06 GPU 固件启动准备：Intel `SYS_I915_GUC_PLAN` 现在从内核 DMA 台账验证同一设备上的完整 sealed `DMA_DEVICE_READ` lease，并返回实际 IOMMU IOVA；GT 所有权、GGTT 保留区和硬件 PTE 写入器仍阻止 GuC 上传。AMD Navi 31 PSP 规划器在观察到 SOS 已启动时跳过 bootloader-ready 等待，并把 mailbox 报告的 SOS 版本与已校验 firmware descriptor 比较；不发送 PSP 命令。NVIDIA ABI 1.43 `SYS_DEVICE_NVIDIA_WPR_HW_STATE` 仅对精确 AD107 设备读取 FB 容量、display fuse 和 VGA workspace 寄存器；内核检查 sealed read-only DMA lease、BAR0/MSI-X 范围和 Bus Master，最多设置 MSE，并按 AD107 上游 HAL 报告无 MMU-lock 区间。NVIDIA 服务将这些内核观测绑定到后续 WPR 快照；完整 RM/启动策略 provider 仍不可用。若将来 provider 给出完整快照，服务才会创建封写且仅 device-read 的 WPR metadata DMA 页。Intel、AMD、NVIDIA 服务和受影响内核对象有编译证据；未做测试套件、QEMU、实体 GPU 或固件启动验收，当前仍无原生厂商 GPU 渲染支持。

2026-12-24 AArch64 桌面构建链恢复：本地用 Ubuntu `libgcc-14-dev-arm64-cross` 与 `linux-libc-dev-arm64-cross` 包补齐 libgcc/UAPI，构建 AArch64 clang wrapper、当前 mlibc shared、libffi、Wayland 静态库及 `os-wayland-framebuffer-demo.elf`/`os-wayland-welcome.elf`/`os-wayland-input-method.elf`（均 ELF64 EM_AARCH64）。以换入当前 mlibc 的测试基线和当前内核执行 `run-aarch64-wayland-qemu.ps1 -WelcomeResizeOnly` 两次通过 persistent compositor、Welcome 独立客户端、SHM buffer 回收与 M11。完整 `-RequireInput` 最初在 `Wayland wl_touch protocol smoke failed: events=6 frames=6 cancels=1 overflow=0 errno=11` 失败；根因是 smoke 以屏幕中心作为 launcher 外侧点击点，而 AArch64 1024x768 的 launcher geometry 为 x=8 y=384 520x332，屏幕中心 (512,384) 位于 launcher header 内。`run_touch_protocol_smoke` 现在基于 `dock_launcher_geometry` 选择 launcher 上方/下方 8 像素的外侧点并拒绝 row/header 点；两次干净 AArch64 `-RequireInput` 运行通过 `Wayland compositor/client PASS`、Dock launcher/workspace、window-menu、UART keyboard 与 `M11-OK`，无 `wl_touch` 失败或 panic。同一构建的 `-AppLaunchOnly` 仍失败于跨客户端剪贴板（ProviderInputInjected=True、ClipboardCrossClient=False、SettingsWorkspaceInjected=False），因此 AArch64 AppLaunch/Settings/clipboard 完整流程仍未通过。依赖包、mlibc/Wayland 构建树、freestanding 头补丁和 MSYS AArch64 builtins 覆盖均为本地未跟踪 staging；AArch64 Mesa、静态 mlibc 和完整构建入口未在此轮重建，仍无 AArch64 Win32 人格。

2026-12-29 VirtIO-input 指针后端（可选）：新增 Ring 3 manifest 服务 `kernel/user/virtio_input.c` 与共享映射头 `virtio_input_mouse.h`，驱动 QEMU 的现代非过渡 `virtio-mouse-pci`（PCI `1AF4:1052`，class `0x090200`）事件队列，把 `REL_X/REL_Y`、`REL_WHEEL`、`REL_HWHEEL` 和 `BTN_LEFT/RIGHT/MIDDLE/SIDE/EXTRA` 按 `SYN_REPORT` 聚合为 OS 输入事件并经 `SYS_INPUT_INJECT` 注入；单报告最多 32 个事件，运动按 4096、滚轮按 16 拆分，Y 轴和滚轮符号直接沿用 OS ABI。内核 `CAP_INPUT` 策略在既有 EHCI 之外新增这一精确 PCI 身份，x86-64/AArch64 的 manifest 校验、Device capability 安装和每次注入都复核该身份；不授予通用第三方驱动。服务要求 `VIRTIO_F_VERSION_1` 与 `VIRTIO_F_ACCESS_PLATFORM`，禁用 INTx、不使用 MSI-X/IRQ/status queue，轮询 64 项事件队列；异常队列或报告触发设备复位并注入 `STATE_RESET`，关停必须确认状态复位与 Bus Master 关闭后才释放 DMA/MMIO，否则保留映射并停止重试。新增 `scripts/build-virtio-input-driver.ps1`（x86-64/AArch64）、`-VirtioInput` x86-64 构建与 Wayland QEMU runner 选项、`OS_AARCH64_VIRTIO_INPUT=1` AArch64 构建入口和两份 manifest；runner 从 rp6 附加 `virtio-mouse-pci,iommu_platform=on,vectors=0`，以驱动 `pointer ready/motion/button/wheel` 标记和 compositor 的 `Wayland pointer axis wheel/value120/frame PASS` 作为验收。host 映射/队列测试、两架构驱动构建及修改后的内核对象编译通过；x86-64 `-VirtioInput` QEMU 运行已通过（driver ready/motion/button/wheel + `Wayland pointer axis wheel/value120/frame PASS`，日志见 `build/qemu-x86-wayland-virtio-input-virtioinput.log`）。AArch64 侧已增加 `run-aarch64-wayland-qemu.ps1 -VirtioInput`、`user:os-wayland-virtio-input-smoke` 标签及仅用于 pointer-smoke 的 `--virtio-input-smoke` 轮询标志；修改后的 `main_aarch64.c` 与 AArch64 Wayland demo 对象编译通过，但 AArch64 QEMU 运行时和完整镜像尚未验证。QEMU 的 virtio-input 鼠标 HID 不产生 `REL_HWHEEL`，该映射仅 host 测试；tablet/键盘、status queue、中断、热拔插、多设备和实体硬件未实现。详见 [VirtIO-input pointer backend](virtio-input-pointer.md)。
