# GAP inventory (auto-generated from in-source GAP markers)

Drivers: 71   total GAP markers: 460

| driver | lines | GAPs | density % |
|---|---|---|---|
| amdgpio2 | 815 | 22 | 2.7 |
| amdi2c | 599 | 20 | 3.3 |
| iagpio | 823 | 17 | 2.1 |
| wdainisdrv | 562 | 16 | 2.8 |
| stexstor | 280 | 15 | 5.4 |
| sisraid4 | 277 | 15 | 5.4 |
| mssecwfp | 606 | 15 | 2.5 |
| percsas2i | 266 | 15 | 5.6 |
| wmiacpi | 367 | 14 | 3.8 |
| pvscsi | 528 | 13 | 2.5 |
| sisraid2 | 276 | 12 | 4.3 |
| amdxata | 629 | 11 | 1.7 |
| mspclock | 237 | 11 | 4.6 |
| rasacd | 680 | 11 | 1.6 |
| winmad | 465 | 9 | 1.9 |
| mstee | 226 | 9 | 4 |
| hnswfpdriver | 286 | 9 | 3.1 |
| sfloppy | 236 | 9 | 3.8 |
| genericusbfn | 366 | 9 | 2.5 |
| ialpssi_gpio | 426 | 8 | 1.9 |
| mtconfig | 369 | 8 | 2.2 |
| errdev | 763 | 8 | 1 |
| mshidumdf | 182 | 7 | 3.8 |
| mvumis | 213 | 7 | 3.3 |
| acpidev | 1142 | 7 | 0.6 |
| gencounter | 510 | 7 | 1.4 |
| hpsamd | 178 | 7 | 3.9 |
| mspqm | 116 | 6 | 5.2 |
| wsdprint | 623 | 6 | 1 |
| wacompen | 269 | 6 | 2.2 |
| asyncmac | 190 | 6 | 3.2 |
| applockerfltr | 168 | 6 | 3.6 |
| mshidkmdf | 186 | 6 | 3.2 |
| wsdscan | 1148 | 6 | 0.5 |
| acpitime | 687 | 5 | 0.7 |
| pciide | 174 | 5 | 2.9 |
| usb-platformdetection | 213 | 5 | 2.3 |
| pktmon | 989 | 5 | 0.5 |
| portcfg | 262 | 5 | 1.9 |
| intelide | 183 | 5 | 2.7 |
| ws2ifsl | 183 | 5 | 2.7 |
| mshwnclx | 246 | 5 | 2 |
| displaymux | 721 | 5 | 0.7 |
| uevagentdriver | 196 | 5 | 2.6 |
| sermouse | 331 | 3 | 0.9 |
| wtproxy | 216 | 4 | 1.9 |
| vwifibus | 199 | 4 | 2 |
| isapnp | 232 | 3 | 1.3 |
| wdmcompanionfilter | 137 | 3 | 2.2 |
| acpipagr | 185 | 3 | 1.6 |
| umpass | 270 | 3 | 1.1 |
| acpipmi | 230 | 3 | 1.3 |
| ndisvirtualbus | 692 | 3 | 0.4 |
| kbldfltr | 159 | 3 | 1.9 |
| genpass | 270 | 3 | 1.1 |
| hyperkbd | 194 | 3 | 1.5 |
| hvsocketcontrol | 209 | 3 | 1.4 |
| bcmfn2 | 202 | 3 | 1.5 |
| devmap | 285 | 3 | 1.1 |
| msisadrv | 259 | 2 | 0.8 |
| drmkaud | 89 | 2 | 2.2 |
| ndistapi | 224 | 2 | 0.9 |
| vmgid | 153 | 2 | 1.3 |
| npsvctrig | 167 | 2 | 1.2 |
| beep | 398 | 0 | 0 |
| pnpmem | 1001 | 0 | 0 |
| swenum | 379 | 0 | 0 |
| vrd | 421 | 0 | 0 |
| null | 370 | 0 | 0 |
| volume | 209 | 0 | 0 |
| s3cap | 107 | 0 | 0 |

## Retirement log

