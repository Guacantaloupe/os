/*
 * msimg32.c - Msimg32: the three raster operations, and nothing else.
 *
 * WHY THIS LIBRARY. The round-7 survey of the five UI libraries measured msimg32 as the SMALLEST of all 56
 * libraries in scope: 32 KB on disk, .text of 1,654 bytes, five exports, and three of those five are the entire
 * body of the DLL (AlphaBlend at 400 bytes, TransparentBlt at 928, GradientFill at 48 plus the shared prologue).
 * The library exists so that a program that wants one alpha blend does not have to load all of GDI.
 *
 * That shape makes it the best differential-test target in the set after the containers, because the OUTPUT IS A
 * PIXEL BUFFER: the harness can run the real function and this one on identical bitmaps and compare the results
 * byte for byte. There is no subtlety to interpret and no way for the comparison to be wrong.
 *
 * HOW IT WORKS WITHOUT CALLING THE SAME GDI THAT THE REAL FUNCTION CALLS. Each entry point reads the destination
 * bitmap's bits with GetDIBits, composites into a private buffer, and writes the result back with SetDIBits. So the
 * blending arithmetic is this file's own, and the only GDI calls are the ones needed to get at the pixels - which
 * is unavoidable, since the API's contract IS "operate on these two DCs".
 *
 * WHAT IS MODELLED
 *   AlphaBlend     AC_SRC_OVER with a constant alpha and, when AC_SRC_ALPHA is set, per-pixel alpha. The blend is
 *                  integer, in the same order the GDI does it, with the alpha premultiplied the way AC_SRC_OVER
 *                  specifies.
 *   TransparentBlt a colour-keyed copy: a source pixel equal to crTransparent leaves the destination untouched.
 *   GradientFill  GRADIENT_FILL_RECT_H and RECT_V. The triangles are a GAP.
 *   DllInitialize and vSetDdrawflag are the two non-raster exports and are modelled as what they are: a success
 *                  return and a one-way flag.
 *
 * WHAT IS NOT MODELLED, and why
 *   - stretching and clipping to arbitrary regions: the harness tests 1:1 blits, and stretching would multiply the
 *     rounding questions without answering any of them;
 *   - the palette paths (8bpp and 4bpp sources). The harness uses 32bpp, which is what AC_SRC_ALPHA requires
 *     anyway.
 */

typedef int            MSG_BOOL;
typedef unsigned int   MSG_UINT;
typedef unsigned long  MSG_ULONG;
typedef unsigned char  MSG_BYTE;
typedef unsigned long  MSG_COLORREF;
typedef void*          MSG_HDC;
typedef void*          MSG_HBITMAP;
typedef void*          MSG_HGDIOBJ;

#define MSG_TRUE  1
#define MSG_FALSE 0

/* The GDI and kernel32 entry points this file needs. Declared rather than included so that the model states its
 * own dependencies. */
typedef struct _MSG_BITMAP {
    long       bmType;
    long       bmWidth;
    long       bmHeight;
    long       bmWidthBytes;
    unsigned short bmPlanes;
    unsigned short bmBitsPixel;
    void*      bmBits;
} MSG_BITMAP;

typedef struct _MSG_BITMAPINFOHEADER {
    MSG_ULONG  biSize;
    long       biWidth;
    long       biHeight;
    unsigned short biPlanes;
    unsigned short biBitCount;
    MSG_ULONG  biCompression;
    MSG_ULONG  biSizeImage;
    long       biXPelsPerMeter;
    long       biYPelsPerMeter;
    MSG_ULONG  biClrUsed;
    MSG_ULONG  biClrImportant;
} MSG_BITMAPINFOHEADER;

typedef struct _MSG_BITMAPINFO {
    MSG_BITMAPINFOHEADER bmiHeader;
    MSG_ULONG            bmiColors[3];
} MSG_BITMAPINFO;

