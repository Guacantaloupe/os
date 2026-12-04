# UCPD.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\ucpd.sys（231 KB，"User Choice Protection Driver"）
导入：ntoskrnl / **HAL** / **FLTMGR** / **cng** / **ci** / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **User Choice Protection Driver** |
| 导入 | 6 DLL：ntoskrnl + **HAL** + **FLTMGR** + **cng** + **ci** + **WDFLDR** |
| 串表 | **一长串具体可执行文件名 + 公司名**，含 **`SHA256`**、**`default-set-mode`** |

## 2. 它是**文件关联默认值保护**驱动

**`UCPD` = User Choice Protection Driver。**

**它保护的是 Windows 的"用户选择"注册表键** ——
**即"默认浏览器 / 默认图片查看器 / 默认压缩软件"等默认应用的记录。**

**为什么需要**：
**大量软件（尤其部分国产软件）会以"守护进程"的形式
反复改写默认应用设置，把用户劫持到自己的产品。**

**微软在 Windows 10/11 引入 `UCPD` 来阻止这类行为。**

**所以 `ucpd.sys` 是一个 minifilter（导 `FLTMGR`），
拦截对"用户选择"键的写入。**

## 3. 串表里是一份**具体的"守卫名单"**

**这份名单是本项目最"指名道姓"的串表**：

| 类别 | 内容 |
|---|---|
| **厂商目录** | `\kingsoft\`（金山）、`\2345Soft\`（2345）、`\LuDaShi\`（鲁大师）、`\ComputerZ`、`\opera\`、`\QQBrowser\` |
| **可执行文件** | `kwsprotect64.exe`（金山毒霸防护）、`kxescore.exe`（金山）、`360Tray.exe`（360 托盘）、`ksyshelper64.exe`（金山）、`2345SFGuard64.exe`（2345 守卫）、`QQBrowser.exe`、`QBDefaultBrowser.exe`、`ComputerZ12_helper_x64.exe`、`opera.exe`、`installer.exe` |
| **公司名（签名者）** | `Beijing Kingsoft Security software Co.,Ltd`、`Beijing Qihu Technology Co., Ltd.`（奇虎 360）、`Shanghai 2345 Mobile Technology Co., Ltd.`、`Chengdu Qilu Technology Co. Ltd.`、`Tencent Technology (Shenzhen) Company Limited`、`Opera Norway AS` |
| **允许的内容** | `explorer.exe`、`msedge.exe` |

**注意最后一行**：`explorer.exe` 与 `msedge.exe` **是"允许修改"的一方** ——
**Windows 自己的外壳与 Edge 可以改默认值。**

**所以这不是"阻止所有修改"，而是"只允许特定签名者"。**

## 4. **为什么按"公司名"而不是"文件名"** —— 这是关键设计

**文件名可以改** —— **恶意程序把自己重命名成 `notepad.exe` 就能绕过名单。**

**而"签名者公司名"不能伪造** ——
**因为 `ci.dll`（代码完整性）可以验证签名链。**

**所以 `ucpd` 导入 `ci`**：
- **`ZwGetCachedSigningLevel`** —— 取进程的签名级别；
- **`NtCompareSigningLevels`** —— 比较签名级别。

**并用 `cng` 做 `SHA256` 哈希** ——
**校验名称或签名的完整性。**

**这是"用代码完整性做策略"的范例** ——
**本项目里 `ci` 出现在 `ksecdd`/`applessd` 等驱动的语境中，
但本驱动是**第一次把 `ci` 用于"决定谁有权改系统设置"**。

## 5. `default-set-mode` 与 `installer.exe`

**`installer.exe`** —— **安装程序**。

**`default-set-mode`** —— **可能是允许安装程序设置默认值的模式。**

**含义**：**安装程序应该被允许设置默认应用**（这是合理的 —— 你刚装了它）。
**但"守护进程反复改"不应该。**

**所以 `ucpd` 区分**：
- **一次性设置**（安装时）→ **允许**；
- **反复改写**（守护进程）→ **阻止**。

**这个区分只能靠"进程身份 + 行为模式"实现** ——
**而名单就是"已知会反复改写的进程"的枚举。**

## 6. 判断

**用户选择保护驱动（ucpd）**：

1. 作为 **minifilter**，拦截对"用户选择"注册表键的写；
2. 用 **`ci`** 验证写入进程的**签名级别**；
3. 按**公司名/签名者**与**已知文件名**判定是否允许；
4. 允许 `explorer.exe`/`msedge.exe`（Windows 自身）；
5. 用 **`cng`** 做 `SHA256` 哈希；
6. 支持 `default-set-mode`（安装程序的一次性设置）。

## 7. 一个"操作系统的边界在哪里"的问题

**这个驱动把微软放在了一个微妙的位置**：

**它阻止的软件（360、金山、2345、腾讯）都是合法公司**，
**它们的行为（保护自己的默认设置）在商业上可以理解**，
**但用户体验上被称为"劫持"。**

**所以 `UCPD` 不是"反恶意软件"** ——
**它拦的不是病毒，而是**合法软件的不受欢迎行为**。**

**这在本项目里是唯一的**：
**其他安全驱动（`mpsdrv`/`WdNisDrv`）拦的是攻击；
`UCPD` 拦的是"合法的、但不该做的"。**

**这也解释了为什么它用"公司名"**：
**因为被拦的对象是**有签名的公司**，不是无签名的恶意代码。**

**这是"代码签名不能表达意图"的例子** ——
**签名证明"这是谁做的"，不能证明"这样做是对的"。**

## 8. 一个可能引起争议的设计

**名单是硬编码的** ——
**这意味着**：
- **名单更新需要更新驱动**（或至少更新配置）；
- **名单里的公司被"特别对待"**；
- **名单外的软件不受限**。

**微软大概通过 Windows Update 更新这个名单。**

**而这正是本项目反复见到的"硬编码例外"模式的最敏感案例**：
**`mpsdrv` 硬编码 `filecoauth`/`sihost`（为了自家功能），
`WdNisDrv` 硬编码进程名（为了检测），
而 `ucpd` 硬编码**竞争对手的产品名**。**

**技术上是同一手法，语境完全不同。**

## 9. 已知缺口

- 拦截的具体注册表键
- 签名验证的实现
- 名单的更新机制
- `default-set-mode` 的语义
- 与 `ci` 的接口细节

## 10. 重写状态

已落地 src/ucpd/ucpd.c：**注册表写拦截** + **签名者判定（ci）** + **已知名单** +
**安装模式** + SHA256；编译检查通过，0 警告。