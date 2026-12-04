/*
 * kernelbase_exports.c - KernelBase: the whole export structure, 2,037 entries.
 *
 * WHY. Kernel32 forwards 211 of its exports INTO this library, so "what does KernelBase contain" is the next question
 * the dependency graph asks. The answer, extracted from the PE export directory and re-verified entry by entry:
 *
 *     2,037 named exports
 *         ~    are FORWARDERS onto api-ms-win-core-* contracts
 *         rest are REAL CODE inside the KernelBase image
 *
 * The harness checks every row two ways: a forwarder must resolve to the address of the function it names, and every
 * local entry must resolve to code INSIDE the KernelBase image (base <= addr < base + SizeOfImage).
 */

typedef struct _KBASE_EXPORT {
    const char* Name;
    const char* ForwardTarget;   /* "DLL.Function", or 0 when the code lives in KernelBase itself */
} KBASE_EXPORT;

const char* const g_kernelbaseModuleName = "KernelBase.dll";

const KBASE_EXPORT g_kernelbaseExports[] = {
    { "AccessCheck", 0 },
    { "AccessCheckAndAuditAlarmW", 0 },
    { "AccessCheckByType", 0 },
    { "AccessCheckByTypeAndAuditAlarmW", 0 },
    { "AccessCheckByTypeResultList", 0 },
    { "AccessCheckByTypeResultListAndAuditAlarmByHandleW", 0 },
    { "AccessCheckByTypeResultListAndAuditAlarmW", 0 },
    { "AcquireSRWLockExclusive", "NTDLL.RtlAcquireSRWLockExclusive" },
    { "AcquireSRWLockShared", "NTDLL.RtlAcquireSRWLockShared" },
    { "AcquireStateLock", 0 },
    { "ActivateActCtx", 0 },
    { "AddAccessAllowedAce", 0 },
    { "AddAccessAllowedAceEx", 0 },
    { "AddAccessAllowedObjectAce", 0 },
    { "AddAccessDeniedAce", 0 },
    { "AddAccessDeniedAceEx", 0 },
    { "AddAccessDeniedObjectAce", 0 },
    { "AddAce", 0 },
    { "AddAuditAccessAce", 0 },
    { "AddAuditAccessAceEx", 0 },
    { "AddAuditAccessObjectAce", 0 },
    { "AddConsoleAliasA", 0 },
    { "AddConsoleAliasW", 0 },
    { "AddDependencyToProcessPackageGraph", 0 },
    { "AddDllDirectory", 0 },
    { "AddExtensionProgId", 0 },
    { "AddMandatoryAce", 0 },
    { "AddPackageDependency", 0 },
    { "AddPackageDependency2", 0 },
    { "AddPackageNameAliasesByPackageDependency", 0 },
    { "AddPackageNameAliasesByPackageFullName", 0 },
    { "AddRefActCtx", 0 },
    { "AddResourceAttributeAce", 0 },
    { "AddSIDToBoundaryDescriptor", 0 },
    { "AddScopedPolicyIDAce", 0 },
    { "AddVectoredContinueHandler", "NTDLL.RtlAddVectoredContinueHandler" },
    { "AddVectoredExceptionHandler", "NTDLL.RtlAddVectoredExceptionHandler" },
    { "AdjustTokenGroups", 0 },
    { "AdjustTokenPrivileges", 0 },
    { "AllocConsole", 0 },
    { "AllocConsoleWithOptions", 0 },
    { "AllocateAndInitializeSid", 0 },
    { "AllocateLocallyUniqueId", 0 },
    { "AllocateUserPhysicalPages", 0 },
    { "AllocateUserPhysicalPages2", 0 },
    { "AllocateUserPhysicalPagesNuma", 0 },
    { "AppContainerDeriveSidFromMoniker", 0 },
    { "AppContainerFreeMemory", 0 },
    { "AppContainerLookupDisplayNameMrtReference", 0 },
    { "AppContainerLookupMoniker", 0 },
    { "AppContainerRegisterSid", 0 },
    { "AppContainerUnregisterSid", 0 },
    { "AppPolicyGetClrCompat", 0 },
    { "AppPolicyGetCreateFileAccess", 0 },
    { "AppPolicyGetLifecycleManagement", 0 },
    { "AppPolicyGetMediaFoundationCodecLoading", 0 },
    { "AppPolicyGetProcessTerminationMethod", 0 },
    { "AppPolicyGetShowDeveloperDiagnostic", 0 },
    { "AppPolicyGetThreadInitializationType", 0 },
    { "AppPolicyGetWindowingModel", 0 },
    { "AppXCheckPplSupport", 0 },
    { "AppXFreeMemory", 0 },
    { "AppXGetApplicationData", 0 },
    { "AppXGetDevelopmentMode", 0 },
    { "AppXGetOSMaxVersionTested", 0 },
    { "AppXGetOSMinVersion", 0 },
    { "AppXGetPackageCapabilities", 0 },
    { "AppXGetPackageSid", 0 },
    { "AppXLookupDisplayName", 0 },
    { "AppXLookupMoniker", 0 },
    { "AppXPostSuccessExtension", 0 },
    { "AppXPreCreationExtension", 0 },
    { "AppXReleaseAppXContext", 0 },
    { "AppXUpdatePackageCapabilities", 0 },
    { "ApplicationUserModelIdFromProductId", 0 },
    { "AreAllAccessesGranted", 0 },
    { "AreAnyAccessesGranted", 0 },
    { "AreExternalFeatureDependenciesEnabled", 0 },
    { "AreFileApisANSI", 0 },
    { "AreShortNamesEnabled", 0 },
    { "AreThereVisibleLogoffScriptsInternal", 0 },
    { "AreThereVisibleShutdownScriptsInternal", 0 },
    { "ArmFeatureUsageSubscriberFlushNotification", 0 },
    { "AttachConsole", 0 },
    { "BaseCheckAppcompatCache", 0 },
    { "BaseCheckAppcompatCacheEx", 0 },
    { "BaseCleanupAppcompatCacheSupport", 0 },
    { "BaseDllFreeResourceId", 0 },
    { "BaseDllMapResourceIdW", 0 },
    { "BaseDumpAppcompatCache", 0 },
    { "BaseFlushAppcompatCache", 0 },
    { "BaseFormatObjectAttributes", 0 },
    { "BaseFreeAppCompatDataForProcess", 0 },
    { "BaseGetConsoleReference", 0 },
    { "BaseGetNamedObjectDirectory", 0 },
    { "BaseInitAppcompatCacheSupport", 0 },
    { "BaseIsAppcompatInfrastructureDisabled", 0 },
    { "BaseMarkFileForDelete", 0 },
    { "BaseReadAppCompatDataForProcess", 0 },
    { "BaseUpdateAppcompatCache", 0 },
    { "BasepAdjustObjectAttributesForPrivateNamespace", 0 },
    { "BasepCopyFileCallback", 0 },
    { "BasepCopyFileExW", 0 },
    { "BasepNotifyTrackingService", 0 },
    { "Beep", 0 },
    { "BuildIoRingCancelRequest", 0 },
    { "BuildIoRingFlushFile", 0 },
    { "BuildIoRingReadFile", 0 },
    { "BuildIoRingReadFileScatter", 0 },
    { "BuildIoRingRegisterBuffers", 0 },
    { "BuildIoRingRegisterFileHandles", 0 },
    { "BuildIoRingWriteFile", 0 },
    { "BuildIoRingWriteFileGather", 0 },
    { "CLOSE_LOCAL_HANDLE_INTERNAL", 0 },
    { "CallEnclave", 0 },
    { "CallNamedPipeW", 0 },
    { "CallbackMayRunLong", 0 },
    { "CancelIo", 0 },
    { "CancelIoEx", 0 },
    { "CancelSynchronousIo", 0 },
    { "CancelThreadpoolIo", "NTDLL.TpCancelAsyncIoOperation" },
    { "CancelWaitableTimer", 0 },
    { "CeipIsOptedIn", 0 },
    { "ChangeTimerQueueTimer", 0 },
    { "CharLowerA", 0 },
    { "CharLowerBuffA", 0 },
    { "CharLowerBuffW", 0 },
    { "CharLowerW", 0 },
    { "CharNextA", 0 },
    { "CharNextExA", 0 },
    { "CharNextW", 0 },
    { "CharPrevA", 0 },
    { "CharPrevExA", 0 },
    { "CharPrevW", 0 },
    { "CharUpperA", 0 },
    { "CharUpperBuffA", 0 },
    { "CharUpperBuffW", 0 },
    { "CharUpperW", 0 },
    { "CheckAllowDecryptedRemoteDestinationPolicy", 0 },
    { "CheckGroupPolicyEnabled", 0 },
    { "CheckIfStateChangeNotificationExists", 0 },
    { "CheckIsMSIXPackage", 0 },
    { "CheckRemoteDebuggerPresent", 0 },
    { "CheckTokenCapability", 0 },
    { "CheckTokenMembership", 0 },
    { "CheckTokenMembershipEx", 0 },
    { "ChrCmpIA", 0 },
    { "ChrCmpIW", 0 },
    { "ClearCommBreak", 0 },
    { "ClearCommError", 0 },
    { "CloseHandle", 0 },
    { "CloseIoRing", 0 },
    { "ClosePackageInfo", 0 },
    { "ClosePrivateNamespace", 0 },
    { "ClosePseudoConsole", 0 },
    { "CloseState", 0 },
    { "CloseStateAtom", 0 },
    { "CloseStateChangeNotification", 0 },
    { "CloseStateContainer", 0 },
    { "CloseStateLock", 0 },
    { "CloseThreadpool", "NTDLL.TpReleasePool" },
    { "CloseThreadpoolCleanupGroup", "NTDLL.TpReleaseCleanupGroup" },
    { "CloseThreadpoolCleanupGroupMembers", "NTDLL.TpReleaseCleanupGroupMembers" },
    { "CloseThreadpoolIo", "NTDLL.TpReleaseIoCompletion" },
    { "CloseThreadpoolTimer", "NTDLL.TpReleaseTimer" },
    { "CloseThreadpoolWait", "NTDLL.TpReleaseWait" },
    { "CloseThreadpoolWork", "NTDLL.TpReleaseWork" },
    { "CommandLineToArgvW", 0 },
    { "CommitStateAtom", 0 },
    { "CompareFileTime", 0 },
    { "CompareObjectHandles", 0 },
    { "CompareStringA", 0 },
    { "CompareStringEx", 0 },
    { "CompareStringOrdinal", 0 },
    { "CompareStringW", 0 },
    { "ConnectNamedPipe", 0 },
    { "ContinueDebugEvent", 0 },
    { "ConvertAuxiliaryCounterToPerformanceCounter", 0 },
    { "ConvertDefaultLocale", 0 },
    { "ConvertFiberToThread", 0 },
    { "ConvertPerformanceCounterToAuxiliaryCounter", 0 },
    { "ConvertThreadToFiber", 0 },
    { "ConvertThreadToFiberEx", 0 },
    { "ConvertToAutoInheritPrivateObjectSecurity", 0 },
    { "CopyContext", 0 },
    { "CopyFile2", 0 },
    { "CopyFileExW", 0 },
    { "CopyFileFromAppW", 0 },
    { "CopyFileW", 0 },
    { "CopyMemoryNonTemporal", "NTDLL.RtlCopyMemoryNonTemporal" },
    { "CopySid", 0 },
    { "CouldMultiUserAppsBehaviorBePossibleForPackage", 0 },
    { "CreateActCtxW", 0 },
    { "CreateAppContainerToken", 0 },
    { "CreateAppSiloToken", 0 },
    { "CreateBoundaryDescriptorW", 0 },
    { "CreateConsoleScreenBuffer", 0 },
    { "CreateDirectory2A", 0 },
    { "CreateDirectory2W", 0 },
    { "CreateDirectoryA", 0 },
    { "CreateDirectoryExW", 0 },
    { "CreateDirectoryFromAppW", 0 },
    { "CreateDirectoryW", 0 },
    { "CreateEnclave", 0 },
    { "CreateEventA", 0 },
    { "CreateEventExA", 0 },
    { "CreateEventExW", 0 },
    { "CreateEventW", 0 },
    { "CreateFiber", 0 },
    { "CreateFiberEx", 0 },
    { "CreateFile2", 0 },
    { "CreateFile2FromAppW", 0 },
    { "CreateFile3", 0 },
    { "CreateFileA", 0 },
    { "CreateFileFromAppW", 0 },
    { "CreateFileMapping2", 0 },
    { "CreateFileMappingFromApp", 0 },
    { "CreateFileMappingNumaW", 0 },
    { "CreateFileMappingW", 0 },
    { "CreateFileW", 0 },
    { "CreateHardLinkA", 0 },
    { "CreateHardLinkW", 0 },
    { "CreateIoCompletionPort", 0 },
    { "CreateIoRing", 0 },
    { "CreateMemoryResourceNotification", 0 },
    { "CreateMutexA", 0 },
    { "CreateMutexExA", 0 },
    { "CreateMutexExW", 0 },
    { "CreateMutexW", 0 },
    { "CreateNamedPipeW", 0 },
    { "CreatePipe", 0 },
    { "CreatePrivateNamespaceW", 0 },
    { "CreatePrivateObjectSecurity", 0 },
    { "CreatePrivateObjectSecurityEx", 0 },
    { "CreatePrivateObjectSecurityWithMultipleInheritance", 0 },
    { "CreateProcessA", 0 },
    { "CreateProcessAsUserA", 0 },
    { "CreateProcessAsUserW", 0 },
    { "CreateProcessInternalA", 0 },
    { "CreateProcessInternalW", 0 },
    { "CreateProcessW", 0 },
    { "CreatePseudoConsole", 0 },
    { "CreatePseudoConsoleAsUser", 0 },
    { "CreateRemoteThread", 0 },
    { "CreateRemoteThreadEx", 0 },
    { "CreateRestrictedToken", 0 },
    { "CreateSemaphoreExW", 0 },
    { "CreateSemaphoreW", 0 },
    { "CreateStateAtom", 0 },
    { "CreateStateChangeNotification", 0 },
    { "CreateStateContainer", 0 },
    { "CreateStateLock", 0 },
    { "CreateStateSubcontainer", 0 },
    { "CreateSymbolicLinkW", 0 },
    { "CreateThread", 0 },
    { "CreateThreadpool", 0 },
    { "CreateThreadpoolCleanupGroup", 0 },
    { "CreateThreadpoolIo", 0 },
    { "CreateThreadpoolTimer", 0 },
    { "CreateThreadpoolWait", 0 },
    { "CreateThreadpoolWork", 0 },
    { "CreateTimerQueue", 0 },
    { "CreateTimerQueueTimer", 0 },
    { "CreateWaitableTimerExW", 0 },
    { "CreateWaitableTimerW", 0 },
    { "CreateWellKnownSid", 0 },
    { "CtrlRoutine", 0 },
    { "CveEventWrite", 0 },
    { "DeactivateActCtx", 0 },
    { "DebugActiveProcess", 0 },
    { "DebugActiveProcessStop", 0 },
    { "DebugBreak", 0 },
    { "DecodePointer", "NTDLL.RtlDecodePointer" },
    { "DecodeRemotePointer", "NTDLL.RtlDecodeRemotePointer" },
    { "DecodeSystemPointer", "NTDLL.RtlDecodeSystemPointer" },
    { "DefineDosDeviceW", 0 },
    { "DelayLoadFailureHook", 0 },
    { "DelayLoadFailureHookLookup", 0 },
    { "DeleteAce", 0 },
    { "DeleteBoundaryDescriptor", 0 },
    { "DeleteCriticalSection", "NTDLL.RtlDeleteCriticalSection" },
    { "DeleteEnclave", 0 },
    { "DeleteFiber", 0 },
    { "DeleteFile2A", 0 },
    { "DeleteFile2W", 0 },
    { "DeleteFileA", 0 },
    { "DeleteFileFromAppW", 0 },
    { "DeleteFileW", 0 },
    { "DeletePackageDependency", 0 },
    { "DeletePersistedRegistryValue", 0 },
    { "DeleteProcThreadAttributeList", 0 },
    { "DeleteStateAtomValue", 0 },
    { "DeleteStateContainer", 0 },
    { "DeleteStateContainerValue", 0 },
    { "DeleteSynchronizationBarrier", 0 },
    { "DeleteTimerQueue", 0 },
    { "DeleteTimerQueueEx", 0 },
    { "DeleteTimerQueueTimer", 0 },
    { "DeleteVolumeMountPointW", 0 },
    { "DeriveCapabilitySidsFromName", 0 },
    { "DestroyPrivateObjectSecurity", 0 },
    { "DeviceIoControl", 0 },
    { "DisablePredefinedHandleTableInternal", 0 },
    { "DisableThreadLibraryCalls", 0 },
    { "DisassociateCurrentThreadFromCallback", "NTDLL.TpDisassociateCallback" },
    { "DiscardVirtualMemory", 0 },
    { "DisconnectNamedPipe", 0 },
    { "DnsHostnameToComputerNameExW", 0 },
    { "DsBindWithSpnExW", 0 },
    { "DsCrackNamesW", 0 },
    { "DsFreeDomainControllerInfoW", 0 },
    { "DsFreeNameResultW", 0 },
    { "DsFreeNgcKey", 0 },
    { "DsFreePasswordCredentials", 0 },
    { "DsGetDomainControllerInfoW", 0 },
    { "DsMakePasswordCredentialsW", 0 },
    { "DsReadNgcKeyW", 0 },
    { "DsUnBindW", 0 },
    { "DsWriteNgcKeyW", 0 },
    { "DuplicateHandle", 0 },
    { "DuplicateStateContainerHandle", 0 },
    { "DuplicateToken", 0 },
    { "DuplicateTokenEx", 0 },
    { "EmptyWorkingSet", 0 },
    { "EnableProcessOptionalXStateFeatures", 0 },
    { "EncodePointer", "NTDLL.RtlEncodePointer" },
    { "EncodeRemotePointer", "NTDLL.RtlEncodeRemotePointer" },
    { "EncodeSystemPointer", "NTDLL.RtlEncodeSystemPointer" },
    { "EnterCriticalPolicySectionInternal", 0 },
    { "EnterCriticalSection", "NTDLL.RtlEnterCriticalSection" },
    { "EnterSynchronizationBarrier", 0 },
    { "EnumCalendarInfoExEx", 0 },
    { "EnumCalendarInfoExW", 0 },
    { "EnumCalendarInfoW", 0 },
    { "EnumDateFormatsExEx", 0 },
    { "EnumDateFormatsExW", 0 },
    { "EnumDateFormatsW", 0 },
    { "EnumDeviceDrivers", 0 },
    { "EnumDynamicTimeZoneInformation", 0 },
    { "EnumLanguageGroupLocalesW", 0 },
    { "EnumPageFilesA", 0 },
    { "EnumPageFilesW", 0 },
    { "EnumProcessModules", 0 },
    { "EnumProcessModulesEx", 0 },
    { "EnumProcesses", 0 },
    { "EnumResourceLanguagesExA", 0 },
    { "EnumResourceLanguagesExW", 0 },
    { "EnumResourceNamesA", 0 },
    { "EnumResourceNamesExA", 0 },
    { "EnumResourceNamesExW", 0 },
    { "EnumResourceNamesW", 0 },
    { "EnumResourceTypesExA", 0 },
    { "EnumResourceTypesExW", 0 },
    { "EnumSystemCodePagesW", 0 },
    { "EnumSystemFirmwareTables", 0 },
    { "EnumSystemGeoID", 0 },
    { "EnumSystemGeoNames", 0 },
    { "EnumSystemLanguageGroupsW", 0 },
    { "EnumSystemLocalesA", 0 },
    { "EnumSystemLocalesEx", 0 },
    { "EnumSystemLocalesW", 0 },
    { "EnumTimeFormatsEx", 0 },
    { "EnumTimeFormatsW", 0 },
    { "EnumUILanguagesW", 0 },
    { "EnumerateExtensionNames", 0 },
    { "EnumerateStateAtomValues", 0 },
    { "EnumerateStateContainerItems", 0 },
    { "EqualDomainSid", 0 },
    { "EqualPrefixSid", 0 },
    { "EqualSid", 0 },
    { "EscapeCommFunction", 0 },
    { "EventActivityIdControl", "NTDLL.EtwEventActivityIdControl" },
    { "EventEnabled", "NTDLL.EtwEventEnabled" },
    { "EventProviderEnabled", "NTDLL.EtwEventProviderEnabled" },
    { "EventRegister", "NTDLL.EtwEventRegister" },
    { "EventSetInformation", "NTDLL.EtwEventSetInformation" },
    { "EventUnregister", "NTDLL.EtwEventUnregister" },
    { "EventWrite", "NTDLL.EtwEventWrite" },
    { "EventWriteEx", "NTDLL.EtwEventWriteEx" },
    { "EventWriteString", "NTDLL.EtwEventWriteString" },
    { "EventWriteTransfer", "NTDLL.EtwEventWriteTransfer" },
    { "ExitProcess", "NTDLL.RtlExitUserProcess" },
    { "ExitThread", "NTDLL.RtlExitUserThread" },
    { "ExpandEnvironmentStringsA", 0 },
    { "ExpandEnvironmentStringsW", 0 },
    { "ExpungeConsoleCommandHistoryA", 0 },
    { "ExpungeConsoleCommandHistoryW", 0 },
    { "ExtensionProgIdExists", 0 },
    { "FatalAppExitA", 0 },
    { "FatalAppExitW", 0 },
    { "FileTimeToLocalFileTime", 0 },
    { "FileTimeToSystemTime", 0 },
    { "FillConsoleOutputAttribute", 0 },
    { "FillConsoleOutputCharacterA", 0 },
    { "FillConsoleOutputCharacterW", 0 },
    { "FindActCtxSectionGuid", 0 },
    { "FindActCtxSectionStringW", 0 },
    { "FindClose", 0 },
    { "FindCloseChangeNotification", 0 },
    { "FindFirstChangeNotificationA", 0 },
    { "FindFirstChangeNotificationW", 0 },
    { "FindFirstFileA", 0 },
    { "FindFirstFileExA", 0 },
    { "FindFirstFileExFromAppW", 0 },
    { "FindFirstFileExW", 0 },
    { "FindFirstFileNameW", 0 },
    { "FindFirstFileW", 0 },
    { "FindFirstFreeAce", 0 },
    { "FindFirstStreamW", 0 },
    { "FindFirstVolumeW", 0 },
    { "FindNLSString", 0 },
    { "FindNLSStringEx", 0 },
    { "FindNextChangeNotification", 0 },
    { "FindNextFileA", 0 },
    { "FindNextFileNameW", 0 },
    { "FindNextFileW", 0 },
    { "FindNextStreamW", 0 },
    { "FindNextVolumeW", 0 },
    { "FindPackageDependency", 0 },
    { "FindPackagesByPackageFamily", 0 },
    { "FindResourceExW", 0 },
    { "FindResourceW", 0 },
    { "FindStringOrdinal", 0 },
    { "FindVolumeClose", 0 },
    { "FlsAlloc", 0 },
    { "FlsFree", 0 },
    { "FlsGetValue", 0 },
    { "FlsGetValue2", "NTDLL.RtlFlsGetValue2" },
    { "FlsSetValue", 0 },
    { "FlushConsoleInputBuffer", 0 },
    { "FlushFileBuffers", 0 },
    { "FlushInstructionCache", 0 },
    { "FlushProcessWriteBuffers", "NTDLL.NtFlushProcessWriteBuffers" },
    { "FlushViewOfFile", 0 },
    { "FoldStringW", 0 },
    { "ForceSyncFgPolicyInternal", 0 },
    { "FormatApplicationUserModelId", 0 },
    { "FormatApplicationUserModelIdA", 0 },
    { "FormatMessageA", 0 },
    { "FormatMessageW", 0 },
    { "FreeConsole", 0 },
    { "FreeEnvironmentStringsA", 0 },
    { "FreeEnvironmentStringsW", 0 },
    { "FreeGPOListInternalA", 0 },
    { "FreeGPOListInternalW", 0 },
    { "FreeLibrary", 0 },
    { "FreeLibraryAndExitThread", 0 },
    { "FreeLibraryWhenCallbackReturns", "NTDLL.TpCallbackUnloadDllOnCompletion" },
    { "FreeResource", 0 },
    { "FreeSid", 0 },
    { "FreeUserPhysicalPages", 0 },
    { "GenerateConsoleCtrlEvent", 0 },
    { "GenerateGPNotificationInternal", 0 },
    { "GetACP", 0 },
    { "GetAcceptLanguagesA", 0 },
    { "GetAcceptLanguagesW", 0 },
    { "GetAce", 0 },
    { "GetAclInformation", 0 },
    { "GetAdjustObjectAttributesForPrivateNamespaceRoutine", 0 },
    { "GetAlternatePackageRoots", 0 },
    { "GetApiSetModuleBaseName", 0 },
    { "GetAppContainerAce", 0 },
    { "GetAppContainerNamedObjectPath", 0 },
    { "GetAppDataFolder", 0 },
    { "GetAppModelVersion", 0 },
    { "GetApplicationRecoveryCallback", 0 },
    { "GetApplicationRestartSettings", 0 },
    { "GetApplicationUserModelId", 0 },
    { "GetApplicationUserModelIdFromToken", 0 },
    { "GetAppliedGPOListInternalA", 0 },
    { "GetAppliedGPOListInternalW", 0 },
    { "GetCPFileNameFromRegistry", 0 },
    { "GetCPHashNode", 0 },
    { "GetCPInfo", 0 },
    { "GetCPInfoExW", 0 },
    { "GetCachedSigningLevel", 0 },
    { "GetCalendar", 0 },
    { "GetCalendarInfoEx", 0 },
    { "GetCalendarInfoW", 0 },
    { "GetCommConfig", 0 },
    { "GetCommMask", 0 },
    { "GetCommModemStatus", 0 },
    { "GetCommPorts", 0 },
    { "GetCommProperties", 0 },
    { "GetCommState", 0 },
    { "GetCommTimeouts", 0 },
    { "GetCommandLineA", 0 },
    { "GetCommandLineW", 0 },
    { "GetCompressedFileSizeA", 0 },
    { "GetCompressedFileSizeW", 0 },
    { "GetComputerNameExA", 0 },
    { "GetComputerNameExW", 0 },
    { "GetConsoleAliasA", 0 },
    { "GetConsoleAliasExesA", 0 },
    { "GetConsoleAliasExesLengthA", 0 },
    { "GetConsoleAliasExesLengthW", 0 },
    { "GetConsoleAliasExesW", 0 },
    { "GetConsoleAliasW", 0 },
    { "GetConsoleAliasesA", 0 },
    { "GetConsoleAliasesLengthA", 0 },
    { "GetConsoleAliasesLengthW", 0 },
    { "GetConsoleAliasesW", 0 },
    { "GetConsoleCP", 0 },
    { "GetConsoleCommandHistoryA", 0 },
    { "GetConsoleCommandHistoryLengthA", 0 },
    { "GetConsoleCommandHistoryLengthW", 0 },
    { "GetConsoleCommandHistoryW", 0 },
    { "GetConsoleCursorInfo", 0 },
    { "GetConsoleDisplayMode", 0 },
    { "GetConsoleFontSize", 0 },
    { "GetConsoleHistoryInfo", 0 },
    { "GetConsoleInputExeNameA", 0 },
    { "GetConsoleInputExeNameW", 0 },
    { "GetConsoleMode", 0 },
    { "GetConsoleOriginalTitleA", 0 },
    { "GetConsoleOriginalTitleW", 0 },
    { "GetConsoleOutputCP", 0 },
    { "GetConsoleProcessList", 0 },
    { "GetConsoleScreenBufferInfo", 0 },
    { "GetConsoleScreenBufferInfoEx", 0 },
    { "GetConsoleSelectionInfo", 0 },
    { "GetConsoleTitleA", 0 },
    { "GetConsoleTitleW", 0 },
    { "GetConsoleWindow", 0 },
    { "GetCurrencyFormatEx", 0 },
    { "GetCurrencyFormatW", 0 },
    { "GetCurrentActCtx", 0 },
    { "GetCurrentApplicationUserModelId", 0 },
    { "GetCurrentConsoleFont", 0 },
    { "GetCurrentConsoleFontEx", 0 },
    { "GetCurrentDirectoryA", 0 },
    { "GetCurrentDirectoryW", 0 },
    { "GetCurrentPackageApplicationContext", 0 },
    { "GetCurrentPackageApplicationResourcesContext", 0 },
    { "GetCurrentPackageContext", 0 },
    { "GetCurrentPackageFamilyName", 0 },
    { "GetCurrentPackageFullName", 0 },
    { "GetCurrentPackageGlobalizationContext", 0 },
    { "GetCurrentPackageId", 0 },
    { "GetCurrentPackageInfo", 0 },
    { "GetCurrentPackageInfo2", 0 },
    { "GetCurrentPackageInfo3", 0 },
    { "GetCurrentPackageInfo_PackageNameAliases", 0 },
    { "GetCurrentPackagePath", 0 },
    { "GetCurrentPackagePath2", 0 },
    { "GetCurrentPackageResourcesContext", 0 },
    { "GetCurrentPackageSecurityContext", 0 },
    { "GetCurrentProcess", 0 },
    { "GetCurrentProcessId", 0 },
    { "GetCurrentProcessorNumber", "NTDLL.RtlGetCurrentProcessorNumber" },
    { "GetCurrentProcessorNumberEx", "NTDLL.RtlGetCurrentProcessorNumberEx" },
    { "GetCurrentTargetPlatformContext", 0 },
    { "GetCurrentThread", 0 },
    { "GetCurrentThreadId", 0 },
    { "GetCurrentThreadStackLimits", 0 },
    { "GetDateFormatA", 0 },
    { "GetDateFormatEx", 0 },
    { "GetDateFormatW", 0 },
    { "GetDeveloperDriveEnablementState", 0 },
    { "GetDeviceDriverBaseNameA", 0 },
    { "GetDeviceDriverBaseNameW", 0 },
    { "GetDeviceDriverFileNameA", 0 },
    { "GetDeviceDriverFileNameW", 0 },
    { "GetDiskFreeSpaceA", 0 },
    { "GetDiskFreeSpaceExA", 0 },
    { "GetDiskFreeSpaceExW", 0 },
    { "GetDiskFreeSpaceW", 0 },
    { "GetDiskSpaceInformationA", 0 },
    { "GetDiskSpaceInformationW", 0 },
    { "GetDiskSpaceInformationWCOS", 0 },
    { "GetDriveTypeA", 0 },
    { "GetDriveTypeW", 0 },
    { "GetDurationFormatEx", 0 },
    { "GetDynamicTimeZoneInformation", 0 },
    { "GetDynamicTimeZoneInformationEffectiveYears", 0 },
    { "GetEffectivePackageStatusForUser", 0 },
    { "GetEffectivePackageStatusForUserSid", 0 },
    { "GetEightBitStringToUnicodeSizeRoutine", 0 },
    { "GetEightBitStringToUnicodeStringRoutine", 0 },
    { "GetEnabledXStateFeatures", 0 },
    { "GetEnvironmentStrings", 0 },
    { "GetEnvironmentStringsA", 0 },
    { "GetEnvironmentStringsW", 0 },
    { "GetEnvironmentVariableA", 0 },
    { "GetEnvironmentVariableW", 0 },
    { "GetEraNameCountedString", 0 },
    { "GetErrorMode", 0 },
    { "GetExitCodeProcess", 0 },
    { "GetExitCodeThread", 0 },
    { "GetExtensionApplicationUserModelId", 0 },
    { "GetExtensionProgIds", 0 },
    { "GetExtensionProperty", 0 },
    { "GetExtensionProperty2", 0 },
    { "GetFallbackDisplayName", 0 },
    { "GetFeatureToggleConfiguration", "NTDLL.RtlGetFeatureToggleConfiguration" },
    { "GetFeatureTogglesChangeToken", "NTDLL.RtlGetFeatureTogglesChangeToken" },
    { "GetFileAttributesA", 0 },
    { "GetFileAttributesExA", 0 },
    { "GetFileAttributesExFromAppW", 0 },
    { "GetFileAttributesExW", 0 },
    { "GetFileAttributesW", 0 },
    { "GetFileInformationByHandle", 0 },
    { "GetFileInformationByHandleEx", 0 },
    { "GetFileInformationByName", 0 },
    { "GetFileMUIInfo", 0 },
    { "GetFileMUIPath", 0 },
    { "GetFileSecurityW", 0 },
    { "GetFileSize", 0 },
    { "GetFileSizeEx", 0 },
    { "GetFileTime", 0 },
    { "GetFileType", 0 },
    { "GetFileVersionInfoA", 0 },
    { "GetFileVersionInfoByHandle", 0 },
    { "GetFileVersionInfoExA", 0 },
    { "GetFileVersionInfoExW", 0 },
    { "GetFileVersionInfoSizeA", 0 },
    { "GetFileVersionInfoSizeExA", 0 },
    { "GetFileVersionInfoSizeExW", 0 },
    { "GetFileVersionInfoSizeW", 0 },
    { "GetFileVersionInfoW", 0 },
    { "GetFinalPathNameByHandleA", 0 },
    { "GetFinalPathNameByHandleW", 0 },
    { "GetFullPathNameA", 0 },
    { "GetFullPathNameW", 0 },
    { "GetGPOListInternalA", 0 },
    { "GetGPOListInternalW", 0 },
    { "GetGamingDeviceModelInformation", 0 },
    { "GetGeoInfoEx", 0 },
    { "GetGeoInfoW", 0 },
    { "GetHandleInformation", 0 },
    { "GetHivePath", 0 },
    { "GetIdForPackageDependencyContext", 0 },
    { "GetIntegratedDisplaySize", 0 },
    { "GetIoRingInfo", 0 },
    { "GetIsEdpEnabled", 0 },
    { "GetIsWdagEnabled", 0 },
    { "GetKernelObjectSecurity", 0 },
    { "GetLargePageMinimum", 0 },
    { "GetLargestConsoleWindowSize", 0 },
    { "GetLastError", 0 },
    { "GetLengthSid", 0 },
    { "GetLocalTime", 0 },
    { "GetLocaleInfoA", 0 },
    { "GetLocaleInfoEx", 0 },
    { "GetLocaleInfoHelper", 0 },
    { "GetLocaleInfoW", 0 },
    { "GetLogicalDriveStringsW", 0 },
    { "GetLogicalDrives", 0 },
    { "GetLogicalProcessorInformation", 0 },
    { "GetLogicalProcessorInformationEx", 0 },
    { "GetLongPathNameA", 0 },
    { "GetLongPathNameW", 0 },
    { "GetMachineTypeAttributes", 0 },
    { "GetMappedFileNameA", 0 },
    { "GetMappedFileNameW", 0 },
    { "GetMemoryErrorHandlingCapabilities", 0 },
    { "GetMemoryNumaClosestInitiatorNode", 0 },
    { "GetMemoryNumaPerformanceInformation", 0 },
    { "GetModuleBaseNameA", 0 },
    { "GetModuleBaseNameW", 0 },
    { "GetModuleFileNameA", 0 },
    { "GetModuleFileNameExA", 0 },
    { "GetModuleFileNameExW", 0 },
    { "GetModuleFileNameW", 0 },
    { "GetModuleHandleA", 0 },
    { "GetModuleHandleExA", 0 },
    { "GetModuleHandleExW", 0 },
    { "GetModuleHandleW", 0 },
    { "GetModuleInformation", 0 },
    { "GetNLSVersion", 0 },
    { "GetNLSVersionEx", 0 },
    { "GetNamedLocaleHashNode", 0 },
    { "GetNamedPipeAttribute", 0 },
    { "GetNamedPipeClientComputerNameW", 0 },
    { "GetNamedPipeHandleStateW", 0 },
    { "GetNamedPipeInfo", 0 },
    { "GetNativeSystemInfo", 0 },
    { "GetNextFgPolicyRefreshInfoInternal", 0 },
    { "GetNumaHighestNodeNumber", 0 },
    { "GetNumaNodeProcessorMask2", 0 },
    { "GetNumaNodeProcessorMaskEx", 0 },
    { "GetNumaProximityNodeEx", 0 },
    { "GetNumberFormatEx", 0 },
    { "GetNumberFormatW", 0 },
    { "GetNumberOfConsoleInputEvents", 0 },
    { "GetNumberOfConsoleMouseButtons", 0 },
    { "GetOEMCP", 0 },
    { "GetOsManufacturingMode", 0 },
    { "GetOsSafeBootMode", 0 },
    { "GetOverlappedResult", 0 },
    { "GetOverlappedResultEx", 0 },
    { "GetPackageApplicationContext", 0 },
    { "GetPackageApplicationIds", 0 },
    { "GetPackageApplicationProperty", 0 },
    { "GetPackageApplicationPropertyString", 0 },
    { "GetPackageApplicationResourcesContext", 0 },
    { "GetPackageContext", 0 },
    { "GetPackageDependencyInformation", 0 },
    { "GetPackageFamilyName", 0 },
    { "GetPackageFamilyNameFromFilePath", 0 },
    { "GetPackageFamilyNameFromProgId", 0 },
    { "GetPackageFamilyNameFromToken", 0 },
    { "GetPackageFullName", 0 },
    { "GetPackageFullNameFromToken", 0 },
    { "GetPackageGlobalizationContext", 0 },
    { "GetPackageGlobalizationProperty", 0 },
    { "GetPackageGraphRevisionId", 0 },
    { "GetPackageId", 0 },
    { "GetPackageInfo", 0 },
    { "GetPackageInfo2", 0 },
    { "GetPackageInfo3", 0 },
    { "GetPackageNameAliasesByPackageFullName", 0 },
    { "GetPackageOSMaxVersionTested", 0 },
    { "GetPackagePath", 0 },
    { "GetPackagePathByFullName", 0 },
    { "GetPackagePathByFullName2", 0 },
    { "GetPackagePathOnVolume", 0 },
    { "GetPackageProperty", 0 },
    { "GetPackagePropertyString", 0 },
    { "GetPackageResourcesContext", 0 },
    { "GetPackageResourcesProperty", 0 },
    { "GetPackageSecurityContext", 0 },
    { "GetPackageSecurityProperty", 0 },
    { "GetPackageStatus", 0 },
    { "GetPackageStatusForUser", 0 },
    { "GetPackageStatusForUserSid", 0 },
    { "GetPackageTargetPlatformProperty", 0 },
    { "GetPackageVolumeSisPath", 0 },
    { "GetPackagedDataForFile", 0 },
    { "GetPackagesByPackageFamily", 0 },
    { "GetPerformanceInfo", 0 },
    { "GetPersistedFileLocationW", 0 },
    { "GetPersistedRegistryLocationW", 0 },
    { "GetPersistedRegistryValueW", 0 },
    { "GetPhysicallyInstalledSystemMemory", 0 },
    { "GetPreviousFgPolicyRefreshInfoInternal", 0 },
    { "GetPriorityClass", 0 },
    { "GetPrivateObjectSecurity", 0 },
    { "GetProcAddress", 0 },
    { "GetProcAddressForCaller", 0 },
    { "GetProcessDefaultCpuSetMasks", 0 },
    { "GetProcessDefaultCpuSets", 0 },
    { "GetProcessGroupAffinity", 0 },
    { "GetProcessHandleCount", 0 },
    { "GetProcessHeap", 0 },
    { "GetProcessHeaps", 0 },
    { "GetProcessId", 0 },
    { "GetProcessIdOfThread", 0 },
    { "GetProcessImageFileNameA", 0 },
    { "GetProcessImageFileNameW", 0 },
    { "GetProcessInformation", 0 },
    { "GetProcessMemoryInfo", 0 },
    { "GetProcessMitigationPolicy", 0 },
    { "GetProcessPreferredUILanguages", 0 },
    { "GetProcessPriorityBoost", 0 },
    { "GetProcessShutdownParameters", 0 },
    { "GetProcessTimes", 0 },
    { "GetProcessVersion", 0 },
    { "GetProcessWorkingSetSize", 0 },
    { "GetProcessWorkingSetSizeEx", 0 },
    { "GetProcessesUsingPackageDependency", 0 },
    { "GetProcessorSystemCycleTime", 0 },
    { "GetProductInfo", 0 },
    { "GetProtocolAumid", 0 },
    { "GetProtocolProperty", 0 },
    { "GetPtrCalData", 0 },
    { "GetPtrCalDataArray", 0 },
    { "GetPublisherCacheFolder", 0 },
    { "GetPublisherRootFolder", 0 },
    { "GetQueuedCompletionStatus", 0 },
    { "GetQueuedCompletionStatusEx", 0 },
    { "GetRegistryExtensionFlags", 0 },
    { "GetRegistryValueWithFallbackW", 0 },
    { "GetResolvedPackageFullNameForPackageDependency", 0 },
    { "GetResolvedPackageFullNameForPackageDependency2", 0 },
    { "GetRoamingLastObservedChangeTime", 0 },
    { "GetRuntimeAttestationReport", 0 },
    { "GetSecureSystemAppDataFolder", 0 },
    { "GetSecurityDescriptorControl", 0 },
    { "GetSecurityDescriptorDacl", 0 },
    { "GetSecurityDescriptorGroup", 0 },
    { "GetSecurityDescriptorLength", 0 },
    { "GetSecurityDescriptorOwner", 0 },
    { "GetSecurityDescriptorRMControl", 0 },
    { "GetSecurityDescriptorSacl", 0 },
    { "GetSerializedAtomBytes", 0 },
    { "GetSharedLocalFolder", 0 },
    { "GetShortPathNameW", 0 },
    { "GetSidIdentifierAuthority", 0 },
    { "GetSidLengthRequired", 0 },
    { "GetSidSubAuthority", 0 },
    { "GetSidSubAuthorityCount", 0 },
    { "GetStagedPackageOrigin", 0 },
    { "GetStagedPackageOrigin2", 0 },
    { "GetStagedPackagePathByFullName", 0 },
    { "GetStagedPackagePathByFullName2", 0 },
    { "GetStartupInfoW", 0 },
    { "GetStateContainerDepth", 0 },
    { "GetStateFolder", 0 },
    { "GetStateRootFolder", 0 },
    { "GetStateRootFolderBase", 0 },
    { "GetStateSettingsFolder", 0 },
    { "GetStateVersion", 0 },
    { "GetStdHandle", 0 },
    { "GetStringScripts", 0 },
    { "GetStringTableEntry", 0 },
    { "GetStringTypeA", 0 },
    { "GetStringTypeExW", 0 },
    { "GetStringTypeW", 0 },
    { "GetSystemAppDataFolder", 0 },
    { "GetSystemAppDataKey", 0 },
    { "GetSystemCpuSetInformation", 0 },
    { "GetSystemDefaultLCID", 0 },
    { "GetSystemDefaultLangID", 0 },
    { "GetSystemDefaultLocaleName", 0 },
    { "GetSystemDefaultUILanguage", 0 },
    { "GetSystemDirectoryA", 0 },
    { "GetSystemDirectoryW", 0 },
    { "GetSystemFileCacheSize", 0 },
    { "GetSystemFirmwareTable", 0 },
    { "GetSystemInfo", 0 },
    { "GetSystemLeapSecondInformation", 0 },
    { "GetSystemMetadataPath", 0 },
    { "GetSystemMetadataPathForPackage", 0 },
    { "GetSystemMetadataPathForPackageFamily", 0 },
    { "GetSystemPreferredUILanguages", 0 },
    { "GetSystemStateRootFolder", 0 },
    { "GetSystemTime", 0 },
    { "GetSystemTimeAdjustment", 0 },
    { "GetSystemTimeAdjustmentPrecise", 0 },
    { "GetSystemTimeAsFileTime", 0 },
    { "GetSystemTimePreciseAsFileTime", 0 },
    { "GetSystemTimes", 0 },
    { "GetSystemWindowsDirectoryA", 0 },
    { "GetSystemWindowsDirectoryW", 0 },
    { "GetSystemWow64Directory2A", 0 },
    { "GetSystemWow64Directory2W", 0 },
    { "GetSystemWow64DirectoryA", 0 },
    { "GetSystemWow64DirectoryW", 0 },
    { "GetTargetPlatformContext", 0 },
    { "GetTempFileNameA", 0 },
    { "GetTempFileNameW", 0 },
    { "GetTempPath2A", 0 },
    { "GetTempPath2W", 0 },
    { "GetTempPathA", 0 },
    { "GetTempPathW", 0 },
    { "GetThreadContext", 0 },
    { "GetThreadDescription", 0 },
    { "GetThreadEnabledXStateFeatures", 0 },
    { "GetThreadErrorMode", 0 },
    { "GetThreadGroupAffinity", 0 },
    { "GetThreadIOPendingFlag", 0 },
    { "GetThreadId", 0 },
    { "GetThreadIdealProcessorEx", 0 },
    { "GetThreadInformation", 0 },
    { "GetThreadLocale", 0 },
    { "GetThreadPreferredUILanguages", 0 },
    { "GetThreadPriority", 0 },
    { "GetThreadPriorityBoost", 0 },
    { "GetThreadSelectedCpuSetMasks", 0 },
    { "GetThreadSelectedCpuSets", 0 },
    { "GetThreadTimes", 0 },
    { "GetThreadUILanguage", 0 },
    { "GetTickCount", 0 },
    { "GetTickCount64", 0 },
    { "GetTimeFormatA", 0 },
    { "GetTimeFormatEx", 0 },
    { "GetTimeFormatW", 0 },
    { "GetTimeZoneInformation", 0 },
    { "GetTimeZoneInformationForYear", 0 },
    { "GetTokenInformation", 0 },
    { "GetTraceEnableFlags", "NTDLL.EtwGetTraceEnableFlags" },
    { "GetTraceEnableLevel", "NTDLL.EtwGetTraceEnableLevel" },
    { "GetTraceLoggerHandle", "NTDLL.EtwGetTraceLoggerHandle" },
    { "GetUILanguageInfo", 0 },
    { "GetUnicodeStringToEightBitSizeRoutine", 0 },
    { "GetUnicodeStringToEightBitStringRoutine", 0 },
    { "GetUserDefaultGeoName", 0 },
    { "GetUserDefaultLCID", 0 },
    { "GetUserDefaultLangID", 0 },
    { "GetUserDefaultLocaleName", 0 },
    { "GetUserDefaultUILanguage", 0 },
    { "GetUserGeoID", 0 },
    { "GetUserInfo", 0 },
    { "GetUserInfoWord", 0 },
    { "GetUserOverrideString", 0 },
    { "GetUserOverrideWord", 0 },
    { "GetUserPreferredUILanguages", 0 },
    { "GetVersion", 0 },
    { "GetVersionExA", 0 },
    { "GetVersionExW", 0 },
    { "GetVolumeInformationA", 0 },
    { "GetVolumeInformationByHandleW", 0 },
    { "GetVolumeInformationW", 0 },
    { "GetVolumeNameForVolumeMountPointW", 0 },
    { "GetVolumePathNameW", 0 },
    { "GetVolumePathNamesForVolumeNameW", 0 },
    { "GetWindowsAccountDomainSid", 0 },
    { "GetWindowsDirectoryA", 0 },
    { "GetWindowsDirectoryW", 0 },
    { "GetWriteWatch", 0 },
    { "GetWsChanges", 0 },
    { "GetWsChangesEx", 0 },
    { "GetXStateFeaturesMask", 0 },
    { "GlobalAlloc", 0 },
    { "GlobalFlags", 0 },
    { "GlobalFree", 0 },
    { "GlobalHandle", 0 },
    { "GlobalLock", 0 },
    { "GlobalMemoryStatusEx", 0 },
    { "GlobalReAlloc", 0 },
    { "GlobalSize", 0 },
    { "GlobalUnlock", 0 },
    { "GuardCheckLongJumpTarget", 0 },
    { "HasPolicyForegroundProcessingCompletedInternal", 0 },
    { "HashData", 0 },
    { "HeapAlloc", "NTDLL.RtlAllocateHeap" },
    { "HeapCompact", 0 },
    { "HeapCreate", 0 },
    { "HeapDestroy", 0 },
    { "HeapFree", "NTDLL.RtlFreeHeap" },
    { "HeapLock", 0 },
    { "HeapQueryInformation", 0 },
    { "HeapReAlloc", "NTDLL.RtlReAllocateHeap" },
    { "HeapSetInformation", 0 },
    { "HeapSize", "NTDLL.RtlSizeHeap" },
    { "HeapSummary", 0 },
    { "HeapUnlock", 0 },
    { "HeapValidate", 0 },
    { "HeapWalk", 0 },
    { "IdnToAscii", 0 },
    { "IdnToNameprepUnicode", 0 },
    { "IdnToUnicode", 0 },
    { "ImpersonateAnonymousToken", 0 },
    { "ImpersonateLoggedOnUser", 0 },
    { "ImpersonateNamedPipeClient", 0 },
    { "ImpersonateSelf", 0 },
    { "IncrementPackageStatusVersion", 0 },
    { "InitOnceBeginInitialize", 0 },
    { "InitOnceComplete", 0 },
    { "InitOnceExecuteOnce", 0 },
    { "InitOnceInitialize", "NTDLL.RtlRunOnceInitialize" },
    { "InitializeAcl", 0 },
    { "InitializeConditionVariable", "NTDLL.RtlInitializeConditionVariable" },
    { "InitializeContext", 0 },
    { "InitializeContext2", 0 },
    { "InitializeCriticalSection", "NTDLL.RtlInitializeCriticalSection" },
    { "InitializeCriticalSectionAndSpinCount", 0 },
    { "InitializeCriticalSectionEx", 0 },
    { "InitializeEnclave", 0 },
    { "InitializeProcThreadAttributeList", 0 },
    { "InitializeProcessForWsWatch", 0 },
    { "InitializeSListHead", "NTDLL.RtlInitializeSListHead" },
    { "InitializeSRWLock", "NTDLL.RtlInitializeSRWLock" },
    { "InitializeSecurityDescriptor", 0 },
    { "InitializeSid", 0 },
    { "InitializeSynchronizationBarrier", 0 },
    { "InstallELAMCertificateInfo", 0 },
    { "InterlockedFlushSList", "NTDLL.RtlInterlockedFlushSList" },
    { "InterlockedPopEntrySList", "NTDLL.RtlInterlockedPopEntrySList" },
    { "InterlockedPushEntrySList", "NTDLL.RtlInterlockedPushEntrySList" },
    { "InterlockedPushListSList", "NTDLL.RtlInterlockedPushListSList" },
    { "InterlockedPushListSListEx", "NTDLL.RtlInterlockedPushListSListEx" },
    { "InternalLcidToName", 0 },
    { "Internal_EnumCalendarInfo", 0 },
    { "Internal_EnumDateFormats", 0 },
    { "Internal_EnumLanguageGroupLocales", 0 },
    { "Internal_EnumSystemCodePages", 0 },
    { "Internal_EnumSystemLanguageGroups", 0 },
    { "Internal_EnumSystemLocales", 0 },
    { "Internal_EnumTimeFormats", 0 },
    { "Internal_EnumUILanguages", 0 },
    { "InternetTimeFromSystemTimeA", 0 },
    { "InternetTimeFromSystemTimeW", 0 },
    { "InternetTimeToSystemTimeA", 0 },
    { "InternetTimeToSystemTimeW", 0 },
    { "InvalidateAppModelVersionCache", 0 },
    { "IsApiSetImplemented", 0 },
    { "IsCharAlphaA", 0 },
    { "IsCharAlphaNumericA", 0 },
    { "IsCharAlphaNumericW", 0 },
    { "IsCharAlphaW", 0 },
    { "IsCharBlankW", 0 },
    { "IsCharCntrlW", 0 },
    { "IsCharDigitW", 0 },
    { "IsCharLowerA", 0 },
    { "IsCharLowerW", 0 },
    { "IsCharPunctW", 0 },
    { "IsCharSpaceA", 0 },
    { "IsCharSpaceW", 0 },
    { "IsCharUpperA", 0 },
    { "IsCharUpperW", 0 },
    { "IsCharXDigitW", 0 },
    { "IsDBCSLeadByte", 0 },
    { "IsDBCSLeadByteEx", 0 },
    { "IsDebuggerPresent", 0 },
    { "IsDeveloperModeEnabled", 0 },
    { "IsDeveloperModePolicyApplied", 0 },
    { "IsEnclaveTypeSupported", 0 },
    { "IsInternetESCEnabled", 0 },
    { "IsIoRingOpSupported", 0 },
    { "IsMrtResourceRedirectionEnabled", 0 },
    { "IsNLSDefinedString", 0 },
    { "IsNormalizedString", 0 },
    { "IsOnDemandRegistrationSupportedForExtensionCategory", 0 },
    { "IsPackageFeatureSupported", 0 },
    { "IsProcessCritical", 0 },
    { "IsProcessInJob", 0 },
    { "IsProcessorFeaturePresent", 0 },
    { "IsSideloadingEnabled", 0 },
    { "IsSideloadingPolicyApplied", 0 },
    { "IsSyncForegroundPolicyRefresh", 0 },
    { "IsThreadAFiber", 0 },
    { "IsThreadpoolTimerSet", "NTDLL.TpIsTimerSet" },
    { "IsTimeZoneRedirectionEnabled", 0 },
    { "IsTokenRestricted", 0 },
    { "IsUserCetAvailableInEnvironment", 0 },
    { "IsValidAcl", 0 },
    { "IsValidCodePage", 0 },
    { "IsValidLanguageGroup", 0 },
    { "IsValidLocale", 0 },
    { "IsValidLocaleName", 0 },
    { "IsValidNLSVersion", 0 },
    { "IsValidRelativeSecurityDescriptor", 0 },
    { "IsValidSecurityDescriptor", 0 },
    { "IsValidSid", 0 },
    { "IsWellKnownSid", 0 },
    { "IsWow64GuestMachineSupported", 0 },
    { "IsWow64Process", 0 },
    { "IsWow64Process2", 0 },
    { "K32EmptyWorkingSet", 0 },
    { "K32EnumDeviceDrivers", 0 },
    { "K32EnumPageFilesA", 0 },
    { "K32EnumPageFilesW", 0 },
    { "K32EnumProcessModules", 0 },
    { "K32EnumProcessModulesEx", 0 },
    { "K32EnumProcesses", 0 },
    { "K32GetDeviceDriverBaseNameA", 0 },
    { "K32GetDeviceDriverBaseNameW", 0 },
    { "K32GetDeviceDriverFileNameA", 0 },
    { "K32GetDeviceDriverFileNameW", 0 },
    { "K32GetMappedFileNameA", 0 },
    { "K32GetMappedFileNameW", 0 },
    { "K32GetModuleBaseNameA", 0 },
    { "K32GetModuleBaseNameW", 0 },
    { "K32GetModuleFileNameExA", 0 },
    { "K32GetModuleFileNameExW", 0 },
    { "K32GetModuleInformation", 0 },
    { "K32GetPerformanceInfo", 0 },
    { "K32GetProcessImageFileNameA", 0 },
    { "K32GetProcessImageFileNameW", 0 },
    { "K32GetProcessMemoryInfo", 0 },
    { "K32GetWsChanges", 0 },
    { "K32GetWsChangesEx", 0 },
    { "K32InitializeProcessForWsWatch", 0 },
    { "K32QueryWorkingSet", 0 },
    { "K32QueryWorkingSetEx", 0 },
    { "KernelBaseGetGlobalData", 0 },
    { "KernelbasePostInit", 0 },
    { "LCIDToLocaleName", 0 },
    { "LCMapStringA", 0 },
    { "LCMapStringEx", 0 },
    { "LCMapStringW", 0 },
    { "LeaveCriticalPolicySectionInternal", 0 },
    { "LeaveCriticalSection", "NTDLL.RtlLeaveCriticalSection" },
    { "LeaveCriticalSectionWhenCallbackReturns", "NTDLL.TpCallbackLeaveCriticalSectionOnCompletion" },
    { "LoadAppInitDlls", 0 },
    { "LoadEnclaveData", 0 },
    { "LoadEnclaveImageA", 0 },
    { "LoadEnclaveImageW", 0 },
    { "LoadLibraryA", 0 },
    { "LoadLibraryExA", 0 },
    { "LoadLibraryExW", 0 },
    { "LoadLibraryW", 0 },
    { "LoadPackagedLibrary", 0 },
    { "LoadResource", 0 },
    { "LoadStringA", 0 },
    { "LoadStringBaseExW", 0 },
    { "LoadStringByReference", 0 },
    { "LoadStringW", 0 },
    { "LocalAlloc", 0 },
    { "LocalFileTimeToFileTime", 0 },
    { "LocalFileTimeToLocalSystemTime", 0 },
    { "LocalFlags", 0 },
    { "LocalFree", 0 },
    { "LocalLock", 0 },
    { "LocalReAlloc", 0 },
    { "LocalSize", 0 },
    { "LocalSystemTimeToLocalFileTime", 0 },
    { "LocalUnlock", 0 },
    { "LocaleNameToLCID", 0 },
    { "LocateXStateFeature", 0 },
    { "LockFile", 0 },
    { "LockFileEx", 0 },
    { "LockResource", 0 },
    { "LogFeatureProcessUsage", 0 },
    { "LogStagedFeatureUsage", 0 },
    { "MakeAbsoluteSD", 0 },
    { "MakeAbsoluteSD2", 0 },
    { "MakeSelfRelativeSD", 0 },
    { "MapGenericMask", 0 },
    { "MapPredefinedHandleInternal", 0 },
    { "MapUserPhysicalPages", 0 },
    { "MapViewOfFile", 0 },
    { "MapViewOfFile3", 0 },
    { "MapViewOfFile3FromApp", 0 },
    { "MapViewOfFileEx", 0 },
    { "MapViewOfFileExNuma", 0 },
    { "MapViewOfFileFromApp", 0 },
    { "MapViewOfFileNuma2", 0 },
    { "MoveFileExW", 0 },
    { "MoveFileFromAppW", 0 },
    { "MoveFileWithProgressTransactedW", 0 },
    { "MoveFileWithProgressW", 0 },
    { "MsixIsSystemPackageByAppUserModelId", 0 },
    { "MsixIsSystemPackageByPackageFullName", 0 },
    { "MulDiv", 0 },
    { "MultiByteToWideChar", 0 },
    { "NamedPipeEventEnum", 0 },
    { "NamedPipeEventSelect", 0 },
    { "NeedCurrentDirectoryForExePathA", 0 },
    { "NeedCurrentDirectoryForExePathW", 0 },
    { "NlsCheckPolicy", 0 },
    { "NlsDispatchAnsiEnumProc", 0 },
    { "NlsGetACPFromLocale", 0 },
    { "NlsGetCacheUpdateCount", 0 },
    { "NlsIsUserDefaultLocale", 0 },
    { "NlsUpdateLocale", 0 },
    { "NlsUpdateSystemLocale", 0 },
    { "NlsValidateLocale", 0 },
    { "NormalizeString", 0 },
    { "NotifyFeatureToggleUsage", "NTDLL.RtlNotifyFeatureToggleUsage" },
    { "NotifyMountMgr", 0 },
    { "NotifyRedirectedStringChange", 0 },
    { "ObjectCloseAuditAlarmW", 0 },
    { "ObjectDeleteAuditAlarmW", 0 },
    { "ObjectOpenAuditAlarmW", 0 },
    { "ObjectPrivilegeAuditAlarmW", 0 },
    { "OfferVirtualMemory", 0 },
    { "OpenCommPort", 0 },
    { "OpenDedicatedMemoryPartition", 0 },
    { "OpenEventA", 0 },
    { "OpenEventW", 0 },
    { "OpenFileById", 0 },
    { "OpenFileMappingFromApp", 0 },
    { "OpenFileMappingW", 0 },
    { "OpenGlobalizationUserSettingsKey", 0 },
    { "OpenMutexW", 0 },
    { "OpenPackageInfoByFullName", 0 },
    { "OpenPackageInfoByFullNameForMachine", 0 },
    { "OpenPackageInfoByFullNameForUser", 0 },
    { "OpenPrivateNamespaceW", 0 },
    { "OpenProcess", 0 },
    { "OpenProcessToken", 0 },
    { "OpenRegKey", 0 },
    { "OpenSemaphoreW", 0 },
    { "OpenState", 0 },
    { "OpenStateAtom", 0 },
    { "OpenStateExplicit", 0 },
    { "OpenStateExplicitForUserSid", 0 },
    { "OpenStateExplicitForUserSidString", 0 },
    { "OpenThread", 0 },
    { "OpenThreadToken", 0 },
    { "OpenWaitableTimerW", 0 },
    { "OutputDebugStringA", 0 },
    { "OutputDebugStringW", 0 },
    { "OverrideRoamingDataModificationTimesInRange", 0 },
    { "PackageFamilyNameFromFullName", 0 },
    { "PackageFamilyNameFromFullNameA", 0 },
    { "PackageFamilyNameFromId", 0 },
    { "PackageFamilyNameFromIdA", 0 },
    { "PackageFamilyNameFromProductId", 0 },
    { "PackageFullNameFromId", 0 },
    { "PackageFullNameFromIdA", 0 },
    { "PackageFullNameFromProductId", 0 },
    { "PackageIdFromFullName", 0 },
    { "PackageIdFromFullNameA", 0 },
    { "PackageIdFromProductId", 0 },
    { "PackageIsEffectiveSupportedUsersMultiple", 0 },
    { "PackageNameAndPublisherIdFromFamilyName", 0 },
    { "PackageNameAndPublisherIdFromFamilyNameA", 0 },
    { "PackagePublisherAddUserIfNecessary", 0 },
    { "PackagePublisherIdFromPublisher", 0 },
    { "PackageRelativeApplicationIdFromProductId", 0 },
    { "PackageSidFromFamilyName", 0 },
    { "PackageSidFromProductId", 0 },
    { "ParseApplicationUserModelId", 0 },
    { "ParseApplicationUserModelIdA", 0 },
    { "ParseURLA", 0 },
    { "ParseURLW", 0 },
    { "PathAddBackslashA", 0 },
    { "PathAddBackslashW", 0 },
    { "PathAddExtensionA", 0 },
    { "PathAddExtensionW", 0 },
    { "PathAllocCanonicalize", 0 },
    { "PathAllocCombine", 0 },
    { "PathAppendA", 0 },
    { "PathAppendW", 0 },
    { "PathCanonicalizeA", 0 },
    { "PathCanonicalizeW", 0 },
    { "PathCchAddBackslash", 0 },
    { "PathCchAddBackslashEx", 0 },
    { "PathCchAddExtension", 0 },
    { "PathCchAppend", 0 },
    { "PathCchAppendEx", 0 },
    { "PathCchCanonicalize", 0 },
    { "PathCchCanonicalizeEx", 0 },
    { "PathCchCombine", 0 },
    { "PathCchCombineEx", 0 },
    { "PathCchFindExtension", 0 },
    { "PathCchIsRoot", 0 },
    { "PathCchRemoveBackslash", 0 },
    { "PathCchRemoveBackslashEx", 0 },
    { "PathCchRemoveExtension", 0 },
    { "PathCchRemoveFileSpec", 0 },
    { "PathCchRenameExtension", 0 },
    { "PathCchSkipRoot", 0 },
    { "PathCchStripPrefix", 0 },
    { "PathCchStripToRoot", 0 },
    { "PathCombineA", 0 },
    { "PathCombineW", 0 },
    { "PathCommonPrefixA", 0 },
    { "PathCommonPrefixW", 0 },
    { "PathCreateFromUrlA", 0 },
    { "PathCreateFromUrlAlloc", 0 },
    { "PathCreateFromUrlW", 0 },
    { "PathFileExistsA", 0 },
    { "PathFileExistsW", 0 },
    { "PathFindExtensionA", 0 },
    { "PathFindExtensionW", 0 },
    { "PathFindFileNameA", 0 },
    { "PathFindFileNameW", 0 },
    { "PathFindNextComponentA", 0 },
    { "PathFindNextComponentW", 0 },
    { "PathGetArgsA", 0 },
    { "PathGetArgsW", 0 },
    { "PathGetCharTypeA", 0 },
    { "PathGetCharTypeW", 0 },
    { "PathGetDriveNumberA", 0 },
    { "PathGetDriveNumberW", 0 },
    { "PathIsFileSpecA", 0 },
    { "PathIsFileSpecW", 0 },
    { "PathIsLFNFileSpecA", 0 },
    { "PathIsLFNFileSpecW", 0 },
    { "PathIsPrefixA", 0 },
    { "PathIsPrefixW", 0 },
    { "PathIsRelativeA", 0 },
    { "PathIsRelativeW", 0 },
    { "PathIsRootA", 0 },
    { "PathIsRootW", 0 },
    { "PathIsSameRootA", 0 },
    { "PathIsSameRootW", 0 },
    { "PathIsUNCA", 0 },
    { "PathIsUNCEx", 0 },
    { "PathIsUNCServerA", 0 },
    { "PathIsUNCServerShareA", 0 },
    { "PathIsUNCServerShareW", 0 },
    { "PathIsUNCServerW", 0 },
    { "PathIsUNCW", 0 },
    { "PathIsURLA", 0 },
    { "PathIsURLW", 0 },
    { "PathIsValidCharA", 0 },
    { "PathIsValidCharW", 0 },
    { "PathMatchSpecA", 0 },
    { "PathMatchSpecExA", 0 },
    { "PathMatchSpecExW", 0 },
    { "PathMatchSpecW", 0 },
    { "PathParseIconLocationA", 0 },
    { "PathParseIconLocationW", 0 },
    { "PathQuoteSpacesA", 0 },
    { "PathQuoteSpacesW", 0 },
    { "PathRelativePathToA", 0 },
    { "PathRelativePathToW", 0 },
    { "PathRemoveBackslashA", 0 },
    { "PathRemoveBackslashW", 0 },
    { "PathRemoveBlanksA", 0 },
    { "PathRemoveBlanksW", 0 },
    { "PathRemoveExtensionA", 0 },
    { "PathRemoveExtensionW", 0 },
    { "PathRemoveFileSpecA", 0 },
    { "PathRemoveFileSpecW", 0 },
    { "PathRenameExtensionA", 0 },
    { "PathRenameExtensionW", 0 },
    { "PathSearchAndQualifyA", 0 },
    { "PathSearchAndQualifyW", 0 },
    { "PathSkipRootA", 0 },
    { "PathSkipRootW", 0 },
    { "PathStripPathA", 0 },
    { "PathStripPathW", 0 },
    { "PathStripToRootA", 0 },
    { "PathStripToRootW", 0 },
    { "PathUnExpandEnvStringsA", 0 },
    { "PathUnExpandEnvStringsW", 0 },
    { "PathUnquoteSpacesA", 0 },
    { "PathUnquoteSpacesW", 0 },
    { "PcwAddQueryItem", 0 },
    { "PcwClearCounterSetSecurity", 0 },
    { "PcwCollectData", 0 },
    { "PcwCompleteNotification", 0 },
    { "PcwCreateNotifier", 0 },
    { "PcwCreateQuery", 0 },
    { "PcwDisconnectCounterSet", 0 },
    { "PcwEnumerateInstances", 0 },
    { "PcwIsNotifierAlive", 0 },
    { "PcwQueryCounterSetSecurity", 0 },
    { "PcwReadNotificationData", 0 },
    { "PcwRegisterCounterSet", 0 },
    { "PcwRemoveQueryItem", 0 },
    { "PcwSendNotification", 0 },
    { "PcwSendStatelessNotification", 0 },
    { "PcwSetCounterSetSecurity", 0 },
    { "PcwSetQueryItemUserData", 0 },
    { "PeekConsoleInputA", 0 },
    { "PeekConsoleInputW", 0 },
    { "PeekNamedPipe", 0 },
    { "PerfCreateInstance", 0 },
    { "PerfDecrementULongCounterValue", 0 },
    { "PerfDecrementULongLongCounterValue", 0 },
    { "PerfDeleteInstance", 0 },
    { "PerfIncrementULongCounterValue", 0 },
    { "PerfIncrementULongLongCounterValue", 0 },
    { "PerfQueryInstance", 0 },
    { "PerfSetCounterRefValue", 0 },
    { "PerfSetCounterSetInfo", 0 },
    { "PerfSetULongCounterValue", 0 },
    { "PerfSetULongLongCounterValue", 0 },
    { "PerfStartProvider", 0 },
    { "PerfStartProviderEx", 0 },
    { "PerfStopProvider", 0 },
    { "PoolPerAppKeyStateInternal", 0 },
    { "PopIoRingCompletion", 0 },
    { "PostQueuedCompletionStatus", 0 },
    { "PrefetchVirtualMemory", 0 },
    { "PrivCopyFileExW", 0 },
    { "PrivilegeCheck", 0 },
    { "PrivilegedServiceAuditAlarmW", 0 },
    { "ProcessIdToSessionId", 0 },
    { "ProductIdFromPackageFamilyName", 0 },
    { "PsmCreateKey", 0 },
    { "PsmCreateKeyWithDynamicId", 0 },
    { "PsmEqualApplication", 0 },
    { "PsmEqualPackage", 0 },
    { "PsmGetApplicationNameFromKey", 0 },
    { "PsmGetAumidFromKey", 0 },
    { "PsmGetDynamicIdFromKey", 0 },
    { "PsmGetKeyFromProcess", 0 },
    { "PsmGetKeyFromToken", 0 },
    { "PsmGetPackageFullNameFromKey", 0 },
    { "PsmIsChildKey", 0 },
    { "PsmIsDynamicKey", 0 },
    { "PsmIsValidKey", 0 },
    { "PssCaptureSnapshot", 0 },
    { "PssDuplicateSnapshot", 0 },
    { "PssFreeSnapshot", 0 },
    { "PssQuerySnapshot", 0 },
    { "PssWalkMarkerCreate", 0 },
    { "PssWalkMarkerFree", 0 },
    { "PssWalkMarkerGetPosition", 0 },
    { "PssWalkMarkerSeekToBeginning", 0 },
    { "PssWalkMarkerSetPosition", 0 },
    { "PssWalkSnapshot", 0 },
    { "PublishStateChangeNotification", 0 },
    { "PublisherFromPackageFullName", 0 },
    { "PulseEvent", 0 },
    { "PurgeComm", 0 },
    { "QISearch", 0 },
    { "QueryActCtxSettingsW", 0 },
    { "QueryActCtxW", 0 },
    { "QueryAuxiliaryCounterFrequency", 0 },
    { "QueryDepthSList", "NTDLL.RtlQueryDepthSList" },
    { "QueryDosDeviceW", 0 },
    { "QueryFullProcessImageNameA", 0 },
    { "QueryFullProcessImageNameW", 0 },
    { "QueryGlobalizationUserSettingsStatus", 0 },
    { "QueryIdleProcessorCycleTime", 0 },
    { "QueryIdleProcessorCycleTimeEx", 0 },
    { "QueryInterruptTime", 0 },
    { "QueryInterruptTimePrecise", 0 },
    { "QueryIoRingCapabilities", 0 },
    { "QueryMemoryResourceNotification", 0 },
    { "QueryOptionalDelayLoadedAPI", 0 },
    { "QueryPartitionInformation", 0 },
    { "QueryPerformanceCounter", "NTDLL.RtlQueryPerformanceCounter" },
    { "QueryPerformanceFrequency", "NTDLL.RtlQueryPerformanceFrequency" },
    { "QueryProcessAffinityUpdateMode", 0 },
    { "QueryProcessCycleTime", 0 },
    { "QueryProtectedPolicy", 0 },
    { "QuerySecurityAccessMask", 0 },
    { "QueryStateAtomValueInfo", 0 },
    { "QueryStateContainerCreatedNew", 0 },
    { "QueryStateContainerItemInfo", 0 },
    { "QueryThreadCycleTime", 0 },
    { "QueryThreadpoolStackInformation", 0 },
    { "QueryUnbiasedInterruptTime", "NTDLL.RtlQueryUnbiasedInterruptTime" },
    { "QueryUnbiasedInterruptTimePrecise", 0 },
    { "QueryVirtualMemoryInformation", 0 },
    { "QueryWorkingSet", 0 },
    { "QueryWorkingSetEx", 0 },
    { "QueueUserAPC", 0 },
    { "QueueUserAPC2", 0 },
    { "QueueUserWorkItem", 0 },
    { "QuirkGetData", 0 },
    { "QuirkGetData2", 0 },
    { "QuirkIsEnabled", 0 },
    { "QuirkIsEnabled2", 0 },
    { "QuirkIsEnabled3", 0 },
    { "QuirkIsEnabledForPackage", 0 },
    { "QuirkIsEnabledForPackage2", 0 },
    { "QuirkIsEnabledForPackage3", 0 },
    { "QuirkIsEnabledForPackage4", 0 },
    { "QuirkIsEnabledForProcess", 0 },
    { "RaiseCustomSystemEventTrigger", 0 },
    { "RaiseException", 0 },
    { "RaiseFailFastException", 0 },
    { "ReOpenFile", 0 },
    { "ReadConsoleA", 0 },
    { "ReadConsoleInputA", 0 },
    { "ReadConsoleInputExA", 0 },
    { "ReadConsoleInputExW", 0 },
    { "ReadConsoleInputW", 0 },
    { "ReadConsoleOutputA", 0 },
    { "ReadConsoleOutputAttribute", 0 },
    { "ReadConsoleOutputCharacterA", 0 },
    { "ReadConsoleOutputCharacterW", 0 },
    { "ReadConsoleOutputW", 0 },
    { "ReadConsoleW", 0 },
    { "ReadDirectoryChangesExW", 0 },
    { "ReadDirectoryChangesW", 0 },
    { "ReadFile", 0 },
    { "ReadFileEx", 0 },
    { "ReadFileScatter", 0 },
    { "ReadProcessMemory", 0 },
    { "ReadStateAtomValue", 0 },
    { "ReadStateContainerValue", 0 },
    { "ReclaimVirtualMemory", 0 },
    { "RecordFeatureUsage2", 0 },
    { "RefreshPackageInfo", 0 },
    { "RefreshPolicyExInternal", 0 },
    { "RefreshPolicyInternal", 0 },
    { "RegCloseKey", 0 },
    { "RegCopyTreeW", 0 },
    { "RegCreateKeyExA", 0 },
    { "RegCreateKeyExInternalA", 0 },
    { "RegCreateKeyExInternalW", 0 },
    { "RegCreateKeyExW", 0 },
    { "RegDeleteKeyExA", 0 },
    { "RegDeleteKeyExInternalA", 0 },
    { "RegDeleteKeyExInternalW", 0 },
    { "RegDeleteKeyExW", 0 },
    { "RegDeleteKeyValueA", 0 },
    { "RegDeleteKeyValueW", 0 },
    { "RegDeleteTreeA", 0 },
    { "RegDeleteTreeW", 0 },
    { "RegDeleteValueA", 0 },
    { "RegDeleteValueW", 0 },
    { "RegDisablePredefinedCacheEx", 0 },
    { "RegEnumKeyExA", 0 },
    { "RegEnumKeyExW", 0 },
    { "RegEnumValueA", 0 },
    { "RegEnumValueW", 0 },
    { "RegFlushKey", 0 },
    { "RegGetKeySecurity", 0 },
    { "RegGetValueA", 0 },
    { "RegGetValueW", 0 },
    { "RegKrnGetAppKeyEventAddressInternal", 0 },
    { "RegKrnGetAppKeyLoaded", 0 },
    { "RegKrnGetClassesEnumTableAddressInternal", 0 },
    { "RegKrnGetHKEY_ClassesRootAddress", 0 },
    { "RegKrnGetTermsrvRegistryExtensionFlags", 0 },
    { "RegKrnResetAppKeyLoaded", 0 },
    { "RegKrnSetDllHasThreadStateGlobal", 0 },
    { "RegKrnSetTermsrvRegistryExtensionFlags", 0 },
    { "RegLoadAppKeyA", 0 },
    { "RegLoadAppKeyW", 0 },
    { "RegLoadKeyA", 0 },
    { "RegLoadKeyW", 0 },
    { "RegLoadMUIStringA", 0 },
    { "RegLoadMUIStringW", 0 },
    { "RegNotifyChangeKeyValue", 0 },
    { "RegOpenCurrentUser", 0 },
    { "RegOpenKeyExA", 0 },
    { "RegOpenKeyExInternalA", 0 },
    { "RegOpenKeyExInternalW", 0 },
    { "RegOpenKeyExW", 0 },
    { "RegOpenUserClassesRoot", 0 },
    { "RegQueryInfoKeyA", 0 },
    { "RegQueryInfoKeyW", 0 },
    { "RegQueryMultipleValuesA", 0 },
    { "RegQueryMultipleValuesW", 0 },
    { "RegQueryValueExA", 0 },
    { "RegQueryValueExW", 0 },
    { "RegRestoreKeyA", 0 },
    { "RegRestoreKeyW", 0 },
    { "RegSaveKeyExA", 0 },
    { "RegSaveKeyExW", 0 },
    { "RegSetKeySecurity", 0 },
    { "RegSetKeyValueA", 0 },
    { "RegSetKeyValueW", 0 },
    { "RegSetValueExA", 0 },
    { "RegSetValueExW", 0 },
    { "RegUnLoadKeyA", 0 },
    { "RegUnLoadKeyW", 0 },
    { "RegisterApplicationRestart", 0 },
    { "RegisterBadMemoryNotification", 0 },
    { "RegisterGPNotificationInternal", 0 },
    { "RegisterStateChangeNotification", 0 },
    { "RegisterStateLock", 0 },
    { "RegisterTraceGuidsW", "NTDLL.EtwRegisterTraceGuidsW" },
    { "RegisterWaitForSingleObjectEx", 0 },
    { "ReleaseActCtx", 0 },
    { "ReleaseMutex", 0 },
    { "ReleaseMutexWhenCallbackReturns", "NTDLL.TpCallbackReleaseMutexOnCompletion" },
    { "ReleasePackagedDataForFile", 0 },
    { "ReleasePseudoConsole", 0 },
    { "ReleaseSRWLockExclusive", "NTDLL.RtlReleaseSRWLockExclusive" },
    { "ReleaseSRWLockShared", "NTDLL.RtlReleaseSRWLockShared" },
    { "ReleaseSemaphore", 0 },
    { "ReleaseSemaphoreWhenCallbackReturns", "NTDLL.TpCallbackReleaseSemaphoreOnCompletion" },
    { "ReleaseStateLock", 0 },
    { "RemapPredefinedHandleInternal", 0 },
    { "RemoveDirectory2A", 0 },
    { "RemoveDirectory2W", 0 },
    { "RemoveDirectoryA", 0 },
    { "RemoveDirectoryFromAppW", 0 },
    { "RemoveDirectoryW", 0 },
    { "RemoveDllDirectory", 0 },
    { "RemoveExtensionProgIds", 0 },
    { "RemovePackageDependency", 0 },
    { "RemovePackageStatus", 0 },
    { "RemovePackageStatusForUser", 0 },
    { "RemoveVectoredContinueHandler", "NTDLL.RtlRemoveVectoredContinueHandler" },
    { "RemoveVectoredExceptionHandler", "NTDLL.RtlRemoveVectoredExceptionHandler" },
    { "ReplaceFileExInternal", 0 },
    { "ReplaceFileFromAppW", 0 },
    { "ReplaceFileW", 0 },
    { "ResetEvent", 0 },
    { "ResetState", 0 },
    { "ResetWriteWatch", 0 },
    { "ResizePseudoConsole", 0 },
    { "ResolveDelayLoadedAPI", 0 },
    { "ResolveDelayLoadsFromDll", 0 },
    { "ResolveLocaleName", 0 },
    { "RestoreLastError", "NTDLL.RtlRestoreLastWin32Error" },
    { "RestoreThreadPreferredUILanguages", 0 },
    { "ResumeThread", 0 },
    { "RevertToSelf", 0 },
    { "RsopLoggingEnabledInternal", 0 },
    { "SHCoCreateInstance", 0 },
    { "SHExpandEnvironmentStringsA", 0 },
    { "SHExpandEnvironmentStringsW", 0 },
    { "SHLoadIndirectString", 0 },
    { "SHLoadIndirectStringInternal", 0 },
    { "SHRegCloseUSKey", 0 },
    { "SHRegCreateUSKeyA", 0 },
    { "SHRegCreateUSKeyW", 0 },
    { "SHRegDeleteEmptyUSKeyA", 0 },
    { "SHRegDeleteEmptyUSKeyW", 0 },
    { "SHRegDeleteUSValueA", 0 },
    { "SHRegDeleteUSValueW", 0 },
    { "SHRegEnumUSKeyA", 0 },
    { "SHRegEnumUSKeyW", 0 },
    { "SHRegEnumUSValueA", 0 },
    { "SHRegEnumUSValueW", 0 },
    { "SHRegGetBoolUSValueA", 0 },
    { "SHRegGetBoolUSValueW", 0 },
    { "SHRegGetUSValueA", 0 },
    { "SHRegGetUSValueW", 0 },
    { "SHRegOpenUSKeyA", 0 },
    { "SHRegOpenUSKeyW", 0 },
    { "SHRegQueryInfoUSKeyA", 0 },
    { "SHRegQueryInfoUSKeyW", 0 },
    { "SHRegQueryUSValueA", 0 },
    { "SHRegQueryUSValueW", 0 },
    { "SHRegSetUSValueA", 0 },
    { "SHRegSetUSValueW", 0 },
    { "SHRegWriteUSValueA", 0 },
    { "SHRegWriteUSValueW", 0 },
    { "SHTruncateString", 0 },
    { "SaveAlternatePackageRootPath", 0 },
    { "SaveStateRootFolderPath", 0 },
    { "ScrollConsoleScreenBufferA", 0 },
    { "ScrollConsoleScreenBufferW", 0 },
    { "SearchPathA", 0 },
    { "SearchPathW", 0 },
    { "SetAclInformation", 0 },
    { "SetCachedSigningLevel", 0 },
    { "SetCalendarInfoW", 0 },
    { "SetClientDynamicTimeZoneInformation", 0 },
    { "SetClientTimeZoneInformation", 0 },
    { "SetCommBreak", 0 },
    { "SetCommConfig", 0 },
    { "SetCommMask", 0 },
    { "SetCommState", 0 },
    { "SetCommTimeouts", 0 },
    { "SetComputerNameA", 0 },
    { "SetComputerNameEx2W", 0 },
    { "SetComputerNameExA", 0 },
    { "SetComputerNameExW", 0 },
    { "SetComputerNameW", 0 },
    { "SetConsoleActiveScreenBuffer", 0 },
    { "SetConsoleCP", 0 },
    { "SetConsoleCtrlHandler", 0 },
    { "SetConsoleCursorInfo", 0 },
    { "SetConsoleCursorPosition", 0 },
    { "SetConsoleDisplayMode", 0 },
    { "SetConsoleHistoryInfo", 0 },
    { "SetConsoleInputExeNameA", 0 },
    { "SetConsoleInputExeNameW", 0 },
    { "SetConsoleMode", 0 },
    { "SetConsoleNumberOfCommandsA", 0 },
    { "SetConsoleNumberOfCommandsW", 0 },
    { "SetConsoleOutputCP", 0 },
    { "SetConsoleScreenBufferInfoEx", 0 },
    { "SetConsoleScreenBufferSize", 0 },
    { "SetConsoleTextAttribute", 0 },
    { "SetConsoleTitleA", 0 },
    { "SetConsoleTitleW", 0 },
    { "SetConsoleWindowInfo", 0 },
    { "SetCriticalSectionSpinCount", "NTDLL.RtlSetCriticalSectionSpinCount" },
    { "SetCurrentConsoleFontEx", 0 },
    { "SetCurrentDirectoryA", 0 },
    { "SetCurrentDirectoryW", 0 },
    { "SetDefaultDllDirectories", 0 },
    { "SetDynamicTimeZoneInformation", 0 },
    { "SetEndOfFile", 0 },
    { "SetEnvironmentStringsW", 0 },
    { "SetEnvironmentVariableA", 0 },
    { "SetEnvironmentVariableW", 0 },
    { "SetErrorMode", 0 },
    { "SetEvent", 0 },
    { "SetEventWhenCallbackReturns", "NTDLL.TpCallbackSetEventOnCompletion" },
    { "SetExtensionProperty", 0 },
    { "SetFileApisToANSI", 0 },
    { "SetFileApisToOEM", 0 },
    { "SetFileAttributesA", 0 },
    { "SetFileAttributesFromAppW", 0 },
    { "SetFileAttributesW", 0 },
    { "SetFileInformationByHandle", 0 },
    { "SetFileIoOverlappedRange", 0 },
    { "SetFilePointer", 0 },
    { "SetFilePointerEx", 0 },
    { "SetFileSecurityW", 0 },
    { "SetFileTime", 0 },
    { "SetFileValidData", 0 },
    { "SetHandleCount", 0 },
    { "SetHandleInformation", 0 },
    { "SetIoRingCompletionEvent", 0 },
    { "SetIsDeveloperModeEnabled", 0 },
    { "SetIsSideloadingEnabled", 0 },
    { "SetKernelObjectSecurity", 0 },
    { "SetLastConsoleEventActive", 0 },
    { "SetLastError", "NTDLL.RtlSetLastWin32Error" },
    { "SetLocalTime", 0 },
    { "SetLocaleInfoW", 0 },
    { "SetNamedPipeHandleState", 0 },
    { "SetPersistedRegistryBOOL", 0 },
    { "SetPersistedRegistryDWORD", 0 },
    { "SetPersistedRegistryString", 0 },
    { "SetPersistedRegistryValue", 0 },
    { "SetPriorityClass", 0 },
    { "SetPrivateObjectSecurity", 0 },
    { "SetPrivateObjectSecurityEx", 0 },
    { "SetProcessAffinityUpdateMode", 0 },
    { "SetProcessDefaultCpuSetMasks", 0 },
    { "SetProcessDefaultCpuSets", 0 },
    { "SetProcessDynamicEHContinuationTargets", 0 },
    { "SetProcessDynamicEnforcedCetCompatibleRanges", 0 },
    { "SetProcessGroupAffinity", 0 },
    { "SetProcessInformation", 0 },
    { "SetProcessMitigationPolicy", 0 },
    { "SetProcessPreferredUILanguages", 0 },
    { "SetProcessPriorityBoost", 0 },
    { "SetProcessShutdownParameters", 0 },
    { "SetProcessValidCallTargets", 0 },
    { "SetProcessValidCallTargetsForMappedView", 0 },
    { "SetProcessWorkingSetSize", 0 },
    { "SetProcessWorkingSetSizeEx", 0 },
    { "SetProtectedPolicy", 0 },
    { "SetProtocolProperty", 0 },
    { "SetRoamingLastObservedChangeTime", 0 },
    { "SetSecurityAccessMask", 0 },
    { "SetSecurityDescriptorControl", 0 },
    { "SetSecurityDescriptorDacl", 0 },
    { "SetSecurityDescriptorGroup", 0 },
    { "SetSecurityDescriptorOwner", 0 },
    { "SetSecurityDescriptorRMControl", 0 },
    { "SetSecurityDescriptorSacl", 0 },
    { "SetStateVersion", 0 },
    { "SetStdHandle", 0 },
    { "SetStdHandleEx", 0 },
    { "SetSystemFileCacheSize", 0 },
    { "SetSystemTime", 0 },
    { "SetSystemTimeAdjustment", 0 },
    { "SetSystemTimeAdjustmentPrecise", 0 },
    { "SetThreadContext", 0 },
    { "SetThreadDescription", 0 },
    { "SetThreadErrorMode", 0 },
    { "SetThreadGroupAffinity", 0 },
    { "SetThreadIdealProcessor", 0 },
    { "SetThreadIdealProcessorEx", 0 },
    { "SetThreadInformation", 0 },
    { "SetThreadLocale", 0 },
    { "SetThreadPreferredUILanguages", 0 },
    { "SetThreadPreferredUILanguages2", 0 },
    { "SetThreadPriority", 0 },
    { "SetThreadPriorityBoost", 0 },
    { "SetThreadSelectedCpuSetMasks", 0 },
    { "SetThreadSelectedCpuSets", 0 },
    { "SetThreadStackGuarantee", 0 },
    { "SetThreadToken", 0 },
    { "SetThreadUILanguage", 0 },
    { "SetThreadpoolStackInformation", 0 },
    { "SetThreadpoolThreadMaximum", "NTDLL.TpSetPoolMaxThreads" },
    { "SetThreadpoolThreadMinimum", 0 },
    { "SetThreadpoolTimer", "NTDLL.TpSetTimer" },
    { "SetThreadpoolTimerEx", "NTDLL.TpSetTimerEx" },
    { "SetThreadpoolWait", "NTDLL.TpSetWait" },
    { "SetThreadpoolWaitEx", "NTDLL.TpSetWaitEx" },
    { "SetTimeZoneInformation", 0 },
    { "SetTokenInformation", 0 },
    { "SetUnhandledExceptionFilter", 0 },
    { "SetUserGeoID", 0 },
    { "SetUserGeoName", 0 },
    { "SetWaitableTimer", 0 },
    { "SetWaitableTimerEx", 0 },
    { "SetXStateFeaturesMask", 0 },
    { "SetupComm", 0 },
    { "SharedLocalIsEnabled", 0 },
    { "SignalObjectAndWait", 0 },
    { "SizeofResource", 0 },
    { "Sleep", 0 },
    { "SleepConditionVariableCS", 0 },
    { "SleepConditionVariableSRW", 0 },
    { "SleepEx", 0 },
    { "SpecialMBToWC", 0 },
    { "StartThreadpoolIo", "NTDLL.TpStartAsyncIoOperation" },
    { "StrCSpnA", 0 },
    { "StrCSpnIA", 0 },
    { "StrCSpnIW", 0 },
    { "StrCSpnW", 0 },
    { "StrCatBuffA", 0 },
    { "StrCatBuffW", 0 },
    { "StrCatChainW", 0 },
    { "StrChrA", 0 },
    { "StrChrA_MB", 0 },
    { "StrChrIA", 0 },
    { "StrChrIW", 0 },
    { "StrChrNIW", 0 },
    { "StrChrNW", 0 },
    { "StrChrW", 0 },
    { "StrCmpCA", 0 },
    { "StrCmpCW", 0 },
    { "StrCmpICA", 0 },
    { "StrCmpICW", 0 },
    { "StrCmpIW", 0 },
    { "StrCmpLogicalW", 0 },
    { "StrCmpNA", 0 },
    { "StrCmpNCA", 0 },
    { "StrCmpNCW", 0 },
    { "StrCmpNIA", 0 },
    { "StrCmpNICA", 0 },
    { "StrCmpNICW", 0 },
    { "StrCmpNIW", 0 },
    { "StrCmpNW", 0 },
    { "StrCmpW", 0 },
    { "StrCpyNW", 0 },
    { "StrCpyNXA", 0 },
    { "StrCpyNXW", 0 },
    { "StrDupA", 0 },
    { "StrDupW", 0 },
    { "StrIsIntlEqualA", 0 },
    { "StrIsIntlEqualW", 0 },
    { "StrPBrkA", 0 },
    { "StrPBrkW", 0 },
    { "StrRChrA", 0 },
    { "StrRChrIA", 0 },
    { "StrRChrIW", 0 },
    { "StrRChrW", 0 },
    { "StrRStrIA", 0 },
    { "StrRStrIW", 0 },
    { "StrSpnA", 0 },
    { "StrSpnW", 0 },
    { "StrStrA", 0 },
    { "StrStrIA", 0 },
    { "StrStrIW", 0 },
    { "StrStrNIW", 0 },
    { "StrStrNW", 0 },
    { "StrStrW", 0 },
    { "StrToInt64ExA", 0 },
    { "StrToInt64ExW", 0 },
    { "StrToIntA", 0 },
    { "StrToIntExA", 0 },
    { "StrToIntExW", 0 },
    { "StrToIntW", 0 },
    { "StrTrimA", 0 },
    { "StrTrimW", 0 },
    { "SubmitIoRing", 0 },
    { "SubmitThreadpoolWork", "NTDLL.TpPostWork" },
    { "SubscribeEdpEnabledStateChange", 0 },
    { "SubscribeFeatureUsageFlush", 0 },
    { "SubscribeStateChangeNotification", 0 },
    { "SubscribeWdagEnabledStateChange", 0 },
    { "SuspendThread", 0 },
    { "SwitchToFiber", 0 },
    { "SwitchToThread", 0 },
    { "SystemTimeToFileTime", 0 },
    { "SystemTimeToTzSpecificLocalTime", 0 },
    { "SystemTimeToTzSpecificLocalTimeEx", 0 },
    { "TerminateEnclave", 0 },
    { "TerminateProcess", 0 },
    { "TerminateProcessOnMemoryExhaustion", 0 },
    { "TerminateThread", 0 },
    { "TestClose", 0 },
    { "TestControlReporting", 0 },
    { "TestCreate", 0 },
    { "TestOpen", 0 },
    { "TestQueryData", 0 },
    { "TestRecoverResults", 0 },
    { "TestReport", 0 },
    { "TestUnlockData", 0 },
    { "TlsAlloc", 0 },
    { "TlsFree", 0 },
    { "TlsGetValue", 0 },
    { "TlsGetValue2", 0 },
    { "TlsSetValue", 0 },
    { "TraceEvent", "NTDLL.EtwLogTraceEvent" },
    { "TraceMessage", "NTDLL.EtwTraceMessage" },
    { "TraceMessageVa", "NTDLL.EtwTraceMessageVa" },
    { "TransactNamedPipe", 0 },
    { "TransmitCommChar", 0 },
    { "TryAcquireSRWLockExclusive", "NTDLL.RtlTryAcquireSRWLockExclusive" },
    { "TryAcquireSRWLockShared", "NTDLL.RtlTryAcquireSRWLockShared" },
    { "TryCreatePackageDependency", 0 },
    { "TryCreatePackageDependency2", 0 },
    { "TryEnterCriticalSection", "NTDLL.RtlTryEnterCriticalSection" },
    { "TrySubmitThreadpoolCallback", 0 },
    { "TzSpecificLocalTimeToSystemTime", 0 },
    { "TzSpecificLocalTimeToSystemTimeEx", 0 },
    { "UnhandledExceptionFilter", 0 },
    { "UnlockFile", 0 },
    { "UnlockFileEx", 0 },
    { "UnmapViewOfFile", 0 },
    { "UnmapViewOfFile2", 0 },
    { "UnmapViewOfFileEx", 0 },
    { "UnregisterApplicationRestart", 0 },
    { "UnregisterBadMemoryNotification", 0 },
    { "UnregisterGPNotificationInternal", 0 },
    { "UnregisterStateChangeNotification", 0 },
    { "UnregisterStateLock", 0 },
    { "UnregisterTraceGuids", "NTDLL.EtwUnregisterTraceGuids" },
    { "UnregisterWaitEx", 0 },
    { "UnsubscribeEdpEnabledStateChange", 0 },
    { "UnsubscribeFeatureUsageFlush", 0 },
    { "UnsubscribeStateChangeNotification", 0 },
    { "UnsubscribeWdagEnabledStateChange", 0 },
    { "UpdatePackageStatus", 0 },
    { "UpdatePackageStatusForUser", 0 },
    { "UpdatePackageStatusForUserSid", 0 },
    { "UpdateProcThreadAttribute", 0 },
    { "UrlApplySchemeA", 0 },
    { "UrlApplySchemeW", 0 },
    { "UrlCanonicalizeA", 0 },
    { "UrlCanonicalizeW", 0 },
    { "UrlCombineA", 0 },
    { "UrlCombineW", 0 },
    { "UrlCompareA", 0 },
    { "UrlCompareW", 0 },
    { "UrlCreateFromPathA", 0 },
    { "UrlCreateFromPathW", 0 },
    { "UrlEscapeA", 0 },
    { "UrlEscapeW", 0 },
    { "UrlFixupW", 0 },
    { "UrlGetLocationA", 0 },
    { "UrlGetLocationW", 0 },
    { "UrlGetPartA", 0 },
    { "UrlGetPartW", 0 },
    { "UrlHashA", 0 },
    { "UrlHashW", 0 },
    { "UrlIsA", 0 },
    { "UrlIsNoHistoryA", 0 },
    { "UrlIsNoHistoryW", 0 },
    { "UrlIsOpaqueA", 0 },
    { "UrlIsOpaqueW", 0 },
    { "UrlIsW", 0 },
    { "UrlUnescapeA", 0 },
    { "UrlUnescapeW", 0 },
    { "VerFindFileA", 0 },
    { "VerFindFileW", 0 },
    { "VerLanguageNameA", 0 },
    { "VerLanguageNameW", 0 },
    { "VerQueryValueA", 0 },
    { "VerQueryValueW", 0 },
    { "VerSetConditionMask", "NTDLL.VerSetConditionMask" },
    { "VerifyApplicationUserModelId", 0 },
    { "VerifyApplicationUserModelIdA", 0 },
    { "VerifyPackageFamilyName", 0 },
    { "VerifyPackageFamilyNameA", 0 },
    { "VerifyPackageFullName", 0 },
    { "VerifyPackageFullNameA", 0 },
    { "VerifyPackageId", 0 },
    { "VerifyPackageIdA", 0 },
    { "VerifyPackageName", 0 },
    { "VerifyPackageNameA", 0 },
    { "VerifyPackagePublisher", 0 },
    { "VerifyPackagePublisherA", 0 },
    { "VerifyPackageRelativeApplicationId", 0 },
    { "VerifyPackageRelativeApplicationIdA", 0 },
    { "VerifyScripts", 0 },
    { "VirtualAlloc", 0 },
    { "VirtualAlloc2", 0 },
    { "VirtualAlloc2FromApp", 0 },
    { "VirtualAllocEx", 0 },
    { "VirtualAllocExNuma", 0 },
    { "VirtualAllocFromApp", 0 },
    { "VirtualFree", 0 },
    { "VirtualFreeEx", 0 },
    { "VirtualLock", 0 },
    { "VirtualProtect", 0 },
    { "VirtualProtectEx", 0 },
    { "VirtualProtectFromApp", 0 },
    { "VirtualQuery", 0 },
    { "VirtualQueryEx", 0 },
    { "VirtualUnlock", 0 },
    { "VirtualUnlockEx", 0 },
    { "WTSGetServiceSessionId", 0 },
    { "WTSIsServerContainer", 0 },
    { "WaitCommEvent", 0 },
    { "WaitForDebugEvent", 0 },
    { "WaitForDebugEventEx", 0 },
    { "WaitForMachinePolicyForegroundProcessingInternal", 0 },
    { "WaitForMultipleObjects", 0 },
    { "WaitForMultipleObjectsEx", 0 },
    { "WaitForSingleObject", 0 },
    { "WaitForSingleObjectEx", 0 },
    { "WaitForThreadpoolIoCallbacks", "NTDLL.TpWaitForIoCompletion" },
    { "WaitForThreadpoolTimerCallbacks", "NTDLL.TpWaitForTimer" },
    { "WaitForThreadpoolWaitCallbacks", "NTDLL.TpWaitForWait" },
    { "WaitForThreadpoolWorkCallbacks", "NTDLL.TpWaitForWork" },
    { "WaitForUserPolicyForegroundProcessingInternal", 0 },
    { "WaitNamedPipeW", 0 },
    { "WaitOnAddress", 0 },
    { "WakeAllConditionVariable", "NTDLL.RtlWakeAllConditionVariable" },
    { "WakeByAddressAll", "NTDLL.RtlWakeAddressAll" },
    { "WakeByAddressSingle", "NTDLL.RtlWakeAddressSingle" },
    { "WakeConditionVariable", "NTDLL.RtlWakeConditionVariable" },
    { "WerGetFlags", 0 },
    { "WerRegisterAdditionalProcess", 0 },
    { "WerRegisterAppLocalDump", 0 },
    { "WerRegisterCustomMetadata", 0 },
    { "WerRegisterExcludedMemoryBlock", 0 },
    { "WerRegisterFile", 0 },
    { "WerRegisterMemoryBlock", 0 },
    { "WerRegisterRuntimeExceptionModule", 0 },
    { "WerSetFlags", 0 },
    { "WerSetMaxProcessHoldMilliseconds", 0 },
    { "WerUnregisterAdditionalProcess", 0 },
    { "WerUnregisterAppLocalDump", 0 },
    { "WerUnregisterCustomMetadata", 0 },
    { "WerUnregisterExcludedMemoryBlock", 0 },
    { "WerUnregisterFile", 0 },
    { "WerUnregisterMemoryBlock", 0 },
    { "WerUnregisterRuntimeExceptionModule", 0 },
    { "WerpNotifyLoadStringResource", 0 },
    { "WerpNotifyUseStringResource", 0 },
    { "WideCharToMultiByte", 0 },
    { "WilFailureNotifyWatchers", 0 },
    { "WilFailureWatcherResume", 0 },
    { "WilFailureWatcherSubscribe", 0 },
    { "WilFailureWatcherSuspend", 0 },
    { "WilFailureWatcherUnsubscribe", 0 },
    { "Wow64DisableWow64FsRedirection", 0 },
    { "Wow64EnableWow64FsRedirection", 0 },
    { "Wow64GetThreadContext", 0 },
    { "Wow64RevertWow64FsRedirection", 0 },
    { "Wow64SetThreadContext", 0 },
    { "Wow64SetThreadDefaultGuestMachine", 0 },
    { "Wow64SuspendThread", 0 },
    { "WriteConsoleA", 0 },
    { "WriteConsoleInputA", 0 },
    { "WriteConsoleInputW", 0 },
    { "WriteConsoleOutputA", 0 },
    { "WriteConsoleOutputAttribute", 0 },
    { "WriteConsoleOutputCharacterA", 0 },
    { "WriteConsoleOutputCharacterW", 0 },
    { "WriteConsoleOutputW", 0 },
    { "WriteConsoleW", 0 },
    { "WriteFile", 0 },
    { "WriteFileEx", 0 },
    { "WriteFileGather", 0 },
    { "WriteProcessMemory", 0 },
    { "WriteStateAtomValue", 0 },
    { "WriteStateContainerValue", 0 },
    { "ZombifyActCtx", 0 },
    { "_AddMUIStringToCache", 0 },
    { "_GetMUIStringFromCache", 0 },
    { "_OpenMuiStringCache", 0 },
    { "__C_specific_handler", "NTDLL.__C_specific_handler" },
    { "__FC_Query_Config", 0 },
    { "__FC_Query_System", 0 },
    { "__FC_Report", 0 },
    { "__FC_Subscribe", 0 },
    { "__FC_Unsubscribe", 0 },
    { "__argc", 0 },
    { "__chkstk", "NTDLL.__chkstk" },
    { "__dllonexit3", 0 },
    { "__misaligned_access", "NTDLL.__misaligned_access" },
    { "__wargv", 0 },
    { "__wgetmainargs", 0 },
    { "_amsg_exit", 0 },
    { "_c_exit", 0 },
    { "_cexit", 0 },
    { "_exit", 0 },
    { "_initterm", 0 },
    { "_initterm_e", 0 },
    { "_invalid_parameter", 0 },
    { "_local_unwind", "NTDLL._local_unwind" },
    { "_onexit", 0 },
    { "_purecall", 0 },
    { "_time64", 0 },
    { "atexit", 0 },
    { "exit", 0 },
    { "hgets", 0 },
    { "hwprintf", 0 },
    { "lstrcmp", 0 },
    { "lstrcmpA", 0 },
    { "lstrcmpW", 0 },
    { "lstrcmpi", 0 },
    { "lstrcmpiA", 0 },
    { "lstrcmpiW", 0 },
    { "lstrcpyn", 0 },
    { "lstrcpynA", 0 },
    { "lstrcpynW", 0 },
    { "lstrlen", 0 },
    { "lstrlenA", 0 },
    { "lstrlenW", 0 },
    { "time", 0 },
    { "wprintf", 0 },
};

