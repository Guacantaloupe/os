/*
 * powrprof.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 139, forwarders 0
 */

typedef struct _POWRPROF_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} POWRPROF_EXPORT;

const char* const g_POWRPROF_ModuleName = "powrprof.dll";

const POWRPROF_EXPORT g_POWRPROF_Exports[] = {
    { "CallNtPowerInformation", 0 },
    { "CanUserWritePwrScheme", 0 },
    { "DeletePwrScheme", 0 },
    { "DevicePowerClose", 0 },
    { "DevicePowerEnumDevices", 0 },
    { "DevicePowerOpen", 0 },
    { "DevicePowerSetDeviceState", 0 },
    { "EnumPwrSchemes", 0 },
    { "GUIDFormatToGlobalPowerPolicy", 0 },
    { "GUIDFormatToPowerPolicy", 0 },
    { "GetActivePwrScheme", 0 },
    { "GetCurrentPowerPolicies", 0 },
    { "GetPwrCapabilities", 0 },
    { "GetPwrDiskSpindownRange", 0 },
    { "IsAdminOverrideActive", 0 },
    { "IsPwrHibernateAllowed", 0 },
    { "IsPwrShutdownAllowed", 0 },
    { "IsPwrSuspendAllowed", 0 },
    { "LoadCurrentPwrScheme", 0 },
    { "MergeLegacyPwrScheme", 0 },
    { "PowerApplyPowerRequestOverride", 0 },
    { "PowerApplySettingChanges", 0 },
    { "PowerCanRestoreIndividualDefaultPowerScheme", 0 },
    { "PowerCleanupOverrides", 0 },
    { "PowerClearUserAwayPrediction", 0 },
    { "PowerCloseEnvironmentalMonitor", 0 },
    { "PowerCloseLimitsMitigation", 0 },
    { "PowerCloseLimitsPolicy", 0 },
    { "PowerCreatePossibleSetting", 0 },
    { "PowerCreateSetting", 0 },
    { "PowerDebugDifPowerPolicies", 0 },
    { "PowerDebugDifSystemPowerPolicies", 0 },
    { "PowerDebugDumpPowerPolicy", 0 },
    { "PowerDebugDumpPowerScheme", 0 },
    { "PowerDebugDumpSystemPowerCapabilities", 0 },
    { "PowerDebugDumpSystemPowerPolicy", 0 },
    { "PowerDeleteScheme", 0 },
    { "PowerDeterminePlatformRole", 0 },
    { "PowerDeterminePlatformRoleEx", 0 },
    { "PowerDuplicateScheme", 0 },
    { "PowerEnumerate", 0 },
    { "PowerEnumerateSettings", 0 },
    { "PowerGetActiveScheme", 0 },
    { "PowerGetActualOverlayScheme", 0 },
    { "PowerGetAdaptiveStandbyDiagnostics", 0 },
    { "PowerGetEffectiveOverlayScheme", 0 },
    { "PowerGetOverlaySchemes", 0 },
    { "PowerGetProfiles", 0 },
    { "PowerGetUserAwayMinPredictionConfidence", 0 },
    { "PowerGetUserConfiguredACPowerMode", 0 },
    { "PowerGetUserConfiguredDCPowerMode", 0 },
    { "PowerImportPowerScheme", 0 },
    { "PowerInformationWithPrivileges", 0 },
    { "PowerIsSettingRangeDefined", 0 },
    { "PowerOpenSystemPowerKey", 0 },
    { "PowerOpenUserPowerKey", 0 },
    { "PowerPolicyToGUIDFormat", 0 },
    { "PowerReadACDefaultIndex", 0 },
    { "PowerReadACValue", 0 },
    { "PowerReadACValueIndex", 0 },
    { "PowerReadACValueIndexEx", 0 },
    { "PowerReadDCDefaultIndex", 0 },
    { "PowerReadDCValue", 0 },
    { "PowerReadDCValueIndex", 0 },
    { "PowerReadDCValueIndexEx", 0 },
    { "PowerReadDescription", 0 },
    { "PowerReadFriendlyName", 0 },
    { "PowerReadIconResourceSpecifier", 0 },
    { "PowerReadPossibleDescription", 0 },
    { "PowerReadPossibleFriendlyName", 0 },
    { "PowerReadPossibleValue", 0 },
    { "PowerReadProfileAlias", 0 },
    { "PowerReadSecurityDescriptor", 0 },
    { "PowerReadSettingAttributes", 0 },
    { "PowerReadValueIncrement", 0 },
    { "PowerReadValueMax", 0 },
    { "PowerReadValueMin", 0 },
    { "PowerReadValueUnitsSpecifier", 0 },
    { "PowerReapplyActiveScheme", 0 },
    { "PowerRefreshProfileSettings", 0 },
    { "PowerRegisterEnvironmentalMonitor", 0 },
    { "PowerRegisterForEffectivePowerModeNotifications", 0 },
    { "PowerRegisterLimitsMitigation", 0 },
    { "PowerRegisterLimitsPolicy", 0 },
    { "PowerRegisterSuspendResumeNotification", 0 },
    { "PowerRemovePowerSetting", 0 },
    { "PowerReplaceDefaultPowerSchemes", 0 },
    { "PowerReportLimitsEvent", 0 },
    { "PowerReportThermalEvent", 0 },
    { "PowerRestoreACDefaultIndex", 0 },
    { "PowerRestoreACProfileIndex", 0 },
    { "PowerRestoreDCDefaultIndex", 0 },
    { "PowerRestoreDCProfileIndex", 0 },
    { "PowerRestoreDefaultPowerSchemes", 0 },
    { "PowerRestoreIndividualDefaultPowerScheme", 0 },
    { "PowerSetActiveOverlayScheme", 0 },
    { "PowerSetActiveScheme", 0 },
    { "PowerSetAlsBrightnessOffset", 0 },
    { "PowerSetBrightnessAndTransitionTimes", 0 },
    { "PowerSetUserAwayPrediction", 0 },
    { "PowerSetUserConfiguredACPowerMode", 0 },
    { "PowerSetUserConfiguredDCPowerMode", 0 },
    { "PowerSettingAccessCheck", 0 },
    { "PowerSettingAccessCheckEx", 0 },
    { "PowerSettingRegisterNotification", 0 },
    { "PowerSettingRegisterNotificationEx", 0 },
    { "PowerSettingUnregisterNotification", 0 },
    { "PowerUnregisterFromEffectivePowerModeNotifications", 0 },
    { "PowerUnregisterSuspendResumeNotification", 0 },
    { "PowerUpdateEnvironmentalMonitorState", 0 },
    { "PowerUpdateEnvironmentalMonitorThresholds", 0 },
    { "PowerUpdateLimitsMitigation", 0 },
    { "PowerWriteACDefaultIndex", 0 },
    { "PowerWriteACProfileIndex", 0 },
    { "PowerWriteACValueIndex", 0 },
    { "PowerWriteDCDefaultIndex", 0 },
    { "PowerWriteDCProfileIndex", 0 },
    { "PowerWriteDCValueIndex", 0 },
    { "PowerWriteDescription", 0 },
    { "PowerWriteFriendlyName", 0 },
    { "PowerWriteIconResourceSpecifier", 0 },
    { "PowerWritePossibleDescription", 0 },
    { "PowerWritePossibleFriendlyName", 0 },
    { "PowerWritePossibleValue", 0 },
    { "PowerWriteSecurityDescriptor", 0 },
    { "PowerWriteSettingAttributes", 0 },
    { "PowerWriteValueIncrement", 0 },
    { "PowerWriteValueMax", 0 },
    { "PowerWriteValueMin", 0 },
    { "PowerWriteValueUnitsSpecifier", 0 },
    { "ReadGlobalPwrPolicy", 0 },
    { "ReadProcessorPwrScheme", 0 },
    { "ReadPwrScheme", 0 },
    { "SetActivePwrScheme", 0 },
    { "SetSuspendState", 0 },
    { "ValidatePowerPolicies", 0 },
    { "WriteGlobalPwrPolicy", 0 },
    { "WriteProcessorPwrScheme", 0 },
    { "WritePwrScheme", 0 },
};

