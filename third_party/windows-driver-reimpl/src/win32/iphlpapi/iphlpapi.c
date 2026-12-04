/*
 * iphlpapi.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 313, forwarders 0
 */

typedef struct _IPHLPAPI_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} IPHLPAPI_EXPORT;

const char* const g_IPHLPAPI_ModuleName = "iphlpapi.dll";

const IPHLPAPI_EXPORT g_IPHLPAPI_Exports[] = {
    { "AddIPAddress", 0 },
    { "AllocateAndGetInterfaceInfoFromStack", 0 },
    { "AllocateAndGetIpAddrTableFromStack", 0 },
    { "CancelIPChangeNotify", 0 },
    { "CancelIfTimestampConfigChange", 0 },
    { "CancelMibChangeNotify2", 0 },
    { "CaptureInterfaceHardwareCrossTimestamp", 0 },
    { "CloseCompartment", 0 },
    { "CloseGetIPPhysicalInterfaceForDestination", 0 },
    { "ConvertCompartmentGuidToId", 0 },
    { "ConvertCompartmentIdToGuid", 0 },
    { "ConvertGuidToStringA", 0 },
    { "ConvertGuidToStringW", 0 },
    { "ConvertInterfaceAliasToLuid", 0 },
    { "ConvertInterfaceGuidToLuid", 0 },
    { "ConvertInterfaceIndexToLuid", 0 },
    { "ConvertInterfaceLuidToAlias", 0 },
    { "ConvertInterfaceLuidToGuid", 0 },
    { "ConvertInterfaceLuidToIndex", 0 },
    { "ConvertInterfaceLuidToNameA", 0 },
    { "ConvertInterfaceLuidToNameW", 0 },
    { "ConvertInterfaceNameToLuidA", 0 },
    { "ConvertInterfaceNameToLuidW", 0 },
    { "ConvertInterfacePhysicalAddressToLuid", 0 },
    { "ConvertIpv4MaskToLength", 0 },
    { "ConvertLengthToIpv4Mask", 0 },
    { "ConvertRemoteInterfaceAliasToLuid", 0 },
    { "ConvertRemoteInterfaceGuidToLuid", 0 },
    { "ConvertRemoteInterfaceIndexToLuid", 0 },
    { "ConvertRemoteInterfaceLuidToAlias", 0 },
    { "ConvertRemoteInterfaceLuidToGuid", 0 },
    { "ConvertRemoteInterfaceLuidToIndex", 0 },
    { "ConvertStringToGuidA", 0 },
    { "ConvertStringToGuidW", 0 },
    { "ConvertStringToInterfacePhysicalAddress", 0 },
    { "CreateAnycastIpAddressEntry", 0 },
    { "CreateCompartment", 0 },
    { "CreateFlVirtualInterface", 0 },
    { "CreateIpForwardEntry", 0 },
    { "CreateIpForwardEntry2", 0 },
    { "CreateIpNetEntry", 0 },
    { "CreateIpNetEntry2", 0 },
    { "CreatePersistentTcpPortReservation", 0 },
    { "CreatePersistentUdpPortReservation", 0 },
    { "CreateProxyArpEntry", 0 },
    { "CreateSortedAddressPairs", 0 },
    { "CreateUnicastIpAddressEntry", 0 },
    { "DeleteAnycastIpAddressEntry", 0 },
    { "DeleteCompartment", 0 },
    { "DeleteFlVirtualInterface", 0 },
    { "DeleteIPAddress", 0 },
    { "DeleteIpForwardEntry", 0 },
    { "DeleteIpForwardEntry2", 0 },
    { "DeleteIpNetEntry", 0 },
    { "DeleteIpNetEntry2", 0 },
    { "DeletePersistentTcpPortReservation", 0 },
    { "DeletePersistentUdpPortReservation", 0 },
    { "DeleteProxyArpEntry", 0 },
    { "DeleteUnicastIpAddressEntry", 0 },
    { "DisableMediaSense", 0 },
    { "EnableRouter", 0 },
    { "FlushIpNetTable", 0 },
    { "FlushIpNetTable2", 0 },
    { "FlushIpPathTable", 0 },
    { "FreeDnsSettings", 0 },
    { "FreeInterfaceDnsSettings", 0 },
    { "FreeMibTable", 0 },
    { "GetAdapterIndex", 0 },
    { "GetAdapterOrderMap", 0 },
    { "GetAdaptersAddresses", 0 },
    { "GetAdaptersInfo", 0 },
    { "GetAnycastIpAddressEntry", 0 },
    { "GetAnycastIpAddressTable", 0 },
    { "GetBestInterface", 0 },
    { "GetBestInterfaceEx", 0 },
    { "GetBestRoute", 0 },
    { "GetBestRoute2", 0 },
    { "GetCurrentThreadCompartmentId", 0 },
    { "GetCurrentThreadCompartmentScope", 0 },
    { "GetDefaultCompartmentId", 0 },
    { "GetDnsSettings", 0 },
    { "GetExtendedTcpTable", 0 },
    { "GetExtendedUdpTable", 0 },
    { "GetFlVirtualInterface", 0 },
    { "GetFlVirtualInterfaceTable", 0 },
    { "GetFriendlyIfIndex", 0 },
    { "GetIcmpStatistics", 0 },
    { "GetIcmpStatisticsEx", 0 },
    { "GetIfEntry", 0 },
    { "GetIfEntry2", 0 },
    { "GetIfEntry2Ex", 0 },
    { "GetIfStackTable", 0 },
    { "GetIfTable", 0 },
    { "GetIfTable2", 0 },
    { "GetIfTable2Ex", 0 },
    { "GetInterfaceActiveTimestampCapabilities", 0 },
    { "GetInterfaceCompartmentId", 0 },
    { "GetInterfaceCurrentTimestampCapabilities", 0 },
    { "GetInterfaceDnsSettings", 0 },
    { "GetInterfaceHardwareTimestampCapabilities", 0 },
    { "GetInterfaceInfo", 0 },
    { "GetInterfaceSupportedTimestampCapabilities", 0 },
    { "GetInvertedIfStackTable", 0 },
    { "GetIpAddrTable", 0 },
    { "GetIpErrorString", 0 },
    { "GetIpForwardEntry2", 0 },
    { "GetIpForwardTable", 0 },
    { "GetIpForwardTable2", 0 },
    { "GetIpInterfaceEntry", 0 },
    { "GetIpInterfaceTable", 0 },
    { "GetIpNetEntry2", 0 },
    { "GetIpNetTable", 0 },
    { "GetIpNetTable2", 0 },
    { "GetIpNetworkConnectionBandwidthEstimates", 0 },
    { "GetIpPathEntry", 0 },
    { "GetIpPathTable", 0 },
    { "GetIpStatistics", 0 },
    { "GetIpStatisticsEx", 0 },
    { "GetJobCompartmentId", 0 },
    { "GetMulticastIpAddressEntry", 0 },
    { "GetMulticastIpAddressTable", 0 },
    { "GetNetworkConnectivityHint", 0 },
    { "GetNetworkConnectivityHintForInterface", 0 },
    { "GetNetworkInformation", 0 },
    { "GetNetworkParams", 0 },
    { "GetNumberOfInterfaces", 0 },
    { "GetOwnerModuleFromPidAndInfo", 0 },
    { "GetOwnerModuleFromTcp6Entry", 0 },
    { "GetOwnerModuleFromTcpEntry", 0 },
    { "GetOwnerModuleFromUdp6Entry", 0 },
    { "GetOwnerModuleFromUdpEntry", 0 },
    { "GetPerAdapterInfo", 0 },
    { "GetPerTcp6ConnectionEStats", 0 },
    { "GetPerTcp6ConnectionStats", 0 },
    { "GetPerTcpConnectionEStats", 0 },
    { "GetPerTcpConnectionStats", 0 },
    { "GetRTTAndHopCount", 0 },
    { "GetSessionCompartmentId", 0 },
    { "GetTcp6Table", 0 },
    { "GetTcp6Table2", 0 },
    { "GetTcpStatistics", 0 },
    { "GetTcpStatisticsEx", 0 },
    { "GetTcpStatisticsEx2", 0 },
    { "GetTcpTable", 0 },
    { "GetTcpTable2", 0 },
    { "GetTeredoPort", 0 },
    { "GetUdp6Table", 0 },
    { "GetUdpStatistics", 0 },
    { "GetUdpStatisticsEx", 0 },
    { "GetUdpStatisticsEx2", 0 },
    { "GetUdpTable", 0 },
    { "GetUniDirectionalAdapterInfo", 0 },
    { "GetUnicastIpAddressEntry", 0 },
    { "GetUnicastIpAddressTable", 0 },
    { "GetWPAOACSupportLevel", 0 },
    { "Icmp6CreateFile", 0 },
    { "Icmp6ParseReplies", 0 },
    { "Icmp6SendEcho2", 0 },
    { "IcmpCloseHandle", 0 },
    { "IcmpCreateFile", 0 },
    { "IcmpParseReplies", 0 },
    { "IcmpSendEcho", 0 },
    { "IcmpSendEcho2", 0 },
    { "IcmpSendEcho2Ex", 0 },
    { "InitializeCompartmentEntry", 0 },
    { "InitializeFlVirtualInterfaceEntry", 0 },
    { "InitializeIpForwardEntry", 0 },
    { "InitializeIpInterfaceEntry", 0 },
    { "InitializeUnicastIpAddressEntry", 0 },
    { "InternalCleanupPersistentStore", 0 },
    { "InternalCreateAnycastIpAddressEntry", 0 },
    { "InternalCreateIpForwardEntry", 0 },
    { "InternalCreateIpForwardEntry2", 0 },
    { "InternalCreateIpNetEntry", 0 },
    { "InternalCreateIpNetEntry2", 0 },
    { "InternalCreateOrRefIpForwardEntry2", 0 },
    { "InternalCreateUnicastIpAddressEntry", 0 },
    { "InternalDeleteAnycastIpAddressEntry", 0 },
    { "InternalDeleteIpForwardEntry", 0 },
    { "InternalDeleteIpForwardEntry2", 0 },
    { "InternalDeleteIpNetEntry", 0 },
    { "InternalDeleteIpNetEntry2", 0 },
    { "InternalDeleteUnicastIpAddressEntry", 0 },
    { "InternalFindInterfaceByAddress", 0 },
    { "InternalGetAnycastIpAddressEntry", 0 },
    { "InternalGetAnycastIpAddressTable", 0 },
    { "InternalGetBoundTcp6EndpointTable", 0 },
    { "InternalGetBoundTcpEndpointTable", 0 },
    { "InternalGetForwardIpTable2", 0 },
    { "InternalGetIPPhysicalInterfaceForDestination", 0 },
    { "InternalGetIfEntry2", 0 },
    { "InternalGetIfTable", 0 },
    { "InternalGetIfTable2", 0 },
    { "InternalGetIpAddrTable", 0 },
    { "InternalGetIpForwardEntry2", 0 },
    { "InternalGetIpForwardTable", 0 },
    { "InternalGetIpInterfaceEntry", 0 },
    { "InternalGetIpInterfaceTable", 0 },
    { "InternalGetIpNetEntry2", 0 },
    { "InternalGetIpNetTable", 0 },
    { "InternalGetIpNetTable2", 0 },
    { "InternalGetMulticastIpAddressEntry", 0 },
    { "InternalGetMulticastIpAddressTable", 0 },
    { "InternalGetRtcSlotInformation", 0 },
    { "InternalGetTcp6Table2", 0 },
    { "InternalGetTcp6TableWithOwnerModule", 0 },
    { "InternalGetTcp6TableWithOwnerPid", 0 },
    { "InternalGetTcpDynamicPortRange", 0 },
    { "InternalGetTcpTable", 0 },
    { "InternalGetTcpTable2", 0 },
    { "InternalGetTcpTableEx", 0 },
    { "InternalGetTcpTableWithOwnerModule", 0 },
    { "InternalGetTcpTableWithOwnerPid", 0 },
    { "InternalGetTunnelPhysicalAdapter", 0 },
    { "InternalGetUdp6Table2", 0 },
    { "InternalGetUdp6TableWithOwnerModule", 0 },
    { "InternalGetUdp6TableWithOwnerPid", 0 },
    { "InternalGetUdpDynamicPortRange", 0 },
    { "InternalGetUdpTable", 0 },
    { "InternalGetUdpTable2", 0 },
    { "InternalGetUdpTableEx", 0 },
    { "InternalGetUdpTableWithOwnerModule", 0 },
    { "InternalGetUdpTableWithOwnerPid", 0 },
    { "InternalGetUnicastIpAddressEntry", 0 },
    { "InternalGetUnicastIpAddressTable", 0 },
    { "InternalIcmpCreateFileEx", 0 },
    { "InternalSetIfEntry", 0 },
    { "InternalSetIpForwardEntry", 0 },
    { "InternalSetIpForwardEntry2", 0 },
    { "InternalSetIpInterfaceEntry", 0 },
    { "InternalSetIpNetEntry", 0 },
    { "InternalSetIpNetEntry2", 0 },
    { "InternalSetIpStats", 0 },
    { "InternalSetTcpDynamicPortRange", 0 },
    { "InternalSetTcpEntry", 0 },
    { "InternalSetTeredoPort", 0 },
    { "InternalSetUdpDynamicPortRange", 0 },
    { "InternalSetUnicastIpAddressEntry", 0 },
    { "IpReleaseAddress", 0 },
    { "IpRenewAddress", 0 },
    { "LookupPersistentTcpPortReservation", 0 },
    { "LookupPersistentUdpPortReservation", 0 },
    { "NTPTimeToNTFileTime", 0 },
    { "NTTimeToNTPTime", 0 },
    { "NhGetGuidFromInterfaceName", 0 },
    { "NhGetInterfaceDescriptionFromGuid", 0 },
    { "NhGetInterfaceNameFromDeviceGuid", 0 },
    { "NhGetInterfaceNameFromGuid", 0 },
    { "NhpAllocateAndGetInterfaceInfoFromStack", 0 },
    { "NotifyAddrChange", 0 },
    { "NotifyCompartmentChange", 0 },
    { "NotifyIfTimestampConfigChange", 0 },
    { "NotifyIpInterfaceChange", 0 },
    { "NotifyNetworkConnectivityHintChange", 0 },
    { "NotifyRouteChange", 0 },
    { "NotifyRouteChange2", 0 },
    { "NotifyStableUnicastIpAddressTable", 0 },
    { "NotifyTeredoPortChange", 0 },
    { "NotifyUnicastIpAddressChange", 0 },
    { "OpenCompartment", 0 },
    { "ParseNetworkString", 0 },
    { "PfAddFiltersToInterface", 0 },
    { "PfAddGlobalFilterToInterface", 0 },
    { "PfBindInterfaceToIPAddress", 0 },
    { "PfBindInterfaceToIndex", 0 },
    { "PfCreateInterface", 0 },
    { "PfDeleteInterface", 0 },
    { "PfDeleteLog", 0 },
    { "PfGetInterfaceStatistics", 0 },
    { "PfMakeLog", 0 },
    { "PfRebindFilters", 0 },
    { "PfRemoveFilterHandles", 0 },
    { "PfRemoveFiltersFromInterface", 0 },
    { "PfRemoveGlobalFilterFromInterface", 0 },
    { "PfSetLogBuffer", 0 },
    { "PfTestPacket", 0 },
    { "PfUnBindInterface", 0 },
    { "RegisterInterfaceTimestampConfigChange", 0 },
    { "ResolveIpNetEntry2", 0 },
    { "ResolveNeighbor", 0 },
    { "RestoreMediaSense", 0 },
    { "SendARP", 0 },
    { "SetAdapterIpAddress", 0 },
    { "SetCurrentThreadCompartmentId", 0 },
    { "SetCurrentThreadCompartmentScope", 0 },
    { "SetDnsSettings", 0 },
    { "SetFlVirtualInterface", 0 },
    { "SetIfEntry", 0 },
    { "SetInterfaceDnsSettings", 0 },
    { "SetIpForwardEntry", 0 },
    { "SetIpForwardEntry2", 0 },
    { "SetIpInterfaceEntry", 0 },
    { "SetIpNetEntry", 0 },
    { "SetIpNetEntry2", 0 },
    { "SetIpStatistics", 0 },
    { "SetIpStatisticsEx", 0 },
    { "SetIpTTL", 0 },
    { "SetJobCompartmentId", 0 },
    { "SetNetworkInformation", 0 },
    { "SetPerTcp6ConnectionEStats", 0 },
    { "SetPerTcp6ConnectionStats", 0 },
    { "SetPerTcpConnectionEStats", 0 },
    { "SetPerTcpConnectionStats", 0 },
    { "SetSessionCompartmentId", 0 },
    { "SetTcpEntry", 0 },
    { "SetUnicastIpAddressEntry", 0 },
    { "UnenableRouter", 0 },
    { "UnregisterInterfaceTimestampConfigChange", 0 },
    { "do_echo_rep", 0 },
    { "do_echo_req", 0 },
    { "if_indextoname", 0 },
    { "if_nametoindex", 0 },
    { "register_icmp", 0 },
};

