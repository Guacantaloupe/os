/*
 * reagent.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 80, forwarders 0, EAT slots 80, ordinal-only 0
 */

typedef struct _REAGENT_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} REAGENT_EXPORT;

const char* const g_REAGENT_ModuleName = "reagent.dll";
const int g_REAGENT_NamedCount = 80;
const int g_REAGENT_SlotCount = 80;

const REAGENT_EXPORT g_REAGENT_Exports[] = {
    { "WinRECheckGuid", 0 },
    { "WinREUpdateWinREHash", 0 },
    { "WinREUseNewPBRImage", 0 },
    { "WinRE_Generalize", 0 },
    { "WinRE_Specialize", 0 },
    { "WinRE_Specialize_Offline", 0 },
    { "WinReAddTrustedBootApp", 0 },
    { "WinReClearAllSettings", 0 },
    { "WinReClearBootApp", 0 },
    { "WinReClearError", 0 },
    { "WinReClearOemImagePath", 0 },
    { "WinReClearRecoveryTestMode", 0 },
    { "WinReClearSetting", 0 },
    { "WinReClearSettingEx", 0 },
    { "WinReConfigureTask", 0 },
    { "WinReConstructWinRe", 0 },
    { "WinReCopyDiagnosticFiles", 0 },
    { "WinReCopyLogFilesToRamdisk", 0 },
    { "WinReCreateLogInstance", 0 },
    { "WinReCreateLogInstanceEx", 0 },
    { "WinReDeleteLogFiles", 0 },
    { "WinReDumpSettings", 0 },
    { "WinReGetConfig", 0 },
    { "WinReGetCustomization", 0 },
    { "WinReGetError", 0 },
    { "WinReGetLogDirPath", 0 },
    { "WinReGetManagedSetting", 0 },
    { "WinReGetRecoveryTestMode", 0 },
    { "WinReGetSetting", 0 },
    { "WinReGetTrustedBootApps", 0 },
    { "WinReGetWIMInfo", 0 },
    { "WinReGetWimVersion", 0 },
    { "WinReHashBootApp", 0 },
    { "WinReHashWimFile", 0 },
    { "WinReInitiateOfflineScanning", 0 },
    { "WinReInstall", 0 },
    { "WinReInstallOnTargetOS", 0 },
    { "WinReInstallOnTargetOSEx", 0 },
    { "WinReInstallTarget", 0 },
    { "WinReIsInstalledOnSystemPartition", 0 },
    { "WinReIsSettingManaged", 0 },
    { "WinReIsWimBootEnabled", 0 },
    { "WinReIsWinPE", 0 },
    { "WinReOobeInstall", 0 },
    { "WinReOpenLogInstance", 0 },
    { "WinRePostBCDRepair", 0 },
    { "WinReQueueRecoveryBoot", 0 },
    { "WinReRegisterRecoveryBoot", 0 },
    { "WinReReinstall", 0 },
    { "WinReRemoveTrustedBootApp", 0 },
    { "WinReRepair", 0 },
    { "WinReRepairEx", 0 },
    { "WinReRestoreConfigAfterPBR", 0 },
    { "WinReRestoreLogFiles", 0 },
    { "WinReSetBootApp", 0 },
    { "WinReSetConfig", 0 },
    { "WinReSetCustomization", 0 },
    { "WinReSetError", 0 },
    { "WinReSetNarratorScheduled", 0 },
    { "WinReSetRecoveryAction", 0 },
    { "WinReSetRecoveryTestMode", 0 },
    { "WinReSetSetting", 0 },
    { "WinReSetSettingEx", 0 },
    { "WinReSetSettings", 0 },
    { "WinReSetTriggerFile", 0 },
    { "WinReSetupBackupWinRE", 0 },
    { "WinReSetupCheckWinRE", 0 },
    { "WinReSetupInstall", 0 },
    { "WinReSetupMigrateData", 0 },
    { "WinReSetupMigrateOEMTools", 0 },
    { "WinReSetupRemoveWinRE", 0 },
    { "WinReSetupRestoreWinREEx", 0 },
    { "WinReSetupSaveWinREPartitionInfo", 0 },
    { "WinReSetupSetImage", 0 },
    { "WinReUnInstall", 0 },
    { "WinReUpdateLogInstance", 0 },
    { "WinReValidateRecoveryWim", 0 },
    { "WinReValidateWimFile", 0 },
    { "winreFindInstallMedia", 0 },
    { "winreGetBinaryArch", 0 },
};

const int g_REAGENT_ExportCount = 80;
