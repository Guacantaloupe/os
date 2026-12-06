/*
 * systemeventsbrokerclient.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 54, forwarders 0, EAT slots 54, ordinal-only 0
 */

typedef struct _SYSTEMEVENTSBROKERCLIENT_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} SYSTEMEVENTSBROKERCLIENT_EXPORT;

const char* const g_SYSTEMEVENTSBROKERCLIENT_ModuleName = "systemeventsbrokerclient.dll";
const int g_SYSTEMEVENTSBROKERCLIENT_NamedCount = 54;
const int g_SYSTEMEVENTSBROKERCLIENT_SlotCount = 54;

const SYSTEMEVENTSBROKERCLIENT_EXPORT g_SYSTEMEVENTSBROKERCLIENT_Exports[] = {
    { "SebCancelEvent", 0 },
    { "SebCreateApplicationTriggerEvent", 0 },
    { "SebCreateAuthenticatorDeviceAuthEvent", 0 },
    { "SebCreateBackgroundDownloadEvent", 0 },
    { "SebCreateBackgroundDownloadEventEx", 0 },
    { "SebCreateBackgroundTransferCompletionEvent", 0 },
    { "SebCreateBroadcastNotificationEvent", 0 },
    { "SebCreateCachedFileUpdatedEvent", 0 },
    { "SebCreateCalendarNotificationEvent", 0 },
    { "SebCreateCallBlockedNotificationEvent", 0 },
    { "SebCreateCallOriginDataRequestedEvent", 0 },
    { "SebCreateChatNotificationEvent", 0 },
    { "SebCreateCommunicationBlockingAppSetAsActiveEvent", 0 },
    { "SebCreateContactNotificationEvent", 0 },
    { "SebCreateContentPrefetchEvent", 0 },
    { "SebCreateDeviceServicingEvent", 0 },
    { "SebCreateDeviceUseEvent", 0 },
    { "SebCreateDisplayOnEvent", 0 },
    { "SebCreateEmailNotificationEvent", 0 },
    { "SebCreateInfrastructureConditionEvent", 0 },
    { "SebCreateKnownFoldersChangedEvent", 0 },
    { "SebCreateLockScreenAppAddedEvent", 0 },
    { "SebCreateLockScreenAppRemovedEvent", 0 },
    { "SebCreateMediaProcessingTriggerEvent", 0 },
    { "SebCreateMessageInterceptNotificationEvent", 0 },
    { "SebCreateMobileBroadbandEvent", 0 },
    { "SebCreateNetOperatorHotSpotAuthEvent", 0 },
    { "SebCreateOEMPreInstallEvent", 0 },
    { "SebCreatePowerStateChangeEvent", 0 },
    { "SebCreateRcsEndUserMessageNotificationEvent", 0 },
    { "SebCreateSessionConnectedEvent", 0 },
    { "SebCreateTelephonyEvent", 0 },
    { "SebCreateUnconstrainedBackgroundDownloadEvent", 0 },
    { "SebCreateUserPresentEvent", 0 },
    { "SebDeleteEvent", 0 },
    { "SebEnumerateEvents", 0 },
    { "SebEnumerateEventsByType", 0 },
    { "SebEnumerateEventsByTypeEx", 0 },
    { "SebGetStatusStateName", 0 },
    { "SebQueryEventData", 0 },
    { "SebQueryEventPackage", 0 },
    { "SebRegisterPrivateEvent", 0 },
    { "SebRegisterWellKnownEvent", 0 },
    { "SebRegisterWellKnownFilteredEvent", 0 },
    { "SebSignalApplicationTriggerEvent", 0 },
    { "SebSignalBackgroundDownloadEvent", 0 },
    { "SebSignalBackgroundTransferCompletionEvent", 0 },
    { "SebSignalDeviceEvent", 0 },
    { "SebSignalEvent", 0 },
    { "SebSignalLevelEvent", 0 },
    { "SebSignalMediaProcessingTriggerEvent", 0 },
    { "SebSignalOEMPreInstallEvent", 0 },
    { "SebSignalSyncEvent", 0 },
    { "SebSignalSyncEventEx", 0 },
};

const int g_SYSTEMEVENTSBROKERCLIENT_ExportCount = 54;
