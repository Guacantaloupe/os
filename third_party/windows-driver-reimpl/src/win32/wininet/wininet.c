/*
 * wininet.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 299, forwarders 0
 */

typedef struct _WININET_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} WININET_EXPORT;

const char* const g_WININET_ModuleName = "wininet.dll";

const WININET_EXPORT g_WININET_Exports[] = {
    { "AppCacheCheckManifest", 0 },
    { "AppCacheCloseHandle", 0 },
    { "AppCacheCreateAndCommitFile", 0 },
    { "AppCacheDeleteGroup", 0 },
    { "AppCacheDeleteIEGroup", 0 },
    { "AppCacheDuplicateHandle", 0 },
    { "AppCacheFinalize", 0 },
    { "AppCacheFreeDownloadList", 0 },
    { "AppCacheFreeGroupList", 0 },
    { "AppCacheFreeIESpace", 0 },
    { "AppCacheFreeSpace", 0 },
    { "AppCacheGetDownloadList", 0 },
    { "AppCacheGetFallbackUrl", 0 },
    { "AppCacheGetGroupList", 0 },
    { "AppCacheGetIEGroupList", 0 },
    { "AppCacheGetInfo", 0 },
    { "AppCacheGetManifestUrl", 0 },
    { "AppCacheLookup", 0 },
    { "CommitUrlCacheEntryA", 0 },
    { "CommitUrlCacheEntryBinaryBlob", 0 },
    { "CommitUrlCacheEntryW", 0 },
    { "CreateMD5SSOHash", 0 },
    { "CreateUrlCacheContainerA", 0 },
    { "CreateUrlCacheContainerW", 0 },
    { "CreateUrlCacheEntryA", 0 },
    { "CreateUrlCacheEntryExW", 0 },
    { "CreateUrlCacheEntryW", 0 },
    { "CreateUrlCacheGroup", 0 },
    { "DeleteIE3Cache", 0 },
    { "DeleteUrlCacheContainerA", 0 },
    { "DeleteUrlCacheContainerW", 0 },
    { "DeleteUrlCacheEntry", 0 },
    { "DeleteUrlCacheEntryA", 0 },
    { "DeleteUrlCacheEntryW", 0 },
    { "DeleteUrlCacheGroup", 0 },
    { "DeleteWpadCacheForNetworks", 0 },
    { "DetectAutoProxyUrl", 0 },
    { "DispatchAPICall", 0 },
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "DllInstall", 0 },
    { "DllRegisterServer", 0 },
    { "DllUnregisterServer", 0 },
    { "FindCloseUrlCache", 0 },
    { "FindFirstUrlCacheContainerA", 0 },
    { "FindFirstUrlCacheContainerW", 0 },
    { "FindFirstUrlCacheEntryA", 0 },
    { "FindFirstUrlCacheEntryExA", 0 },
    { "FindFirstUrlCacheEntryExW", 0 },
    { "FindFirstUrlCacheEntryW", 0 },
    { "FindFirstUrlCacheGroup", 0 },
    { "FindNextUrlCacheContainerA", 0 },
    { "FindNextUrlCacheContainerW", 0 },
    { "FindNextUrlCacheEntryA", 0 },
    { "FindNextUrlCacheEntryExA", 0 },
    { "FindNextUrlCacheEntryExW", 0 },
    { "FindNextUrlCacheEntryW", 0 },
    { "FindNextUrlCacheGroup", 0 },
    { "ForceNexusLookup", 0 },
    { "ForceNexusLookupExW", 0 },
    { "FreeUrlCacheSpaceA", 0 },
    { "FreeUrlCacheSpaceW", 0 },
    { "FtpCommandA", 0 },
    { "FtpCommandW", 0 },
    { "FtpCreateDirectoryA", 0 },
    { "FtpCreateDirectoryW", 0 },
    { "FtpDeleteFileA", 0 },
    { "FtpDeleteFileW", 0 },
    { "FtpFindFirstFileA", 0 },
    { "FtpFindFirstFileW", 0 },
    { "FtpGetCurrentDirectoryA", 0 },
    { "FtpGetCurrentDirectoryW", 0 },
    { "FtpGetFileA", 0 },
    { "FtpGetFileEx", 0 },
    { "FtpGetFileSize", 0 },
    { "FtpGetFileW", 0 },
    { "FtpOpenFileA", 0 },
    { "FtpOpenFileW", 0 },
    { "FtpPutFileA", 0 },
    { "FtpPutFileEx", 0 },
    { "FtpPutFileW", 0 },
    { "FtpRemoveDirectoryA", 0 },
    { "FtpRemoveDirectoryW", 0 },
    { "FtpRenameFileA", 0 },
    { "FtpRenameFileW", 0 },
    { "FtpSetCurrentDirectoryA", 0 },
    { "FtpSetCurrentDirectoryW", 0 },
    { "GetProxyDllInfo", 0 },
    { "GetUrlCacheConfigInfoA", 0 },
    { "GetUrlCacheConfigInfoW", 0 },
    { "GetUrlCacheEntryBinaryBlob", 0 },
    { "GetUrlCacheEntryInfoA", 0 },
    { "GetUrlCacheEntryInfoExA", 0 },
    { "GetUrlCacheEntryInfoExW", 0 },
    { "GetUrlCacheEntryInfoW", 0 },
    { "GetUrlCacheGroupAttributeA", 0 },
    { "GetUrlCacheGroupAttributeW", 0 },
    { "GetUrlCacheHeaderData", 0 },
    { "GopherCreateLocatorA", 0 },
    { "GopherCreateLocatorW", 0 },
    { "GopherFindFirstFileA", 0 },
    { "GopherFindFirstFileW", 0 },
    { "GopherGetAttributeA", 0 },
    { "GopherGetAttributeW", 0 },
    { "GopherGetLocatorTypeA", 0 },
    { "GopherGetLocatorTypeW", 0 },
    { "GopherOpenFileA", 0 },
    { "GopherOpenFileW", 0 },
    { "HttpAddRequestHeadersA", 0 },
    { "HttpAddRequestHeadersW", 0 },
    { "HttpCheckDavCompliance", 0 },
    { "HttpCloseDependencyHandle", 0 },
    { "HttpDuplicateDependencyHandle", 0 },
    { "HttpEndRequestA", 0 },
    { "HttpEndRequestW", 0 },
    { "HttpGetServerCredentials", 0 },
    { "HttpGetTunnelSocket", 0 },
    { "HttpIndicatePageLoadComplete", 0 },
    { "HttpIsHostHstsEnabled", 0 },
    { "HttpOpenDependencyHandle", 0 },
    { "HttpOpenRequestA", 0 },
    { "HttpOpenRequestW", 0 },
    { "HttpPushClose", 0 },
    { "HttpPushEnable", 0 },
    { "HttpPushWait", 0 },
    { "HttpQueryInfoA", 0 },
    { "HttpQueryInfoW", 0 },
    { "HttpSendRequestA", 0 },
    { "HttpSendRequestExA", 0 },
    { "HttpSendRequestExW", 0 },
    { "HttpSendRequestW", 0 },
    { "HttpWebSocketClose", 0 },
    { "HttpWebSocketCompleteUpgrade", 0 },
    { "HttpWebSocketQueryCloseStatus", 0 },
    { "HttpWebSocketReceive", 0 },
    { "HttpWebSocketSend", 0 },
    { "HttpWebSocketShutdown", 0 },
    { "IncrementUrlCacheHeaderData", 0 },
    { "InternetAlgIdToStringA", 0 },
    { "InternetAlgIdToStringW", 0 },
    { "InternetAttemptConnect", 0 },
    { "InternetAutodial", 0 },
    { "InternetAutodialCallback", 0 },
    { "InternetAutodialHangup", 0 },
    { "InternetCanonicalizeUrlA", 0 },
    { "InternetCanonicalizeUrlW", 0 },
    { "InternetCheckConnectionA", 0 },
    { "InternetCheckConnectionW", 0 },
    { "InternetClearAllPerSiteCookieDecisions", 0 },
    { "InternetCloseHandle", 0 },
    { "InternetCombineUrlA", 0 },
    { "InternetCombineUrlW", 0 },
    { "InternetConfirmZoneCrossing", 0 },
    { "InternetConfirmZoneCrossingA", 0 },
    { "InternetConfirmZoneCrossingW", 0 },
    { "InternetConnectA", 0 },
    { "InternetConnectW", 0 },
    { "InternetConvertUrlFromWireToWideChar", 0 },
    { "InternetCrackUrlA", 0 },
    { "InternetCrackUrlW", 0 },
    { "InternetCreateUrlA", 0 },
    { "InternetCreateUrlW", 0 },
    { "InternetDial", 0 },
    { "InternetDialA", 0 },
    { "InternetDialW", 0 },
    { "InternetEnumPerSiteCookieDecisionA", 0 },
    { "InternetEnumPerSiteCookieDecisionW", 0 },
    { "InternetErrorDlg", 0 },
    { "InternetFindNextFileA", 0 },
    { "InternetFindNextFileW", 0 },
    { "InternetFortezzaCommand", 0 },
    { "InternetFreeCookies", 0 },
    { "InternetFreeProxyInfoList", 0 },
    { "InternetGetCertByURL", 0 },
    { "InternetGetCertByURLA", 0 },
    { "InternetGetConnectedState", 0 },
    { "InternetGetConnectedStateEx", 0 },
    { "InternetGetConnectedStateExA", 0 },
    { "InternetGetConnectedStateExW", 0 },
    { "InternetGetCookieA", 0 },
    { "InternetGetCookieEx2", 0 },
    { "InternetGetCookieExA", 0 },
    { "InternetGetCookieExW", 0 },
    { "InternetGetCookieW", 0 },
    { "InternetGetLastResponseInfoA", 0 },
    { "InternetGetLastResponseInfoW", 0 },
    { "InternetGetPerSiteCookieDecisionA", 0 },
    { "InternetGetPerSiteCookieDecisionW", 0 },
    { "InternetGetProxyForUrl", 0 },
    { "InternetGetSecurityInfoByURL", 0 },
    { "InternetGetSecurityInfoByURLA", 0 },
    { "InternetGetSecurityInfoByURLW", 0 },
    { "InternetGoOnline", 0 },
    { "InternetGoOnlineA", 0 },
    { "InternetGoOnlineW", 0 },
    { "InternetHangUp", 0 },
    { "InternetInitializeAutoProxyDll", 0 },
    { "InternetLockRequestFile", 0 },
    { "InternetOpenA", 0 },
    { "InternetOpenUrlA", 0 },
    { "InternetOpenUrlW", 0 },
    { "InternetOpenW", 0 },
    { "InternetQueryDataAvailable", 0 },
    { "InternetQueryFortezzaStatus", 0 },
    { "InternetQueryOptionA", 0 },
    { "InternetQueryOptionW", 0 },
    { "InternetReadFile", 0 },
    { "InternetReadFileExA", 0 },
    { "InternetReadFileExW", 0 },
    { "InternetSecurityProtocolToStringA", 0 },
    { "InternetSecurityProtocolToStringW", 0 },
    { "InternetSetCookieA", 0 },
    { "InternetSetCookieEx2", 0 },
    { "InternetSetCookieExA", 0 },
    { "InternetSetCookieExW", 0 },
    { "InternetSetCookieW", 0 },
    { "InternetSetDialState", 0 },
    { "InternetSetDialStateA", 0 },
    { "InternetSetDialStateW", 0 },
    { "InternetSetFilePointer", 0 },
    { "InternetSetOptionA", 0 },
    { "InternetSetOptionExA", 0 },
    { "InternetSetOptionExW", 0 },
    { "InternetSetOptionW", 0 },
    { "InternetSetPerSiteCookieDecisionA", 0 },
    { "InternetSetPerSiteCookieDecisionW", 0 },
    { "InternetSetSecureLegacyServersAppCompat", 0 },
    { "InternetSetStatusCallback", 0 },
    { "InternetSetStatusCallbackA", 0 },
    { "InternetSetStatusCallbackW", 0 },
    { "InternetShowSecurityInfoByURL", 0 },
    { "InternetShowSecurityInfoByURLA", 0 },
    { "InternetShowSecurityInfoByURLW", 0 },
    { "InternetTimeFromSystemTime", 0 },
    { "InternetTimeFromSystemTimeA", 0 },
    { "InternetTimeFromSystemTimeW", 0 },
    { "InternetTimeToSystemTime", 0 },
    { "InternetTimeToSystemTimeA", 0 },
    { "InternetTimeToSystemTimeW", 0 },
    { "InternetUnlockRequestFile", 0 },
    { "InternetWriteFile", 0 },
    { "InternetWriteFileExA", 0 },
    { "InternetWriteFileExW", 0 },
    { "IsHostInProxyBypassList", 0 },
    { "IsUrlCacheEntryExpiredA", 0 },
    { "IsUrlCacheEntryExpiredW", 0 },
    { "LoadUrlCacheContent", 0 },
    { "ParseX509EncodedCertificateForListBoxEntry", 0 },
    { "PrivacyGetZonePreferenceW", 0 },
    { "PrivacySetZonePreferenceW", 0 },
    { "ReadUrlCacheEntryStream", 0 },
    { "ReadUrlCacheEntryStreamEx", 0 },
    { "RegisterUrlCacheNotification", 0 },
    { "ResumeSuspendedDownload", 0 },
    { "RetrieveUrlCacheEntryFileA", 0 },
    { "RetrieveUrlCacheEntryFileW", 0 },
    { "RetrieveUrlCacheEntryStreamA", 0 },
    { "RetrieveUrlCacheEntryStreamW", 0 },
    { "RunOnceUrlCache", 0 },
    { "SetUrlCacheConfigInfoA", 0 },
    { "SetUrlCacheConfigInfoW", 0 },
    { "SetUrlCacheEntryGroup", 0 },
    { "SetUrlCacheEntryGroupA", 0 },
    { "SetUrlCacheEntryGroupW", 0 },
    { "SetUrlCacheEntryInfoA", 0 },
    { "SetUrlCacheEntryInfoW", 0 },
    { "SetUrlCacheGroupAttributeA", 0 },
    { "SetUrlCacheGroupAttributeW", 0 },
    { "SetUrlCacheHeaderData", 0 },
    { "ShowCertificate", 0 },
    { "ShowClientAuthCerts", 0 },
    { "ShowSecurityInfo", 0 },
    { "ShowX509EncodedCertificate", 0 },
    { "UnlockUrlCacheEntryFile", 0 },
    { "UnlockUrlCacheEntryFileA", 0 },
    { "UnlockUrlCacheEntryFileW", 0 },
    { "UnlockUrlCacheEntryStream", 0 },
    { "UpdateUrlCacheContentPath", 0 },
    { "UrlCacheCheckEntriesExist", 0 },
    { "UrlCacheCloseEntryHandle", 0 },
    { "UrlCacheContainerSetEntryMaximumAge", 0 },
    { "UrlCacheCreateContainer", 0 },
    { "UrlCacheFindFirstEntry", 0 },
    { "UrlCacheFindNextEntry", 0 },
    { "UrlCacheFreeEntryInfo", 0 },
    { "UrlCacheFreeGlobalSpace", 0 },
    { "UrlCacheGetContentPaths", 0 },
    { "UrlCacheGetEntryInfo", 0 },
    { "UrlCacheGetGlobalCacheSize", 0 },
    { "UrlCacheGetGlobalLimit", 0 },
    { "UrlCacheReadEntryStream", 0 },
    { "UrlCacheReloadSettings", 0 },
    { "UrlCacheRetrieveEntryFile", 0 },
    { "UrlCacheRetrieveEntryStream", 0 },
    { "UrlCacheServer", 0 },
    { "UrlCacheSetGlobalLimit", 0 },
    { "UrlCacheUpdateEntryExtraData", 0 },
    { "UrlZonesDetach", 0 },
    { "_GetFileExtensionFromUrl", 0 },
};

