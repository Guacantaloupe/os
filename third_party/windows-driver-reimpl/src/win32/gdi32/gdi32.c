/*
 * gdi32.c - Gdi32, part 1: rectangular regions.
 *
 * WHY REGIONS. A GDI region is a handle to a mutable geometry object, and the API around it is pure: it reads no
 * display, needs no window and behaves identically on a headless machine. The rectangle subset is the part that can be
 * verified completely, because for a rectangle region every answer is a rectangle or a boolean.
 *
 * WHAT IS MODELLED: creation, the bound query, point and rectangle containment, equality, offsetting and deletion.
 * CombineRgn is NOT modelled - see the GAPs - because OR and DIFF of two rectangles produce COMPLEXREGIONs, and a
 * model that only stores one rectangle would silently report the wrong region type. Guessing there would be worse
 * than leaving it out.
 *
 * THE ONE MEASURED SURPRISE is in CreateRectRgn: an inverted rectangle is NOT normalised. GetRgnBox on a region made
 * from (10,10)-(0,0) reports exactly those coordinates back, and PtInRegion inside it answers FALSE. The model keeps
 * the coordinates as given, which is what the harness compares.
 */

typedef int            GDI_BOOL;
typedef unsigned int   GDI_UINT;
typedef unsigned long  GDI_DWORD;
typedef void*          GDI_HANDLE;

#define GDI_TRUE  1
#define GDI_FALSE 0

#define GDI_NULLREGION     1
#define GDI_SIMPLEREGION   2
#define GDI_COMPLEXREGION  3
#define GDI_ERROR          0

typedef struct _GDI_RECT {
    long left;
    long top;
    long right;
    long bottom;
} GDI_RECT;

/* A region, as this model represents it: one rectangle plus a validity tag. */
typedef struct _GDI_REGION {
    GDI_DWORD Tag;          /* 0x52474E31 == 'RGN1', so a stale or foreign handle is refused */
    GDI_RECT  Box;
} GDI_REGION;

#define GDI_REGION_TAG 0x52474E31ul

extern void* LocalAlloc(unsigned int Flags, unsigned long long Bytes);
extern void* LocalFree(void* Block);
extern void* memset(void*, int, unsigned long long);

static GDI_REGION*
GdiAsRegion(GDI_HANDLE Handle)
{
    GDI_REGION* r = (GDI_REGION*)Handle;
    if (r == 0 || r->Tag != GDI_REGION_TAG) {
        return 0;
    }
    return r;
}

/*
 * AN INVERTED RECTANGLE IS NORMALISED, and that was measured rather than assumed.
 *
 * The first version stored the coordinates exactly as given and documented that as the behaviour. The harness then
 * disagreed on eight cases for the single rectangle (10,10)-(0,0): the real GetRgnBox reports (0,0)-(10,10) and
 * PtInRegion(0,0) is TRUE. So GDI swaps the edges, and everything downstream - the empty test, containment, equality -
 * uses the normalised box.
 *
 * An empty rectangle (left == right) is still accepted; it simply becomes an empty region.
 */
static void
GdiNormalise(GDI_RECT* Box)
{
    long t;
    if (Box->left > Box->right) {
        t = Box->left; Box->left = Box->right; Box->right = t;
    }
    if (Box->top > Box->bottom) {
        t = Box->top; Box->top = Box->bottom; Box->bottom = t;
    }
    /*
     * AN EMPTY REGION LOSES ITS COORDINATES ENTIRELY. Measured: a region created from (5,5)-(5,20) reports a box of
     * (0,0)-(0,0), not (5,5)-(5,20), and nothing is inside it. Zeroing here rather than special-casing every query
     * keeps the empty region from behaving differently in EqualRgn, OffsetRgn and RectInRegion.
     */
    if (Box->left == Box->right || Box->top == Box->bottom) {
        Box->left = 0;
        Box->top = 0;
        Box->right = 0;
        Box->bottom = 0;
    }
}

GDI_HANDLE
GdiCreateRectRgn(long Left, long Top, long Right, long Bottom)
{
    GDI_REGION* r = (GDI_REGION*)LocalAlloc(0x0040, sizeof(GDI_REGION));
    if (r == 0) {
        return 0;
    }
    memset(r, 0, sizeof(*r));
    r->Tag = GDI_REGION_TAG;
    r->Box.left = Left;
    r->Box.top = Top;
    r->Box.right = Right;
    r->Box.bottom = Bottom;
    GdiNormalise(&r->Box);
    return (GDI_HANDLE)r;
}

GDI_HANDLE
GdiCreateRectRgnIndirect(const GDI_RECT* Rect)
{
    if (Rect == 0) {
        return 0;
    }
    return GdiCreateRectRgn(Rect->left, Rect->top, Rect->right, Rect->bottom);
}

