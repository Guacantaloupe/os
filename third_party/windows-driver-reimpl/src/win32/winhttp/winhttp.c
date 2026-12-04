/*
 * winhttp.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 92, forwarders 0
 */

typedef struct _WINHTTP_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} WINHTTP_EXPORT;

const char* const g_WINHTTP_ModuleName = "winhttp.dll";

const WINHTTP_EXPORT g_WINHTTP_Exports[] = {
    { "DllCanUnloadNow", 0 },
    { "DllGetClassObject", 0 },
    { "Private1", 0 },
    { "SvchostPushServiceGlobals", 0 },
    { "WinHttpAddRequestHeaders", 0 },
    { "WinHttpAddRequestHeadersEx", 0 },
    { "WinHttpAutoProxySvcMain", 0 },
    { "WinHttpCheckPlatform", 0 },
    { "WinHttpCloseHandle", 0 },
    { "WinHttpConnect", 0 },
    { "WinHttpConnectionDeletePolicyEntries", 0 },
    { "WinHttpConnectionDeletePolicyEntriesByAppSid", 0 },
    { "WinHttpConnectionDeleteProxyInfo", 0 },
    { "WinHttpConnectionFreeNameList", 0 },
    { "WinHttpConnectionFreeProxyInfo", 0 },
    { "WinHttpConnectionFreeProxyList", 0 },
    { "WinHttpConnectionGetNameList", 0 },
    { "WinHttpConnectionGetProxyInfo", 0 },
    { "WinHttpConnectionGetProxyList", 0 },
    { "WinHttpConnectionOnlyConvert", 0 },
    { "WinHttpConnectionOnlyReceive", 0 },
    { "WinHttpConnectionOnlySend", 0 },
    { "WinHttpConnectionSetPolicyEntries", 0 },
    { "WinHttpConnectionSetProxyInfo", 0 },
    { "WinHttpConnectionUpdateIfIndexTable", 0 },
    { "WinHttpCrackUrl", 0 },
    { "WinHttpCreateProxyList", 0 },
    { "WinHttpCreateProxyManager", 0 },
    { "WinHttpCreateProxyResolver", 0 },
    { "WinHttpCreateProxyResult", 0 },
    { "WinHttpCreateUiCompatibleProxyString", 0 },
    { "WinHttpCreateUrl", 0 },
    { "WinHttpDetectAutoProxyConfigUrl", 0 },
    { "WinHttpFreeProxyResult", 0 },
    { "WinHttpFreeProxyResultEx", 0 },
    { "WinHttpFreeProxySettings", 0 },
    { "WinHttpFreeProxySettingsEx", 0 },
    { "WinHttpFreeQueryConnectionGroupResult", 0 },
    { "WinHttpGetDefaultProxyConfiguration", 0 },
    { "WinHttpGetIEProxyConfigForCurrentUser", 0 },
    { "WinHttpGetProxyForUrl", 0 },
    { "WinHttpGetProxyForUrlEx", 0 },
    { "WinHttpGetProxyForUrlEx2", 0 },
    { "WinHttpGetProxyForUrlHvsi", 0 },
    { "WinHttpGetProxyResult", 0 },
    { "WinHttpGetProxyResultEx", 0 },
    { "WinHttpGetProxySettingsEx", 0 },
    { "WinHttpGetProxySettingsResultEx", 0 },
    { "WinHttpGetProxySettingsVersion", 0 },
    { "WinHttpGetTunnelSocket", 0 },
    { "WinHttpOpen", 0 },
    { "WinHttpOpenRequest", 0 },
    { "WinHttpPacJsWorkerMain", 0 },
    { "WinHttpProbeConnectivity", 0 },
    { "WinHttpProtocolCompleteUpgrade", 0 },
    { "WinHttpProtocolReceive", 0 },
    { "WinHttpProtocolSend", 0 },
    { "WinHttpQueryAuthSchemes", 0 },
    { "WinHttpQueryConnectionGroup", 0 },
    { "WinHttpQueryDataAvailable", 0 },
    { "WinHttpQueryHeaders", 0 },
    { "WinHttpQueryHeadersEx", 0 },
    { "WinHttpQueryOption", 0 },
    { "WinHttpReadData", 0 },
    { "WinHttpReadDataEx", 0 },
    { "WinHttpReadProxySettings", 0 },
    { "WinHttpReadProxySettingsHvsi", 0 },
    { "WinHttpReceiveResponse", 0 },
    { "WinHttpRefreshProxySettings", 0 },
    { "WinHttpRegisterProxyChangeNotification", 0 },
    { "WinHttpResetAutoProxy", 0 },
    { "WinHttpResolverGetProxyForUrl", 0 },
    { "WinHttpSaveProxyCredentials", 0 },
    { "WinHttpSendRequest", 0 },
    { "WinHttpSetCredentials", 0 },
    { "WinHttpSetDefaultProxyConfiguration", 0 },
    { "WinHttpSetOption", 0 },
    { "WinHttpSetProxySettingsPerUser", 0 },
    { "WinHttpSetSecureLegacyServersAppCompat", 0 },
    { "WinHttpSetStatusCallback", 0 },
    { "WinHttpSetTimeouts", 0 },
    { "WinHttpTimeFromSystemTime", 0 },
    { "WinHttpTimeToSystemTime", 0 },
    { "WinHttpUnregisterProxyChangeNotification", 0 },
    { "WinHttpWebSocketClose", 0 },
    { "WinHttpWebSocketCompleteUpgrade", 0 },
    { "WinHttpWebSocketQueryCloseStatus", 0 },
    { "WinHttpWebSocketReceive", 0 },
    { "WinHttpWebSocketSend", 0 },
    { "WinHttpWebSocketShutdown", 0 },
    { "WinHttpWriteData", 0 },
    { "WinHttpWriteProxySettings", 0 },
};

