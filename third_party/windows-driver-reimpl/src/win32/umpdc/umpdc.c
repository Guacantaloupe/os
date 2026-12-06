/*
 * umpdc.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 49, forwarders 0, EAT slots 49, ordinal-only 0
 */

typedef struct _UMPDC_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} UMPDC_EXPORT;

const char* const g_UMPDC_ModuleName = "umpdc.dll";
const int g_UMPDC_NamedCount = 49;
const int g_UMPDC_SlotCount = 49;

const UMPDC_EXPORT g_UMPDC_Exports[] = {
    { "PdcAcquireRwLockExclusive", 0 },
    { "PdcActivationClientActivityRequest", 0 },
    { "PdcActivationClientRegister", 0 },
    { "PdcActivationClientUnregister", 0 },
    { "PdcAllocate", 0 },
    { "PdcFree", 0 },
    { "PdcNotificationClientAcknowledge", 0 },
    { "PdcNotificationClientRegister", 0 },
    { "PdcNotificationClientUnregister", 0 },
    { "PdcPortClose", 0 },
    { "PdcPortOpen", 0 },
    { "PdcPortSendMessage", 0 },
    { "PdcPortSendMessageSynchronously", 0 },
    { "PdcPpmProfileClientRegister", 0 },
    { "PdcPpmProfileClientUnregister", 0 },
    { "PdcPpmProfileDisable", 0 },
    { "PdcPpmProfileEnable", 0 },
    { "PdcReleaseRwLockExclusive", 0 },
    { "PdcResiliencyClientAcknowledge", 0 },
    { "PdcResiliencyClientRegister", 0 },
    { "PdcResiliencyClientUnregister", 0 },
    { "PdcRwLockInitialize", 0 },
    { "PdcSignalClientPulse", 0 },
    { "PdcSignalClientRegister", 0 },
    { "PdcSignalClientSetActive", 0 },
    { "PdcSignalClientUnregister", 0 },
    { "PdcSleep", 0 },
    { "PdcTaskClientRegister", 0 },
    { "PdcTaskClientRequest", 0 },
    { "PdcTaskClientUnregister", 0 },
    { "Pdcv2ActivationClientActivate", 0 },
    { "Pdcv2ActivationClientDeactivate", 0 },
    { "Pdcv2ActivationClientRegister", 0 },
    { "Pdcv2ActivationClientRenewActivation", 0 },
    { "Pdcv2ActivationClientSetBrokeredProcessId", 0 },
    { "Pdcv2ActivationClientUnregister", 0 },
    { "SleepstudyHelperBlockerActiveDereference", 0 },
    { "SleepstudyHelperBlockerActiveReference", 0 },
    { "SleepstudyHelperBuildBlocker", 0 },
    { "SleepstudyHelperCreateBlockerFromGuid", 0 },
    { "SleepstudyHelperCreateLibrary", 0 },
    { "SleepstudyHelperCreateLibraryEx", 0 },
    { "SleepstudyHelperDestroyBlocker", 0 },
    { "SleepstudyHelperDestroyBlockerBuilder", 0 },
    { "SleepstudyHelperDestroyLibrary", 0 },
    { "SleepstudyHelperGetBlockerGuid", 0 },
    { "SleepstudyHelperSetBlockerFriendlyName", 0 },
    { "SleepstudyHelperSetBlockerParentHandle", 0 },
    { "SleepstudyHelperSetBlockerVisible", 0 },
};

const int g_UMPDC_ExportCount = 49;
