/*
 * gdi32_combine.c - Gdi32, part 2: region algebra (CombineRgn).
 *
 * WHY A WHOLE FILE. Part 1 modelled a region as ONE rectangle and left CombineRgn out, because OR and DIFF of two
 * rectangles produce COMPLEXREGIONs and a single-rectangle model would silently report the wrong region TYPE. This file
 * does the algebra properly.
 *
 * THE REPRESENTATION. A region is a list of non-overlapping rectangles in a BAND DECOMPOSITION: split the plane at every
 * y-coordinate where something starts or ends, then for each horizontal band store the x-intervals that are covered,
 * merged into maximal runs. Every rectilinear region has exactly one such decomposition, so equality, area and type can
 * all be decided exactly rather than approximately.
 *
 * THE BOOLEAN OPS are then trivial and identical: for each band, compute the covered intervals of A and of B and apply
 * AND / OR / DIFF / XOR to them. Nothing about the operation is special-cased per shape.
 *
 * WHAT IS MODELLED: CreateRectRgn, CreateRectRgnIndirect, SetRectRgn, CombineRgn, GetRgnBox, PtInRegion, RectInRegion,
 * EqualRgn, OffsetRgn, DeleteObject - the same surface as part 1, plus CombineRgn.
 */

typedef int            G2_BOOL;
typedef unsigned long  G2_DWORD;
typedef void*          G2_HANDLE;

#define G2_TRUE  1
#define G2_FALSE 0

#define G2_NULLREGION     1
#define G2_SIMPLEREGION   2
#define G2_COMPLEXREGION  3
#define G2_ERROR          0

#define G2_RGN_AND   1
#define G2_RGN_OR    2
#define G2_RGN_XOR   3
#define G2_RGN_DIFF  4
#define G2_RGN_COPY  5

typedef struct _G2_RECT {
    long left;
    long top;
    long right;
    long bottom;
} G2_RECT;

#define G2_MAX_BANDS 64
#define G2_MAX_RUNS  64

/* One horizontal band: y0..y1 with up to G2_MAX_RUNS covered x-intervals, each a [left, right) run. */
typedef struct _G2_BAND {
    long y0;
    long y1;
    int  Runs;
    long Left[G2_MAX_RUNS];
    long Right[G2_MAX_RUNS];
} G2_BAND;

typedef struct _G2_REGION {
    G2_DWORD Tag;
    int      Bands;
    G2_BAND  Band[G2_MAX_BANDS];
} G2_REGION;

#define G2_TAG 0x324E4752ul   /* 'RGN2' */

extern void* LocalAlloc(unsigned int Flags, unsigned long long Bytes);
extern void* LocalFree(void* Block);
extern void* memcpy(void*, const void*, unsigned long long);
extern void* memset(void*, int, unsigned long long);

/* ------------------------------------------------------------------ */
/* Band helpers                                                       */
/* ------------------------------------------------------------------ */

static G2_REGION*
G2AsRegion(G2_HANDLE Handle)
{
    G2_REGION* r = (G2_REGION*)Handle;
    if (r == 0 || r->Tag != G2_TAG) {
        return 0;
    }
    return r;
}

static void G2Canonicalise(G2_REGION* Region);

static void
G2SortRuns(G2_BAND* Band)
{
    int i;
    int j;
    for (i = 1; i < Band->Runs; i++) {
        long l = Band->Left[i];
        long rr = Band->Right[i];
        j = i - 1;
        while (j >= 0 && Band->Left[j] > l) {
            Band->Left[j + 1] = Band->Left[j];
            Band->Right[j + 1] = Band->Right[j];
            j--;
        }
        Band->Left[j + 1] = l;
        Band->Right[j + 1] = rr;
    }
    /* Merge overlapping or touching runs, so the representation is canonical. */
    {
        int out = 0;
        for (i = 0; i < Band->Runs; i++) {
            if (out > 0 && Band->Left[i] <= Band->Right[out - 1]) {
                if (Band->Right[i] > Band->Right[out - 1]) {
                    Band->Right[out - 1] = Band->Right[i];
                }
            } else {
                Band->Left[out] = Band->Left[i];
                Band->Right[out] = Band->Right[i];
                out++;
            }
        }
        Band->Runs = out;
    }
}

