/*
 * Minimal unmodified-PE GUI probe for the pinned Wine/WoW64 runtime.
 *
 * The probe creates one top-level window, shows it, runs a real message loop,
 * closes itself with a timer, writes a marker file and exits. Expected marker
 * file (in the current directory):
 *   wine-gui-test.marker  ->  "wine wow64 gui test PASS\n"
 *
 * Exit code 0 on success. Built for both x86-64 and i386. No CRT is used.
 * The window remains visible for the configured timer interval so a QEMU
 * screenshot or manual inspection can confirm that the GUI path is real.
 */
#include "wine_wow64_api.h"

#define GUI_MARKER_NAME "wine-gui-test.marker"
#define GUI_MARKER_TEXT "wine wow64 gui test PASS\n"
#define GUI_TIMER_MS 1500u

static void __cdecl write_marker(const char *name, const char *text, DWORD length)
{
    DWORD written = 0;
    HANDLE file = CreateFileA(name, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return;
    WriteFile(file, text, length, &written, NULL);
    CloseHandle(file);
}

static void WINAPI close_window(HWND hwnd, UINT message, UINT_PTR id, DWORD time)
{
    (void)message;
    (void)id;
    (void)time;
    DestroyWindow(hwnd);
    PostQuitMessage(0);
}

void __cdecl wine_gui_entry(void)
{
    static const char title[] = "Wine WoW64 GUI test";
    static const char marker[] = GUI_MARKER_TEXT;
    HINSTANCE instance = GetModuleHandleA(NULL);
    HWND window;
    MSG message;
    BOOL result;

    window = CreateWindowExA(0, "STATIC", title, WS_OVERLAPPEDWINDOW,
                             80, 80, 320, 200, NULL, NULL, instance, NULL);
    if (!window) {
        write_marker("wine-gui-test.failed", "window creation failed\n", 23);
        ExitProcess(2);
    }

    ShowWindow(window, SW_SHOWNORMAL);
    UpdateWindow(window);
    SetTimer(window, 1, GUI_TIMER_MS, close_window);

    while ((result = GetMessageA(&message, NULL, 0, 0)) > 0) {
        TranslateMessage(&message);
        DispatchMessageA(&message);
    }

    if (result != 0) {
        write_marker("wine-gui-test.failed", "message loop failed\n", 20);
        ExitProcess(3);
    }

    write_marker(GUI_MARKER_NAME, marker, (DWORD)(sizeof(marker) - 1));
    ExitProcess(0);
}
