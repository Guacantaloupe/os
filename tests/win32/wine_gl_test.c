/*
 * Minimal WGL/OpenGL probe for the pinned Wine/WoW64 runtime.
 *
 * The probe creates one real top-level window, selects a pixel format on its
 * device context, creates a WGL context, queries GL_VENDOR/GL_RENDERER/
 * GL_VERSION and writes the result to wine-gl-test.marker. It first tries the
 * core-profile 4.3 context that Blender needs (through
 * wglCreateContextAttribsARB) and falls back to a legacy context otherwise.
 *
 * Marker (in the current directory):
 *   wine-gl-test.marker
 *     wine opengl test PASS
 *     CONTEXT=<core43|legacy>
 *     GL_VENDOR=<...>
 *     GL_RENDERER=<...>
 *     GL_VERSION=<...>
 *
 * Exit code 0 when a WGL context became current and glGetString returned.
 * This proves the Wine OpenGL path; it does not by itself prove that the
 * reported GL version satisfies Blender's GL 4.3 requirement.
 */
#include "wine_wow64_api.h"

typedef void *HDC;
typedef void *HGLRC;
typedef uint16_t WORD;
typedef uint32_t *PROC;
typedef unsigned char GLubyte;

#define PFD_DOUBLEBUFFER 0x00000001u
#define PFD_DRAW_TO_WINDOW 0x00000004u
#define PFD_SUPPORT_OPENGL 0x00000020u
#define PFD_TYPE_RGBA 0u

#define GL_VENDOR 0x1F00u
#define GL_RENDERER 0x1F01u
#define GL_VERSION 0x1F02u

#define WGL_CONTEXT_MAJOR_VERSION_ARB 0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB 0x2092
#define WGL_CONTEXT_PROFILE_MASK_ARB 0x9126
#define WGL_CONTEXT_CORE_PROFILE_BIT_ARB 0x00000001

typedef struct {
    WORD nSize;
    WORD nVersion;
    DWORD dwFlags;
    unsigned char iPixelType;
    unsigned char cColorBits;
    unsigned char cRedBits;
    unsigned char cRedShift;
    unsigned char cGreenBits;
    unsigned char cGreenShift;
    unsigned char cBlueBits;
    unsigned char cBlueShift;
    unsigned char cAlphaBits;
    unsigned char cAlphaShift;
    unsigned char cAccumBits;
    unsigned char cAccumRedBits;
    unsigned char cAccumGreenBits;
    unsigned char cAccumBlueBits;
    unsigned char cAccumAlphaBits;
    unsigned char cDepthBits;
    unsigned char cStencilBits;
    unsigned char cAuxBuffers;
    unsigned char iLayerType;
    unsigned char bReserved;
    DWORD dwLayerMask;
    DWORD dwVisibleMask;
    DWORD dwDamageMask;
} PIXELFORMATDESCRIPTOR;

typedef HGLRC (WINAPI *PFNWGLCREATECONTEXTATTRIBSARBPROC)(
    HDC hdc, HGLRC hShareContext, const int *attribList);

/* user32.dll */
__declspec(dllimport) HDC WINAPI GetDC(HWND hWnd);
__declspec(dllimport) int WINAPI ReleaseDC(HWND hWnd, HDC hDC);

/* gdi32.dll */
__declspec(dllimport) int WINAPI ChoosePixelFormat(HDC hdc,
                                                   const PIXELFORMATDESCRIPTOR *ppfd);
__declspec(dllimport) BOOL WINAPI SetPixelFormat(HDC hdc, int format,
                                                  const PIXELFORMATDESCRIPTOR *ppfd);

/* opengl32.dll */
__declspec(dllimport) HGLRC WINAPI wglCreateContext(HDC hdc);
__declspec(dllimport) BOOL WINAPI wglMakeCurrent(HDC hdc, HGLRC hglrc);
__declspec(dllimport) BOOL WINAPI wglDeleteContext(HGLRC hglrc);
__declspec(dllimport) PROC WINAPI wglGetProcAddress(LPCSTR name);
__declspec(dllimport) const GLubyte *WINAPI glGetString(unsigned int name);