const int g_kernelbaseExportCount = (int)(sizeof(g_kernelbaseExports) / sizeof(g_kernelbaseExports[0]));

/* ================================================================== */
/* PathCch support: a SELF-CONTAINED copy of the path core.            */
/*                                                                     */
/* The verified implementations live in shlwapi.c, but a harness may    */
/* only link ONE source file, so KernelBase cannot call into them.      */
/* Rather than duplicate the code by hand (and risk drift), this block  */
/* is mechanically copied from shlwapi.c's Part 5 and Part 6 with the   */
/* symbols renamed. Both sides are covered by their own harnesses, so   */
/* a divergence shows up as a test failure on whichever side changed.   */
/* ================================================================== */
/* ================================================================== */
/* Part 5: PathCanonicalizeA.                                          */
/*                                                                     */
/* Three rules that only a harness could pin down:                     */
/*   "C:\a\\b"  -> "C:\a\\b"  an EMPTY segment still emits a separator,  */
/*                            and the following segment adds ANOTHER one */
/*                            (which is how a doubled separator survives)*/
/*   "C:\a\b\"  -> "C:\a\b\"  a trailing separator is an empty segment   */
/*   "a\..\x"   -> "\x"       popping to empty leaves a root separator,  */
/*                            while a leading ".." is dropped silently  */
/*   "C:\a\.."  -> "C:\"      a bare drive gets its root back           */
/* ================================================================== */

