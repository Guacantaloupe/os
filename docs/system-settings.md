# 系统设置需求目录

系统设置是操作系统提供的统一入口。页面可以显示设备状态和选择偏好；涉及硬件、驱动、网络或账户权限的改动必须交给对应的操作系统服务执行，并由系统的权限策略检查。普通应用不能借设置页面获得额外权限。

本文逐项记录需求和当前代码覆盖情况。清单中的类别目前没有任何一项完整实现；“部分”表示 Settings 已提供有限的可操作功能。系统中存在相关驱动或协议，不代表已有可供用户操作的设置页面。

## 显示与桌面

| 设置项 | 当前状态 | 后续工作 |
| --- | --- | --- |
| 显示设置 | 部分（单输出模式页已接入，尚无运行时验收） | Settings 可列出 GPU Output ABI v2 提供的模式并请求应用；多显示器排列、缩放和持久化未实现 |
| 多显示器管理 | 未实现 | 枚举输出、排列位置、主显示器和热插拔 |
| 分辨率与刷新率 | 部分（ABI v2 modeset 流程已接入，尚无运行时验收） | 仅支持提供 ABI v2 MODESET 的当前输出；未知刷新率会标为未知，切换失败保留原桌面，尚无多显示器和持久化 |
| 字体 | 未实现 | 字体安装、选择和渲染偏好 |
| 主题 | 部分（Fluent 2 窗口主题已接入） | Settings 可选择 Fluent 2、Windows 11、10 或 7 窗口装饰，并切换窗口明暗；统一控件、第三方应用主题传播和完整 Fluent 2 控件库未实现 |
| 壁纸 | 部分（BMP 导入、持久保存和桌面渲染已接入；尚无运行验收） | File Manager 可将选中的 24 位未压缩 BMP（最大 8 MiB）设为壁纸；画面按屏幕比例居中裁切并使用双槽记录恢复。裁剪位置/适配模式选择、其他图片格式和缩略图预览未实现 |
| 颜色 | 部分（桌面强调色已接入） | Settings 可选择蓝、青、紫、琥珀色，影响系统窗口边框与任务栏选中状态，并通过双槽配置恢复。DWM 明暗可切换；应用级明暗主题传播未实现 |
| 窗口行为 | 部分 | Settings 可切换工作区、移动窗口，并通过 Window Snapping 调整相邻窗口的吸附距离；零表示关闭，释放距离为捕获距离的两倍。分屏调整会在有限时间内协调两个窗口的提交，通用多窗口事务仍未实现 |
| 任务栏 | 部分 | Settings 可隐藏/显示 Dock 和启用自动隐藏，隐藏时仍可用 Meta+Space 打开应用菜单；位置设置未实现 |
| 通知 | 部分 | Settings 的“通知”类别进入应用权限页；选中声明 `notifications.send` 的内建 Linux 应用后，页面显示 `NOTIFICATIONS: APPROVED` 或 `NOTIFICATIONS: BLOCKED`，可点击该行或按 G 授权、撤销通知提交。授权或撤销都会终止该应用现有实例；变更后需重新启动应用才能取得或失去提交通道。Notification Center 可查看最多 8 条 compositor 内存历史、关闭单条或清空全部；目前没有实时横幅、托盘计数、持久历史或运行时验收 |
| 剪贴板 | 部分 | Settings 有清除和剪贴板服务检查入口；没有完整历史与保留策略 |

## 音频、网络与连接

| 设置项 | 当前状态 | 后续工作 |
| --- | --- | --- |
| 音频设置 | 部分（Audio 页面已接入 Desktop Session 操作，尚无运行时验收） | Settings 可显示输出设备状态和 48 kHz stereo S16LE 格式是否可用、保存主音量偏好并播放测试音；当前偏好只缩放测试音，普通应用混音/系统输出音量控制、设备选择、路由、录音和运行时验收未完成 |
| 网络设置 | 部分 | Settings 可管理应用的 IPv4 连接/监听授权；没有连接状态和接口配置 |
| Wi-Fi | 未实现 | 无线设备、扫描、凭据和连接管理 |
| 以太网 | 未实现 | 有线接口、链路状态、地址和路由配置 |
| 蓝牙 | 未实现 | 控制器、配对、设备和授权管理 |
| VPN | 未实现 | VPN 配置、连接状态和凭据保护 |
| 代理 | 未实现 | 系统代理配置及应用策略 |
| DNS | 未实现 | 解析器地址、搜索域和安全策略 |
| 防火墙 | 未实现 | 系统级流量规则、策略查看和变更审计 |