/*
 * Rebuilds a region from a list of rectangles: collects every distinct y edge, then for each band asks "is the band's
 * midpoint inside this rectangle" and appends the x range. That is O(rects * edges) and exact.
 */
static void
G2FromRects(G2_REGION* Region, const G2_RECT* Rects, int Count)
{
    long ys[2 * G2_MAX_RUNS];
    int ysCount = 0;
    int i;
    int j;

    Region->Bands = 0;
    for (i = 0; i < Count; i++) {
        if (Rects[i].left >= Rects[i].right || Rects[i].top >= Rects[i].bottom) {
            continue;
        }
        ys[ysCount++] = Rects[i].top;
        ys[ysCount++] = Rects[i].bottom;
    }
    /* Sort the y edges. */
    for (i = 1; i < ysCount; i++) {
        long v = ys[i];
        j = i - 1;
        while (j >= 0 && ys[j] > v) {
            ys[j + 1] = ys[j];
            j--;
        }
        ys[j + 1] = v;
    }
    for (i = 0; i + 1 < ysCount; i++) {
        long y0 = ys[i];
        long y1 = ys[i + 1];
        G2_BAND band;
        int k;
        if (y0 == y1) {
            continue;
        }
        band.y0 = y0;
        band.y1 = y1;
        band.Runs = 0;
        for (k = 0; k < Count; k++) {
            if (Rects[k].left >= Rects[k].right || Rects[k].top >= Rects[k].bottom) {
                continue;
            }
            if (Rects[k].top <= y0 && Rects[k].bottom >= y1) {
                if (band.Runs < G2_MAX_RUNS) {
                    band.Left[band.Runs] = Rects[k].left;
                    band.Right[band.Runs] = Rects[k].right;
                    band.Runs++;
                }
            }
        }
        G2SortRuns(&band);
        if (band.Runs > 0) {
            if (Region->Bands < G2_MAX_BANDS) {
                Region->Band[Region->Bands] = band;
                Region->Bands++;
            }
        }
    }
    G2Canonicalise(Region);
}

/* Flattens the bands back into rectangles, one per run. */
static int
G2ToRects(const G2_REGION* Region, G2_RECT* Rects, int Max)
{
    int n = 0;
    int i;
    int k;
    for (i = 0; i < Region->Bands; i++) {
        for (k = 0; k < Region->Band[i].Runs; k++) {
            if (n < Max) {
                Rects[n].left = Region->Band[i].Left[k];
                Rects[n].top = Region->Band[i].y0;
                Rects[n].right = Region->Band[i].Right[k];
                Rects[n].bottom = Region->Band[i].y1;
                n++;
            }
        }
    }
    return n;
}

/* ------------------------------------------------------------------ */
/* Interval arithmetic                                                */
/* ------------------------------------------------------------------ */

static void
G2AddRun(G2_BAND* Band, long Left, long Right)
{
    if (Left >= Right || Band->Runs >= G2_MAX_RUNS) {
        return;
    }
    Band->Left[Band->Runs] = Left;
    Band->Right[Band->Runs] = Right;
    Band->Runs++;
}

/* Computes the boolean op on two sorted run lists for one band. */
static void
G2CombineRuns(const G2_BAND* A, const G2_BAND* B, int Op, G2_BAND* Out, long Y0, long Y1)
{
    long cuts[4 * G2_MAX_RUNS];
    int cutCount = 0;
    int i;
    int j;

    Out->y0 = Y0;
    Out->y1 = Y1;
    Out->Runs = 0;
    for (i = 0; i < A->Runs; i++) {
        cuts[cutCount++] = A->Left[i];
        cuts[cutCount++] = A->Right[i];
    }
    for (i = 0; i < B->Runs; i++) {
        cuts[cutCount++] = B->Left[i];
        cuts[cutCount++] = B->Right[i];
    }
    /* Sort the cut points. */
    for (i = 1; i < cutCount; i++) {
        long v = cuts[i];
        j = i - 1;
        while (j >= 0 && cuts[j] > v) {
            cuts[j + 1] = cuts[j];
            j--;
        }
        cuts[j + 1] = v;
    }
    /* For each elementary interval, test coverage on both sides and apply the op. */
    for (i = 0; i + 1 < cutCount; i++) {
        long x0 = cuts[i];
        long x1 = cuts[i + 1];
        int inA = 0;
        int inB = 0;
        int k;
        if (x0 == x1) {
            continue;
        }
        for (k = 0; k < A->Runs; k++) {
            if (A->Left[k] <= x0 && A->Right[k] >= x1) {
                inA = 1;
                break;
            }
        }
        for (k = 0; k < B->Runs; k++) {
            if (B->Left[k] <= x0 && B->Right[k] >= x1) {
                inB = 1;
                break;
            }
        }
        {
            int keep = 0;
            switch (Op) {
            case G2_RGN_AND:  keep = (inA && inB); break;
            case G2_RGN_OR:   keep = (inA || inB); break;
            case G2_RGN_XOR:  keep = (inA != inB); break;
            case G2_RGN_DIFF: keep = (inA && !inB); break;
            default:          keep = inA; break;
            }
            if (keep) {
                G2AddRun(Out, x0, x1);
            }
        }
    }
    G2SortRuns(Out);
}

