/*
 * winscard.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 80, forwarders 0, EAT slots 80, ordinal-only 0
 */

typedef struct _WINSCARD_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} WINSCARD_EXPORT;

const char* const g_WINSCARD_ModuleName = "winscard.dll";
const int g_WINSCARD_NamedCount = 80;
const int g_WINSCARD_SlotCount = 80;

const WINSCARD_EXPORT g_WINSCARD_Exports[] = {
    { "ClassInstall32", 0 },
    { "SCardAccessNewReaderEvent", 0 },
    { "SCardAccessStartedEvent", 0 },
    { "SCardAddReaderToGroupA", 0 },
    { "SCardAddReaderToGroupW", 0 },
    { "SCardAudit", 0 },
    { "SCardBeginTransaction", 0 },
    { "SCardCancel", 0 },
    { "SCardConnectA", 0 },
    { "SCardConnectW", 0 },
    { "SCardControl", 0 },
    { "SCardDisconnect", 0 },
    { "SCardEndTransaction", 0 },
    { "SCardEstablishContext", 0 },
    { "SCardForgetCardTypeA", 0 },
    { "SCardForgetCardTypeW", 0 },
    { "SCardForgetReaderA", 0 },
    { "SCardForgetReaderGroupA", 0 },
    { "SCardForgetReaderGroupW", 0 },
    { "SCardForgetReaderW", 0 },
    { "SCardFreeMemory", 0 },
    { "SCardGetAttrib", 0 },
    { "SCardGetCardTypeProviderNameA", 0 },
    { "SCardGetCardTypeProviderNameW", 0 },
    { "SCardGetDeviceTypeIdA", 0 },
    { "SCardGetDeviceTypeIdW", 0 },
    { "SCardGetProviderIdA", 0 },
    { "SCardGetProviderIdW", 0 },
    { "SCardGetReaderDeviceInstanceIdA", 0 },
    { "SCardGetReaderDeviceInstanceIdW", 0 },
    { "SCardGetReaderIconA", 0 },
    { "SCardGetReaderIconW", 0 },
    { "SCardGetStatusChangeA", 0 },
    { "SCardGetStatusChangeW", 0 },
    { "SCardGetTransmitCount", 0 },
    { "SCardIntroduceCardTypeA", 0 },
    { "SCardIntroduceCardTypeW", 0 },
    { "SCardIntroduceReaderA", 0 },
    { "SCardIntroduceReaderGroupA", 0 },
    { "SCardIntroduceReaderGroupW", 0 },
    { "SCardIntroduceReaderW", 0 },
    { "SCardIsValidContext", 0 },
    { "SCardListCardsA", 0 },
    { "SCardListCardsW", 0 },
    { "SCardListInterfacesA", 0 },
    { "SCardListInterfacesW", 0 },
    { "SCardListReaderGroupsA", 0 },
    { "SCardListReaderGroupsW", 0 },
    { "SCardListReadersA", 0 },
    { "SCardListReadersW", 0 },
    { "SCardListReadersWithDeviceInstanceIdA", 0 },
    { "SCardListReadersWithDeviceInstanceIdW", 0 },
    { "SCardLocateCardsA", 0 },
    { "SCardLocateCardsByATRA", 0 },
    { "SCardLocateCardsByATRW", 0 },
    { "SCardLocateCardsW", 0 },
    { "SCardPciRaw", 0 },
    { "SCardPciT0", 0 },
    { "SCardPciT1", 0 },
    { "SCardReadCacheA", 0 },
    { "SCardReadCacheW", 0 },
    { "SCardReconnect", 0 },
    { "SCardReleaseAllEvents", 0 },
    { "SCardReleaseContext", 0 },
    { "SCardReleaseNewReaderEvent", 0 },
    { "SCardReleaseStartedEvent", 0 },
    { "SCardRemoveReaderFromGroupA", 0 },
    { "SCardRemoveReaderFromGroupW", 0 },
    { "SCardSetAttrib", 0 },
    { "SCardSetCardTypeProviderNameA", 0 },
    { "SCardSetCardTypeProviderNameW", 0 },
    { "SCardState", 0 },
    { "SCardStatusA", 0 },
    { "SCardStatusW", 0 },
    { "SCardTransmit", 0 },
    { "SCardWriteCacheA", 0 },
    { "SCardWriteCacheW", 0 },
    { "g_rgSCardRawPci", 0 },
    { "g_rgSCardT0Pci", 0 },
    { "g_rgSCardT1Pci", 0 },
};

const int g_WINSCARD_ExportCount = 80;
