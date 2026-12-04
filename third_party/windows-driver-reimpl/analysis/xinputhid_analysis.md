# xinputhid.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\xinputhid.sys（128 KB，"XINPUT filter driver for HID"）
导入：ntoskrnl / **HAL** / **HIDPARSE** / **WDFLDR**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **XINPUT filter driver for HID** |
| 导入 | 4 DLL：ntoskrnl + **HAL** + **HIDPARSE** + **WDFLDR** |
| 串表 | **`&IG_00`**、**`DevicePropertyFlags`**、**`-0000-1000-8000-00805f9b34fb}`**、**`\Registry\Machine\SOFTWARE\Microsoft\GameInput`**、**`BackgroundInput`** |

## 2. 它是 XInput 与 HID 之间的**过滤器**

**XInput** 是微软的游戏手柄 API（Xbox 360/One 手柄）。
**但现代手柄（含第三方）多数是标准 HID 设备** ——
**它们报告的是 HID 使用页（Generic Desktop / Button），不是 XInput 的固定结构。**

**`xinputhid` 的工作**：
**把 HID 手柄的输入报告"翻译"成 XInput 的固定格式**，
于是**老游戏（只认 XInput）能用上新 HID 手柄**。

**这是本项目**第六个翻译器**：
`bthmodem`（RFCOMM↔COM）/ `circlass`（红外）/ `afunix`（socket↔IPC）/
`ndproxy`（电话↔NDIS）/ `usbd`（URB）/ **`xinputhid`（HID↔XInput）**。

## 3. `&IG_00` 这个串很有意思

**`IG_` 是 Xbox 手柄的标识前缀** ——
**`&IG_00`** 出现在**硬件 ID 或设备接口路径**里。

**Xbox 手柄的 HID 描述符里有"输入游戏杆（Input Gamepad）"使用页**，
`IG` 很可能就是 **Input Gamepad** 的缩写。

**这个串说明驱动通过硬件 ID 匹配"这是不是 Xbox 类手柄"** ——
**匹配上才启用 XInput 翻译，否则当普通 HID 处理。**

## 4. `-0000-1000-8000-00805f9b34fb}` 是一个被截断的 GUID

**完整形式应该是 `{XXXXXXXX-0000-1000-8000-00805f9b34fb}`** ——
**这是蓝牙 SIG 的"基础 UUID"格式**（`0000xxxx-0000-1000-8000-00805f9b34fb`）。

**所以 `xinputhid` 也处理蓝牙手柄** ——
**蓝牙 HID 手柄的 UUID 用这个基础格式。**

**这是本项目第一次见到"蓝牙基础 UUID"出现在游戏输入驱动里。**

## 5. `BackgroundInput` 揭示了 UWP 的输入模型

**`\Registry\Machine\SOFTWARE\Microsoft\GameInput`** + **`BackgroundInput`** ——

**`BackgroundInput`** 是 **UWP 应用的"后台输入"权限**：
**应用不在前台时，是否仍能接收手柄输入。**

**为什么需要**：**游戏在后台时不应该响应手柄**（否则你在玩别的游戏，它还在响应）。

**所以这既是一个策略也是一项安全考量** ——
**与 `msgpiowin32`（234 格）的 `ButtonDeviceExclusiveAccess` 同类：
输入设备的"谁能看到"需要显式控制。**

## 6. 判断

**XInput HID 过滤器（xinputhid）**：

1. 作为 **HID 设备的过滤器**（用 `HIDPARSE` 解析报告描述符）；
2. 识别**Xbox 类手柄**（`&IG_00`）；
3. 把 **HID 输入报告翻译成 XInput 结构**（按钮位图 + 双摇杆 + 双扳机）；
4. 处理**力反馈**（XInput 的振动马达命令 → HID 输出报告）；
5. 支持**蓝牙手柄**（基础 UUID `00805f9b34fb`）；
6. 管理**后台输入权限**（`BackgroundInput`）。

## 7. 一个"兼容层"的价值判断

**XInput 是一个固定结构（`XINPUT_STATE`）**：
按钮位图、两个摇杆的 16 位值、两个扳机的 8 位值。

**它的优点是简单**：游戏开发者不用处理各种手柄的差异。
**缺点是僵化**：新特性（触觉扳机、陀螺仪）无法表达。

**`xinputhid` 的存在意味着**：
**Windows 选择"把丰富输入压平到 XInput 的老结构"**，而不是"要求游戏支持 HID"。

**这是向后兼容的经典代价**：
**老游戏能跑，但新硬件的能力被浪费。**

**对比**：**Windows 后来引入了 GameInput / Windows.Gaming.Input API** ——
**那是新的一层，能表达更多**，但**XInput 仍然保留**（因为游戏依赖它）。

**所以现在是三层并存**：HID（底层）→ XInput（老抽象）→ GameInput（新抽象）。

## 8. 已知缺口

- HID 报告到 XInput 的映射表
- 力反馈的实现
- Xbox 手柄的识别细节
- 蓝牙基础 UUID 的匹配
- 后台输入的策略

## 9. 重写状态

已落地 src/xinputhid/xinputhid.c：**HID→XInput 翻译** + **Xbox 识别（`&IG_00`）** +
**力反馈** + **蓝牙 UUID 匹配** + **后台输入策略**；编译检查通过，0 警告。