## 账户、输入与区域

| 设置项 | 当前状态 | 后续工作 |
| --- | --- | --- |
| 用户账户与权限 | 部分 | Settings 可调整应用声明的 IPv4 connect/listen、有界 `printer.submit` 和 `notifications.send` 权限；没有用户账户、登录身份或通用权限管理 |
| 鼠标 | 部分 | 可调指针速度 (M)、指针加速 (A，默认关闭：1000 px/s 以下 1.0x，线性升至 5000 px/s 的 2.0x)、光标尺寸 (C)、滚轮速度 (S)、主键左右手 (B)、双击时间 (D) 和样式 (T：Classic/Inverted)；设备选择和触控板未实现 |
| 键盘 | 部分 | 可选择 US/Dvorak 布局和设置按键重复；设备与快捷键配置未实现 |
| 触控板 | 未实现 | 手势、速度、点击和掌托设置 |
| 触摸屏 | 未实现 | 校准、方向和触摸策略 |
| 手写笔 | 未实现 | 按键、压力、倾斜和掌触策略 |
| 输入法 | 未实现 | 有操作系统输入法服务和 Wayland text-input 集成；Settings 没有输入法、词典和候选偏好页面 |
| 语言与区域 | 未实现 | US/Dvorak 是键盘布局选项；界面语言、格式和区域偏好未实现 |
| 日期与时间 | 部分 | Settings 可选择全系统 12/24 小时 UTC 显示格式，Clock 与 Terminal 读取该偏好；时区、网络校时、RTC 管理和本地化日期格式未实现 |
| 屏幕键盘 | 未实现 | OS 管理的屏幕键盘及显示/输入偏好 |

## 电源、存储与外设

| 设置项 | 当前状态 | 后续工作 |
| --- | --- | --- |
| 电源 | 未实现 | 电源策略和设备电源状态 |
| 电池 | 未实现 | 电池状态、容量、充电和健康信息 |
| 睡眠 | 未实现 | 睡眠策略、唤醒源和恢复会话 |
| 存储空间 | 部分（容量页与双架构挂载路径已接入，尚无运行时验收） | Settings 通过只读 Desktop Session 操作查看 `/data` 持久卷是否挂载及其总量/可用量，并查看 `/ext` RAM 卷容量；没有逐目录用量或清理 |
| 打印机与扫描仪 | 部分 | 有 USB 打印提交路径和打印权限；没有 Settings 设备管理页，也没有扫描仪支持 |
| 外部设备 | 未实现 | 设备清单、连接状态、安全移除和用户偏好 |
| 驱动程序 | 部分 | Settings 可查看受管理驱动并请求启动/停止；硬件匹配和完整设备属性未实现 |

## 应用与系统维护

| 设置项 | 当前状态 | 后续工作 |
| --- | --- | --- |
| 应用安装与卸载 | 部分 | Settings 可从开发者预置的 `/data/system/sideload.osbin` 安装已编译、本机 ISA 的 OS-native ELF，二次确认后登记、启动和卸载；已安装条目进入 Desktop Session 应用目录和系统启动器；发布者未验证，不支持 `.osapp.zip`、源码构建、签名发行或应用商店 |
| 默认应用 | 部分 | 默认应用和文件关联页面可为 `text/plain`、`image/bmp` 选择内建目录中声明 `open` 的处理程序。选择和重置通过 Desktop Session 校验 Settings 身份后写入双槽记录；已验证 x86-64 重启恢复。尚不支持已安装应用声明文件类型或通用 MIME 注册表。 |
| 文件关联 | 部分 | Welcome 的内建 text/plain 示例和 File Manager 的有限文本文件打开流程会按目录声明调用 Text Viewer；没有用户可配置的默认处理程序或完整 MIME 注册表 |
| 开机启动项 | 未实现 | 用户可管理的启动服务及授权展示 |
| 后台应用 | 未实现 | 后台运行状态、资源策略和停止控制 |
| 系统更新 | 未实现 | 签名更新、回滚和更新状态 |
| 辅助功能 | 部分 | 可调整系统光标尺寸；屏幕阅读、放大、高对比和减少动画等尚未实现 |
| 系统备份 | 未实现 | 用户数据备份、目标选择和校验 |
| 系统恢复 | 未实现 | 恢复点、回滚和启动失败恢复流程 |
| 系统版本与硬件信息 | 部分（信息页已接入，尚无运行时验收） | 显示产品版本未设置、目标架构、PMM 总量/可用 RAM 和 framebuffer 分辨率；CPU 型号、固件/设备型号与正式 OS 版本尚无来源 |

