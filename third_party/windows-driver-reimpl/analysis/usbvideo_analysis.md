# usbvideo.sys 逆向分析记录

目标文件：C:\Windows\system32\drivers\usbvideo.sys（431 KB，"USB Video Class Driver" 10.0.26100.9974）
.text 272745 字节（另有 PAGE 段 0x9099、INIT 段 0x2f8 存代码）。
INF：usbvideo.inf -> Class = Camera，ClassGuid = {ca3e7ab9-b4c3-4ae6-8251-579ef933890f}。

## 1. 形态

- FileDescription：USB Video Class Driver
- 导入 DLL：4 个，145 个函数 —— ntoskrnl(102) + HAL(1) + ks.sys(39) + USBD(3)
- 串表：**全是 UVC 描述符校验失败消息**

## 2. 导入表 -> 机制

ks.sys（39 个）说明它是 KS 滤镜驱动：KsInitializeDriver、KsCreateFilterFactory、
KsPinAcquireProcessingMutex、KsPinGetLeadingEdgeStreamPointer、KsStreamPointerClone/Advance/Delete/Unlock、
KsRegisterCountedWorker、KsPinGetReferenceClockInterface、KsPinRegisterPowerCallbacks、KsMergeAutomationTables、_KsEdit。

ntoskrnl 的要点：
- 取消安全队列：IoCsqInitialize / IoCsqInsertIrp / IoCsqRemoveNextIrp
- 设备接口别名：IoGetDeviceInterfaceAlias（同一设备暴露多个 KS 接口）
- 属性存储：IoSetDevicePropertyData / IoGetDevicePropertyData / IoOpenDeviceInterfaceRegistryKey
- 电源设置回调：PoRegisterPowerSettingCallback / PoUnregisterPowerSettingCallback
- 工作项与线程：IoAllocateWorkItem / IoQueueWorkItemEx / PsCreateSystemThread / KeSetPriorityThread
- 版本与特性门：RtlGetVersion、RtlQueryFeatureConfiguration 七件套、KseQueryDeviceFlags
- 诊断：Etw、DbgkWerCaptureLiveKernelDump、RtlLogUnexpectedCodepath
- 物理地址：ExUuidCreate（会话/流标识）

## 3. 串表：UVC 描述符校验器

```
The total size of Configuration Descriptor is too short
Wrong Descriptor Type for USB_CONFIGURATION_DESCRIPTOR.
Invalid descriptor length for classSpecInterfaceDescriptor
Invalid H264 Encoding Unit for VIDEO_SUBCLASS_CONTROL
Invalid InputHeader for VIDEO_SUBCLASS_STREAMING
Invalid UNCOMPRESSED Format for VIDEO_SUBCLASS_STREAMING
Invalid Still Image Frame for VIDEO_SUBCLASS_STREAMING
Invalid Mpeg2TS Format for VIDEO_SUBCLASS_STREAMING
Invalid FrameBased Frame for VIDEO_SUBCLASS_STREAMING
Invalid Stream Based Format for VIDEO_SUBCLASS_STREAMING
SkipCameraEnumeration     InterruptReissueLimit
CacheUVCControl  MsxuControlBitmask  SensorCameraMode  UVCFLAGS
```

这是一份**按 UVC 子类分类的描述符校验清单**：控制子类（H264 编码单元）、流式子类
（未压缩/静态图像/Mpeg2TS/帧基/流基格式）、以及 InputHeader 校验。

## 4. 判断

UVC 摄像头类驱动（KS 滤镜 + USB 视频）：

1. 用 KsInitializeDriver / KsCreateFilterFactory 建 KS 滤镜工厂，把摄像头暴露成 KS 滤镜；
2. 解析 UVC 配置描述符，按子类逐项校验（串表就是这张校验表的错误文案）；
3. 视频流取帧走 USBD 端点 + 计数worker（KsRegisterCountedWorker）；
4. 请求取消走 IoCsq 取消安全队列；
5. 通过 IoGetDeviceInterfaceAlias 暴露多个接口别名（捕获/预览等）；
6. 电源设置回调响应系统功耗策略；
7. SensorCameraMode / UVCFLAGS / MsxuControlBitmask 是传感器模式与厂商扩展控制位。

## 5. 已知缺口

- UVC 描述符结构的逐字段校验顺序
- KS 引脚与流指针的调度细节
- MJPEG/H264 帧解析与同步
- 厂商扩展控制（MsxuControlBitmask）语义
- WMI 数据块

## 6. 重写状态

已落地 src/usbvideo/usbvideo.c：KS 滤镜工厂注册骨架（Ks* 原型本地声明）+ IoCsq 取消安全队列 +
UVC 描述符校验器（按子类分派）+ 设备接口别名 + 电源设置回调 + 计数 worker 桩；编译检查通过，0 警告。
骨架级（272 KB 只取主干）。