/*
 * secur32.c - Secur32: a FORWARDING FACADE, modelled as data and verified by POINTER IDENTITY.
 *
 * WHY THIS IS A MODEL AND NOT A STUB. Secur32 has 98 exports. The fact a reverse engineer needs is that almost all of them
 * are FORWARDERS: the export directory entry is a string naming another DLL and function, so GetProcAddress returns the
 * address of code that lives in sspicli.dll. Only a handful are real functions in secur32 itself.
 *
 * That claim is VERIFIABLE without reimplementing SSPI. For a forwarded export,
 *
 *     GetProcAddress(secur32, name) == GetProcAddress(sspicli, name)
 *
 * must hold EXACTLY - the same code address, not merely the same behaviour - and for a non-forwarded export it must NOT
 * hold. The harness checks both directions over every name below, so the table is the model and pointer identity is the
 * test.
 *
 * MEASURED: 91 of 98 exports forward to sspicli; the remaining 7 are code in secur32:
 * GetComputerObjectNameA, GetComputerObjectNameW, SecpFreeMemory, SecpTranslateName, SecpTranslateNameEx, TranslateNameA, TranslateNameW
 */

typedef struct _SEC_EXPORT {
    const char* Name;
    int         ForwardsToSspicli;
} SEC_EXPORT;

const SEC_EXPORT g_secur32Exports[] = {
    { "AcceptSecurityContext", 1 },
    { "AcquireCredentialsHandleA", 1 },
    { "AcquireCredentialsHandleW", 1 },
    { "AddCredentialsA", 1 },
    { "AddCredentialsW", 1 },
    { "AddSecurityPackageA", 1 },
    { "AddSecurityPackageW", 1 },
    { "ApplyControlToken", 1 },
    { "ChangeAccountPasswordA", 1 },
    { "ChangeAccountPasswordW", 1 },
    { "CompleteAuthToken", 1 },
    { "CredMarshalTargetInfo", 1 },
    { "CredUnmarshalTargetInfo", 1 },
    { "DecryptMessage", 1 },
    { "DeleteSecurityContext", 1 },
    { "DeleteSecurityPackageA", 1 },
    { "DeleteSecurityPackageW", 1 },
    { "EncryptMessage", 1 },
    { "EnumerateSecurityPackagesA", 1 },
    { "EnumerateSecurityPackagesW", 1 },
    { "ExportSecurityContext", 1 },
    { "FreeContextBuffer", 1 },
    { "FreeCredentialsHandle", 1 },
    { "GetComputerObjectNameA", 0 },
    { "GetComputerObjectNameW", 0 },
    { "GetSecurityUserInfo", 1 },
    { "GetUserNameExA", 1 },
    { "GetUserNameExW", 1 },
    { "ImpersonateSecurityContext", 1 },
    { "ImportSecurityContextA", 1 },
    { "ImportSecurityContextW", 1 },
    { "InitSecurityInterfaceA", 1 },
    { "InitSecurityInterfaceW", 1 },
    { "InitializeSecurityContextA", 1 },
    { "InitializeSecurityContextW", 1 },
    { "LsaCallAuthenticationPackage", 1 },
    { "LsaConnectUntrusted", 1 },
    { "LsaDeregisterLogonProcess", 1 },
    { "LsaEnumerateLogonSessions", 1 },
    { "LsaFreeReturnBuffer", 1 },
    { "LsaGetLogonSessionData", 1 },
    { "LsaLogonUser", 1 },
    { "LsaLookupAuthenticationPackage", 1 },
    { "LsaRegisterLogonProcess", 1 },
    { "LsaRegisterPolicyChangeNotification", 1 },
    { "LsaUnregisterPolicyChangeNotification", 1 },
    { "MakeSignature", 1 },
    { "QueryContextAttributesA", 1 },
    { "QueryContextAttributesW", 1 },
    { "QueryCredentialsAttributesA", 1 },
    { "QueryCredentialsAttributesW", 1 },
    { "QuerySecurityContextToken", 1 },
    { "QuerySecurityPackageInfoA", 1 },
    { "QuerySecurityPackageInfoW", 1 },
    { "RevertSecurityContext", 1 },
    { "SaslAcceptSecurityContext", 1 },
    { "SaslEnumerateProfilesA", 1 },
    { "SaslEnumerateProfilesW", 1 },
    { "SaslGetContextOption", 1 },
    { "SaslGetProfilePackageA", 1 },
    { "SaslGetProfilePackageW", 1 },
    { "SaslIdentifyPackageA", 1 },
    { "SaslIdentifyPackageW", 1 },
    { "SaslInitializeSecurityContextA", 1 },
    { "SaslInitializeSecurityContextW", 1 },
    { "SaslSetContextOption", 1 },
    { "SealMessage", 1 },
    { "SeciAllocateAndSetCallFlags", 1 },
    { "SeciAllocateAndSetIPAddress", 1 },
    { "SeciFreeCallContext", 1 },
    { "SecpFreeMemory", 0 },
    { "SecpTranslateName", 0 },
    { "SecpTranslateNameEx", 0 },
    { "SetContextAttributesA", 1 },
    { "SetContextAttributesW", 1 },
    { "SetCredentialsAttributesA", 1 },
    { "SetCredentialsAttributesW", 1 },
    { "SspiCompareAuthIdentities", 1 },
    { "SspiCopyAuthIdentity", 1 },
    { "SspiDecryptAuthIdentity", 1 },
    { "SspiEncodeAuthIdentityAsStrings", 1 },
    { "SspiEncodeStringsAsAuthIdentity", 1 },
    { "SspiEncryptAuthIdentity", 1 },
    { "SspiExcludePackage", 1 },
    { "SspiFreeAuthIdentity", 1 },
    { "SspiGetTargetHostName", 1 },
    { "SspiIsAuthIdentityEncrypted", 1 },
    { "SspiLocalFree", 1 },
    { "SspiMarshalAuthIdentity", 1 },
    { "SspiPrepareForCredRead", 1 },
    { "SspiPrepareForCredWrite", 1 },
    { "SspiUnmarshalAuthIdentity", 1 },
    { "SspiValidateAuthIdentity", 1 },
    { "SspiZeroAuthIdentity", 1 },
    { "TranslateNameA", 0 },
    { "TranslateNameW", 0 },
    { "UnsealMessage", 1 },
    { "VerifySignature", 1 }
};

const int g_secur32ExportCount = (int)(sizeof(g_secur32Exports) / sizeof(g_secur32Exports[0]));