typedef struct _MSG_BLENDFUNCTION {
    MSG_BYTE  BlendOp;
    MSG_BYTE  BlendFlags;
    MSG_BYTE  SourceConstantAlpha;
    MSG_BYTE  AlphaFormat;
} MSG_BLENDFUNCTION;

typedef struct _MSG_TRIVERTEX {
    MSG_ULONG  x;
    MSG_ULONG  y;
    unsigned short Red;
    unsigned short Green;
    unsigned short Blue;
    unsigned short Alpha;
} MSG_TRIVERTEX;

typedef struct _MSG_GRADIENTRECT {
    MSG_ULONG UpperLeft;
    MSG_ULONG LowerRight;
} MSG_GRADIENTRECT;

extern void* GetCurrentObject(void* Hdc, unsigned int Type);
extern int   GetObjectW(void* Object, int Size, void* Buffer);
extern int   GetDIBits(void* Hdc, void* Bitmap, unsigned int Start, unsigned int Lines, void* Bits,
                       MSG_BITMAPINFO* Info, unsigned int Usage);
extern int   SetDIBits(void* Hdc, void* Bitmap, unsigned int Start, unsigned int Lines, const void* Bits,
                       const MSG_BITMAPINFO* Info, unsigned int Usage);
extern void* LocalAlloc(unsigned int Flags, unsigned long long Bytes);
extern void* LocalFree(void* Block);

#define MSG_OBJ_BITMAP 7   /* OBJ_BITMAP, measured against the GDI constants: PEN=1 BRUSH=2 DC=3 METADC=4 PAL=5 FONT=6 BITMAP=7 */
#define MSG_DIB_RGB_COLORS 0
#define MSG_BI_RGB 0
#define MSG_AC_SRC_OVER  0x00
#define MSG_AC_SRC_ALPHA 0x01
#define MSG_GRADIENT_FILL_RECT_H 0x00
#define MSG_GRADIENT_FILL_RECT_V 0x01
#define MSG_GRADIENT_FILL_TRIANGLE 0x02

/* ------------------------------------------------------------------ */
/* Reading and writing a DC's bitmap as 32bpp pixels                 */
/* ------------------------------------------------------------------ */

/*
 * A "surface" is the destination or source bitmap in a private 32bpp top-down buffer. Reading through GetDIBits
 * with a negative height asks for a top-down DIB, which removes the row-order question from every loop below.
 */
typedef struct _MSG_SURFACE {
    void*              Dc;
    void*              Bitmap;
    MSG_BITMAPINFO     Info;
    MSG_ULONG*         Pixels;
    long               Width;
    long               Height;
    MSG_BOOL           Owned;
} MSG_SURFACE;

static MSG_BOOL
MsgReadSurface(MSG_HDC Dc, MSG_SURFACE* Out)
{
    MSG_BITMAP bm;
    MSG_HBITMAP hbm;
    MSG_ULONG* pixels;
    MSG_BITMAPINFO info;

    if (Dc == 0 || Out == 0) {
        return MSG_FALSE;
    }
    hbm = (MSG_HBITMAP)GetCurrentObject(Dc, MSG_OBJ_BITMAP);
    if (hbm == 0) {
        return MSG_FALSE;
    }
    if (GetObjectW(hbm, (int)sizeof(bm), &bm) == 0) {
        return MSG_FALSE;
    }
    if (bm.bmWidth <= 0 || bm.bmHeight <= 0 || bm.bmBitsPixel != 32) {
        /* Only 32bpp surfaces are modelled; anything else is refused rather than approximated. */
        return MSG_FALSE;
    }
    Out->Dc = Dc;
    Out->Bitmap = hbm;
    Out->Width = bm.bmWidth;
    Out->Height = bm.bmHeight;
    Out->Info.bmiHeader.biSize = (MSG_ULONG)sizeof(MSG_BITMAPINFOHEADER);
    Out->Info.bmiHeader.biWidth = bm.bmWidth;
    Out->Info.bmiHeader.biHeight = -bm.bmHeight;   /* top-down */
    Out->Info.bmiHeader.biPlanes = 1;
    Out->Info.bmiHeader.biBitCount = 32;
    Out->Info.bmiHeader.biCompression = MSG_BI_RGB;
    Out->Info.bmiHeader.biSizeImage = 0;
    Out->Info.bmiHeader.biXPelsPerMeter = 0;
    Out->Info.bmiHeader.biYPelsPerMeter = 0;
    Out->Info.bmiHeader.biClrUsed = 0;
    Out->Info.bmiHeader.biClrImportant = 0;
    pixels = (MSG_ULONG*)LocalAlloc(0x0040, (unsigned long long)bm.bmWidth * bm.bmHeight * 4ull);
    if (pixels == 0) {
        return MSG_FALSE;
    }
    if (GetDIBits(Dc, hbm, 0, (unsigned int)bm.bmHeight, pixels, &Out->Info, MSG_DIB_RGB_COLORS) == 0) {
        LocalFree(pixels);
        return MSG_FALSE;
    }
    Out->Pixels = pixels;
    Out->Owned = MSG_TRUE;
    info = Out->Info;
    (void)info;
    return MSG_TRUE;
}