## 当前实现边界

显示模式页位于 Settings 的“显示设置”和“分辨率与刷新率”类别，可用左右方向键或鼠标选择，由 Enter 或 Apply 请求应用。服务仅向受信任 Settings 暴露有界的 Desktop Session 模式列表；compositor 保留 GPU Output ABI v2 provider capability。切换前分配新场景与 present 缓冲，失败时保留当前逻辑尺寸；成功后如 GPU present 失效，compositor 会把场景缩放到最初的 firmware framebuffer 尺寸继续显示。当前仅有单输出模式控制，没有多显示器管理、缩放设置或跨重启的模式保存；实现尚无运行时验收。

Audio 页面通过不携带 capability 的 Desktop Session 操作读取输出就绪状态与持久主音量偏好，可用左右方向键或鼠标按 5% 步进调节偏好，并用 Enter、空格或按钮请求播放测试音。当前音量偏好只应用于这个测试音；普通应用音频混音和系统音量路由还未接入。页面只把匹配的 48 kHz、双声道、S16LE 输出格式显示为可用；输出未就绪或格式不匹配时显示不可用，并在状态栏显示 IPC 或服务错误。该页面和后端路径尚无运行时验收；设备选择、应用级控制与录音也未实现。

在 `--compact-settings-ui` 兼容模式下，Settings 仍提供覆盖本清单 50 个类别的目录，每页显示 7 项，可用鼠标或键盘浏览；默认启动使用分组双栏的现代 Settings 应用（见本文末尾“现代 Settings 应用界面”）。目录按类别明确标注“部分”或“未实现”；进入未实现项会显示说明。已有功能通过对应类别进入，包括内建壁纸选择、Dock 显示和自动隐藏开关、驱动控制、应用权限与剪贴板、音频主音量和测试音、桌面/键盘/指针设置、12/24 小时 UTC 显示格式、存储空间和系统信息。壁纸支持 compositor 内建的默认、Blue Horizon、Aurora、Dusk 渐变预设；File Manager 也可把用户选择的 24 位未压缩 BMP（最大 8 MiB）交给 Desktop Session，服务校验并解码后按双槽记录持久保存，桌面以居中裁切方式渲染。非 BMP 格式、裁剪位置/适配方式选择和缩略图预览未实现；Desktop Session 只收到图片字节 MemoryObject，不接收用户文件路径。Dock 自动隐藏时，指针移至屏幕底边即可显示任务栏，最大化窗口可使用完整工作区。Dock 设置与其他桌面设置一起由 Desktop Session 校验 Settings 身份，并写入带校验和的双槽记录。桌面偏好格式 v13 保存窗口吸附距离、强调色、指针滚轮、主键、双击、样式和指针加速设置，并兼容读取 v12、v11、v10、v9、v8、v7、v6 及更早格式；UTC 时间格式单独保存在带校验和的双槽记录中。该目录和现有控制不代表 50 类系统服务或控制都已完成。Dock 隐藏时 Meta+Space 仍可打开应用菜单。

“应用安装与卸载”是独立的开发者 sideload 页面，不是 `.osapp.zip` 安装器或文件选择器。开发者需从外部把由 `scripts/osapp_package.py sideload-elf` 生成的胶囊预置到固定路径 `/data/system/sideload.osbin`；Settings 会显示声明的应用 ID、名称和 capsule 声称的 ELF SHA-256，App Manager 安装时重新计算并校验该摘要、本机 ISA ELF 加载性和 OS-native ABI 标记。安装要求先 review 再单独确认；发布者身份没有经过验证。App Manager 将 ELF 与用户批准类别的 receipt 持久保存到 `/data/system/apps/<id>/`，启动前及重启恢复时都重新校验文件 hash 和可加载性。该 receipt 的校验和没有密钥，不抵御对数据卷的离线篡改。动态条目可在此页枚举、启动和卸载；已安装条目通过只读 App Manager 快照进入 Desktop Session 应用目录，并可从系统启动器启动，启动时不授予可选能力。运行时尚无验收；不支持源码包编译、签名发行、可信发布者验证、权限提升或多 ISA 执行。