const int g_IPHLPAPI_ExportCount = (int)(sizeof(g_IPHLPAPI_Exports) / sizeof(g_IPHLPAPI_Exports[0]));
/* ================================================================== */
/* Part 2: the BUFFER CONTRACT of the two adapter enumerators.          */
/*                                                                     */
/* This part models what the two entry points RETURN when the caller   */
/* asks how much room it needs - the first call every caller makes,    */
/* and the one whose error code is easiest to get wrong.               */
/*                                                                     */
/* MEASURED:                                                           */
/*   GetAdaptersInfo(NULL, &size)          -> 111 ERROR_BUFFER_OVERFLOW, size = 5632 */
/*   GetAdaptersInfo(NULL, NULL)           -> 87  ERROR_INVALID_PARAMETER           */
/*   GetAdaptersAddresses(..., NULL size)  -> 87                                    */
/*   GetAdaptersAddresses(9999, ...)       -> 87  (bad family)                      */
/*   GetAdaptersAddresses(NULL buf)        -> 111, size = 25120                     */
/*                                                                     */
/* The exact SIZES are machine state, so they are not modelled - but    */
/* "non-zero" and "a multiple of four" are properties both sides must   */
/* agree on, and those are compared.                                   */
/* ================================================================== */

#define IP_ERROR_INVALID_PARAMETER 87ul
#define IP_ERROR_BUFFER_OVERFLOW   111ul

