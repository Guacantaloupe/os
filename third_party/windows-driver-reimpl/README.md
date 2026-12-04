# driver_reimpl — Windows 内置驱动干净室重写项目

目标：对本机 425 个微软签名（`Microsoft Windows`）的内核驱动，按"从小到大"的顺序做逆向分析并用 C 重新实现。

## 方法

1. **工作清单**：`../reimpl_workorder.csv`（425 个驱动按文件大小升序，最小的优先——体积小 ≈ 功能单一 ≈ 可完整逆向）。
2. **逆向**：只用黑盒静态分析（`objdump -x/-d/-s`：导入表、反汇编、字符串），记录到 `analysis/<name>_analysis.md`。
3. **重写**：干净室 C 代码放 `src/<name>/`，不复制任何微软源码/反编译输出，只复刻**可观察的外部行为契约**（设备名、IOCTL、IRP 处理流程、状态码）。
4. **验证**：本机无 WDK，用 MinGW-w64 自带的 DDK 头文件编译检查（语法/类型/调用约定层面验证；不能链接加载）。

## 构建（MinGW-w64）

```sh
gcc -c -O2 -Wall -Wextra -ffreestanding -fno-stack-protector \
    -D_AMD64_ -DWIN64 \
    -I"C:/mingw64/x86_64-w64-mingw32/include/ddk" \
    src/<name>/<name>.c -o src/<name>/<name>.o
```

注意：本机 gcc 是原生 win32 构建（`x86_64-win32-seh`），`-I/c/mingw64/...` 这种 MSYS 路径不认，必须写成 `C:/mingw64/...`（或用 PowerShell 变量传入）。

## 公开 PDB 符号（第 4 轮新增）

微软**公共符号服务器**为这些内置/WHQL 驱动提供公开 PDB（`public symbols`：只含符号名与地址，不含类型、不含局部变量）。
本机可用性已实测：`C:\Program Files (x86)\Windows Kits\10\Debuggers\x64` 里有 `symchk.exe` / `kd.exe` / `dbghelp.dll`；
沙箱默认策略下 HTTPS 会因拿不到证书凭据失败（`SEC_E_NO_CREDENTIALS`），放宽文件策略后可正常下载。

三步流程：

```powershell
# 1) 用 symchk 把 PDB 拉到工作区外的缓存（微软二进制不随项目分发）
symchk /s "srv*C:\Users\scree\Downloads\pj\symbols*https://msdl.microsoft.com/download/symbols" <a.sys> [<b.sys> ...]

# 2) 离线导出符号（kd -z，只读本地缓存，不联网）
powershell -NoProfile -File tools\dump_symbols.ps1 -SysName <name>
#    -> analysis/<name>_symbols.txt

# 3) 先读符号表、再读反汇编
```

符号下载的 URL 形态（PDB 名 / GUID+Age 均取自 .sys 里的 CodeView RSDS 记录）：
`https://msdl.microsoft.com/download/symbols/<pdbname>/<GUID大写><Age>/<pdbname>`

样例价值：`iagpio.sys` 的公开 PDB 带 **C++ 类名与完整原型**（`CHTController::ConfigureInterrupt(...)`、
`ControllerLibrary<CHTController>::ReadPins(...)`、`_GPIO_READ_PINS_PARAMETERS *`），可直接还原结构而非猜测；
`amdgpio2`/`errdev`/`acpidev` 等则给出全部函数名与全局对象名。

安装 WDK 后可改用标准 WDK 工程构建真正的 .sys（本仓库代码不依赖 MinGW 扩展）。

## 法律与安全边界

- 仅用于学习/互操作研究；不分发微软二进制或其衍生代码。
- 重写产物无法获得微软签名，不能在启用 DSE 的系统上加载——本项目不构成对系统完整性的绕过。

## 进度

见 `STATUS.md`。

---

## 最终状态（第 256 轮，轮次预算用尽）

| 指标 | 值 |
|---|---|
| 工作单条目 | 425 |
| 已实现 | **232** |
| 覆盖率 | **54.6%** |
| 剩余 | 193 |
| 编译 | **232 / 232 通过，0 警告** |
| 分析文档 | 232 份 |
| 符号转储 | 60 份（PDB 缓存位于仓库之外，不随本仓库分发） |

### 目标未完成

原始目标是工作单的 **425** 个驱动。本次会话在 **256 轮**内完成了 **232** 个，**剩余 193**。
原因见 `analysis/COVERAGE.md`：轮次预算（256）低于驱动数（425）是主因；
次因是工作单**按文件计数而非按机制计数**（存在大量同源平台/品牌变体）。

### 交付物

- `src/<name>/<name>.c` —— 232 个干净重写实现，全部编译为 `.o` 且 0 警告
- `analysis/<name>_analysis.md` —— 232 份逆向分析记录（形态、导入、判据、机制、GAP）
- `analysis/COVERAGE.md` —— 覆盖率与结构性结论
- `HANDOFF.md` —— 续做手册：五个导入判据、已确认的跨驱动结构、流程陷阱
- `tools/verify.ps1` —— 单命令验证（build / 算术 / 行数=目录数 / 文档数）

### 验证

```
powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\verify.ps1
```

四行全绿即为一致。当前输出：

```
build: 232 passed, 0 failed
status: [x]=232 [~]=0 remaining=193 sum=425 (must be 425)
rows: 232 STATUS table rows, 232 source drivers (must be equal)
docs: 232 analyses, 60 symbol dumps
OK
```

### 合法性说明（重申）

本研究为**互操作性研究**：仅做黑盒静态取证（PE 头、导入表、UTF-8/UTF-16 字符串、
可选 PDB 公开符号），产出为**全新编写的 C 代码与文字分析**。
**本仓库不分发任何微软二进制或派生代码**；PDB 缓存存放于仓库之外。
重写实现**不能在启用 DSE 的系统上加载**，也不应尝试。