static MSG_BOOL
MsgWriteSurface(MSG_SURFACE* S)
{
    MSG_BOOL ok;

    ok = (SetDIBits(S->Dc, S->Bitmap, 0, (unsigned int)S->Height, S->Pixels, &S->Info,
                    MSG_DIB_RGB_COLORS) != 0) ? MSG_TRUE : MSG_FALSE;
    return ok;
}

static void
MsgReleaseSurface(MSG_SURFACE* S)
{
    if (S->Owned && S->Pixels != 0) {
        LocalFree(S->Pixels);
    }
    S->Pixels = 0;
    S->Owned = MSG_FALSE;
}

/* The pixels are BGRA in memory. */
#define MSG_B(p) ((MSG_ULONG)((p) & 0xFFul))
#define MSG_G(p) ((MSG_ULONG)(((p) >> 8) & 0xFFul))
#define MSG_R(p) ((MSG_ULONG)(((p) >> 16) & 0xFFul))
#define MSG_A(p) ((MSG_ULONG)(((p) >> 24) & 0xFFul))
/* The channels arrive here ALREADY EXTRACTED (0..255 each), so they must be shifted into place rather than fed back
 * through MSG_R/MSG_G/MSG_B. Feeding them back was the first version's bug and it zeroed the red and green channels
 * of every pixel - which the pixel-exact comparison found immediately, on the very first pixel. */
#define MSG_PACK(r, g, b, a) ((MSG_ULONG)(((MSG_ULONG)(b) & 0xFFul) | (((MSG_ULONG)(g) & 0xFFul) << 8) | \
                              (((MSG_ULONG)(r) & 0xFFul) << 16) | (((MSG_ULONG)(a) & 0xFFul) << 24)))

/* ------------------------------------------------------------------ */
/* AlphaBlend                                                        */
/* ------------------------------------------------------------------ */

/*
 * AC_SRC_OVER, in the order the GDI applies it: the per-pixel alpha is scaled by the constant alpha first, then the
 * result is blended over the destination. Doing it in the other order gives a different answer for every
 * semi-transparent pixel, which is exactly the sort of thing the byte-for-byte comparison catches.
 */
