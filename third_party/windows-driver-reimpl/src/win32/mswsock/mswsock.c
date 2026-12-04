/*
 * mswsock.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 64, forwarders 0
 */

typedef struct _MSWSOCK_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} MSWSOCK_EXPORT;

const char* const g_MSWSOCK_ModuleName = "mswsock.dll";

const MSWSOCK_EXPORT g_MSWSOCK_Exports[] = {
    { "AcceptEx", 0 },
    { "EnumProtocolsA", 0 },
    { "EnumProtocolsW", 0 },
    { "GetAcceptExSockaddrs", 0 },
    { "GetAddressByNameA", 0 },
    { "GetAddressByNameW", 0 },
    { "GetNameByTypeA", 0 },
    { "GetNameByTypeW", 0 },
    { "GetServiceA", 0 },
    { "GetServiceW", 0 },
    { "GetSocketErrorMessageW", 0 },
    { "GetTypeByNameA", 0 },
    { "GetTypeByNameW", 0 },
    { "MigrateWinsockConfiguration", 0 },
    { "MigrateWinsockConfigurationEx", 0 },
    { "NPLoadNameSpaces", 0 },
    { "NSPStartup", 0 },
    { "ProcessSocketNotifications", 0 },
    { "SetServiceA", 0 },
    { "SetServiceW", 0 },
    { "StartWsdpService", 0 },
    { "StopWsdpService", 0 },
    { "Tcpip4_WSHAddressToString", 0 },
    { "Tcpip4_WSHEnumProtocols", 0 },
    { "Tcpip4_WSHGetBroadcastSockaddr", 0 },
    { "Tcpip4_WSHGetProviderGuid", 0 },
    { "Tcpip4_WSHGetSockaddrType", 0 },
    { "Tcpip4_WSHGetSocketInformation", 0 },
    { "Tcpip4_WSHGetWSAProtocolInfo", 0 },
    { "Tcpip4_WSHGetWildcardSockaddr", 0 },
    { "Tcpip4_WSHGetWinsockMapping", 0 },
    { "Tcpip4_WSHIoctl", 0 },
    { "Tcpip4_WSHJoinLeaf", 0 },
    { "Tcpip4_WSHNotify", 0 },
    { "Tcpip4_WSHOpenSocket", 0 },
    { "Tcpip4_WSHOpenSocket2", 0 },
    { "Tcpip4_WSHSetSocketInformation", 0 },
    { "Tcpip4_WSHStringToAddress", 0 },
    { "Tcpip6_WSHAddressToString", 0 },
    { "Tcpip6_WSHEnumProtocols", 0 },
    { "Tcpip6_WSHGetProviderGuid", 0 },
    { "Tcpip6_WSHGetSockaddrType", 0 },
    { "Tcpip6_WSHGetSocketInformation", 0 },
    { "Tcpip6_WSHGetWSAProtocolInfo", 0 },
    { "Tcpip6_WSHGetWildcardSockaddr", 0 },
    { "Tcpip6_WSHGetWinsockMapping", 0 },
    { "Tcpip6_WSHIoctl", 0 },
    { "Tcpip6_WSHJoinLeaf", 0 },
    { "Tcpip6_WSHNotify", 0 },
    { "Tcpip6_WSHOpenSocket", 0 },
    { "Tcpip6_WSHOpenSocket2", 0 },
    { "Tcpip6_WSHSetSocketInformation", 0 },
    { "Tcpip6_WSHStringToAddress", 0 },
    { "TransmitFile", 0 },
    { "WSARecvEx", 0 },
    { "WSPStartup", 0 },
    { "dn_expand", 0 },
    { "getnetbyname", 0 },
    { "inet_network", 0 },
    { "rcmd", 0 },
    { "rexec", 0 },
    { "rresvport", 0 },
    { "s_perror", 0 },
    { "sethostname", 0 },
};

const int g_MSWSOCK_ExportCount = (int)(sizeof(g_MSWSOCK_Exports) / sizeof(g_MSWSOCK_Exports[0]));
/* ================================================================== */
/* Part 2: GetAcceptExSockaddrs - a pure address computation.          */
/*                                                                     */
/* It takes an AcceptEx output buffer plus the split lengths and returns */
/* two pointers INTO that buffer. No socket, no network, so it is one   */
/* of the few mswsock exports that can be checked deterministically.    */
/*                                                                     */
/* The harness compares the OFFSETS of the two returned pointers inside  */
/* the buffer (the absolute addresses differ between the two sides       */
/* because the model and the real call get different buffers), plus the  */
/* two lengths, and re-parses the sockaddr the real function points at.  */
/* ================================================================== */

void
MsGetAcceptExSockaddrs(void* OutputBuffer, unsigned long ReceiveDataLength, unsigned long LocalAddressLength,
                       unsigned long RemoteAddressLength, void** LocalSockaddr, int* LocalSockaddrLength,
                       void** RemoteSockaddr, int* RemoteSockaddrLength)
{
    unsigned char* base = (unsigned char*)OutputBuffer;

    if (LocalSockaddr != 0) {
        *LocalSockaddr = (void*)(base + ReceiveDataLength);
    }
    if (LocalSockaddrLength != 0) {
        *LocalSockaddrLength = (int)LocalAddressLength;
    }
    if (RemoteSockaddr != 0) {
        *RemoteSockaddr = (void*)(base + ReceiveDataLength + LocalAddressLength);
    }
    if (RemoteSockaddrLength != 0) {
        *RemoteSockaddrLength = (int)RemoteAddressLength;
    }
}