static void
KbAppend(char* Out, unsigned long Cap, unsigned long* Len, char c)
{
    if (*Len + 1 < Cap) {
        Out[*Len] = c;
    }
    (*Len)++;
}

static int
KbCanonCore(const char* Path, char* Out, unsigned long Cap)
{
    unsigned long len = 0;
    unsigned long segStart[64];
    int segs = 0;
    int needSep = 0;
    int wroteAnything = 0;
    int hasRoot = 0;
    int lastWasSep = 1;
    int afterEmpty = 0;
    int endedWithSep = 0;
    const char* p = Path;

    if (Path == 0 || Out == 0 || Cap == 0) {
        return 0;
    }
    if (p[0] == '\\' && p[1] == '\\') {
        KbAppend(Out, Cap, &len, '\\');
        KbAppend(Out, Cap, &len, '\\');
        p += 2;
        wroteAnything = 1;
        hasRoot = 1;
    } else if (p[0] != 0 && p[1] == ':') {
        KbAppend(Out, Cap, &len, p[0]);
        KbAppend(Out, Cap, &len, ':');
        KbAppend(Out, Cap, &len, '\\');
        p += (p[2] == '\\') ? 3 : 2;
        wroteAnything = 1;
        hasRoot = 1;
    } else if (p[0] == '\\') {
        KbAppend(Out, Cap, &len, '\\');
        p += 1;
        wroteAnything = 1;
        hasRoot = 1;
    }

    while (*p != 0) {
        const char* s = p;
        unsigned long n;
        while (*p != 0 && *p != '\\') {
            p++;
        }
        n = (unsigned long)(p - s);
        if (*p == '\\') {
            p++;
            endedWithSep = (*p == 0) ? 1 : 0;
        } else {
            endedWithSep = 0;
        }
        if (n == 1 && s[0] == '.') {
            continue;
        }
        if (n == 2 && s[0] == '.' && s[1] == '.') {
            if (segs > 0) {
                segs--;
                len = segStart[segs];
                /*
                 * Drop the separator that introduced the popped segment, unless what remains is a bare prefix
                 * ("C:\" or "\\"). Without this, "C:\a\b\.." comes back as "C:\a\" instead of "C:\a".
                 */
                if (len > 0 && Out[len - 1] == '\\') {
                    unsigned long rootLen = 0;
                    if (hasRoot) {
                        rootLen = (Out[1] == ':') ? 3 : 2;
                    }
                    if (len > rootLen) {
                        len--;
                    }
                }
                if (hasRoot && len > 0 && Out[len - 1] == ':') {
                    KbAppend(Out, Cap, &len, '\\');
                }
                needSep = 1;
                /* After the trim the last character is NOT a separator, so the next segment has to put one back. */
                lastWasSep = (len > 0 && Out[len - 1] == '\\') ? 1 : 0;
                afterEmpty = 0;
            } else if (wroteAnything) {
                needSep = 1;
            }
            continue;
        }
        if (n == 0) {
            KbAppend(Out, Cap, &len, '\\');
            lastWasSep = 1;
            afterEmpty = 1;
            wroteAnything = 1;
            continue;
        }
        if (needSep && len == 0) {
            /* Popped all the way back to nothing: the result keeps a ROOT separator ("a\..\x" -> "\x"), while a
             * ".." seen before anything was written does not ("..\x" -> "x"). */
            KbAppend(Out, Cap, &len, '\\');
        } else if (afterEmpty || !lastWasSep) {
            if (len > 0 || needSep) {
                KbAppend(Out, Cap, &len, '\\');
            } else if (!hasRoot) {
                KbAppend(Out, Cap, &len, '\\');
            }
        }
        needSep = 0;
        afterEmpty = 0;
        if (segs < 64) {
            segStart[segs] = len;
            segs++;
        }
        {
            unsigned long k;
            for (k = 0; k < n; k++) {
                KbAppend(Out, Cap, &len, s[k]);
            }
        }
        lastWasSep = 0;
        wroteAnything = 1;
    }
    if (endedWithSep) {
        KbAppend(Out, Cap, &len, '\\');
    }
    if (len == 0) {
        KbAppend(Out, Cap, &len, '\\');
    } else if (Out[len - 1] == ':') {
        KbAppend(Out, Cap, &len, '\\');
    }
    if (len < Cap) {
        Out[len] = '\0';
    } else {
        Out[Cap - 1] = '\0';
    }
    return 1;
}
/* ================================================================== */
/* Part 6: PathCombineA - concatenation followed by canonicalisation.  */
/*                                                                     */
/* MEASURED:                                                           */
/*   ("C:\a", "b")        -> "C:\a\b"                                  */
/*   ("C:\a", "\b")       -> "C:\b"        a rooted file replaces the dir */
/*   ("C:\a", "d:\b")     -> "d:\b"        an absolute file wins        */
/*   ("C:\a", "d:b")      -> "d:b"         a DRIVE-RELATIVE file is copied VERBATIM */
/*   ("C:\a", NULL)       -> "C:\a"                                     */
/*   (NULL, "b")          -> "b"                                        */
/*   ("", "")             -> "\"                                        */
/*   ("C:", "b")          -> "C:\b"                                     */
/*   ("C:\a\", "..\b")    -> "C:\b"        the join IS canonicalised    */
/*   ("C:\a\b", "..")     -> "C:\a"                                     */
/*   ("\\server\share","x")-> "\\server\share\x"                        */
/* ================================================================== */


