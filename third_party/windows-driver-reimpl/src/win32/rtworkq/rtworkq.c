/*
 * rtworkq.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 37, forwarders 0, EAT slots 37, ordinal-only 0
 */

typedef struct _RTWORKQ_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} RTWORKQ_EXPORT;

const char* const g_RTWORKQ_ModuleName = "rtworkq.dll";
const int g_RTWORKQ_NamedCount = 37;
const int g_RTWORKQ_SlotCount = 37;

const RTWORKQ_EXPORT g_RTWORKQ_Exports[] = {
    { "RtwqAddPeriodicCallback", 0 },
    { "RtwqAllocateSerialWorkQueue", 0 },
    { "RtwqAllocateWorkQueue", 0 },
    { "RtwqBeginRegisterWorkQueueWithMMCSS", 0 },
    { "RtwqBeginUnregisterWorkQueueWithMMCSS", 0 },
    { "RtwqCancelDeadline", 0 },
    { "RtwqCancelWorkItem", 0 },
    { "RtwqCreateAsyncResult", 0 },
    { "RtwqDebugGetOutstandingRefs", 0 },
    { "RtwqDebugSetCleanShutdown", 0 },
    { "RtwqEndRegisterWorkQueueWithMMCSS", 0 },
    { "RtwqEndUnregisterWorkQueueWithMMCSS", 0 },
    { "RtwqGetPlatform", 0 },
    { "RtwqGetWorkQueueMMCSSClass", 0 },
    { "RtwqGetWorkQueueMMCSSPriority", 0 },
    { "RtwqGetWorkQueueMMCSSTaskId", 0 },
    { "RtwqInvokeCallback", 0 },
    { "RtwqJoinWorkQueue", 0 },
    { "RtwqLockPlatform", 0 },
    { "RtwqLockSharedWorkQueue", 0 },
    { "RtwqLockWorkQueue", 0 },
    { "RtwqPutWaitingWorkItem", 0 },
    { "RtwqPutWorkItem", 0 },
    { "RtwqRegisterPlatformEvents", 0 },
    { "RtwqRegisterPlatformWithMMCSS", 0 },
    { "RtwqRemovePeriodicCallback", 0 },
    { "RtwqScheduleWorkItem", 0 },
    { "RtwqSetDeadline", 0 },
    { "RtwqSetDeadline2", 0 },
    { "RtwqSetLongRunning", 0 },
    { "RtwqShutdown", 0 },
    { "RtwqStartup", 0 },
    { "RtwqUnjoinWorkQueue", 0 },
    { "RtwqUnlockPlatform", 0 },
    { "RtwqUnlockWorkQueue", 0 },
    { "RtwqUnregisterPlatformEvents", 0 },
    { "RtwqUnregisterPlatformFromMMCSS", 0 },
};

const int g_RTWORKQ_ExportCount = 37;