const int g_WINHTTP_ExportCount = (int)(sizeof(g_WINHTTP_Exports) / sizeof(g_WINHTTP_Exports[0]));
/* ================================================================== */
/* Part 2: WinHttpCrackUrl - the SAME parser task, DIFFERENT answers.  */
/*                                                                     */
/* MEASURED against the real function, and compared with wininet's     */
/* InternetCrackUrlA on identical URLs:                                */
/*                                                                     */
/*   URL                                 wininet       winhttp          */
/*   http://...                          nScheme 3     nScheme 1       */
/*   https://...                         nScheme 4     nScheme 2       */
/*   ftp://...                           nScheme 1     nScheme 3       */
/*   ftp://... default port              21            0 (none)         */
/*   file:///C:/temp/x.txt               parses       FAILS 12006       */
/*                                                                     */
/* So the two libraries agree on how to SPLIT a URL and disagree on    */
/* the enum values, on the ftp default port, and on whether file: is   */
/* acceptable at all. A model written from one of them is wrong for    */
/* the other in three specific ways - which is exactly why both were   */
/* measured instead of being assumed equivalent.                        */
/* ================================================================== */

#define WH_SCHEME_UNKNOWN 0
#define WH_SCHEME_HTTP    1
#define WH_SCHEME_HTTPS   2
#define WH_SCHEME_FTP     3

typedef struct _WH_URL {
    unsigned short Scheme[32];
    unsigned long SchemeLen;
    int SchemeNum;
    unsigned short Host[128];
    unsigned long HostLen;
    unsigned short Port;
    unsigned short User[64];
    unsigned long UserLen;
    unsigned short Pass[64];
    unsigned long PassLen;
    unsigned short Path[256];
    unsigned long PathLen;
    unsigned short Extra[256];
    unsigned long ExtraLen;
} WH_URL;

static unsigned long
WhCopy(unsigned short* Out, unsigned long Cap, const unsigned short* From, unsigned long Count)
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