static int
KbCombineCore(const char* Directory, const char* File, char* Out, unsigned long Cap)
{
    char joined[520];
    unsigned long used = 0;
    unsigned long i;

    if (Out == 0 || Cap == 0) {
        return 0;
    }
    Out[0] = '\0';
    if (File == 0) {
        /* MEASURED: a NULL file just copies (and canonicalises) the directory. */
        return KbCanonCore(Directory == 0 ? "" : Directory, Out, Cap);
    }
    /* A file with a drive letter is copied verbatim - it is not even canonicalised. */
    if (File[0] != 0 && File[1] == ':') {
        for (i = 0; File[i] != 0 && used + 1 < sizeof(joined); i++) {
            joined[used++] = File[i];
        }
        joined[used] = '\0';
        for (i = 0; i <= used && i + 1 < Cap; i++) {
            Out[i] = joined[i];
        }
        return 1;
    }
    /* MEASURED: an EMPTY file leaves the directory alone (no trailing separator is added). */
    if (File[0] == 0) {
        return KbCanonCore(Directory == 0 ? "" : Directory, Out, Cap);
    }
    /*
     * A rooted file keeps the DRIVE of the directory: ("C:\a", "\b") gives "C:\b", not "\b".
     * A UNC file has no drive to keep, so it replaces the directory outright.
     */
    if (File[0] == '\\') {
        if (Directory != 0 && Directory[0] != 0 && Directory[1] == ':' && File[1] != '\\') {
            joined[0] = Directory[0];
            joined[1] = ':';
            joined[2] = '\0';
            for (i = 0; File[i] != 0 && used + 3 < sizeof(joined); i++) {
                joined[2 + i] = File[i];
                used = 2 + i;
            }
            joined[used + 1] = '\0';
            return KbCanonCore(joined, Out, Cap);
        }
        return KbCanonCore(File, Out, Cap);
    }
    if (Directory == 0 || Directory[0] == 0) {
        return KbCanonCore(File, Out, Cap);
    }
    for (i = 0; Directory[i] != 0 && used + 2 < sizeof(joined); i++) {
        joined[used++] = Directory[i];
    }
    if (used > 0 && joined[used - 1] != '\\' && File[0] != '\\') {
        if (used + 1 < sizeof(joined)) {
            joined[used++] = '\\';
        }
    }
    for (i = 0; File[i] != 0 && used + 1 < sizeof(joined); i++) {
        joined[used++] = File[i];
    }
    joined[used] = '\0';
    return KbCanonCore(joined, Out, Cap);
}