static int
G2Combine(G2_REGION* Out, const G2_REGION* A, const G2_REGION* B, int Op)
{
    long ys[2 * G2_MAX_BANDS];
    int ysCount = 0;
    int i;
    int j;

    Out->Bands = 0;
    for (i = 0; i < A->Bands; i++) {
        ys[ysCount++] = A->Band[i].y0;
        ys[ysCount++] = A->Band[i].y1;
    }
    for (i = 0; i < B->Bands; i++) {
        ys[ysCount++] = B->Band[i].y0;
        ys[ysCount++] = B->Band[i].y1;
    }
    for (i = 1; i < ysCount; i++) {
        long v = ys[i];
        j = i - 1;
        while (j >= 0 && ys[j] > v) {
            ys[j + 1] = ys[j];
            j--;
        }
        ys[j + 1] = v;
    }
    for (i = 0; i + 1 < ysCount; i++) {
        G2_BAND ea;
        G2_BAND eb;
        G2_BAND out;
        long y0 = ys[i];
        long y1 = ys[i + 1];
        int k;
        if (y0 == y1) {
            continue;
        }
        ea.y0 = eb.y0 = y0;
        ea.y1 = eb.y1 = y1;
        ea.Runs = eb.Runs = 0;
        for (k = 0; k < A->Bands; k++) {
            if (A->Band[k].y0 <= y0 && A->Band[k].y1 >= y1) {
                int t;
                for (t = 0; t < A->Band[k].Runs; t++) {
                    G2AddRun(&ea, A->Band[k].Left[t], A->Band[k].Right[t]);
                }
            }
        }
        for (k = 0; k < B->Bands; k++) {
            if (B->Band[k].y0 <= y0 && B->Band[k].y1 >= y1) {
                int t;
                for (t = 0; t < B->Band[k].Runs; t++) {
                    G2AddRun(&eb, B->Band[k].Left[t], B->Band[k].Right[t]);
                }
            }
        }
        G2SortRuns(&ea);
        G2SortRuns(&eb);
        G2CombineRuns(&ea, &eb, Op, &out, y0, y1);
        if (out.Runs > 0) {
            if (Out->Bands < G2_MAX_BANDS) {
                Out->Band[Out->Bands] = out;
                Out->Bands++;
            }
        }
    }
    G2Canonicalise(Out);
    return G2_TRUE;
}

/*
 * MERGES VERTICALLY ADJACENT BANDS THAT HAVE THE SAME RUNS.
 *
 * Without this, the union of (0,0)-(10,10) with (2,2)-(8,8) decomposes into three bands that all cover x 0..10 - one
 * rectangle geometrically, three in the list - and the type came out COMPLEX where the real GDI says SIMPLEREGION. The
 * fix is to make the representation CANONICAL, not to special-case the type: after merging, the rectangle count and the
 * band list both mean what they look like.
 */
static void
G2Canonicalise(G2_REGION* Region)
{
    int out = 0;
    int i;
    int k;
    int same;

    for (i = 0; i < Region->Bands; i++) {
        if (out > 0 && Region->Band[out - 1].y1 == Region->Band[i].y0 &&
            Region->Band[out - 1].Runs == Region->Band[i].Runs) {
            same = 1;
            for (k = 0; k < Region->Band[i].Runs; k++) {
                if (Region->Band[out - 1].Left[k] != Region->Band[i].Left[k] ||
                    Region->Band[out - 1].Right[k] != Region->Band[i].Right[k]) {
                    same = 0;
                    break;
                }
            }
            if (same) {
                Region->Band[out - 1].y1 = Region->Band[i].y1;
                continue;
            }
        }
        if (out != i) {
            Region->Band[out] = Region->Band[i];
        }
        out++;
    }
    Region->Bands = out;
}