存储页只接收 Desktop Session 返回的容量数值；查询仅授权给受信任的 Settings，服务端检查 `/data` 文件系统标识与根卷不同后才报告其已挂载，不向 Settings 授予 VFS 路径权限。系统信息页通过只读 Linux ABI 查询显示内核 ABI 版本、目标 ISA、在线 CPU 数和 PMM RAM 总量/可用量，并从受信任 Desktop Session 读取 framebuffer 分辨率；产品版本、CPU 型号和固件标识尚无可靠来源。应用权限页可以管理清单声明的 IPv4 connect/listen、有界 `printer.submit` 和 `notifications.send` 权限；它不提供网卡、打印机或扫描仪的设备配置。通知历史由 compositor 限制为 8 条、每个获准应用每秒最多提交一条，且重启后丢失；通知发送方虽会取得共享 Desktop Session endpoint，但 compositor 以 App Manager 返回的不可变应用身份将其操作限制为提交通知。其实现位于 `kernel/user/wayland_welcome.c` 和 `kernel/user/wayland_framebuffer_demo.c`，设置服务协议位于 `kernel/include/abi/desktop_session.h`，受信任系统应用目录位于 `kernel/include/abi/os_app_catalog.h`。增加新页面时，应通过系统服务提供受限读写操作，不应向 Settings 客户端授予任意设备或内核访问权。

桌面偏好、截图和导入壁纸现在优先写到 `/data/system`；数据卷不可用时，截图与壁纸仍回退到启动镜像复制进 RAM 的 `/ext/system`。PrintScreen 会进入屏幕区域选择，拖动后松开鼠标左键保存裁剪 BMP；Enter 保存全屏，Escape 或右键取消。Ctrl+PrintScreen 直接保存全屏，compositor 显示保存结果。截图仍覆盖固定的 `last-screenshot.bmp`，没有预览窗口或另存位置选择。自定义壁纸数据按同一双槽设置记录选取文件，导入到非活动槽后再更新校验和记录，崩溃时仍由上一活动槽恢复。x86-64 启动代码只把唯一 GPT 类型 GUID `a9d5c020-317c-4d7a-9000-4f5344415441` 指定的分区尝试以 ext4 可写方式挂到 `/data`。AArch64 构建现包含隔离的 Ring 3 轮询式 NVMe block service，并在封存 VFS 前按同一 GUID 查找 ext4 数据分区；只有 block 服务提供读、写、flush 且 flush 探测成功时，GPT 解析器才会把唯一匹配分区标为可写并挂载。缺失设备、GPT 异常、GUID 缺失或重复、几何/flush 不支持以及挂载失败都会跳过 `/data`；其他 GPT 分区不会被可写挂载，也不会自动格式化。该路径目前只有代码与交叉构建证据，没有 QEMU 或实体磁盘写入、同步和重启读回验收。持久卷后续也将用于应用偏好、文件管理和备份。

AArch64 可用 `scripts/run-aarch64-persistent-data-qemu.ps1` 启动带 NVMe 的独立 QEMU 配置。首次运行仅在 `build/aarch64/os-data-nvme.img` 不存在时生成 128 MiB ext4 分区和 GPT；之后原样复用该数据盘，不会覆盖或自动格式化已有镜像。x86-64 可用 `scripts/run-x86_64-persistent-data-qemu.ps1` 启动独立 AHCI/QEMU 配置，首次运行也只在数据盘路径不存在时创建 GPT 与 ext4 分区，后续原样复用；两个脚本都可用 `-DataDisk` 指定镜像、`-SizeMiB` 设置首次创建的分区容量。运行时写入、flush 和重启读回尚未验收。