const int g_POWRPROF_ExportCount = (int)(sizeof(g_POWRPROF_Exports) / sizeof(g_POWRPROF_Exports[0]));
/* ================================================================== */
/* Part 2: CallNtPowerInformation - the level dispatcher.              */
/*                                                                     */
/* MEASURED (output buffer non-NULL, input buffer NULL):               */
/*                                                                     */
/*   level 0,1,2,3,6  -> 0xC000000D INVALID_PARAMETER at EVERY size    */
/*                       (these levels need an INPUT buffer)           */
/*   level 4          -> size 0: 0xC000000D                            */
/*                       size 4..64: 0xC0000023 BUFFER_TOO_SMALL       */
/*                       size 128+: SUCCESS                            */
/*   level 5          -> size 0: 0xC000000D                            */
/*                       size 4..16: 0xC0000023                        */
/*                       size 64+: SUCCESS                             */
/*   level 4 with a non-NULL input -> 0xC0000061 PRIVILEGE_NOT_HELD    */
/*                                                                     */
/* THREE DISTINCT FAILURE CODES FOR THREE DISTINCT REASONS, plus a      */
/* size-0 case that pre-empts all of them. The thresholds are the sizes */
/* of the output structures; the harness walks every size from 0 to 200 */
/* so that a wrong threshold shows up as an exact first-mismatch size.  */
/* ================================================================== */

#define PWR_STATUS_SUCCESS            0x00000000ul
#define PWR_STATUS_INVALID_PARAMETER  0xC000000Dul
#define PWR_STATUS_BUFFER_TOO_SMALL   0xC0000023ul
#define PWR_STATUS_PRIVILEGE_NOT_HELD 0xC0000061ul

/*
 * MEASURED by walking every size from 0 to 200 - and my first guess (124 and 48, the struct sizes I expected) was
 * wrong at BOTH levels. The harness reported the exact first mismatching size for each, which is why it walks the
 * whole range instead of sampling: 76 and 32 are not numbers anyone would have guessed.
 */
#define PWR_LEVEL4_MIN_OUTPUT  76ul
#define PWR_LEVEL5_MIN_OUTPUT  32ul

unsigned long
PwrCallPowerInformation(unsigned long Level, const void* Input, unsigned long InputLength,
                        void* Output, unsigned long OutputLength)
{
    (void)InputLength;
    /* MEASURED: a zero-length output buffer is rejected before anything else. */
    if (OutputLength == 0 || Output == 0) {
        return PWR_STATUS_INVALID_PARAMETER;
    }
    switch (Level) {
    case 4:
        if (Input != 0) {
            /* Asking for the capabilities WITH an input buffer goes down a privileged path. */
            return PWR_STATUS_PRIVILEGE_NOT_HELD;
        }
        if (OutputLength < PWR_LEVEL4_MIN_OUTPUT) {
            return PWR_STATUS_BUFFER_TOO_SMALL;
        }
        return PWR_STATUS_SUCCESS;
    case 5:
        if (OutputLength < PWR_LEVEL5_MIN_OUTPUT) {
            return PWR_STATUS_BUFFER_TOO_SMALL;
        }
        return PWR_STATUS_SUCCESS;
    default:
        /* Every other level tested wants an input buffer, and NULL is not one. */
        return PWR_STATUS_INVALID_PARAMETER;
    }
}