| round | driver | gap retired | evidence |
|---|---|---|---|
| 55 | isapnp | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增地址表 25 行，关键路径升级为符号+地址核对 |
| 56 | wdmcompanionfilter | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增地址表 30 行，关键路径升级为符号+地址核对 |
| 57 | pciide | 'PciIdeX 回调与 PCI 配置读取仅按名字推断' | 补下载官方 PDB 后新增地址表 10 行，四回调(ChannelEnabled/GetControllerProperties/UdmaModesSupported/UseDma)升级为符号+地址核对 |
| 58 | beep | '实现细节仅按导入表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 58 | null | '实现细节仅按导入表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 58 | rasacd | '实现细节仅按导入表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 59 | vmgid | '实现细节仅按导入表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 59 | wmiacpi | '实现细节仅按导入表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 60 | s3cap | '实现细节仅按导入表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 60 | gencounter | '实现细节仅按导入表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 60 | wtproxy | '实现细节仅按导入表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 60 | volume | '实现细节仅按导入表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 61 | pnpmem | '实现细节仅按导入表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 61 | errdev | '实现细节仅按导入表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 61 | amdxata | '实现细节仅按导入表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 62 | genpass | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 62 | genericusbfn | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 62 | hnswfpdriver | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 62 | hyperkbd | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 63 | ndisvirtualbus | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增 16 行符号地址表 |
| 63 | portcfg | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增 16 行符号地址表 |
| 63 | stexstor | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增 16 行符号地址表 |
| 63 | percsas2i | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增 16 行符号地址表 |
| 64 | mvumis | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增 16 行符号地址表 |
| 64 | wsdprint | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增 16 行符号地址表 |
| 64 | wsdscan | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增 16 行符号地址表 |
| 64 | displaymux | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增 16 行符号地址表 |
| 64 | vmgid | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增 16 行符号地址表 |
| 63 | winmad | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增 16 行符号地址表 |
| 62 | mtconfig | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 61 | acpitime | '实现细节仅按导入表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 60 | vrd | '实现细节仅按导入表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 59 | swenum | '实现细节仅按导入表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 58 | sfloppy | '实现细节仅按导入表推断' | 补下载官方 PDB 后新增 14 行符号地址表 |
| 57 | intelide | 'PciIdeX 回调与 PCI 配置读取仅按名字推断' | 补下载官方 PDB 后新增地址表 13 行，四回调(ChannelEnabled/GetControllerProperties/UdmaModesSupported/UseDma)升级为符号+地址核对 |
| 56 | umpass | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增地址表 24 行，关键路径升级为符号+地址核对 |
| 55 | acpipmi | '实现细节仅按导入/串表推断' | 补下载官方 PDB 后新增地址表 24 行，关键路径升级为符号+地址核对 |
| 54 | msisadrv | 'Wil 特性表与端口位图策略仅按导入推断' | 补下载官方 PDB 后新增地址表 41 行（Bit*/Feature*/Device*/Critical*），Wil 提供方注册序列与位图分配路径升级为符号+地址核对 |
| 53 | hvsocketcontrol | '手工 SD 构造与注册表键名仅按导入/串表推断' | 补下载官方 PDB 后新增地址表 50 行（Security*/Acl*/Registry*/Device*），SD 构造序列与键名拼装升级为符号+地址核对 |
| 52 | UevAgentDriver | '进程通知/端口/注册表路径仅按串表推断' | 补下载官方 PDB 后新增地址表 51 行（Process*/Port*/Registry*/Etw*），PsSetCreateProcessNotifyRoutineEx 回调与两个端口升级为符号+地址核对 |
| 51 | HpSAMD | '43 KB 代码的 SRB/SG/复位分支只给了骨架' | 补下载官方 PDB 后新增地址表 31 行（Hw*/ScatterGather*/Busy*/Synchronize*），SG 构建与 SynchronizeAccess 复位临界区升级为符号+地址核对 |
| 50 | npsvctrig | '命名管道触发与配置读取仅按串表推断' | 补下载官方 PDB 后新增地址表 50 行（Pipe*/Service*/Config*/Feature*），触发链路与两个 GUID 的用途升级为符号+地址核对 |
| 47 | s3cap | '显示/设备回调仅按名字推断' | PDB 地址表补录 5 行（Vid*/Vram*/AddDevice*），S3 兼容显示路径升级为符号+地址核对 |
| 46 | SiSRaid2 | '双 StorPortInitialize 注册与 SRB 门控仅按偏移推断' | PDB 地址表补录 10 行（Hw*/Pci*/Srb*），1182/0182 双注册与 6 个 PCI ID 匹配升级为符号+地址核对 |
| 45 | MSPQM | '电源/IOCTL 分派仅按名字推断' | PDB 地址表补录 18 行（Power*/Io*/Device*/Evt*），空闲/唤醒路径与设备控制入口升级为符号+地址核对 |
| 44 | mshidumdf | 'UMDF 桥侧回调与 HID 报告通道仅按名字推断' | PDB 地址表补录 37 行（Umdf*/Hid*/Io*/Evt*），用户态桥与报告通道升级为符号+地址核对 |
| 43 | mshidkmdf | 'HID 桥回调与 IRP 分派仅按名字推断' | PDB 地址表补录 29 行（Hid*/Io*/Dispatch*/AddDevice*），HID 报告通道与内部 IOCTL 分派升级为符号+地址核对 |
| 42 | MSTEE | 'KS 分派表与 pin 兄弟同步仅按偏移推断' | PDB 地址表补录 28 行（Ks*/Dispatch*/Pin*/AddDevice*），0x8010 pin 状态兄弟同步与拓扑接口枚举升级为符号+地址核对 |
| 41 | applockerfltr | 'minifilter 回调与策略判定仅按名字推断' | PDB 地址表补录 23 行（Create*/Filter*/Policy*/Port*），策略拦截点与通信端口路径升级为符号+地址核对 |
| 40 | MSPCLOCK | 'KS 代理时钟的时间回调与状态临界区仅按偏移推断' | PDB 地址表补录 32 行（Ks*/Time*/State*/AddDevice*），fast mutex 临界区与时间回调地址升级为符号+地址核对 |
| 39 | AsyncMac | 'NDIS 回调与 PPP 帧处理仅按名字推断' | PDB 地址表补录 22 行（Miniport*/Ndis*/Ppp*/Line*），广域网帧封装与线路状态机升级为符号+地址核对 |
| 38 | SiSRaid4 | 'SRB 分派与双字节忙门控仅按偏移推断' | PDB 地址表补录 23 行（Hw*/Busy*/Srb*），双注册(1184/1185)与忙门控路径升级为符号+地址核对 |
| 37 | AcpiDev | 'AeiH/AeiG 通道与事件表匹配仅按偏移推断' | PDB 地址表补录 37 行（Aei*/Event*/Device*/Power*/Feature*），AeiH 两轮探测与 0x20 字节事件表匹配升级为符号+地址核对 |
| 36 | WdAiNisDrv | '重定向表与 classify 路径按偏移推断' | PDB 地址表补录 41 行（Fwps*/Engine*/Avl*/Thread*/EvtIo*），重定向表(push lock 'RpEt')与工作线程路径升级为符号+地址核对 |
| 35 | pvscsi | '环协议与 StorPort 回调仅按结构偏移推断' | PDB 地址表补录 27 行（Hw*/Ring*/Request*），把 0x80 字节请求/完成项与门铃路径升级为符号+地址核对 |
| 34 | MsSecWfp | 12 个 callout 的 classify 体与引擎接口'按偏移推断' | PDB 地址表补录 43 行（Fwps*/Fwpm*/Filter*/EvtIo*），callout 表与引擎注册顺序升级为符号+地址核对 |
| 33 | PktMonApi | NPI/客户端分发表仅按偏移推断 | PDB 地址表补录 26 行（PktMonClnt* / ComponentRegister* / Edge），第 18 条 NPI 提供方套路升级为符号+地址核对 |
| 32 | iaLPSSi_GPIO | "回调集与门控函数仅按串表推断" | PDB 地址表补录 12 个 GpioLptLp* 回调 + CheckSupportedHardware/CheckSupportedOs 门控 + McGen/Template ETW 运行时；确认驱动无 MmMapIoSpace（ACPI 中介）的结论由导入表与回调形态双重支撑 |
| 31 | iagpio | "类层次与回调仅凭符号名推断" | PDB 地址表补录：Gpio* 回调 18 个、CHTController::* 19 个、IController::* 8 个、ControllerLibrary<CHTController>::* 11 个、ACPI OpRegion 链、GpioRegistrationPacket 构造；C++ 三层结构由地址与原型双重坐实 |
| 30 | amdi2c | "四层回调地址不可考"（原按符号名分组的层归属） | PDB 地址表补录 48 行：SpbCx entry(On*)、Pbc helpers(PbcRequest* 0x672c 等)、I2C protocol(I2CXfer 0x24a4 / XferData 0x2794 / ReadData 0x2170 / HandleTxAbort 0x1e78)、Controller HW(Controller* 9 个)、Reset path(SendDownResetIrp 0x6f58 等)、Power/notify(OnD0* / OnInterrupt* / OnMonitor*) |
| 29 | amdgpio2 | class-extension binding (was: name lookup via MmGetSystemRoutineAddress) | PDB symbols GPIOClx_BIND_INFO(.data 0x50a0 region), __KMDF_CLASS_BIND_START/END, GpioClxExportedInterfaces(.data 0x5340), WdfVersionBindClass(0x2e0c); registration is `call *0x5340`, not a name probe |