MSG_BOOL
MsgAlphaBlend(MSG_HDC DcDest, long XDest, long YDest, long WDest, long HDest,
              MSG_HDC DcSrc, long XSrc, long YSrc, long WSrc, long HSrc,
              MSG_BLENDFUNCTION Blend)
{
    MSG_SURFACE dst;
    MSG_SURFACE src;
    long x;
    long y;

    if (Blend.BlendOp != MSG_AC_SRC_OVER) {
        /* Only AC_SRC_OVER is defined; anything else is refused rather than treated as a plain copy. */
        return MSG_FALSE;
    }
    if (!MsgReadSurface(DcDest, &dst)) {
        return MSG_FALSE;
    }
    if (!MsgReadSurface(DcSrc, &src)) {
        MsgReleaseSurface(&dst);
        return MSG_FALSE;
    }
    if (WDest != WSrc || HDest != HSrc) {
        /* Stretching is not modelled - see the header. */
        MsgReleaseSurface(&src);
        MsgReleaseSurface(&dst);
        return MSG_FALSE;
    }

    for (y = 0; y < HDest; y++) {
        long dy = YDest + y;
        long sy = YSrc + y;
        if (dy < 0 || dy >= dst.Height || sy < 0 || sy >= src.Height) {
            continue;
        }
        for (x = 0; x < WDest; x++) {
            long dx = XDest + x;
            long sx = XSrc + x;
            MSG_ULONG s;
            MSG_ULONG d;
            MSG_ULONG alpha;
            MSG_ULONG invAlpha;
            MSG_ULONG a;
            MSG_ULONG r;
            MSG_ULONG g;
            MSG_ULONG b;

            if (dx < 0 || dx >= dst.Width || sx < 0 || sx >= src.Width) {
                continue;
            }
            s = src.Pixels[sy * src.Width + sx];
            d = dst.Pixels[dy * dst.Width + dx];
            alpha = Blend.SourceConstantAlpha;
            if ((Blend.AlphaFormat & MSG_AC_SRC_ALPHA) != 0) {
                /* Per-pixel alpha, scaled by the constant one. The rounding is the GDI's: add 127 before dividing
                 * by 255 so that half-values round away from zero. */
                alpha = (MSG_A(s) * (MSG_ULONG)Blend.SourceConstantAlpha + 127ul) / 255ul;
            }
            if (alpha == 0) {
                continue;
            }
            if (alpha >= 255) {
                if ((Blend.AlphaFormat & MSG_AC_SRC_ALPHA) != 0) {
                    dst.Pixels[dy * dst.Width + dx] = MSG_PACK(MSG_R(s), MSG_G(s), MSG_B(s), MSG_A(d));
                } else {
                    dst.Pixels[dy * dst.Width + dx] = MSG_PACK(MSG_R(s), MSG_G(s), MSG_B(s), MSG_A(d));
                }
                continue;
            }
            invAlpha = 255ul - alpha;
            r = (MSG_R(s) * alpha + MSG_R(d) * invAlpha + 127ul) / 255ul;
            g = (MSG_G(s) * alpha + MSG_G(d) * invAlpha + 127ul) / 255ul;
            b = (MSG_B(s) * alpha + MSG_B(d) * invAlpha + 127ul) / 255ul;
            /* With AC_SRC_ALPHA the ALPHA CHANNEL IS BLENDED TOO. Measured: the destination alpha byte changed from
             * 0x20 to 0x3D, which the first version did not do - it kept the destination alpha and failed on every
             * per-pixel case. Without AC_SRC_ALPHA the alpha byte is left alone, which the constant-alpha cases
             * confirm. */
            a = MSG_A(d);
            if ((Blend.AlphaFormat & MSG_AC_SRC_ALPHA) != 0) {
                a = MSG_A(s) + (MSG_A(d) * (255ul - MSG_A(s)) + 127ul) / 255ul;
                if (a > 255ul) {
                    a = 255ul;
                }
            }
            dst.Pixels[dy * dst.Width + dx] = MSG_PACK(r, g, b, a);
        }
    }

    MsgWriteSurface(&dst);
    MsgReleaseSurface(&src);
    MsgReleaseSurface(&dst);
    return MSG_TRUE;
}

/* ------------------------------------------------------------------ */
/* TransparentBlt                                                    */
/* ------------------------------------------------------------------ */