/* The region type is decided by the rectangle count, which the band form makes exact. */
static int
G2Type(const G2_REGION* Region)
{
    G2_RECT rects[G2_MAX_BANDS * G2_MAX_RUNS];
    int n = G2ToRects(Region, rects, G2_MAX_BANDS * G2_MAX_RUNS);
    if (n == 0) {
        return G2_NULLREGION;
    }
    if (n == 1) {
        return G2_SIMPLEREGION;
    }
    return G2_COMPLEXREGION;
}

/* ------------------------------------------------------------------ */
/* The API                                                           */
/* ------------------------------------------------------------------ */

static G2_REGION*
G2New(void)
{
    G2_REGION* r = (G2_REGION*)LocalAlloc(0x0040, sizeof(G2_REGION));
    if (r == 0) {
        return 0;
    }
    memset(r, 0, sizeof(*r));
    r->Tag = G2_TAG;
    return r;
}

G2_HANDLE
G2CreateRectRgn(long Left, long Top, long Right, long Bottom)
{
    G2_REGION* r = G2New();
    G2_RECT rect;
    if (r == 0) {
        return 0;
    }
    if (Left > Right) {
        long t = Left; Left = Right; Right = t;
    }
    if (Top > Bottom) {
        long t = Top; Top = Bottom; Bottom = t;
    }
    rect.left = Left;
    rect.top = Top;
    rect.right = Right;
    rect.bottom = Bottom;
    G2FromRects(r, &rect, 1);
    return (G2_HANDLE)r;
}

G2_HANDLE
G2CreateRectRgnIndirect(const G2_RECT* Rect)
{
    if (Rect == 0) {
        return 0;
    }
    return G2CreateRectRgn(Rect->left, Rect->top, Rect->right, Rect->bottom);
}

G2_BOOL
G2SetRectRgn(G2_HANDLE Handle, long Left, long Top, long Right, long Bottom)
{
    G2_REGION* r = G2AsRegion(Handle);
    G2_RECT rect;
    if (r == 0) {
        return G2_FALSE;
    }
    if (Left > Right) {
        long t = Left; Left = Right; Right = t;
    }
    if (Top > Bottom) {
        long t = Top; Top = Bottom; Bottom = t;
    }
    rect.left = Left;
    rect.top = Top;
    rect.right = Right;
    rect.bottom = Bottom;
    G2FromRects(r, &rect, 1);
    return G2_TRUE;
}

int
G2CombineRgn(G2_HANDLE Dest, G2_HANDLE Src1, G2_HANDLE Src2, int Mode)
{
    G2_REGION* d = G2AsRegion(Dest);
    G2_REGION* a = G2AsRegion(Src1);
    G2_REGION* b;
    G2_REGION temp;

    if (d == 0 || a == 0) {
        return G2_ERROR;
    }
    if (Mode == G2_RGN_COPY) {
        G2FromRects(d, (G2_RECT*)0, 0);
        d->Bands = a->Bands;
        memcpy(d->Band, a->Band, sizeof(a->Band));
        return G2Type(d);
    }
    b = G2AsRegion(Src2);
    if (b == 0) {
        return G2_ERROR;
    }
    if (Mode != G2_RGN_AND && Mode != G2_RGN_OR && Mode != G2_RGN_XOR && Mode != G2_RGN_DIFF) {
        return G2_ERROR;
    }
    /* Combine into a temporary so that Dest may alias Src1 or Src2. */
    memset(&temp, 0, sizeof(temp));
    G2Combine(&temp, a, b, Mode);
    d->Bands = temp.Bands;
    memcpy(d->Band, temp.Band, sizeof(temp.Band));
    return G2Type(d);
}