/* ================================================================== */
/* Part 2: PathCchCanonicalizeEx / PathCchCombineEx.                   */
/*                                                                     */
/* MEASURED differences from the shlwapi generation:                   */
/*   - HRESULT instead of BOOL                                         */
/*   - a too-small buffer gives 0x8007007A INSUFFICIENT_BUFFER,        */
/*     where shlwapi's PathCanonicalizeA writes past it                */
/*   - "\\?\C:\a" is canonicalised to "C:\a" (the prefix is stripped)  */
/* ================================================================== */

#define KBCCH_E_INSUFFICIENT 0x8007007Aul
#define KBCCH_S_OK           0x00000000ul
#define KBCCH_E_INVALIDARG   0x80070057ul

static int
KbWideToNarrow(const unsigned short* In, char* Out, unsigned long Cap)
{
    unsigned long i = 0;
    if (In == 0 || Out == 0 || Cap == 0) {
        return 0;
    }
    while (In[i] != 0) {
        if (In[i] > 0x7F || i + 1 >= Cap) {
            return 0;
        }
        Out[i] = (char)In[i];
        i++;
    }
    Out[i] = '\0';
    return 1;
}

static unsigned long
KbNarrowToWide(const char* In, unsigned short* Out, unsigned long Cap)
{
    unsigned long i;
    unsigned long n = 0;
    while (In[n] != 0) {
        n++;
    }
    if (n + 1 > Cap) {
        return KBCCH_E_INSUFFICIENT;
    }
    for (i = 0; i <= n; i++) {
        Out[i] = (unsigned short)(unsigned char)In[i];
    }
    return KBCCH_S_OK;
}