持久 `/data` 只接受带 ext4 journal 且成功完成日志恢复的文件系统；缺少 journal 或恢复失败时拒绝可写挂载，设置和壁纸回退到易失性 `/ext/system`。其他 ext4 卷仍可按各自 mount policy 只读访问。

Session Password 类别可从设置发起密码修改。旧密码验证、新密码确认和凭据保存由合成器的锁屏界面处理。未配置密码时可通过 Super+L 进行首次设置。

## 现代 Settings 应用界面（默认）

Settings 现在默认是一个独立的现代桌面应用窗口，而不是 320x180 小窗里的旧式目录页。实现保留 Settings 在独立进程/窗口中运行，没有贸然拆分已有 13k 行的 `wayland_welcome.c`；纯 UI 模型、布局、页面/命令映射和渲染/hit-test 抽取为 `settings_ui_model.h` 与 `settings_modern_ui.h`，由应用和 host 测试共用。默认窗口为 960x620，最小 640x440；宽度至少 840 像素时使用左侧导航/右侧内容的两栏平板式布局，更窄时切换为列表页与带返回按钮的详情页。实现参考 Android Settings 的分组列表、彩色圆形图标、搜索框、层级详情页和大号点击区域，同时使用 OS 既有 Fluent 2 明暗/强调色主题、卡片、按钮、开关、单选和进度条。

左侧导航按“网络和互联网、已连接设备、应用、显示和壁纸、声音、输入和辅助功能、时间与语言、隐私和安全、电源、存储、系统”分组，覆盖全部 50 个类别（保留旧类别的顺序和索引，供兼容模式使用）。搜索框对标题、旧名称、说明和分组名做不区分大小写的多词匹配，并容忍连字符、空格等分隔差异（例如输入 `wifi` 可找到“Wi-Fi”）。当前选中项会被滚入可视区域。页面顶部固定显示标题、说明和 `Partial` / `Not available` 标签；未实现类别显示诚实的不可用原因和空状态，不生成任何可点击操作。可用类别通过 Fluent 2 卡片列出真实控制项：显示模式、主题、强调色、壁纸、任务栏、音量与测试音、鼠标、键盘、辅助功能、工作区/窗口移动/吸附、日期时间、存储、系统信息、驱动、应用权限/剪贴板、侧载、默认应用、快捷键和会话密码等。所有控制命令都分发到既有 Desktop Session/驱动/App Manager 操作，不新增 capability，不改变服务端权限检查；Settings 仍只持有原有受信任能力。键盘导航目前支持输入搜索、上下选择、PageUp/PageDown 滚动和单栏返回；逐个控件的焦点遍历、屏幕阅读器、触摸输入和搜索框 IME 组合输入尚未实现或尚未验收。现代 Settings 在 xdg configure 收到后不会立即提交第一帧：它会先完成设置目录/会话刷新、初始类别选择、页面刷新和 `ensure_visible`，再提交第一帧，从而避免启动时短暂显示“导航停在顶部、当前类别不可见”的旧状态；首次绘制会输出 `Settings modern first frame: nav_scroll=... selected=...`，每次导航滚动也会输出 `Settings modern nav scroll=...`。

Settings 的目录条目、`org.os.system.settings` 应用身份、窗口标题 “System Settings”、Dock 默认固定项、Start 搜索和 Meta+I 启动路径保持不变。首次运行的桌面增加一个 Settings 桌面快捷方式：它排在已有桌面文件之后（若桌面文件占用了前几个格子则留出一个空格），不改变 File Manager 现有图标和桌面上下文菜单；已保存的桌面图标布局不会被重写，用户移除快捷方式后不会自动重新添加。此图标只影响展示，不授予任何能力。File Manager 的图标与上下文菜单回归路径仍由原有测试覆盖。

### 回归兼容模式

旧 QEMU 测试大量依赖 Settings 的 320x180 设计坐标、7 项分页目录、`Enter` 打开类别、Tab 返回以及 `M/A/S/B/D/T/C/L` 等直接快捷键。默认现代界面不保留这些坐标和按键路径。为了不静默破坏既有验收，提供两条兼容入口：