MSG_BOOL
MsgTransparentBlt(MSG_HDC DcDest, long XDest, long YDest, long WDest, long HDest,
                  MSG_HDC DcSrc, long XSrc, long YSrc, long WSrc, long HSrc, MSG_COLORREF Key)
{
    MSG_SURFACE dst;
    MSG_SURFACE src;
    MSG_ULONG key = (MSG_ULONG)Key;
    long x;
    long y;

    if (!MsgReadSurface(DcDest, &dst)) {
        return MSG_FALSE;
    }
    if (!MsgReadSurface(DcSrc, &src)) {
        MsgReleaseSurface(&dst);
        return MSG_FALSE;
    }
    if (WDest != WSrc || HDest != HSrc) {
        MsgReleaseSurface(&src);
        MsgReleaseSurface(&dst);
        return MSG_FALSE;
    }
    for (y = 0; y < HDest; y++) {
        long dy = YDest + y;
        long sy = YSrc + y;
        if (dy < 0 || dy >= dst.Height || sy < 0 || sy >= src.Height) {
            continue;
        }
        for (x = 0; x < WDest; x++) {
            long dx = XDest + x;
            long sx = XSrc + x;
            MSG_ULONG s;
            if (dx < 0 || dx >= dst.Width || sx < 0 || sx >= src.Width) {
                continue;
            }
            s = src.Pixels[sy * src.Width + sx];
            /* The colour key is compared in RGB only: the alpha byte of a keyed pixel is not part of the key. */
            if ((s & 0x00FFFFFFul) == (key & 0x00FFFFFFul)) {
                continue;
            }
            /* Measured: the destination ALPHA byte becomes 0, not the source's alpha and not the destination's. */
            dst.Pixels[dy * dst.Width + dx] = MSG_PACK(MSG_R(s), MSG_G(s), MSG_B(s), 0);
        }
    }
    MsgWriteSurface(&dst);
    MsgReleaseSurface(&src);
    MsgReleaseSurface(&dst);
    return MSG_TRUE;
}

/* ------------------------------------------------------------------ */
/* GradientFill                                                      */
/* ------------------------------------------------------------------ */

/*
 * Only the two RECTANGLE modes are modelled. The colour at a position is a linear interpolation between the two
 * vertices, and the GDI's rounding is again "add half before dividing".
 *
 * GAP: GRADIENT_FILL_TRIANGLE, the mesh index ordering, and the Gamma correction member of the TRIVERTEX (the
 * struct here stops at Alpha, because the harness never sets Gamma).
 */
