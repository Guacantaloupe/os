/*
 * userenv.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 59, forwarders 0
 */

typedef struct _USERENV_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} USERENV_EXPORT;

const char* const g_USERENV_ModuleName = "userenv.dll";

const USERENV_EXPORT g_USERENV_Exports[] = {
    { "AreThereVisibleLogoffScripts", 0 },
    { "AreThereVisibleShutdownScripts", 0 },
    { "CreateAppContainerProfile", 0 },
    { "CreateEnvironmentBlock", 0 },
    { "CreateProfile", 0 },
    { "DeleteAppContainerProfile", 0 },
    { "DeleteProfileA", 0 },
    { "DeleteProfileW", 0 },
    { "DeriveAppContainerSidFromAppContainerName", 0 },
    { "DeriveRestrictedAppContainerSidFromAppContainerSidAndRestrictedName", 0 },
    { "DestroyEnvironmentBlock", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "DllRegisterServer", 0 },
    { "DllUnregisterServer", 0 },
    { "EnterCriticalPolicySection", 0 },
    { "ExpandEnvironmentStringsForUserA", 0 },
    { "ExpandEnvironmentStringsForUserW", 0 },
    { "ForceSyncFgPolicy", 0 },
    { "FreeGPOListA", 0 },
    { "FreeGPOListW", 0 },
    { "GenerateGPNotification", 0 },
    { "GetAllUsersProfileDirectoryA", 0 },
    { "GetAllUsersProfileDirectoryW", 0 },
    { "GetAppContainerFolderPath", 0 },
    { "GetAppContainerRegistryLocation", 0 },
    { "GetAppliedGPOListA", 0 },
    { "GetAppliedGPOListW", 0 },
    { "GetDefaultUserProfileDirectoryA", 0 },
    { "GetDefaultUserProfileDirectoryW", 0 },
    { "GetGPOListA", 0 },
    { "GetGPOListW", 0 },
    { "GetNextFgPolicyRefreshInfo", 0 },
    { "GetPreviousFgPolicyRefreshInfo", 0 },
    { "GetProfileType", 0 },
    { "GetProfilesDirectoryA", 0 },
    { "GetProfilesDirectoryW", 0 },
    { "GetUserProfileDirectoryA", 0 },
    { "GetUserProfileDirectoryW", 0 },
    { "HasPolicyForegroundProcessingCompleted", 0 },
    { "LeaveCriticalPolicySection", 0 },
    { "LoadProfileExtender", 0 },
    { "LoadUserProfileA", 0 },
    { "LoadUserProfileW", 0 },
    { "ProcessGroupPolicyCompleted", 0 },
    { "ProcessGroupPolicyCompletedEx", 0 },
    { "RefreshPolicy", 0 },
    { "RefreshPolicyEx", 0 },
    { "RegisterGPNotification", 0 },
    { "RsopAccessCheckByType", 0 },
    { "RsopFileAccessCheck", 0 },
    { "RsopLoggingEnabled", 0 },
    { "RsopResetPolicySettingStatus", 0 },
    { "RsopSetPolicySettingStatus", 0 },
    { "UnloadProfileExtender", 0 },
    { "UnloadUserProfile", 0 },
    { "UnregisterGPNotification", 0 },
    { "WaitForMachinePolicyForegroundProcessing", 0 },
    { "WaitForUserPolicyForegroundProcessing", 0 },
};

const int g_USERENV_ExportCount = (int)(sizeof(g_USERENV_Exports) / sizeof(g_USERENV_Exports[0]));extern void SetLastError(unsigned long Code);


/* ================================================================== */
/* Part 2: the profile-directory contract.                             */
/*                                                                     */
/* The PATHS are machine state ("C:\Users\scree"), so they cannot be    */
/* modelled - but the CONTRACT around them can, and the harness         */
/* compares the contract plus one invariant about the length:           */
/*                                                                     */
/* MEASURED:                                                           */
/*   GetUserProfileDirectoryA(tok, NULL, &len)   -> FALSE, error 87    */
/*   GetUserProfileDirectoryA(tok, NULL, NULL)   -> FALSE, error 87    */
/*   GetUserProfileDirectoryA(NULL, NULL, &len)  -> FALSE, error 87    */
/*   GetUserProfileDirectoryA(tok, buf, &512)    -> TRUE,  *len = 15   */
/*                                                  ("C:\Users\scree" is 14 chars, so the length INCLUDES the NUL) */
/*   GetProfilesDirectoryA(NULL, &len)           -> FALSE, error 87    */
/*   GetProfilesDirectoryA(buf, &512)            -> TRUE,  *len = 9    */
/*                                                  and GetLastError is NOT touched on success              */
/*   GetDefaultUserProfileDirectoryA(NULL, &len) -> FALSE, error 87    */
/*                                                                     */
/* THE INVARIANT both sides must satisfy: on success *len == strlen(buf) + 1. */
/* ================================================================== */

#define UE_ERROR_INVALID_PARAMETER 87ul

static int
UeCheckArgs(const char* Buffer, const unsigned long* Length)
{
    if (Buffer == 0 || Length == 0) {
        return 0;
    }
    return 1;
}

static unsigned long
UeCopyOut(char* Buffer, unsigned long* Length, const char* Placeholder)
{
    unsigned long n = 0;
    while (Placeholder[n] != '\0') {
        Buffer[n] = Placeholder[n];
        n++;
    }
    Buffer[n] = '\0';
    *Length = n + 1;
    return n + 1;
}

int
UeGetUserProfileDirectory(const void* Token, char* Buffer, unsigned long* Length)
{
    if (Token == 0 || !UeCheckArgs(Buffer, Length)) {
        SetLastError(UE_ERROR_INVALID_PARAMETER);
        return 0;
    }
    UeCopyOut(Buffer, Length, "C:\\Users\\model");
    return 1;
}

int
UeGetProfilesDirectory(char* Buffer, unsigned long* Length)
{
    if (!UeCheckArgs(Buffer, Length)) {
        SetLastError(UE_ERROR_INVALID_PARAMETER);
        return 0;
    }
    UeCopyOut(Buffer, Length, "C:\\Users");
    return 1;
}

int
UeGetDefaultUserProfileDirectory(char* Buffer, unsigned long* Length)
{
    if (!UeCheckArgs(Buffer, Length)) {
        SetLastError(UE_ERROR_INVALID_PARAMETER);
        return 0;
    }
    UeCopyOut(Buffer, Length, "C:\\Users\\Default");
    return 1;
}