- Settings 接受 `--compact-settings-ui` 启动参数；带此参数时使用原有 320x180 紧凑界面，窗口最小尺寸也恢复为 240x144。窗口身份、启动参数和所有后台操作路径不变。
- 测试镜像可以带 boot module 标记 `test:settings-compact-ui`。`kernel/src/app_manager.c` 仅在启动 Settings 且发现该标记时追加 `--compact-settings-ui`；普通镜像和普通用户启动不带此标记。标记只选择展示层，不改变能力、权限或可信启动目录。QEMU runner 为依赖旧 Settings 坐标/键盘的测试自动创建这个标记文件并加入 Limine 模块：x86-64 为 `AppLaunchOnly`、`PointerSpeedOnly`、`DefaultHandlers(Resume)Test`、`DockAutoHide(Resume/OffResume)Test`、`InstalledCatalog(Remove)Test`、`NotificationPostTest`、`SessionPasswordTest`、`ShortcutEditor(Resume)Test`、`WindowSnapSettings(Resume)Test`、`Accent(Resume)Test`；AArch64 为 `AppLaunchOnly` 和 `KeyboardLayoutOnly`。不依赖 Settings 界面的启动/快捷键/桌面上下文/桌面图标测试保持使用现代界面。需要强制旧界面时，可在测试命令中加 `-SettingsCompactUi`；例如 `-FileManagerOnly -SettingsShortcutTest -SettingsCompactUi` 会让只验证启动/焦点的 SettingsShortcut 也走紧凑界面并带上标记。该开关只用于显式回归，不影响普通启动。

桌面图标测试已适配新的首次运行默认布局：File Manager 位于第 0 格、Settings 在无桌面文件时位于第 1 格，快捷方式选择器测试改用 Notification Center；有桌面文件时 Settings 放在最后一个文件之后并保留一个空位，桌面文件测试仍从第 1、2 格开始。`DesktopFiles` 测试的预期不受影响。

### 验证状态与待做

- 已完成：`kernel/user/settings_ui_model.h` 与 `kernel/user/settings_modern_ui.h` 提供纯 host 可测试的类别表、搜索、布局、导航行、页面行、命令映射、文本换行、图标和渲染/hit-test；`tests/settings_modern_ui_test.c` 覆盖类别/分组不变量、搜索、两栏/单栏布局、导航与搜索点击、全部页面的命令映射、主题/鼠标/显示等控件点击、禁用项、文本换行、明暗渲染检查，以及现代 QMP profile 使用的 960x620 导航/搜索坐标锁定。`scripts/test-settings-modern-ui-host.ps1` 通过（GCC `-Wall -Wextra -Werror`）。
- 已完成（2026-12-30）：从当前 x86-64 工作树构建完整 `kernel.elf`，并重新构建 x86-64 与 AArch64 的 `os-wayland-framebuffer-demo.elf`、`os-wayland-welcome.elf`、`os-wayland-input-method.elf`；x86-64 内核字符串确认包含 `--compact-settings-ui` 与 `test:settings-compact-ui`。AArch64 桌面目标编译通过（内核未要求重建）。修改过的 PowerShell runner 和新增 wrapper 通过语法解析，新增 PPM 裁剪脚本通过合成图测试。
- 已完成（2026-12-30，StageOnly，不启动 QEMU）：现代 Settings ESP `build/wayland-file-manager-settings-modern-20261230-043512-164-esp`，27 个 Limine 启动路径哈希校验通过，未包含 `test:settings-compact-ui` 模块；配套 fresh `/data` 盘 `build/settings-modern-qemu/20261230-043512-164/data-gpt.img`。另有 compact StageOnly ESP：PointerSpeedOnly（30 条启动路径，含 `test:wayland-pointer-settings`）、AppLaunchOnly（30 条）、`SettingsShortcutTest -SettingsCompactUi`（29 条）；三者都带 `test:settings-compact-ui` 标记。StageOnly 日志：`build/settings-modern-stage/modern-stage.log`。
- QEMU 验收通过（2026-12-30）：`scripts/test-settings-modern-qemu.ps1` 报告 `Modern Settings QMP acceptance PASS (instance 2 -> 3)`。串口日志 `build/qemu-x86-wayland-file-manager-settings-modern-20261230-051055-990.log` 证明 960x620/two-pane 窗口、初始 `nav_scroll=600 selected=0`、滚轮滚动到 824、Theme 页面、搜索 Display、Alt+F4 关闭并回收 surface、通过 Settings 桌面图标重开新实例（instance 2→3）。运行时截图和完整命令见 [QEMU pass](evidence/settings-modern-ui/20261230-qemu-pass.md)。此次运行使用当前工作树的完整内核与桌面，包含未提交的 sched/smp 诊断；未修改这些文件。
- 仍待验证：`--compact-settings-ui`/`test:settings-compact-ui` 旧界面路径的运行时回归（已完成 StageOnly ESP 和加载标记校验）、AArch64 现代 Settings 运行时、触控/物理键盘交互、逐控件焦点遍历、搜索框 IME 和辅助功能；基础 ESP 原有 Win32 smoke 模块未改动。

