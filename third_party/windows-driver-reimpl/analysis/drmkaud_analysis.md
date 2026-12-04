# drmkaud.sys 逆向分析记录（符号 + 反汇编，最小驱动样本）

目标文件：`C:\Windows\system32\drivers\drmkaud.sys`（60 KB 中大部分是版本资源与导入桩，"Microsoft Trusted Audio Drivers" 10.0.26100.9818）
**公开 PDB 无公有符号**（只有 5 行头），但导入表只有 2 个函数、`.text` 只有 **198 字节**，可以完全逐指令读完。

## 一、规模

| 节 | 大小 |
|---|---|
| .text | **0xC6 (198) 字节** |
| .rdata | 0x3FC |
| .data | 0xC0 |
| INIT | 0xD0 |
| .idata | 0x242 |

`.text` 里真正有指令的只有 6 段，其余全是 `int3` 填充。

## 二、导入表（全部 2 项）

```
ks.sys   : KsInitializeDriver
drmk.sys : DrmGetFilterDescriptor
```

## 三、全部逻辑（逐指令）

### DriverEntry = INIT 0x6010

```c
NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    __security_init_cookie();                    // 0x6020 → 0x6044
    return DrvInit(DriverObject, RegistryPath);  // 0x602b → 0x6078
}
```

### DrvInit = INIT 0x6078

```c
NTSTATUS DrvInit(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    PVOID descriptor = NULL;
    DrmGetFilterDescriptor(&descriptor);         // 0x6093  call [iat 0x5000]
    g_DrmFilterDescriptor = descriptor;          // 0x60ae  store → .data 0x3020
    return KsInitializeDriver(DriverObject,       // 0x60b8  call [iat 0x5010]
                              RegistryPath,
                              &g_FilterTemplate); // r8 = .rdata 0x2000
}
```

**整个驱动就是这三步**：拿到 DRMK 提供的过滤器描述符 → 存到全局 → 用 `.rdata 0x2000` 的
`KSFILTER_DESCRIPTOR` 模板调用 `KsInitializeDriver`。

### .text 里的其余 5 段

| 地址 | 内容 | 说明 |
|---|---|---|
| 0x1010 | `mov ecx,2; int 0x29` | **`__fastfail(2)`**（栈 cookie 校验失败路径） |
| 0x1030 | `ret 0` | 空桩 |
| 0x1050 | `cmp rcx,[0x3000]; rol/ror; jne/jmp 0x1010` | **`__security_check_cookie`** |
| 0x1090 | `jmp *%rax` | 间接调用蹦床（CFG 前后兼容形态） |
| 0x10c0 | `jmp *[0x5178]` | IAT 蹦床 |

## 四、结论

`drmkaud.sys` 是**纯胶合驱动**：把 DRMK（DirectMusic 内核组件）的过滤器描述符转交给 KS 框架，
自身零业务逻辑、零设备、零 IOCTL、零 WPP/ETW。所有音频语义都在 `drmk.sys` 里。

它是本项目"体积 ≈ 复杂度"假设的下界验证点：**60 KB 的 PE 文件里只有 198 字节代码**，
其余是版本资源、导入表和填充。

## 五、已知缺口

- `.rdata 0x2000` 的 `KSFILTER_DESCRIPTOR` 模板内容（Pins/Nodes/Categories 指针）未逐字段展开
- `.data 0x3020` 全局的后续使用（是否被 `drmk.sys` 回调）未追踪
- 无 PDB 公有符号，故函数名均为本项目自拟

## 六、重写状态

已落地 `src/drmkaud/drmkaud.c`（~90 行）：`DrmGetFilterDescriptor` + `KsInitializeDriver` 两步，
过滤器模板与全局指针按观测偏移镜像；编译检查通过，0 警告。
