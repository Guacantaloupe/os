/*
 * Minimal Win32 declarations for the pinned Wine/WoW64 probe programs.
 *
 * These probes deliberately avoid the Windows SDK, MinGW headers and the
 * Microsoft C runtime. They only need a handful of stable, documented Win32
 * imports so that the same sources can be built for x86 and x86-64 with
 * clang + lld-link + llvm-dlltool.
 */
#ifndef WINE_WOW64_API_H
#define WINE_WOW64_API_H

#include <stddef.h>
#include <stdint.h>

#define WINAPI __stdcall
#define WINAPIV __cdecl

typedef void *HANDLE;
typedef void *HWND;
typedef void *HINSTANCE;
typedef unsigned int DWORD;
typedef unsigned int UINT;
typedef int BOOL;
typedef uintptr_t WPARAM;
typedef intptr_t LPARAM;
typedef intptr_t LRESULT;
typedef const char *LPCSTR;
typedef char *LPSTR;
typedef DWORD *LPDWORD;
typedef void *LPVOID;
typedef uintptr_t UINT_PTR;

#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define STD_OUTPUT_HANDLE ((DWORD)-11)
#define STD_ERROR_HANDLE ((DWORD)-12)
#define GENERIC_WRITE 0x40000000u
#define CREATE_ALWAYS 2u
#define FILE_ATTRIBUTE_NORMAL 0x80u
#define WS_OVERLAPPEDWINDOW 0x00CF0000u
#define SW_SHOWNORMAL 1
#define WM_TIMER 0x0113u
#define TRUE 1u
#define FALSE 0u

typedef void (WINAPI *TIMERPROC)(HWND, UINT, UINT_PTR, DWORD);

/* Layout-compatible with the Windows x86 and x86-64 MSG structure. */
typedef struct {
    HWND hwnd;
    UINT message;
    WPARAM wParam;
    LPARAM lParam;
    DWORD time;
    int x;
    int y;
} MSG;

/* kernel32.dll */
__declspec(dllimport) HANDLE WINAPI GetStdHandle(DWORD nStdHandle);
__declspec(dllimport) BOOL WINAPI WriteFile(HANDLE hFile,
                                            const void *lpBuffer,
                                            DWORD nNumberOfBytesToWrite,
                                            LPDWORD lpNumberOfBytesWritten,
                                            LPVOID lpOverlapped);
__declspec(dllimport) __attribute__((noreturn)) void WINAPI
ExitProcess(UINT uExitCode);
__declspec(dllimport) HANDLE WINAPI CreateFileA(LPCSTR lpFileName,
                                                DWORD dwDesiredAccess,
                                                DWORD dwShareMode,
                                                LPVOID lpSecurityAttributes,
                                                DWORD dwCreationDisposition,
                                                DWORD dwFlagsAndAttributes,
                                                HANDLE hTemplateFile);
__declspec(dllimport) BOOL WINAPI CloseHandle(HANDLE hObject);
__declspec(dllimport) HINSTANCE WINAPI GetModuleHandleA(LPCSTR lpModuleName);

/* user32.dll */
__declspec(dllimport) HWND WINAPI CreateWindowExA(
    DWORD dwExStyle, LPCSTR lpClassName, LPCSTR lpWindowName, DWORD dwStyle,
    int X, int Y, int nWidth, int nHeight, HWND hWndParent, HANDLE hMenu,
    HINSTANCE hInstance, LPVOID lpParam);
__declspec(dllimport) BOOL WINAPI ShowWindow(HWND hWnd, int nCmdShow);
__declspec(dllimport) BOOL WINAPI UpdateWindow(HWND hWnd);
__declspec(dllimport) BOOL WINAPI GetMessageA(MSG *lpMsg, HWND hWnd,
                                              UINT wMsgFilterMin,
                                              UINT wMsgFilterMax);
__declspec(dllimport) BOOL WINAPI TranslateMessage(const MSG *lpMsg);
__declspec(dllimport) LRESULT WINAPI DispatchMessageA(const MSG *lpMsg);
__declspec(dllimport) UINT_PTR WINAPI SetTimer(HWND hWnd, UINT_PTR nIDEvent,
                                               UINT uElapse, TIMERPROC lpTimerFunc);
__declspec(dllimport) BOOL WINAPI DestroyWindow(HWND hWnd);
__declspec(dllimport) void WINAPI PostQuitMessage(int nExitCode);

#endif