### x86-64 运行时验收准备

- **现代 Settings 验收 wrapper**：`scripts/test-settings-modern-qemu.ps1`。不带 `-StageOnly` 时创建 fresh `/data` 盘、stage ESP 并运行 QEMU；带 `-StageOnly` 只构建/校验并打印 QEMU 命令。验收步骤：确认首次运行 `Desktop shortcut Settings default added slot=...` 标记和桌面截图；注入 Meta+I；等待 `Settings modern UI ready: window=960x620 layout=two-pane` 和 `Settings modern first frame: nav_scroll=600 selected=0`；确认 960x620 窗口和两栏布局；导航滚轮依据运行时 `Settings modern nav scroll=...` 标记推进到稳定 824，再点击 Theme，随后搜索 Display 并截取 960x620 客户区；注入 Alt+F4 关闭并确认该实例 surface 回收；通过 Settings 桌面图标双击重开；确认新的 app instance id 和新的 first-frame 标记。串口日志路径由 StageLabel 决定，为 `build/qemu-x86-wayland-file-manager-<StageLabel>.log`。
- **现代 QMP 预期标记**：`Desktop shortcut Settings default added slot=...`、`Global shortcut Settings launched`、`app-manager: launched org.os.system.settings instance <id>`、`Settings keyboard focus entered`、`Settings modern UI ready: window=960x620 layout=two-pane`、`Settings modern first frame: nav_scroll=600 selected=0`、`Settings modern nav scroll=<n> selected=<cat> source=ensure|wheel ...`、`Settings category opened index=4 page=16`、`Settings category opened index=0 page=9`、`Desktop shortcut opened entry=3`、`Wayland app window surface resource reclaimed instance=<id>`。截图写入串口日志路径前缀：`*.settings-modern-desktop.ppm`、`*.settings-modern-launch.ppm`、`*.settings-modern-launch-window.ppm`、`*.settings-modern-theme-window.ppm`、`*.settings-modern-display-window.ppm`、`*.settings-modern-reopen-window.ppm`。QMP 截图完整显示尺寸取决于 QEMU 输出；窗口裁剪脚本同时校验裁剪矩形和 PPM 负载。
- **紧凑回归标记**：现代/紧凑启动都会在 Settings 首次绘制时打印 `Settings modern UI ready: window=960x620 layout=two-pane` 或 `Settings compact UI ready: window=320x180`，用于在串口日志中直接确认兼容路径。compact StageOnly 证据路径：`build/wayland-pointer-speed-settings-compact-mouse-esp`、`build/wayland-app-launch-settings-compact-applaunch-esp`、`build/wayland-file-manager-settings-compact-shortcut-esp`。`AppLaunchOnly`/`PointerSpeedOnly` 自动带标记；`SettingsShortcut` 可显式加 `-SettingsCompactUi`，现有 wrapper 入口为 `scripts/test-desktop-window-controls-qemu.ps1 -SettingsShortcut -SettingsCompactUi -BaseEsp esp`（不加速标记时保持现代启动检查）。
- **已修复并复跑**：首轮 QMP 运行发现启动前未选中的第一帧会短暂提交；现已将第一帧推迟到初始类别刷新和导航滚动完成后，并增加 first-frame/nav-scroll 标记与带重试的滚轮验收。修复后的 QMP 运行随后通过（instance 2→3），记录见 [QEMU pass](evidence/settings-modern-ui/20261230-qemu-pass.md)。AArch64 现代界面、实体输入、compact 运行时回归和逐控件焦点遍历仍待验证。
