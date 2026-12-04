/*
 * urlmon.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 131, forwarders 0
 */

typedef struct _URLMON_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} URLMON_EXPORT;

const char* const g_URLMON_ModuleName = "urlmon.dll";

const URLMON_EXPORT g_URLMON_Exports[] = {
    { "AsyncGetClassBits", 0 },
    { "AsyncInstallDistributionUnit", 0 },
    { "BindAsyncMoniker", 0 },
    { "CAuthenticateHostUI_CreateInstance", 0 },
    { "CDLGetLongPathNameA", 0 },
    { "CDLGetLongPathNameW", 0 },
    { "CORPolicyProvider", 0 },
    { "CoGetClassObjectFromURL", 0 },
    { "CoInstall", 0 },
    { "CoInternetCanonicalizeIUri", 0 },
    { "CoInternetCombineIUri", 0 },
    { "CoInternetCombineUrl", 0 },
    { "CoInternetCombineUrlEx", 0 },
    { "CoInternetCompareUrl", 0 },
    { "CoInternetCreateSecurityManager", 0 },
    { "CoInternetCreateZoneManager", 0 },
    { "CoInternetFeatureSettingsChanged", 0 },
    { "CoInternetGetMobileBrowserAppCompatMode", 0 },
    { "CoInternetGetMobileBrowserForceDesktopMode", 0 },
    { "CoInternetGetProtocolFlags", 0 },
    { "CoInternetGetSecurityUrl", 0 },
    { "CoInternetGetSecurityUrlEx", 0 },
    { "CoInternetGetSession", 0 },
    { "CoInternetIsFeatureEnabled", 0 },
    { "CoInternetIsFeatureEnabledForIUri", 0 },
    { "CoInternetIsFeatureEnabledForUrl", 0 },
    { "CoInternetIsFeatureZoneElevationEnabled", 0 },
    { "CoInternetParseIUri", 0 },
    { "CoInternetParseUrl", 0 },
    { "CoInternetQueryInfo", 0 },
    { "CoInternetSetFeatureEnabled", 0 },
    { "CoInternetSetMobileBrowserAppCompatMode", 0 },
    { "CoInternetSetMobileBrowserForceDesktopMode", 0 },
    { "CompareSecurityIds", 0 },
    { "CompatFlagsFromClsid", 0 },
    { "CopyBindInfo", 0 },
    { "CopyStgMedium", 0 },
    { "CreateAsyncBindCtx", 0 },
    { "CreateAsyncBindCtxEx", 0 },
    { "CreateFormatEnumerator", 0 },
    { "CreateIUriBuilder", 0 },
    { "CreateURLMoniker", 0 },
    { "CreateURLMonikerEx", 0 },
    { "CreateURLMonikerEx2", 0 },
    { "CreateUri", 0 },
    { "CreateUriFromMultiByteString", 0 },
    { "CreateUriPriv", 0 },
    { "CreateUriWithFragment", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "DllInstall", 0 },
    { "DllRegisterServer", 0 },
    { "DllRegisterServerEx", 0 },
    { "DllUnregisterServer", 0 },
    { "Extract", 0 },
    { "FaultInIEFeature", 0 },
    { "FileBearsMarkOfTheWeb", 0 },
    { "FindMediaType", 0 },
    { "FindMediaTypeClass", 0 },
    { "FindMimeFromData", 0 },
    { "GetAddSitesFileUrl", 0 },
    { "GetClassFileOrMime", 0 },
    { "GetClassURL", 0 },
    { "GetComponentIDFromCLSSPEC", 0 },
    { "GetIDNFlagsForUri", 0 },
    { "GetIUriPriv", 0 },
    { "GetIUriPriv2", 0 },
    { "GetLabelsFromNamedHost", 0 },
    { "GetMarkOfTheWeb", 0 },
    { "GetPortFromUrlScheme", 0 },
    { "GetPropertyFromName", 0 },
    { "GetPropertyName", 0 },
    { "GetSoftwareUpdateInfo", 0 },
    { "GetUrlmonThreadNotificationHwnd", 0 },
    { "GetZoneFromAlternateDataStreamEx", 0 },
    { "HlinkGoBack", 0 },
    { "HlinkGoForward", 0 },
    { "HlinkNavigateMoniker", 0 },
    { "HlinkNavigateString", 0 },
    { "HlinkSimpleNavigateToMoniker", 0 },
    { "HlinkSimpleNavigateToString", 0 },
    { "IECompatLogCSSFix", 0 },
    { "IEGetUserPrivateNamespaceName", 0 },
    { "IEInstallScope", 0 },
    { "IntlPercentEncodeNormalize", 0 },
    { "IsAsyncMoniker", 0 },
    { "IsDWORDProperty", 0 },
    { "IsIntranetAvailable", 0 },
    { "IsJITInProgress", 0 },
    { "IsLoggingEnabledA", 0 },
    { "IsLoggingEnabledW", 0 },
    { "IsStringProperty", 0 },
    { "IsValidURL", 0 },
    { "MkParseDisplayNameEx", 0 },
    { "ObtainUserAgentString", 0 },
    { "PrivateCoInstall", 0 },
    { "QueryAssociations", 0 },
    { "QueryClsidAssociation", 0 },
    { "RegisterBindStatusCallback", 0 },
    { "RegisterFormatEnumerator", 0 },
    { "RegisterMediaTypeClass", 0 },
    { "RegisterMediaTypes", 0 },
    { "RegisterWebPlatformPermanentSecurityManager", 0 },
    { "ReleaseBindInfo", 0 },
    { "RestrictHTTP2", 0 },
    { "RevokeBindStatusCallback", 0 },
    { "RevokeFormatEnumerator", 0 },
    { "SetAccessForIEAppContainer", 0 },
    { "SetSoftwareUpdateAdvertisementState", 0 },
    { "ShouldDisplayPunycodeForUri", 0 },
    { "ShouldShowIntranetWarningSecband", 0 },
    { "ShowTrustAlertDialog", 0 },
    { "URLDownloadA", 0 },
    { "URLDownloadToCacheFileA", 0 },
    { "URLDownloadToCacheFileW", 0 },
    { "URLDownloadToFileA", 0 },
    { "URLDownloadToFileW", 0 },
    { "URLDownloadW", 0 },
    { "URLOpenBlockingStreamA", 0 },
    { "URLOpenBlockingStreamW", 0 },
    { "URLOpenPullStreamA", 0 },
    { "URLOpenPullStreamW", 0 },
    { "URLOpenStreamA", 0 },
    { "URLOpenStreamW", 0 },
    { "UnregisterWebPlatformPermanentSecurityManager", 0 },
    { "UrlMkBuildVersion", 0 },
    { "UrlMkGetSessionOption", 0 },
    { "UrlMkSetSessionOption", 0 },
    { "UrlmonCleanupCurrentThread", 0 },
    { "WriteHitLogging", 0 },
    { "ZonesReInit", 0 },
};