unsigned long
KbPathCchCanonicalize(const unsigned short* In, unsigned short* Out, unsigned long Cap)
{
    char narrowIn[520];
    char narrowOut[520];
    const unsigned short* src = In;

    if (In == 0 || Out == 0 || Cap == 0) {
        return KBCCH_E_INVALIDARG;
    }
    if (In[0] == '\\' && In[1] == '\\' && In[2] == '?' && In[3] == '\\') {
        src = In + 4;
    }
    if (!KbWideToNarrow(src, narrowIn, sizeof(narrowIn))) {
        return KBCCH_E_INVALIDARG;
    }
    KbCanonCore(narrowIn, narrowOut, sizeof(narrowOut));
    return KbNarrowToWide(narrowOut, Out, Cap);
}

unsigned long
KbPathCchCombine(const unsigned short* In, const unsigned short* More, unsigned short* Out, unsigned long Cap)
{
    char narrowIn[520];
    char narrowMore[520];
    char narrowOut[520];

    if (In == 0 || More == 0 || Out == 0 || Cap == 0) {
        return KBCCH_E_INVALIDARG;
    }
    if (!KbWideToNarrow(In, narrowIn, sizeof(narrowIn)) ||
        !KbWideToNarrow(More, narrowMore, sizeof(narrowMore))) {
        return KBCCH_E_INVALIDARG;
    }
    KbCombineCore(narrowIn, narrowMore, narrowOut, sizeof(narrowOut));
    return KbNarrowToWide(narrowOut, Out, Cap);
}

