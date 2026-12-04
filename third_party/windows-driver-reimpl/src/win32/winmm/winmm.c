/*
 * winmm.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 180, forwarders 0
 */

typedef struct _WINMM_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} WINMM_EXPORT;

const char* const g_WINMM_ModuleName = "winmm.dll";

const WINMM_EXPORT g_WINMM_Exports[] = {
    { "CloseDriver", 0 },
    { "DefDriverProc", 0 },
    { "DriverCallback", 0 },
    { "DrvGetModuleHandle", 0 },
    { "GetDriverModuleHandle", 0 },
    { "OpenDriver", 0 },
    { "PlaySound", 0 },
    { "PlaySoundA", 0 },
    { "PlaySoundW", 0 },
    { "SendDriverMessage", 0 },
    { "WOWAppExit", 0 },
    { "auxGetDevCapsA", 0 },
    { "auxGetDevCapsW", 0 },
    { "auxGetNumDevs", 0 },
    { "auxGetVolume", 0 },
    { "auxOutMessage", 0 },
    { "auxSetVolume", 0 },
    { "joyConfigChanged", 0 },
    { "joyGetDevCapsA", 0 },
    { "joyGetDevCapsW", 0 },
    { "joyGetNumDevs", 0 },
    { "joyGetPos", 0 },
    { "joyGetPosEx", 0 },
    { "joyGetThreshold", 0 },
    { "joyReleaseCapture", 0 },
    { "joySetCapture", 0 },
    { "joySetThreshold", 0 },
    { "mciDriverNotify", 0 },
    { "mciDriverYield", 0 },
    { "mciExecute", 0 },
    { "mciFreeCommandResource", 0 },
    { "mciGetCreatorTask", 0 },
    { "mciGetDeviceIDA", 0 },
    { "mciGetDeviceIDFromElementIDA", 0 },
    { "mciGetDeviceIDFromElementIDW", 0 },
    { "mciGetDeviceIDW", 0 },
    { "mciGetDriverData", 0 },
    { "mciGetErrorStringA", 0 },
    { "mciGetErrorStringW", 0 },
    { "mciGetYieldProc", 0 },
    { "mciLoadCommandResource", 0 },
    { "mciSendCommandA", 0 },
    { "mciSendCommandW", 0 },
    { "mciSendStringA", 0 },
    { "mciSendStringW", 0 },
    { "mciSetDriverData", 0 },
    { "mciSetYieldProc", 0 },
    { "midiConnect", 0 },
    { "midiDisconnect", 0 },
    { "midiInAddBuffer", 0 },
    { "midiInClose", 0 },
    { "midiInGetDevCapsA", 0 },
    { "midiInGetDevCapsW", 0 },
    { "midiInGetErrorTextA", 0 },
    { "midiInGetErrorTextW", 0 },
    { "midiInGetID", 0 },
    { "midiInGetNumDevs", 0 },
    { "midiInMessage", 0 },
    { "midiInOpen", 0 },
    { "midiInPrepareHeader", 0 },
    { "midiInReset", 0 },
    { "midiInStart", 0 },
    { "midiInStop", 0 },
    { "midiInUnprepareHeader", 0 },
    { "midiOutCacheDrumPatches", 0 },
    { "midiOutCachePatches", 0 },
    { "midiOutClose", 0 },
    { "midiOutGetDevCapsA", 0 },
    { "midiOutGetDevCapsW", 0 },
    { "midiOutGetErrorTextA", 0 },
    { "midiOutGetErrorTextW", 0 },
    { "midiOutGetID", 0 },
    { "midiOutGetNumDevs", 0 },
    { "midiOutGetVolume", 0 },
    { "midiOutLongMsg", 0 },
    { "midiOutMessage", 0 },
    { "midiOutOpen", 0 },
    { "midiOutPrepareHeader", 0 },
    { "midiOutReset", 0 },
    { "midiOutSetVolume", 0 },
    { "midiOutShortMsg", 0 },
    { "midiOutUnprepareHeader", 0 },
    { "midiStreamClose", 0 },
    { "midiStreamOpen", 0 },
    { "midiStreamOut", 0 },
    { "midiStreamPause", 0 },
    { "midiStreamPosition", 0 },
    { "midiStreamProperty", 0 },
    { "midiStreamRestart", 0 },
    { "midiStreamStop", 0 },
    { "mixerClose", 0 },
    { "mixerGetControlDetailsA", 0 },
    { "mixerGetControlDetailsW", 0 },
    { "mixerGetDevCapsA", 0 },
    { "mixerGetDevCapsW", 0 },
    { "mixerGetID", 0 },
    { "mixerGetLineControlsA", 0 },
    { "mixerGetLineControlsW", 0 },
    { "mixerGetLineInfoA", 0 },
    { "mixerGetLineInfoW", 0 },
    { "mixerGetNumDevs", 0 },
    { "mixerMessage", 0 },
    { "mixerOpen", 0 },
    { "mixerSetControlDetails", 0 },
    { "mmDrvInstall", 0 },
    { "mmGetCurrentTask", 0 },
    { "mmTaskBlock", 0 },
    { "mmTaskCreate", 0 },
    { "mmTaskSignal", 0 },
    { "mmTaskYield", 0 },
    { "mmioAdvance", 0 },
    { "mmioAscend", 0 },
    { "mmioClose", 0 },
    { "mmioCreateChunk", 0 },
    { "mmioDescend", 0 },
    { "mmioFlush", 0 },
    { "mmioGetInfo", 0 },
    { "mmioInstallIOProcA", 0 },
    { "mmioInstallIOProcW", 0 },
    { "mmioOpenA", 0 },
    { "mmioOpenW", 0 },
    { "mmioRead", 0 },
    { "mmioRenameA", 0 },
    { "mmioRenameW", 0 },
    { "mmioSeek", 0 },
    { "mmioSendMessage", 0 },
    { "mmioSetBuffer", 0 },
    { "mmioSetInfo", 0 },
    { "mmioStringToFOURCCA", 0 },
    { "mmioStringToFOURCCW", 0 },
    { "mmioWrite", 0 },
    { "mmsystemGetVersion", 0 },
    { "sndPlaySoundA", 0 },
    { "sndPlaySoundW", 0 },
    { "timeBeginPeriod", 0 },
    { "timeEndPeriod", 0 },
    { "timeGetDevCaps", 0 },
    { "timeGetSystemTime", 0 },
    { "timeGetTime", 0 },
    { "timeKillEvent", 0 },
    { "timeSetEvent", 0 },
    { "waveInAddBuffer", 0 },
    { "waveInClose", 0 },
    { "waveInGetDevCapsA", 0 },
    { "waveInGetDevCapsW", 0 },
    { "waveInGetErrorTextA", 0 },
    { "waveInGetErrorTextW", 0 },
    { "waveInGetID", 0 },
    { "waveInGetNumDevs", 0 },
    { "waveInGetPosition", 0 },
    { "waveInMessage", 0 },
    { "waveInOpen", 0 },
    { "waveInPrepareHeader", 0 },
    { "waveInReset", 0 },
    { "waveInStart", 0 },
    { "waveInStop", 0 },
    { "waveInUnprepareHeader", 0 },
    { "waveOutBreakLoop", 0 },
    { "waveOutClose", 0 },
    { "waveOutGetDevCapsA", 0 },
    { "waveOutGetDevCapsW", 0 },
    { "waveOutGetErrorTextA", 0 },
    { "waveOutGetErrorTextW", 0 },
    { "waveOutGetID", 0 },
    { "waveOutGetNumDevs", 0 },
    { "waveOutGetPitch", 0 },
    { "waveOutGetPlaybackRate", 0 },
    { "waveOutGetPosition", 0 },
    { "waveOutGetVolume", 0 },
    { "waveOutMessage", 0 },
    { "waveOutOpen", 0 },
    { "waveOutPause", 0 },
    { "waveOutPrepareHeader", 0 },
    { "waveOutReset", 0 },
    { "waveOutRestart", 0 },
    { "waveOutSetPitch", 0 },
    { "waveOutSetPlaybackRate", 0 },
    { "waveOutSetVolume", 0 },
    { "waveOutUnprepareHeader", 0 },
    { "waveOutWrite", 0 },
};