int
WhCrackUrl(const unsigned short* Url, WH_URL* Out)
{
    const unsigned short* p = Url;
    const unsigned short* schemeEnd;
    const unsigned short* authorityStart;
    const unsigned short* authorityEnd;
    unsigned long n = 0;
    int i;
    unsigned short lowered[32];

    if (Url == 0 || Out == 0) {
        return 0;
    }
    Out->SchemeLen = 0; Out->Scheme[0] = 0; Out->SchemeNum = WH_SCHEME_UNKNOWN;
    Out->HostLen = 0; Out->Host[0] = 0; Out->Port = 0;
    Out->UserLen = 0; Out->User[0] = 0; Out->PassLen = 0; Out->Pass[0] = 0;
    Out->PathLen = 0; Out->Path[0] = 0; Out->ExtraLen = 0; Out->Extra[0] = 0;

    while (Url[n] != 0) {
        n++;
    }
    if (n == 0) {
        return 0;
    }
    schemeEnd = p;
    while (*schemeEnd != 0 && *schemeEnd != (unsigned short)':') {
        schemeEnd++;
    }
    if (*schemeEnd != (unsigned short)':' || schemeEnd[1] != (unsigned short)'/' || schemeEnd[2] != (unsigned short)'/') {
        return 0;
    }
    Out->SchemeLen = WhCopy(Out->Scheme, 32, p, (unsigned long)(schemeEnd - p));
    if (Out->SchemeLen < 32) {
        for (i = 0; i < (int)Out->SchemeLen; i++) {
            unsigned short c = Out->Scheme[i];
            lowered[i] = (c >= (unsigned short)'A' && c <= (unsigned short)'Z') ? (unsigned short)(c + 32) : c;
        }
        lowered[Out->SchemeLen] = 0;
        if (Out->SchemeLen == 4 && lowered[0] == 'h' && lowered[1] == 't' && lowered[2] == 't' && lowered[3] == 'p') {
            Out->SchemeNum = WH_SCHEME_HTTP;
        } else if (Out->SchemeLen == 5 && lowered[0] == 'h' && lowered[1] == 't' && lowered[2] == 't' &&
                   lowered[3] == 'p' && lowered[4] == 's') {
            Out->SchemeNum = WH_SCHEME_HTTPS;
        } else if (Out->SchemeLen == 3 && lowered[0] == 'f' && lowered[1] == 't' && lowered[2] == 'p') {
            Out->SchemeNum = WH_SCHEME_FTP;
        } else if (Out->SchemeLen == 4 && lowered[0] == 'f' && lowered[1] == 'i' && lowered[2] == 'l' && lowered[3] == 'e') {
            /* MEASURED: WinHttp REJECTS file: URLs outright, where wininet parses them. */
            return 0;
        }
    }
    authorityStart = schemeEnd + 3;
    authorityEnd = authorityStart;
    while (*authorityEnd != 0 && *authorityEnd != (unsigned short)'/' && *authorityEnd != (unsigned short)'?' &&
           *authorityEnd != (unsigned short)'#') {
        authorityEnd++;
    }
    {
        const unsigned short* at = 0;
        const unsigned short* q = authorityStart;
        while (q < authorityEnd) {
            if (*q == (unsigned short)'@') {
                at = q;
            }
            q++;
        }
        if (at != 0) {
            const unsigned short* colonU = 0;
            const unsigned short* r = authorityStart;
            while (r < at) {
                if (*r == (unsigned short)':') { colonU = r; break; }
                r++;
            }
            if (colonU != 0) {
                Out->UserLen = WhCopy(Out->User, 64, authorityStart, (unsigned long)(colonU - authorityStart));
                Out->PassLen = WhCopy(Out->Pass, 64, colonU + 1, (unsigned long)(at - colonU - 1));
            } else {
                Out->UserLen = WhCopy(Out->User, 64, authorityStart, (unsigned long)(at - authorityStart));
            }
            authorityStart = at + 1;
        }
        {
            const unsigned short* portStart = 0;
            const unsigned short* r = authorityStart;
            while (r < authorityEnd) {
                if (*r == (unsigned short)':') { portStart = r; break; }
                r++;
            }
            if (portStart != 0) {
                const unsigned short* d = portStart + 1;
                unsigned long port = 0;
                Out->HostLen = WhCopy(Out->Host, 128, authorityStart, (unsigned long)(portStart - authorityStart));
                while (d < authorityEnd && *d >= (unsigned short)'0' && *d <= (unsigned short)'9') {
                    port = port * 10 + (unsigned long)(*d - (unsigned short)'0');
                    d++;
                }
                Out->Port = (unsigned short)port;
            } else {
                Out->HostLen = WhCopy(Out->Host, 128, authorityStart, (unsigned long)(authorityEnd - authorityStart));
            }
        }
    }
    if (Out->Port == 0) {
        /* MEASURED: WinHttp has NO default port for ftp - only http and https get one. */
        if (Out->SchemeNum == WH_SCHEME_HTTP) {
            Out->Port = 80;
        } else if (Out->SchemeNum == WH_SCHEME_HTTPS) {
            Out->Port = 443;
        }
    }
    {
        const unsigned short* pathStart = authorityEnd;
        const unsigned short* pathEnd = pathStart;
        while (*pathEnd != 0 && *pathEnd != (unsigned short)'?' && *pathEnd != (unsigned short)'#') {
            pathEnd++;
        }
        Out->PathLen = WhCopy(Out->Path, 256, pathStart, (unsigned long)(pathEnd - pathStart));
        if (*pathEnd != 0) {
            unsigned long len = 0;
            const unsigned short* e = pathEnd;
            while (e[len] != 0) {
                len++;
            }
            Out->ExtraLen = WhCopy(Out->Extra, 256, pathEnd, len);
        }
    }
    return 1;
}