/* ================================================================== */
/* Part 3: PathCchRemoveFileSpec / RenameExtension / AddExtension.     */
/*                                                                     */
/* MEASURED - note S_FALSE (1) is a real answer meaning "unchanged":   */
/*   RemoveFileSpec("C:\a\b.txt")    -> S_OK,    "C:\a"                */
/*   RemoveFileSpec("a.txt")         -> S_OK,    ""                    */
/*   RemoveFileSpec("C:\")           -> S_FALSE, unchanged             */
/*   RemoveFileSpec("C:")            -> S_FALSE, unchanged             */
/*   RemoveFileSpec("")              -> S_FALSE, unchanged             */
/*   RenameExtension("C:\a\b.tar.gz", ".log") -> "C:\a\b.tar.log"      */
/*   RenameExtension("", ".log")     -> ".log"                         */
/*   RenameExtension with cch too small      -> 0x80070057 (NOT 0x7A!)  */
/*   AddExtension("C:\a\b", "txt")   -> "C:\a\b.txt"  (dot added here)  */
/*   AddExtension("C:\a\b.txt","txt")-> S_FALSE, unchanged             */
/*   AddExtension("C:\a\b.", "txt")  -> S_FALSE, unchanged             */
/* ================================================================== */

#define KBPCCH_S_OK          0x00000000ul
#define KBPCCH_S_FALSE       0x00000001ul
#define KBPCCH_E_INVALIDARG  0x80070057ul