const int g_WINMM_ExportCount = (int)(sizeof(g_WINMM_Exports) / sizeof(g_WINMM_Exports[0]));
/* ================================================================== */
/* Part 2: mmioStringToFOURCCA - a tiny, locale-free converter with    */
/* three rules that are easy to get wrong.                             */
/*                                                                     */
/* MEASURED:                                                           */
/*   "RIFF"  -> 0x46464952   "riff" with MMIO_TOUPPER -> 0x46464952    */
/*   "ABC"   -> 0x20434241   (PADDED WITH SPACES to four characters)   */
/*   "ABCDE" -> 0x44434241   (TRUNCATED to four)                       */
/*   ""      -> 0x20202020   (four spaces, not zero)                   */
/*   NULL    -> 0                                                      */
/*                                                                     */
/* The packing is little-endian: the first character lands in the low  */
/* byte. Getting that backwards produces "FFIR" and looks plausible.   */
/* ================================================================== */

#define WM_MMIO_TOUPPER 0x00000010ul

unsigned long
WmMmioStringToFourCCA(const char* Text, unsigned int Flags)
{
    char four[4];
    int i;
    unsigned long value = 0;

    if (Text == 0) {
        return 0;
    }
    {
        int ended = 0;
        for (i = 0; i < 4; i++) {
            char c;
            /*
             * MEASURED: a short string is padded with SPACES, not with NULs. The `ended` flag matters: without it the
             * loop keeps reading PAST the terminator and picks up whatever literal happens to sit next in memory, which
             * made "AB" turn into "AB A".
             */
            if (!ended && Text[i] == '\0') {
                ended = 1;
            }
            c = ended ? ' ' : Text[i];
            if ((Flags & WM_MMIO_TOUPPER) != 0 && c >= 'a' && c <= 'z') {
                c = (char)(c - 32);
            }
            four[i] = c;
        }
    }
    for (i = 3; i >= 0; i--) {
        value = (value << 8) | (unsigned long)(unsigned char)four[i];
    }
    return value;
}
