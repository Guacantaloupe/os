/*
 * credui.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 26, forwarders 0, EAT slots 26, ordinal-only 0
 */

typedef struct _CREDUI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} CREDUI_EXPORT;

const char* const g_CREDUI_ModuleName = "credui.dll";
const int g_CREDUI_NamedCount = 26;
const int g_CREDUI_SlotCount = 26;

const CREDUI_EXPORT g_CREDUI_Exports[] = {
    { "CredPackAuthenticationBufferA", 0 },
    { "CredPackAuthenticationBufferW", 0 },
    { "CredUICmdLinePromptForCredentialsA", 0 },
    { "CredUICmdLinePromptForCredentialsW", 0 },
    { "CredUIConfirmCredentialsA", 0 },
    { "CredUIConfirmCredentialsW", 0 },
    { "CredUIInitControls", 0 },
    { "CredUIParseUserNameA", 0 },
    { "CredUIParseUserNameW", 0 },
    { "CredUIPromptForCredentialsA", 0 },
    { "CredUIPromptForCredentialsW", 0 },
    { "CredUIPromptForWindowsCredentialsA", 0 },
    { "CredUIPromptForWindowsCredentialsW", 0 },
    { "CredUIPromptForWindowsCredentialsWorker", 0 },
    { "CredUIReadSSOCredA", 0 },
    { "CredUIReadSSOCredW", 0 },
    { "CredUIStoreSSOCredA", 0 },
    { "CredUIStoreSSOCredW", 0 },
    { "CredUnPackAuthenticationBufferA", 0 },
    { "CredUnPackAuthenticationBufferW", 0 },
    { "SspiGetCredUIContext", 0 },
    { "SspiIsPromptingNeeded", 0 },
    { "SspiPromptForCredentialsA", 0 },
    { "SspiPromptForCredentialsW", 0 },
    { "SspiUnmarshalCredUIContext", 0 },
    { "SspiUpdateCredentials", 0 },
};

const int g_CREDUI_ExportCount = 26;
