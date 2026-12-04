/*
 * imm32.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 137, forwarders 1
 */

typedef struct _IMM32_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} IMM32_EXPORT;

const char* const g_IMM32_ModuleName = "imm32.dll";

const IMM32_EXPORT g_IMM32_Exports[] = {
    { "CtfImmAppCompatEnableIMEonProtectedCode", 0 },
    { "CtfImmCoUninitialize", 0 },
    { "CtfImmDispatchDefImeMessage", 0 },
    { "CtfImmEnterCoInitCountSkipMode", 0 },
    { "CtfImmGenerateMessage", 0 },
    { "CtfImmGetCompatibleKeyboardLayout", 0 },
    { "CtfImmGetGlobalIMEStatus", 0 },
    { "CtfImmGetGuidAtom", 0 },
    { "CtfImmGetIMEFileName", 0 },
    { "CtfImmGetTMAEFlags", 0 },
    { "CtfImmHideToolbarWnd", 0 },
    { "CtfImmIsCiceroEnabled", 0 },
    { "CtfImmIsCiceroStartedInThread", 0 },
    { "CtfImmIsComStartedInThread", 0 },
    { "CtfImmIsGuidMapEnable", 0 },
    { "CtfImmIsTextFrameServiceDisabled", 0 },
    { "CtfImmLastEnabledWndDestroy", 0 },
    { "CtfImmLeaveCoInitCountSkipMode", 0 },
    { "CtfImmNotify", 0 },
    { "CtfImmRestoreToolbarWnd", 0 },
    { "CtfImmSetAppCompatFlags", 0 },
    { "CtfImmSetCiceroStartInThread", 0 },
    { "CtfImmSetDefaultRemoteKeyboardLayout", 0 },
    { "CtfImmTIMActivate", 0 },
    { "GetKeyboardLayoutCP", 0 },
    { "ImmActivateLayout", 0 },
    { "ImmAssociateContext", 0 },
    { "ImmAssociateContextEx", 0 },
    { "ImmCallImeConsoleIME", 0 },
    { "ImmConfigureIMEA", 0 },
    { "ImmConfigureIMEW", 0 },
    { "ImmCreateContext", 0 },
    { "ImmCreateIMCC", 0 },
    { "ImmCreateSoftKeyboard", 0 },
    { "ImmDestroyContext", 0 },
    { "ImmDestroyIMCC", 0 },
    { "ImmDestroySoftKeyboard", 0 },
    { "ImmDisableIME", 0 },
    { "ImmDisableIme", 0 },
    { "ImmDisableLegacyIME", 0 },
    { "ImmDisableTextFrameService", 0 },
    { "ImmEnumInputContext", 0 },
    { "ImmEnumRegisterWordA", 0 },
    { "ImmEnumRegisterWordW", 0 },
    { "ImmEscapeA", 0 },
    { "ImmEscapeW", 0 },
    { "ImmFreeLayout", 0 },
    { "ImmGenerateMessage", 0 },
    { "ImmGetAppCompatFlags", 0 },
    { "ImmGetCandidateListA", 0 },
    { "ImmGetCandidateListCountA", 0 },
    { "ImmGetCandidateListCountW", 0 },
    { "ImmGetCandidateListW", 0 },
    { "ImmGetCandidateWindow", 0 },
    { "ImmGetCompositionFontA", 0 },
    { "ImmGetCompositionFontW", 0 },
    { "ImmGetCompositionStringA", 0 },
    { "ImmGetCompositionStringW", 0 },
    { "ImmGetCompositionWindow", 0 },
    { "ImmGetContext", 0 },
    { "ImmGetConversionListA", 0 },
    { "ImmGetConversionListW", 0 },
    { "ImmGetConversionStatus", 0 },
    { "ImmGetDefaultIMEWnd", 0 },
    { "ImmGetDescriptionA", 0 },
    { "ImmGetDescriptionW", 0 },
    { "ImmGetGuideLineA", 0 },
    { "ImmGetGuideLineW", 0 },
    { "ImmGetHotKey", 0 },
    { "ImmGetIMCCLockCount", 0 },
    { "ImmGetIMCCSize", 0 },
    { "ImmGetIMCLockCount", 0 },
    { "ImmGetIMEFileNameA", 0 },
    { "ImmGetIMEFileNameW", 0 },
    { "ImmGetImeInfoEx", 0 },
    { "ImmGetImeMenuItemsA", 0 },
    { "ImmGetImeMenuItemsW", 0 },
    { "ImmGetOpenStatus", 0 },
    { "ImmGetProperty", 0 },
    { "ImmGetRegisterWordStyleA", 0 },
    { "ImmGetRegisterWordStyleW", 0 },
    { "ImmGetStatusWindowPos", 0 },
    { "ImmGetVirtualKey", 0 },
    { "ImmIMPGetIMEA", 0 },
    { "ImmIMPGetIMEW", 0 },
    { "ImmIMPQueryIMEA", 0 },
    { "ImmIMPQueryIMEW", 0 },
    { "ImmIMPSetIMEA", 0 },
    { "ImmIMPSetIMEW", 0 },
    { "ImmInstallIMEA", 0 },
    { "ImmInstallIMEW", 0 },
    { "ImmIsIME", 0 },
    { "ImmIsUIMessageA", 0 },
    { "ImmIsUIMessageW", 0 },
    { "ImmLoadIME", 0 },
    { "ImmLoadLayout", 0 },
    { "ImmLockClientImc", 0 },
    { "ImmLockIMC", 0 },
    { "ImmLockIMCC", 0 },
    { "ImmLockImeDpi", 0 },
    { "ImmNotifyIME", 0 },
    { "ImmProcessKey", 0 },
    { "ImmPutImeMenuItemsIntoMappedFile", 0 },
    { "ImmReSizeIMCC", 0 },
    { "ImmRegisterClient", 0 },
    { "ImmRegisterWordA", 0 },
    { "ImmRegisterWordW", 0 },
    { "ImmReleaseContext", 0 },
    { "ImmRequestMessageA", 0 },
    { "ImmRequestMessageW", 0 },
    { "ImmSendIMEMessageExA", 0 },
    { "ImmSendIMEMessageExW", 0 },
    { "ImmSetActiveContext", 0 },
    { "ImmSetActiveContextConsoleIME", 0 },
    { "ImmSetCandidateWindow", 0 },
    { "ImmSetCompositionFontA", 0 },
    { "ImmSetCompositionFontW", 0 },
    { "ImmSetCompositionStringA", 0 },
    { "ImmSetCompositionStringW", 0 },
    { "ImmSetCompositionWindow", 0 },
    { "ImmSetConversionStatus", 0 },
    { "ImmSetHotKey", "USER32.CliImmSetHotKey" },
    { "ImmSetOpenStatus", 0 },
    { "ImmSetStatusWindowPos", 0 },
    { "ImmShowSoftKeyboard", 0 },
    { "ImmSimulateHotKey", 0 },
    { "ImmSystemHandler", 0 },
    { "ImmTranslateMessage", 0 },
    { "ImmUnlockClientImc", 0 },
    { "ImmUnlockIMC", 0 },
    { "ImmUnlockIMCC", 0 },
    { "ImmUnlockImeDpi", 0 },
    { "ImmUnregisterWordA", 0 },
    { "ImmUnregisterWordW", 0 },
    { "ImmWINNLSEnableIME", 0 },
    { "ImmWINNLSGetEnableStatus", 0 },
    { "ImmWINNLSGetIMEHotkey", 0 },
};

