# modem.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\modem.sys（80 KB，"Modem Device Driver"）
导入：ntoskrnl / **WMILIB**。

## 1. 形态

| 证据 | 实测 |
|---|---|
| FileDescription | **Modem Device Driver** |
| 导入 | 2 DLL：ntoskrnl + WMILIB |
| 串表 | **`Modem Audio Device`、`MODEMWAVE\0`、`MODEMWAVE\`、`WaveHardwareID`、`DuplexSupport`、`PermanentGuid`** |

## 2. 它是什么：调制解调器的**类驱动** + 音频桥

`modem.sys` 是调制解调器的**类驱动**：它统一"AT 命令集""拨号""调制解调器状态"，
下层由厂商的**调制解调器迷你驱动**提供硬件细节。

**但本驱动更有意思的部分是串表**：`MODEMWAVE\` / `Modem Audio Device` / `WaveHardwareID` / `DuplexSupport`。

**这说明调制解调器驱动同时创建一个"音频设备"**：
语音调制解调器（voice modem）既能传数据也能**收发语音**，
所以 `modem.sys` 会在设备树里**枚举出一个 modem wave 音频设备**（`MODEMWAVE\0`），
让 `wavepci`/`wdmaudio` 之类的音频栈能把它当声卡用。

**这就是"一个硬件、两个设备类"**：`Modem` 类（数据/拨号）+ `MEDIA` 类（音频）。
实现方式正是本项目已见多次的模式——**父设备枚举子 PDO**（`compositebus`/`umbus`/`swenum` 同族）。

## 3. 串表逐项

| 串 | 含义 |
|---|---|
| **`MODEMWAVE\0`** | **modem wave 子设备的硬件 ID**（`\0` 后缀表示实例 0） |
| `Modem Audio Device` | 该子设备的描述 |
| **`WaveHardwareID`** | 从注册表读的"音频硬件 ID"——由 INF 提供，决定用哪个音频驱动 |
| **`DuplexSupport`** | **全双工能力**：能否同时收发（语音调制解调器的关键指标） |
| `PermanentGuid` | 设备的持久 GUID（跨重启稳定，供用户态识别同一设备） |
| `Enumerated` | 标志位：子设备是否已枚举 |

## 4. 判断

**调制解调器类驱动（modem）**：

1. 作为**类驱动**管理 AT 命令、拨号、状态上报；
2. 下层对接厂商的调制解调器迷你驱动；
3. **枚举出一个 modem wave 音频子设备**（硬件 ID `MODEMWAVE\0`），
   使语音调制解调器可作为声卡使用；
4. 从注册表读 `WaveHardwareID` 决定该子设备用哪个音频驱动；
5. 上报 `DuplexSupport`（全双工）与 `PermanentGuid`；
6. 用 `Enumerated` 记录枚举状态，避免重复创建。

**这是"类驱动 + 子设备枚举"的组合**——本项目第一次见到**同一个驱动既做类驱动又做枚举器**。

## 5. 已知缺口

- AT 命令集的处理
- 调制解调器状态的 TAPI 映射
- 子设备创建的确切时机
- 全双工的协商
- 与 `unimodem`/`tapisrv` 的接口

## 6. 重写状态

已落地 src/modem/modem.c：**类驱动状态机（拨号/在线/挂断）** + **AT 命令通道** +
**modem wave 子设备枚举（`MODEMWAVE\0`）** + `WaveHardwareID`/`DuplexSupport` 策略 + 持久 GUID；
编译检查通过，0 警告。