int
G2GetRgnBox(G2_HANDLE Handle, G2_RECT* Box)
{
    G2_REGION* r = G2AsRegion(Handle);
    long left = 0;
    long top = 0;
    long right = 0;
    long bottom = 0;
    int any = 0;
    int i;
    int k;

    if (r == 0) {
        return G2_ERROR;
    }
    for (i = 0; i < r->Bands; i++) {
        for (k = 0; k < r->Band[i].Runs; k++) {
            if (!any) {
                left = r->Band[i].Left[k];
                right = r->Band[i].Right[k];
                top = r->Band[i].y0;
                bottom = r->Band[i].y1;
                any = 1;
            } else {
                if (r->Band[i].Left[k] < left) {
                    left = r->Band[i].Left[k];
                }
                if (r->Band[i].Right[k] > right) {
                    right = r->Band[i].Right[k];
                }
                if (r->Band[i].y0 < top) {
                    top = r->Band[i].y0;
                }
                if (r->Band[i].y1 > bottom) {
                    bottom = r->Band[i].y1;
                }
            }
        }
    }
    if (Box != 0) {
        Box->left = left;
        Box->top = top;
        Box->right = right;
        Box->bottom = bottom;
    }
    return any ? G2Type(r) : G2_NULLREGION;
}

G2_BOOL
G2PtInRegion(G2_HANDLE Handle, long X, long Y)
{
    G2_REGION* r = G2AsRegion(Handle);
    int i;
    int k;
    if (r == 0) {
        return G2_FALSE;
    }
    for (i = 0; i < r->Bands; i++) {
        if (Y < r->Band[i].y0 || Y >= r->Band[i].y1) {
            continue;
        }
        for (k = 0; k < r->Band[i].Runs; k++) {
            if (X >= r->Band[i].Left[k] && X < r->Band[i].Right[k]) {
                return G2_TRUE;
            }
        }
    }
    return G2_FALSE;
}

G2_BOOL
G2RectInRegion(G2_HANDLE Handle, const G2_RECT* Rect)
{
    G2_REGION* r = G2AsRegion(Handle);
    int i;
    int k;
    if (r == 0 || Rect == 0) {
        return G2_FALSE;
    }
    if (Rect->left >= Rect->right || Rect->top >= Rect->bottom) {
        return G2_FALSE;
    }
    for (i = 0; i < r->Bands; i++) {
        if (Rect->bottom <= r->Band[i].y0 || Rect->top >= r->Band[i].y1) {
            continue;
        }
        for (k = 0; k < r->Band[i].Runs; k++) {
            if (Rect->right <= r->Band[i].Left[k] || Rect->left >= r->Band[i].Right[k]) {
                continue;
            }
            return G2_TRUE;
        }
    }
    return G2_FALSE;
}

G2_BOOL
G2EqualRgn(G2_HANDLE A, G2_HANDLE B)
{
    G2_REGION* a = G2AsRegion(A);
    G2_REGION* b = G2AsRegion(B);
    int i;
    int k;

    if (a == 0 || b == 0) {
        return G2_FALSE;
    }
    if (a->Bands != b->Bands) {
        return G2_FALSE;
    }
    for (i = 0; i < a->Bands; i++) {
        if (a->Band[i].y0 != b->Band[i].y0 || a->Band[i].y1 != b->Band[i].y1) {
            return G2_FALSE;
        }
        if (a->Band[i].Runs != b->Band[i].Runs) {
            return G2_FALSE;
        }
        for (k = 0; k < a->Band[i].Runs; k++) {
            if (a->Band[i].Left[k] != b->Band[i].Left[k] || a->Band[i].Right[k] != b->Band[i].Right[k]) {
                return G2_FALSE;
            }
        }
    }
    return G2_TRUE;
}

int
G2OffsetRgn(G2_HANDLE Handle, long X, long Y)
{
    G2_REGION* r = G2AsRegion(Handle);
    int i;
    int k;
    if (r == 0) {
        return G2_ERROR;
    }
    for (i = 0; i < r->Bands; i++) {
        r->Band[i].y0 += Y;
        r->Band[i].y1 += Y;
        for (k = 0; k < r->Band[i].Runs; k++) {
            r->Band[i].Left[k] += X;
            r->Band[i].Right[k] += X;
        }
    }
    return G2Type(r);
}

G2_BOOL
G2DeleteObject(G2_HANDLE Handle)
{
    G2_REGION* r = G2AsRegion(Handle);
    if (r == 0) {
        return G2_FALSE;
    }
    r->Tag = 0;
    LocalFree(r);
    return G2_TRUE;
}