static char *append_text(char *out, const char *text)
{
    while (*text) *out++ = *text++;
    return out;
}

static char *append_gl_string(char *out, const char *label,
                              const GLubyte *value)
{
    out = append_text(out, label);
    if (value)
        out = append_text(out, (const char *)value);
    else
        out = append_text(out, "(null)");
    *out++ = '\n';
    return out;
}

static void __cdecl write_marker(const char *name, const char *text, DWORD length)
{
    DWORD written = 0;
    HANDLE file = CreateFileA(name, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return;
    WriteFile(file, text, length, &written, NULL);
    CloseHandle(file);
}

static void __cdecl fail(const char *stage)
{
    char text[160];
    char *p = text;
    const char *suffix = "\n";
    p = append_text(p, "wine opengl test FAILED at ");
    p = append_text(p, stage);
    p = append_text(p, suffix);
    write_marker("wine-gl-test.failed", text, (DWORD)(p - text));
    ExitProcess(2);
}

void __cdecl wine_gl_entry(void)
{
    static const char title[] = "Wine OpenGL test";
    HINSTANCE instance = GetModuleHandleA(NULL);
    PIXELFORMATDESCRIPTOR pfd;
    HWND window;
    HDC dc;
    HGLRC legacy = NULL;
    HGLRC core = NULL;
    PFNWGLCREATECONTEXTATTRIBSARBPROC create_attribs;
    const GLubyte *vendor;
    const GLubyte *renderer;
    const GLubyte *version;
    const char *context_kind = "legacy";
    char text[2048];
    char *p;
    int index = 0;
    int i;

    for (i = 0; i < (int)sizeof(pfd); i++)
        ((unsigned char *)&pfd)[i] = 0;
    pfd.nSize = (WORD)sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;

    window = CreateWindowExA(0, "STATIC", title, WS_OVERLAPPEDWINDOW,
                             40, 40, 128, 128, NULL, NULL, instance, NULL);
    if (!window) fail("window");
    ShowWindow(window, SW_SHOWNORMAL);
    UpdateWindow(window);

    dc = GetDC(window);
    if (!dc) fail("getdc");

    index = ChoosePixelFormat(dc, &pfd);
    if (!index) fail("choose_pixel_format");
    if (!SetPixelFormat(dc, index, &pfd)) fail("set_pixel_format");

    legacy = wglCreateContext(dc);
    if (!legacy) fail("wgl_create_context_legacy");
    if (!wglMakeCurrent(dc, legacy)) fail("wgl_make_current_legacy");

    create_attribs = (PFNWGLCREATECONTEXTATTRIBSARBPROC)
        (uintptr_t)wglGetProcAddress("wglCreateContextAttribsARB");
    if (create_attribs) {
        static const int attribs[] = {
            WGL_CONTEXT_MAJOR_VERSION_ARB, 4,
            WGL_CONTEXT_MINOR_VERSION_ARB, 3,
            WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
            0
        };
        core = create_attribs(dc, NULL, attribs);
        if (core && wglMakeCurrent(dc, core)) {
            wglDeleteContext(legacy);
            legacy = NULL;
            context_kind = "core43";
        } else if (core) {
            wglDeleteContext(core);
        }
    }

    vendor = glGetString(GL_VENDOR);
    renderer = glGetString(GL_RENDERER);
    version = glGetString(GL_VERSION);
    if (!version) {
        wglMakeCurrent(NULL, NULL);
        fail("gl_get_string");
    }

    p = text;
    p = append_text(p, "wine opengl test PASS\nCONTEXT=");
    p = append_text(p, context_kind);
    *p++ = '\n';
    p = append_gl_string(p, "GL_VENDOR=", vendor);
    p = append_gl_string(p, "GL_RENDERER=", renderer);
    p = append_gl_string(p, "GL_VERSION=", version);
    write_marker("wine-gl-test.marker", text, (DWORD)(p - text));

    wglMakeCurrent(NULL, NULL);
    if (core) wglDeleteContext(core);
    if (legacy) wglDeleteContext(legacy);
    ReleaseDC(window, dc);
    DestroyWindow(window);
    ExitProcess(0);
}