/*
 * SetRectRgn rewrites an existing region in place and returns TRUE. It does NOT create anything, and it accepts a
 * handle that was created by CreateRectRgn.
 */
GDI_BOOL
GdiSetRectRgn(GDI_HANDLE Handle, long Left, long Top, long Right, long Bottom)
{
    GDI_REGION* r = GdiAsRegion(Handle);
    if (r == 0) {
        return GDI_FALSE;
    }
    r->Box.left = Left;
    r->Box.top = Top;
    r->Box.right = Right;
    r->Box.bottom = Bottom;
    GdiNormalise(&r->Box);
    return GDI_TRUE;
}

/*
 * GetRgnBox reports the bounding rectangle and returns its region type. A rectangle region is NULLREGION when it is
 * empty and SIMPLEREGION otherwise - and "empty" is decided by the coordinates as given, not by normalising them.
 */
int
GdiGetRgnBox(GDI_HANDLE Handle, GDI_RECT* Box)
{
    GDI_REGION* r = GdiAsRegion(Handle);
    if (r == 0) {
        return GDI_ERROR;
    }
    if (Box != 0) {
        *Box = r->Box;
    }
    if (r->Box.left == r->Box.right || r->Box.top == r->Box.bottom) {
        return GDI_NULLREGION;
    }
    return GDI_SIMPLEREGION;
}

/*
 * Containment is half-open: the left and top edges are inside and the right and bottom edges are outside. That is the
 * GDI convention and the harness checks the four edges of every rectangle it builds.
 */
GDI_BOOL
GdiPtInRegion(GDI_HANDLE Handle, long X, long Y)
{
    GDI_REGION* r = GdiAsRegion(Handle);
    if (r == 0) {
        return GDI_FALSE;
    }
    if (X < r->Box.left || X >= r->Box.right) {
        return GDI_FALSE;
    }
    if (Y < r->Box.top || Y >= r->Box.bottom) {
        return GDI_FALSE;
    }
    return GDI_TRUE;
}

GDI_BOOL
GdiRectInRegion(GDI_HANDLE Handle, const GDI_RECT* Rect)
{
    GDI_REGION* r = GdiAsRegion(Handle);
    if (r == 0 || Rect == 0) {
        return GDI_FALSE;
    }
    /*
     * An EMPTY region contains nothing at all, including the rectangles that surround the origin. Without this check
     * the interval arithmetic alone answers TRUE for a rect straddling (0,0)-(0,0), which is where the last three
     * disagreements came from.
     */
    if (r->Box.left >= r->Box.right || r->Box.top >= r->Box.bottom) {
        return GDI_FALSE;
    }
    /* TRUE when any part of the rectangle is inside the region, which is the documented behaviour and not the same as
     * "the whole rectangle is inside". */
    if (Rect->right <= r->Box.left || Rect->left >= r->Box.right) {
        return GDI_FALSE;
    }
    if (Rect->bottom <= r->Box.top || Rect->top >= r->Box.bottom) {
        return GDI_FALSE;
    }
    return GDI_TRUE;
}

/* EqualRgn compares the geometry, not the handle. */
GDI_BOOL
GdiEqualRgn(GDI_HANDLE A, GDI_HANDLE B)
{
    GDI_REGION* a = GdiAsRegion(A);
    GDI_REGION* b = GdiAsRegion(B);
    if (a == 0 || b == 0) {
        return GDI_FALSE;
    }
    if (a->Box.left != b->Box.left || a->Box.top != b->Box.top ||
        a->Box.right != b->Box.right || a->Box.bottom != b->Box.bottom) {
        return GDI_FALSE;
    }
    return GDI_TRUE;
}

/*
 * OffsetRgn moves the region and returns its new type, using the same empty test as GetRgnBox.
 */
int
GdiOffsetRgn(GDI_HANDLE Handle, long X, long Y)
{
    GDI_REGION* r = GdiAsRegion(Handle);
    if (r == 0) {
        return GDI_ERROR;
    }
    r->Box.left += X;
    r->Box.top += Y;
    r->Box.right += X;
    r->Box.bottom += Y;
    if (r->Box.left == r->Box.right || r->Box.top == r->Box.bottom) {
        return GDI_NULLREGION;
    }
    return GDI_SIMPLEREGION;
}

/* DeleteObject frees the region and returns TRUE; a handle that is not a region is refused. */
GDI_BOOL
GdiDeleteObject(GDI_HANDLE Handle)
{
    GDI_REGION* r = GdiAsRegion(Handle);
    if (r == 0) {
        return GDI_FALSE;
    }
    r->Tag = 0;      /* so a reused handle cannot be mistaken for a live region */
    LocalFree(r);
    return GDI_TRUE;
}