const int g_WININET_ExportCount = (int)(sizeof(g_WININET_Exports) / sizeof(g_WININET_Exports[0]));
/* ================================================================== */
/* Part 2: InternetCrackUrlA - a real URL PARSER.                      */
/*                                                                     */
/* MEASURED, on the real function:                                     */
/*   http://www.example.com/path/to/file?query=1#frag                  */
/*      scheme http(3) host www.example.com port 80                    */
/*      path "/path/to/file"   extra "?query=1#frag"                   */
/*   https://user:pass@host.example.com:8443/a/b                       */
/*      scheme https(4) user user pass pass port 8443 path /a/b        */
/*   ftp://ftp.example.com/pub     -> nScheme 1, default port 21       */
/*   file:///C:/temp/x.txt         -> nScheme 5, port 0,               */
/*                                    path "C:\temp\x.txt"  (SLASHES BECOME BACKSLASHES) */
/*   http://example.com            -> path EMPTY (length 0)            */
/*   http://example.com/           -> path "/"                         */
/*   example.com/path  and  ""     -> FAIL, error 12006                */
/* ================================================================== */

#define WI_SCHEME_UNKNOWN 0
#define WI_SCHEME_FTP     1
#define WI_SCHEME_HTTP    3
#define WI_SCHEME_HTTPS   4
#define WI_SCHEME_FILE    5

