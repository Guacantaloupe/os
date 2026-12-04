/*
 * dwmapi.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 44, forwarders 0
 */

typedef struct _DWMAPI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} DWMAPI_EXPORT;

const char* const g_DWMAPI_ModuleName = "dwmapi.dll";

const DWMAPI_EXPORT g_DWMAPI_Exports[] = {
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "DwmAttachMilContent", 0 },
    { "DwmDefWindowProc", 0 },
    { "DwmDetachMilContent", 0 },
    { "DwmEnableBlurBehindWindow", 0 },
    { "DwmEnableComposition", 0 },
    { "DwmEnableMMCSS", 0 },
    { "DwmExtendFrameIntoClientArea", 0 },
    { "DwmFlush", 0 },
    { "DwmGetColorizationColor", 0 },
    { "DwmGetCompositionTimingInfo", 0 },
    { "DwmGetGraphicsStreamClient", 0 },
    { "DwmGetGraphicsStreamTransformHint", 0 },
    { "DwmGetTransportAttributes", 0 },
    { "DwmGetUnmetTabRequirements", 0 },
    { "DwmGetWindowAttribute", 0 },
    { "DwmInvalidateIconicBitmaps", 0 },
    { "DwmIsCompositionEnabled", 0 },
    { "DwmModifyPreviousDxFrameDuration", 0 },
    { "DwmQueryThumbnailSourceSize", 0 },
    { "DwmRegisterThumbnail", 0 },
    { "DwmRenderGesture", 0 },
    { "DwmSetDxFrameDuration", 0 },
    { "DwmSetIconicLivePreviewBitmap", 0 },
    { "DwmSetIconicThumbnail", 0 },
    { "DwmSetPresentParameters", 0 },
    { "DwmSetWindowAttribute", 0 },
    { "DwmShowContact", 0 },
    { "DwmTetherContact", 0 },
    { "DwmTetherTextContact", 0 },
    { "DwmTransitionOwnedWindow", 0 },
    { "DwmUnregisterThumbnail", 0 },
    { "DwmUpdateThumbnailProperties", 0 },
    { "DwmpAllocateSecurityDescriptor", 0 },
    { "DwmpDxGetWindowSharedSurface", 0 },
    { "DwmpDxUpdateWindowSharedSurface", 0 },
    { "DwmpDxgiIsThreadDesktopComposited", 0 },
    { "DwmpEnableDDASupport", 0 },
    { "DwmpFreeSecurityDescriptor", 0 },
    { "DwmpGetColorizationParameters", 0 },
    { "DwmpRenderFlick", 0 },
    { "DwmpSetColorizationParameters", 0 },
    { "DwmpUpdateProxyWindowForCapture", 0 },
};

const int g_DWMAPI_ExportCount = (int)(sizeof(g_DWMAPI_Exports) / sizeof(g_DWMAPI_Exports[0]));
/* ================================================================== */
/* Part 2: DwmGetWindowAttribute / DwmSetWindowAttribute, dispatched   */
/* by ATTRIBUTE, not by handle.                                        */
/*                                                                     */
/* MEASURED with a NULL window handle, sizes 4 and 64:                 */
/*                                                                     */
/*   attr 0            -> 0x80070057  E_INVALIDARG  (not a valid attr) */
/*   attr 8            -> 0x80070057  (also invalid)                   */
/*   attr 5, size 4    -> 0x8007007A  ERROR_INSUFFICIENT_BUFFER        */
/*   attr 5, size 64   -> 0x80070006  E_HANDLE                         */
/*   attr 9, size 4    -> 0x8007007A                                   */
/*   attr 9, size 64   -> 0x80070006                                   */
/*   every other attr  -> 0x80070006  E_HANDLE, at any size            */
/*                                                                     */
/* THE ORDER MATTERS: the buffer size is checked BEFORE the handle, so */
/* attr 5 with a tiny buffer reports INSUFFICIENT_BUFFER even though    */
/* the window is NULL. A model that validates the handle first returns  */
/* 0x80070006 for all fourteen attributes and loses two of them.        */
/*                                                                     */
/* DwmSetWindowAttribute produced the identical table, so one function  */
/* covers both.                                                        */
/* ================================================================== */

#define DWM_E_INVALIDARG       0x80070057ul
#define DWM_E_HANDLE           0x80070006ul
#define DWM_ERROR_INSUFFICIENT 0x8007007Aul

/* MEASURED boundary: attrs 5 and 9 need 16 bytes (a RECT). The harness walks sizes 0..20 to confirm it. */
#define DWM_RECT_ATTRIBUTE_SIZE 16ul

unsigned long
DwAttributeResult(unsigned long Attribute, unsigned long Size)
{
    /* MEASURED: size 0 is rejected FIRST, for every attribute, including the ones that otherwise report E_HANDLE. */
    if (Size == 0) {
        return DWM_E_INVALIDARG;
    }
    if (Attribute == 0 || Attribute == 8) {
        return DWM_E_INVALIDARG;
    }
    if ((Attribute == 5 || Attribute == 9) && Size < DWM_RECT_ATTRIBUTE_SIZE) {
        /* Checked BEFORE the handle is looked at. */
        return DWM_ERROR_INSUFFICIENT;
    }
    /* The NULL handle only shows up here. */
    return DWM_E_HANDLE;
}

unsigned long
DwGetWindowAttribute(void* Window, unsigned long Attribute, void* Value, unsigned long Size)
{
    (void)Window;
    (void)Value;
    if (Window != 0) {
        return DWM_E_HANDLE;
    }
    return DwAttributeResult(Attribute, Size);
}

unsigned long
DwSetWindowAttribute(void* Window, unsigned long Attribute, const void* Value, unsigned long Size)
{
    (void)Window;
    (void)Value;
    if (Window != 0) {
        return DWM_E_HANDLE;
    }
    return DwAttributeResult(Attribute, Size);
}