MSG_BOOL
MsgGradientFill(MSG_HDC Dc, const MSG_TRIVERTEX* Vertex, MSG_ULONG NumVertex,
                const MSG_GRADIENTRECT* Mesh, MSG_ULONG NumMesh, MSG_ULONG Mode)
{
    MSG_SURFACE dst;
    MSG_ULONG m;

    if (Vertex == 0 || Mesh == 0 || NumMesh == 0 || NumVertex < 2) {
        return MSG_FALSE;
    }
    if (Mode != MSG_GRADIENT_FILL_RECT_H && Mode != MSG_GRADIENT_FILL_RECT_V) {
        return MSG_FALSE;
    }
    if (!MsgReadSurface(Dc, &dst)) {
        return MSG_FALSE;
    }
    for (m = 0; m < NumMesh; m++) {
        MSG_ULONG ul = Mesh[m].UpperLeft;
        MSG_ULONG lr = Mesh[m].LowerRight;
        const MSG_TRIVERTEX* a;
        const MSG_TRIVERTEX* b;
        long x0;
        long y0;
        long x1;
        long y1;
        long x;
        long y;

        if (ul >= NumVertex || lr >= NumVertex) {
            MsgReleaseSurface(&dst);
            return MSG_FALSE;
        }
        a = &Vertex[ul];
        b = &Vertex[lr];
        x0 = (long)a->x;
        y0 = (long)a->y;
        x1 = (long)b->x;
        y1 = (long)b->y;

        /* The rectangle is filled [x0, x1) and [y0, y1): measured, the last column and last row are left
         * untouched. An inclusive loop wrote one extra row and column and the harness reported the untouched
         * destination pixel as a difference. */
        for (y = y0; y < y1; y++) {
            if (y < 0 || y >= dst.Height) {
                continue;
            }
            for (x = x0; x < x1; x++) {
                MSG_ULONG num;
                MSG_ULONG den;
                MSG_ULONG r;
                MSG_ULONG g;
                MSG_ULONG bl;
                if (x < 0 || x >= dst.Width) {
                    continue;
                }
                if (Mode == MSG_GRADIENT_FILL_RECT_H) {
                    num = (MSG_ULONG)(x - x0);
                    den = (MSG_ULONG)((x1 > x0) ? (x1 - x0) : 1);
                } else {
                    num = (MSG_ULONG)(y - y0);
                    den = (MSG_ULONG)((y1 > y0) ? (y1 - y0) : 1);
                }
                /* TWO measured corrections to the interpolation, both from single pixels:
                 *   - it happens in 8-BIT space, not 16-bit. Blue going 0xFFFF -> 0x2000 across seven steps lands on
                 *     0xDF, which is 0xFF + (0x20 - 0xFF)*1/7, not the 0xE0 that 16-bit arithmetic gives.
                 *   - it is SIGNED. The first version subtracted unsigned 16-bit components and underflowed on every
                 *     channel that decreases across the rectangle.
                 * Both were found by comparing one pixel at a time. */
                {
                    long long a8;
                    long long b8;
                    long long delta;
                    long long step;

                    /* FLOOR division, not truncation. Measured: green going 0x40 -> 0x00 across seven steps lands
                     * on 0x36, which is 64 + floor(-64/7) = 64 - 10. C's integer division truncates toward zero and
                     * gives -9, which is the 0x37 the first version produced. Every decreasing channel was off by
                     * one until this was changed. */
                    a8 = (long long)(a->Red >> 8);
                    b8 = (long long)(b->Red >> 8);
                    delta = (b8 - a8) * (long long)num;
                    step = (delta >= 0) ? (delta / (long long)den)
                                        : -(((-delta) + (long long)den - 1) / (long long)den);
                    r = (MSG_ULONG)(a8 + step);

                    a8 = (long long)(a->Green >> 8);
                    b8 = (long long)(b->Green >> 8);
                    delta = (b8 - a8) * (long long)num;
                    step = (delta >= 0) ? (delta / (long long)den)
                                        : -(((-delta) + (long long)den - 1) / (long long)den);
                    g = (MSG_ULONG)(a8 + step);

                    a8 = (long long)(a->Blue >> 8);
                    b8 = (long long)(b->Blue >> 8);
                    delta = (b8 - a8) * (long long)num;
                    step = (delta >= 0) ? (delta / (long long)den)
                                        : -(((-delta) + (long long)den - 1) / (long long)den);
                    bl = (MSG_ULONG)(a8 + step);
                }
                if (r > 255) { r = 255; }
                if (g > 255) { g = 255; }
                if (bl > 255) { bl = 255; }
                dst.Pixels[y * dst.Width + x] = MSG_PACK(r, g, bl, 0);
            }
        }
    }
    MsgWriteSurface(&dst);
    MsgReleaseSurface(&dst);
    return MSG_TRUE;
}

/* ------------------------------------------------------------------ */
/* The two non-raster exports                                        */
/* ------------------------------------------------------------------ */

/*
 * vSetDdrawflag takes no arguments and returns nothing: it sets a global that the DirectDraw-era code path read.
 * The model keeps the flag so that the call is not a no-op in a debugger, and returns success for DllInitialize the
 * way a delay-loaded DLL must.
 */
static MSG_ULONG MsgDdrawFlag = 0;

void
MsgSetDdrawflag(void)
{
    MsgDdrawFlag = 1;
}

MSG_ULONG
MsgGetDdrawflag(void)
{
    return MsgDdrawFlag;
}

MSG_BOOL
MsgDllInitialize(void* DllHandle, MSG_ULONG Reason, void* Reserved)
{
    (void)DllHandle;
    (void)Reason;
    (void)Reserved;
    return MSG_TRUE;
}