typedef struct _WI_URL {
    char Scheme[32];
    unsigned long SchemeLen;
    int SchemeNum;
    char Host[128];
    unsigned long HostLen;
    unsigned short Port;
    char User[64];
    unsigned long UserLen;
    char Pass[64];
    unsigned long PassLen;
    char Path[256];
    unsigned long PathLen;
    char Extra[256];
    unsigned long ExtraLen;
} WI_URL;

static unsigned long
WiCopy(char* Out, unsigned long Cap, const char* From, unsigned long Count)
{
    unsigned long i;
    if (Count > Cap - 1) {
        Count = Cap - 1;
    }
    for (i = 0; i < Count; i++) {
        Out[i] = From[i];
    }
    Out[Count] = '\0';
    return Count;
}

int
WiCrackUrlA(const char* Url, WI_URL* Out)
{
    const char* p = Url;
    const char* schemeEnd;
    const char* authorityStart;
    const char* authorityEnd;

    if (Url == 0 || Out == 0) {
        return 0;
    }
    Out->SchemeLen = 0;
    Out->Scheme[0] = '\0';
    Out->SchemeNum = WI_SCHEME_UNKNOWN;
    Out->HostLen = 0;
    Out->Host[0] = '\0';
    Out->Port = 0;
    Out->UserLen = 0;
    Out->User[0] = '\0';
    Out->PassLen = 0;
    Out->Pass[0] = '\0';
    Out->PathLen = 0;
    Out->Path[0] = '\0';
    Out->ExtraLen = 0;
    Out->Extra[0] = '\0';

    /* A scheme is mandatory: a URL with no "://" is rejected with error 12006. */
    schemeEnd = p;
    while (*schemeEnd != '\0' && *schemeEnd != ':') {
        schemeEnd++;
    }
    if (*schemeEnd != ':' || schemeEnd[1] != '/' || schemeEnd[2] != '/') {
        return 0;
    }
    Out->SchemeLen = WiCopy(Out->Scheme, sizeof(Out->Scheme), p, (unsigned long)(schemeEnd - p));
    {
        /* Case-insensitive classification. "http" is FOUR characters and "https" is five; the first version had
         * those lengths swapped, which turned every http URL into https with port 443. */
        char lowered[32];
        int i;
        if (Out->SchemeLen < 32) {
            for (i = 0; i < (int)Out->SchemeLen; i++) {
                char c = Out->Scheme[i];
                lowered[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
            }
            lowered[Out->SchemeLen] = '\0';
            if (Out->SchemeLen == 4 && lowered[0] == 'h' && lowered[1] == 't' && lowered[2] == 't' && lowered[3] == 'p') {
                Out->SchemeNum = WI_SCHEME_HTTP;
            } else if (Out->SchemeLen == 5 && lowered[0] == 'h' && lowered[1] == 't' && lowered[2] == 't' &&
                       lowered[3] == 'p' && lowered[4] == 's') {
                Out->SchemeNum = WI_SCHEME_HTTPS;
            } else if (Out->SchemeLen == 3 && lowered[0] == 'f' && lowered[1] == 't' && lowered[2] == 'p') {
                Out->SchemeNum = WI_SCHEME_FTP;
            } else if (Out->SchemeLen == 4 && lowered[0] == 'f' && lowered[1] == 'i' && lowered[2] == 'l' &&
                       lowered[3] == 'e') {
                Out->SchemeNum = WI_SCHEME_FILE;
            }
        }
    }

    authorityStart = schemeEnd + 3;
    authorityEnd = authorityStart;
    while (*authorityEnd != '\0' && *authorityEnd != '/' && *authorityEnd != '?' && *authorityEnd != '#') {
        authorityEnd++;
    }
    {
        const char* at = 0;
        const char* colon = 0;
        const char* q = authorityStart;
        while (q < authorityEnd) {
            if (*q == '@') {
                at = q;
            } else if (*q == ':' && at != 0 && colon == 0) {
                colon = q;
            }
            q++;
        }
        if (at != 0) {
            const char* userStart = authorityStart;
            const char* colonU = 0;
            const char* r = userStart;
            while (r < at) {
                if (*r == ':') {
                    colonU = r;
                    break;
                }
                r++;
            }
            if (colonU != 0) {
                Out->UserLen = WiCopy(Out->User, sizeof(Out->User), userStart, (unsigned long)(colonU - userStart));
                Out->PassLen = WiCopy(Out->Pass, sizeof(Out->Pass), colonU + 1, (unsigned long)(at - colonU - 1));
            } else {
                Out->UserLen = WiCopy(Out->User, sizeof(Out->User), userStart, (unsigned long)(at - userStart));
            }
            authorityStart = at + 1;
        }
        {
            const char* hostStart = authorityStart;
            const char* portStart = 0;
            const char* r = hostStart;
            while (r < authorityEnd) {
                if (*r == ':') {
                    portStart = r;
                    break;
                }
                r++;
            }
            if (portStart != 0) {
                unsigned long port = 0;
                const char* d = portStart + 1;
                Out->HostLen = WiCopy(Out->Host, sizeof(Out->Host), hostStart, (unsigned long)(portStart - hostStart));
                while (d < authorityEnd && *d >= '0' && *d <= '9') {
                    port = port * 10 + (unsigned long)(*d - '0');
                    d++;
                }
                Out->Port = (unsigned short)port;
            } else {
                Out->HostLen = WiCopy(Out->Host, sizeof(Out->Host), hostStart, (unsigned long)(authorityEnd - hostStart));
            }
        }
    }
    if (Out->Port == 0) {
        if (Out->SchemeNum == WI_SCHEME_HTTP) {
            Out->Port = 80;
        } else if (Out->SchemeNum == WI_SCHEME_HTTPS) {
            Out->Port = 443;
        } else if (Out->SchemeNum == WI_SCHEME_FTP) {
            Out->Port = 21;
        }
    }
    /* The path runs from the authority end up to the first '?' or '#'. */
    {
        const char* pathStart = authorityEnd;
        const char* pathEnd = pathStart;
        while (*pathEnd != '\0' && *pathEnd != '?' && *pathEnd != '#') {
            pathEnd++;
        }
        if (Out->SchemeNum == WI_SCHEME_FILE) {
            /* MEASURED: file: paths come back with BACKSLASHES, not forward slashes. */
            unsigned long i;
            Out->PathLen = WiCopy(Out->Path, sizeof(Out->Path), pathStart, (unsigned long)(pathEnd - pathStart));
            for (i = 0; i < Out->PathLen; i++) {
                if (Out->Path[i] == '/') {
                    Out->Path[i] = '\\';
                }
            }
        } else {
            Out->PathLen = WiCopy(Out->Path, sizeof(Out->Path), pathStart, (unsigned long)(pathEnd - pathStart));
        }
        if (*pathEnd != '\0') {
            Out->ExtraLen = 0;
            {
                const char* e = pathEnd;
                unsigned long len = 0;
                while (e[len] != '\0') {
                    len++;
                }
                Out->ExtraLen = WiCopy(Out->Extra, sizeof(Out->Extra), pathEnd, len);
            }
        }
    }
    /*
     * MEASURED: a file: URL drops the leading slash and comes back with BACKSLASHES:
     *   file:///C:/temp/x.txt  ->  "C:\temp\x.txt"   (13 characters, no leading backslash)
     */
    if (Out->SchemeNum == WI_SCHEME_FILE && Out->PathLen > 0 && Out->Path[0] == '\\') {
        unsigned long k;
        for (k = 0; k + 1 <= Out->PathLen; k++) {
            Out->Path[k] = Out->Path[k + 1];
        }
        Out->PathLen--;
    }
    return 1;
}