const int g_URLMON_ExportCount = (int)(sizeof(g_URLMON_Exports) / sizeof(g_URLMON_Exports[0]));
/* ================================================================== */
/* Part 2: CoInternetParseUrl - a THIRD url parser, with yet another   */
/* set of answers.                                                     */
/*                                                                     */
/* MEASURED (PARSE_SCHEMA = 13, PARSE_DOMAIN = 15, PARSE_PATH_FROM_URL = 9; the mingw header ships an older subset of  */
/* the enum, so the numbers are used directly):                        */
/*                                                                     */
/*   url                         SCHEMA      DOMAIN            PATH_FROM_URL */
/*   http://www.example.com/a/b  "http"      "www.example.com"  0x80070057   */
/*   https://h/p                 "https"     "h"                0x80070057   */
/*   ftp://f/x                   "ftp"       "f"                0x80070057   */
/*   file:///C:/t.txt            "file"      ""                  S_OK "C:\t.txt" */
/*   example.com/x               ""  (S_OK)  0x80004005 E_FAIL   0x80070057   */
/*                                                                     */
/* NOTE THE OUTPUT PARAMETER: pcchResult is IN/OUT. Passing 0 for the  */
/* buffer size makes the function return S_OK with an EMPTY string -   */
/* which looks exactly like success and tells you nothing. That cost   */
/* one probe round to notice.                                          */
/* ================================================================== */