#define IP_AF_UNSPEC 0
#define IP_AF_INET   2
#define IP_AF_INET6  23

unsigned long
IpGetAdaptersInfo(void* Buffer, unsigned long* Size)
{
    if (Size == 0) {
        /* The size pointer itself is mandatory, and its absence is a PARAMETER error, not an overflow. */
        return IP_ERROR_INVALID_PARAMETER;
    }
    if (Buffer == 0) {
        /* A null buffer with a valid size pointer is the standard size query. */
        *Size = 4;
        return IP_ERROR_BUFFER_OVERFLOW;
    }
    /* A buffer that this model never fills is always "too small", which is the honest answer for a model that has no
     * adapters to enumerate. */
    *Size = 4;
    return IP_ERROR_BUFFER_OVERFLOW;
}

unsigned long
IpGetAdaptersAddresses(unsigned long Family, unsigned long Flags, void* Reserved,
                       void* Buffer, unsigned long* Size)
{
    (void)Flags;
    (void)Reserved;
    if (Family != IP_AF_UNSPEC && Family != IP_AF_INET && Family != IP_AF_INET6) {
        return IP_ERROR_INVALID_PARAMETER;
    }
    if (Size == 0) {
        return IP_ERROR_INVALID_PARAMETER;
    }
    if (Buffer == 0) {
        *Size = 4;
        return IP_ERROR_BUFFER_OVERFLOW;
    }
    *Size = 4;
    return IP_ERROR_BUFFER_OVERFLOW;
}