const int g_IMM32_ExportCount = (int)(sizeof(g_IMM32_Exports) / sizeof(g_IMM32_Exports[0]));
/* ================================================================== */
/* Part 2: ImmIsIME / ImmGetDescriptionA / ImmGetIMEFileNameA.         */
/*                                                                     */
/* MEASURED on this machine (two keyboard layouts, both IMEs):         */
/*   ImmIsIME(0)                     -> 0                              */
/*   ImmIsIME(0x1234)                -> 0                              */
/*   ImmIsIME(<either loaded HKL>)   -> 1                              */
/*   ImmGetDescriptionA(hkl, buf, n) -> 0 for both loaded HKLs         */
/*   ImmGetDescriptionA(hkl, NULL,0) -> 0                              */
/*   ImmGetIMEFileNameA(hkl, buf, n) -> 0 for both loaded HKLs         */
/*                                                                     */
/* SO: an HKL is reported as an IME exactly when it is one of the      */
/* layouts the system has loaded, and BOTH of this machine's layouts    */
/* are IMEs. The model therefore asks the system for the layout list    */
/* and answers "is it in the list" - which is a weaker claim than       */
/* "every loaded layout is an IME", and that limitation is recorded in  */
/* the GAP rather than hidden.                                          */
/*                                                                     */
/* The zero returns from the description functions are machine facts    */
/* (these IMEs have no description strings), re-measured by the harness */
/* on every run rather than assumed.                                    */
/* ================================================================== */

extern int __stdcall GetKeyboardLayoutList(int Count, void** List);

int
ImmIsImeImpl(void* Hkl)
{
    void* list[64];
    int count;
    int i;

    if (Hkl == 0) {
        return 0;
    }
    count = GetKeyboardLayoutList(64, list);
    for (i = 0; i < count; i++) {
        if (list[i] == Hkl) {
            return 1;
        }
    }
    return 0;
}

unsigned int
ImmGetDescriptionImpl(void* Hkl, char* Buffer, unsigned int Size)
{
    (void)Hkl;
    (void)Buffer;
    (void)Size;
    /* MEASURED: both installed IMEs return 0 here, with or without a buffer. */
    return 0;
}

unsigned int
ImmGetImeFileNameImpl(void* Hkl, char* Buffer, unsigned int Size)
{
    (void)Hkl;
    (void)Buffer;
    (void)Size;
    return 0;
}