#define UM_S_OK          0ul
#define UM_E_FAIL        0x80004005ul
#define UM_E_INVALIDARG  0x80070057ul

static unsigned long
UmCopy(unsigned short* Out, unsigned long Cap, const unsigned short* From, unsigned long Count)
{
    unsigned long i;
    if (Count > Cap - 1) {
        Count = Cap - 1;
    }
    for (i = 0; i < Count; i++) {
        Out[i] = From[i];
    }
    Out[Count] = 0;
    return Count;
}

unsigned long
UmParseUrl(int Action, const unsigned short* Url, unsigned short* Out, unsigned long Cap)
{
    unsigned long n = 0;
    unsigned long schemeLen = 0;
    const unsigned short* schemeEnd;
    const unsigned short* authorityStart;
    const unsigned short* authorityEnd;
    int isFile = 0;

    if (Url == 0 || Out == 0 || Cap == 0) {
        return UM_E_INVALIDARG;
    }
    Out[0] = 0;
    while (Url[n] != 0) {
        n++;
    }
    schemeEnd = Url;
    while (*schemeEnd != 0 && *schemeEnd != (unsigned short)':') {
        schemeEnd++;
    }
    if (*schemeEnd == (unsigned short)':' && schemeEnd[1] == (unsigned short)'/' && schemeEnd[2] == (unsigned short)'/') {
        schemeLen = (unsigned long)(schemeEnd - Url);
    } else {
        schemeLen = 0;
    }
    if (schemeLen == 4 && (Url[0] | 32) == 'f' && (Url[1] | 32) == 'i' && (Url[2] | 32) == 'l' && (Url[3] | 32) == 'e') {
        isFile = 1;
    }
    if (Action == 13) {
        /* PARSE_SCHEMA: a URL with no scheme is NOT an error - it yields the empty string. */
        UmCopy(Out, Cap, Url, schemeLen);
        return UM_S_OK;
    }
    if (Action == 15) {
        if (schemeLen == 0) {
            return UM_E_FAIL;
        }
        authorityStart = schemeEnd + 3;
        authorityEnd = authorityStart;
        while (*authorityEnd != 0 && *authorityEnd != (unsigned short)'/' && *authorityEnd != (unsigned short)'?' &&
               *authorityEnd != (unsigned short)'#') {
            authorityEnd++;
        }
        {
            const unsigned short* at = 0;
            const unsigned short* colon = 0;
            const unsigned short* q = authorityStart;
            while (q < authorityEnd) {
                if (*q == (unsigned short)'@') {
                    at = q;
                } else if (*q == (unsigned short)':' && at != 0) {
                    colon = q;
                }
                q++;
            }
            (void)colon;
            if (at != 0) {
                authorityStart = at + 1;
            }
            {
                const unsigned short* r = authorityStart;
                while (r < authorityEnd) {
                    if (*r == (unsigned short)':') {
                        authorityEnd = r;
                        break;
                    }
                    r++;
                }
            }
        }
        UmCopy(Out, Cap, authorityStart, (unsigned long)(authorityEnd - authorityStart));
        return UM_S_OK;
    }
    if (Action == 9) {
        /* PARSE_PATH_FROM_URL: only meaningful for file: URLs; everything else is INVALIDARG. */
        const unsigned short* pathStart;
        unsigned long i;
        if (!isFile) {
            return UM_E_INVALIDARG;
        }
        pathStart = schemeEnd + 3;
        while (*pathStart != 0 && *pathStart != (unsigned short)'/') {
            pathStart++;
        }
        if (*pathStart == (unsigned short)'/') {
            pathStart++;
        }
        for (i = 0; pathStart[i] != 0; i++) {
            unsigned short c = pathStart[i];
            if (i < Cap - 1) {
                Out[i] = (c == (unsigned short)'/') ? (unsigned short)'\\' : c;
            }
        }
        if (i < Cap) {
            Out[i] = 0;
        } else {
            Out[Cap - 1] = 0;
        }
        return UM_S_OK;
    }
    return UM_E_INVALIDARG;
}