static unsigned long
KbWStrLen(const unsigned short* s)
{
    unsigned long n = 0;
    while (s != 0 && s[n] != 0) {
        n++;
    }
    return n;
}

/* Length of the ROOT portion: "C:\" is 3, "C:" is 2, "\\server\share" is the share, "" is 0. */
static unsigned long
KbPathRootLen(const unsigned short* s)
{
    unsigned long i;
    if (s == 0 || s[0] == 0) {
        return 0;
    }
    if (s[0] == '\\' && s[1] == '\\') {
        /* UNC: backslash, server, backslash, share */
        int seen = 0;
        for (i = 2; s[i] != 0; i++) {
            if (s[i] == '\\') {
                seen++;
                if (seen == 2) {
                    return i;
                }
            }
        }
        return i;
    }
    if (s[1] == ':') {
        return (s[2] == '\\') ? 3 : 2;
    }
    if (s[0] == '\\') {
        return 1;
    }
    return 0;
}

unsigned long
KbPathCchRemoveFileSpec(unsigned short* Path, unsigned long Cap)
{
    unsigned long len;
    unsigned long root;
    unsigned long i;
    long cut = -1;

    (void)Cap;
    if (Path == 0) {
        return KBPCCH_E_INVALIDARG;
    }
    len = KbWStrLen(Path);
    root = KbPathRootLen(Path);
    if (len <= root) {
        /* MEASURED: a root (or an empty string) is reported as unchanged with S_FALSE. */
        return KBPCCH_S_FALSE;
    }
    for (i = 0; i < len; i++) {
        if (Path[i] == '\\') {
            cut = (long)i;
        }
    }
    if (cut < 0) {
        Path[0] = 0;
        return KBPCCH_S_OK;
    }
    {
        unsigned long newLen = (unsigned long)cut;
        if (newLen < root) {
            newLen = root;
        }
        Path[newLen] = 0;
    }
    return KBPCCH_S_OK;
}

unsigned long
KbPathCchRenameExtension(unsigned short* Path, unsigned long Cap, const unsigned short* Ext)
{
    unsigned long len;
    unsigned long i;
    unsigned long dot = 0xFFFFFFFFul;
    unsigned long extLen;
    unsigned long slash = 0;
    unsigned long keep;

    if (Path == 0 || Ext == 0) {
        return KBPCCH_E_INVALIDARG;
    }
    len = KbWStrLen(Path);
    extLen = KbWStrLen(Ext);
    for (i = 0; i < len; i++) {
        if (Path[i] == '\\') {
            slash = i + 1;
        }
    }
    for (i = slash; i < len; i++) {
        if (Path[i] == '.') {
            dot = i;
        }
    }
    keep = (dot == 0xFFFFFFFFul) ? len : dot;
    /* MEASURED: too small a buffer is E_INVALIDARG here, not INSUFFICIENT_BUFFER. */
    if (keep + extLen + 1 > Cap) {
        return KBPCCH_E_INVALIDARG;
    }
    for (i = 0; i < extLen; i++) {
        Path[keep + i] = Ext[i];
    }
    Path[keep + extLen] = 0;
    return KBPCCH_S_OK;
}

unsigned long
KbPathCchAddExtension(unsigned short* Path, unsigned long Cap, const unsigned short* Ext)
{
    unsigned long len;
    unsigned long i;
    unsigned long slash = 0;
    unsigned long extLen;

    if (Path == 0 || Ext == 0) {
        return KBPCCH_E_INVALIDARG;
    }
    len = KbWStrLen(Path);
    extLen = KbWStrLen(Ext);
    for (i = 0; i < len; i++) {
        if (Path[i] == '\\') {
            slash = i + 1;
        }
    }
    for (i = slash; i < len; i++) {
        if (Path[i] == '.') {
            /* MEASURED: any dot after the last separator counts, even a trailing one. */
            return KBPCCH_S_FALSE;
        }
    }
    if (len + extLen + 2 > Cap) {
        return KBPCCH_E_INVALIDARG;
    }
    Path[len] = '.';
    for (i = 0; i < extLen; i++) {
        Path[len + 1 + i] = Ext[i];
    }
    Path[len + 1 + extLen] = 0;
    return KBPCCH_S_OK;
}

/* ================================================================== */
/* Part 4: PathCchAddBackslashEx / RemoveBackslashEx / FindExtension / */
/*         IsRoot.                                                     */
/*                                                                     */
/* MEASURED, and the SURPRISES are in IsRoot:                          */
/*   IsRoot("C:\")          -> 1     IsRoot("C:")            -> 0       */
/*   IsRoot("\\server\share")-> 1    IsRoot("\\server\share\")-> 0      */
/*   IsRoot("\\?\C:\")      -> 1     IsRoot("")               -> 0      */
/*   AddBackslashEx  on a path that ALREADY ends in "\" -> S_FALSE      */
/*   AddBackslashEx  on ""                             -> S_FALSE      */
/*   RemoveBackslashEx on "C:\"  -> S_FALSE and the end pointer stops   */
/*                                   ON the backslash (offset 2)        */
/*   FindExtension on "a.b\c"    -> the dot BEFORE the separator does   */
/*                                   not count; the offset is the end   */
/* ================================================================== */

#define KBPCCH_E_INVALIDARG 0x80070057ul

int
KbPathCchIsRoot(const unsigned short* Path)
{
    unsigned long i;
    int separators = 0;

    if (Path == 0 || Path[0] == 0) {
        return 0;
    }
    if (Path[0] == '\\' && Path[1] == '\\') {
        if (Path[2] == '?' && Path[3] == '\\') {
            /* MEASURED: "\\?\C:\" is a root. */
            return (Path[4] != 0 && Path[5] == ':' && Path[6] == '\\' && Path[7] == 0) ? 1 : 0;
        }
        for (i = 2; Path[i] != 0; i++) {
            if (Path[i] == '\\') {
                separators++;
            }
        }
        /* Exactly one separator (between server and share) and no trailing one. */
        return (separators == 1) ? 1 : 0;
    }
    if (Path[1] == ':') {
        /* MEASURED: "C:" alone is NOT a root here, only "C:\". */
        return (Path[2] == '\\' && Path[3] == 0) ? 1 : 0;
    }
    if (Path[0] == '\\') {
        return (Path[1] == 0) ? 1 : 0;
    }
    return 0;
}

unsigned long
KbPathCchAddBackslashEx(unsigned short* Path, unsigned long Cap, unsigned short** End, unsigned long* Remaining)
{
    unsigned long len;
    if (Path == 0) {
        return KBPCCH_E_INVALIDARG;
    }
    len = KbWStrLen(Path);
    if (len == 0 || Path[len - 1] == '\\') {
        if (End != 0) {
            *End = Path + len;
        }
        if (Remaining != 0) {
            *Remaining = Cap - len;
        }
        return KBPCCH_S_FALSE;
    }
    if (len + 2 > Cap) {
        return KBPCCH_E_INVALIDARG;
    }
    Path[len] = '\\';
    Path[len + 1] = 0;
    if (End != 0) {
        *End = Path + len + 1;
    }
    if (Remaining != 0) {
        *Remaining = Cap - len - 1;
    }
    return KBPCCH_S_OK;
}

unsigned long
KbPathCchRemoveBackslashEx(unsigned short* Path, unsigned long Cap, unsigned short** End, unsigned long* Remaining)
{
    unsigned long len;
    (void)Cap;
    if (Path == 0) {
        return KBPCCH_E_INVALIDARG;
    }
    len = KbWStrLen(Path);
    if (len == 0) {
        if (End != 0) {
            *End = Path;
        }
        return KBPCCH_S_FALSE;
    }
    if (Path[len - 1] != '\\') {
        if (End != 0) {
            *End = Path + len;
        }
        if (Remaining != 0) {
            *Remaining = 0;
        }
        return KBPCCH_S_FALSE;
    }
    if (KbPathCchIsRoot(Path)) {
        /* MEASURED: a root keeps its backslash and the end pointer stops ON it. */
        if (End != 0) {
            *End = Path + len - 1;
        }
        if (Remaining != 0) {
            *Remaining = 1;
        }
        return KBPCCH_S_FALSE;
    }
    Path[len - 1] = 0;
    if (End != 0) {
        *End = Path + len - 1;
    }
    if (Remaining != 0) {
        *Remaining = 0;
    }
    return KBPCCH_S_OK;
}

/* Returns the OFFSET of the extension, which is the end of the string when there is none. */
unsigned long
KbPathCchFindExtension(const unsigned short* Path)
{
    unsigned long i;
    unsigned long lastSlash = 0;
    unsigned long lastDot = 0;
    int hasDot = 0;

    if (Path == 0) {
        return 0;
    }
    for (i = 0; Path[i] != 0; i++) {
        if (Path[i] == '\\') {
            lastSlash = i;
        } else if (Path[i] == '.') {
            lastDot = i;
            hasDot = 1;
        }
    }
    /* MEASURED: a dot BEFORE the last separator does not count. */
    if (hasDot && lastDot > lastSlash) {
        return lastDot;
    }
    return i;
}

/* ================================================================== */
/* Part 5: PathCchAppendEx / StripToRoot / RemoveExtension.            */
/*                                                                     */
/* MEASURED:                                                           */
/*   AppendEx("C:\a","b")     -> "C:\a\b"                              */
/*   AppendEx("C:\a","\b")    -> "C:\a\b"   APPENDS (Combine gives C:\b)*/
/*   AppendEx("C:\a","")      -> "C:\a"                                 */
/*   AppendEx tiny cch        -> 0x8007007A                             */
/*   StripToRoot("C:\a\b")    -> S_OK,   "C:\"                          */
/*   StripToRoot("C:\")       -> S_FALSE                                */
/*   StripToRoot("a\b")       -> 0x80070057  a RELATIVE path is refused */
/*   StripToRoot("")          -> 0x80070057                             */
/*   StripToRoot("\\server\share\x\y") -> "\\server\share"              */
/*   RemoveExtension("C:\a\b.txt")   -> S_OK, "C:\a\b"                  */
/*   RemoveExtension("C:\a\b")       -> S_FALSE                         */
/* ================================================================== */

unsigned long
KbPathCchAppend(unsigned short* Path, unsigned long Cap, const unsigned short* More)
{
    char narrowPath[520];
    char narrowMore[520];
    char joined[1040];
    char narrowOut[520];
    unsigned long used = 0;
    unsigned long i;
    unsigned long result;

    if (Path == 0 || More == 0) {
        return KBPCCH_E_INVALIDARG;
    }
    if (!KbWideToNarrow(Path, narrowPath, sizeof(narrowPath)) ||
        !KbWideToNarrow(More, narrowMore, sizeof(narrowMore))) {
        return KBPCCH_E_INVALIDARG;
    }
    /* MEASURED: an EMPTY fragment leaves the path alone (no trailing separator is added). */
    if (narrowMore[0] == 0) {
        KbCanonCore(narrowPath, narrowOut, sizeof(narrowOut));
        return KbNarrowToWide(narrowOut, Path, Cap);
    }
    if (narrowMore[1] == ':') {
        KbCanonCore(narrowMore, narrowOut, sizeof(narrowOut));
        return KbNarrowToWide(narrowOut, Path, Cap);
    }
    for (i = 0; narrowPath[i] != 0 && used + 2 < sizeof(joined); i++) {
        joined[used++] = narrowPath[i];
    }
    if (used > 0 && joined[used - 1] != '\\') {
        joined[used++] = '\\';
    }
    /* MEASURED: a leading backslash on the fragment is stripped, so it appends. */
    if (narrowMore[0] == '\\') {
        i = 1;
    } else {
        i = 0;
    }
    for (; narrowMore[i] != 0 && used + 1 < sizeof(joined); i++) {
        joined[used++] = narrowMore[i];
    }
    joined[used] = '\0';
    KbCanonCore(joined, narrowOut, sizeof(narrowOut));
    result = KbNarrowToWide(narrowOut, Path, Cap);
    return result;
}

unsigned long
KbPathCchStripToRoot(unsigned short* Path, unsigned long Cap)
{
    unsigned long len;
    unsigned long root;
    (void)Cap;
    if (Path == 0) {
        return KBPCCH_E_INVALIDARG;
    }
    len = KbWStrLen(Path);
    root = KbPathRootLen(Path);
    if (root == 0) {
        /*
         * MEASURED: a relative path (or the empty string) is refused outright - AND the output buffer is cleared.
         * The clearing matters: returning the error while leaving the caller's path intact is a different answer.
         */
        Path[0] = 0;
        return KBPCCH_E_INVALIDARG;
    }
    if (len <= root) {
        return KBPCCH_S_FALSE;
    }
    Path[root] = 0;
    return KBPCCH_S_OK;
}

unsigned long
KbPathCchRemoveExtension(unsigned short* Path, unsigned long Cap)
{
    unsigned long len;
    unsigned long ext;
    (void)Cap;
    if (Path == 0) {
        return KBPCCH_E_INVALIDARG;
    }
    len = KbWStrLen(Path);
    ext = KbPathCchFindExtension(Path);
    if (ext >= len) {
        /* MEASURED: no extension means S_FALSE, not an error. */
        return KBPCCH_S_FALSE;
    }
    Path[ext] = 0;
    return KBPCCH_S_OK;
}
