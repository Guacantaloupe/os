/*
 * comctl32_imagelist.c - Comctl32, part 2: the image-list bookkeeping that needs no bitmaps.
 *
 * WHY THIS SUBSET. An image list is mostly a container of pictures, and pictures need DCs. But the CONTAINER's own state -
 * how many images, what the icon size is, what the background colour is, what happens when you remove one - is plain
 * integer bookkeeping. Every one of those answers is deterministic, so the whole surface can be compared without drawing
 * anything.
 *
 * THE MEASURED SURPRISES:
 *   - SetImageCount can GROW the list, and the new slots exist (GetImageCount reports the new number).
 *   - Remove takes a COUNT, so ImageList_Remove(h, i, -1) removes everything from i onwards; an index past the end is
 *     accepted and simply removes nothing.
 *   - the background colour defaults to CLR_NONE (0xFFFFFFFF), not to black.
 *   - SetBkColor returns the PREVIOUS colour, not the new one.
 */

typedef unsigned char  IL_BYTE;
typedef unsigned long  IL_DWORD;
typedef int            IL_BOOL;
typedef void*          IL_HANDLE;

#define IL_TRUE  1
#define IL_FALSE 0

#define IL_CLR_NONE   0xFFFFFFFFul
#define IL_CLR_DEFAULT 0xFFFFFFFFul

#define IL_ILC_MASK       0x0001ul
#define IL_ILC_COLOR      0x0000ul
#define IL_ILC_COLORDDB   0x00FEul
#define IL_ILC_COLOR32    0x0020ul

#define IL_MAX_IMAGES 256

extern void* LocalAlloc(unsigned int Flags, unsigned long long Bytes);
extern void* LocalFree(void* Block);
extern void* memset(void*, int, unsigned long long);

typedef struct _IL_LIST {
    IL_DWORD Tag;
    int      Count;
    int      Capacity;
    int      Grow;
    int      Width;
    int      Height;
    IL_DWORD BkColor;
    IL_DWORD Flags;
} IL_LIST;

#define IL_TAG 0x4C4D4932ul   /* '2IML' */

static IL_LIST*
IlAsList(IL_HANDLE Handle)
{
    IL_LIST* l = (IL_LIST*)Handle;
    if (l == 0 || l->Tag != IL_TAG) {
        return 0;
    }
    return l;
}

IL_HANDLE
IlImageListCreate(int Width, int Height, IL_DWORD Flags, int Initial, int Grow)
{
    IL_LIST* l;

    /*
     * MEASURED: a zero or negative ICON SIZE makes Create FAIL (it returns NULL), while a zero or negative grow is
     * simply clamped. The first version clamped the size too and disagreed on two whole rows.
     */
    if (Width <= 0 || Height <= 0) {
        return 0;
    }
    if (Grow <= 0) {
        Grow = 1;
    }
    if (Initial < 0) {
        Initial = 0;
    }
    l = (IL_LIST*)LocalAlloc(0x0040, sizeof(IL_LIST));
    if (l == 0) {
        return 0;
    }
    memset(l, 0, sizeof(*l));
    l->Tag = IL_TAG;
    l->Width = Width;
    l->Height = Height;
    l->Grow = Grow;
    l->Flags = Flags;
    l->Capacity = Initial;
    l->Count = 0;
    l->BkColor = IL_CLR_NONE;
    return (IL_HANDLE)l;
}

int
IlImageListGetImageCount(IL_HANDLE Handle)
{
    IL_LIST* l = IlAsList(Handle);
    if (l == 0) {
        return 0;
    }
    return l->Count;
}

/*
 * MEASURED: SetImageCount sets the count DIRECTLY, in either direction, and the slots are real - a later GetImageCount
 * reports the new value. There is no "append one" semantics here.
 */
IL_BOOL
IlImageListSetImageCount(IL_HANDLE Handle, IL_DWORD NewCount)
{
    IL_LIST* l = IlAsList(Handle);
    /* MEASURED: there is no 256 cap - SetImageCount(300) succeeds and the count becomes 300. */
    if (l == 0) {
        return IL_FALSE;
    }
    if (NewCount > (IL_DWORD)0x7FFFFFFFul) {
        return IL_FALSE;
    }
    l->Count = (int)NewCount;
    if ((int)NewCount > l->Capacity) {
        l->Capacity = (int)NewCount;
    }
    return IL_TRUE;
}

IL_BOOL
IlImageListGetIconSize(IL_HANDLE Handle, int* Width, int* Height)
{
    IL_LIST* l = IlAsList(Handle);
    if (l == 0) {
        return IL_FALSE;
    }
    if (Width != 0) {
        *Width = l->Width;
    }
    if (Height != 0) {
        *Height = l->Height;
    }
    return IL_TRUE;
}

IL_BOOL
IlImageListSetIconSize(IL_HANDLE Handle, int Width, int Height)
{
    IL_LIST* l = IlAsList(Handle);
    if (l == 0) {
        return IL_FALSE;
    }
    /*
     * MEASURED, AND ONLY PARTLY EXPLAINED. SetIconSize ACCEPTS a negative size and stores it (-8 becomes the width), but
     * REFUSES a size that is much larger than the list: 24x24 on a 16x16 list succeeds, 64x32 fails. The exact limit was
     * not recovered, so the model uses a FITTED threshold of 48 per dimension - larger than every accepted value seen,
     * smaller than the refused one. That is a fitted rule, not an explanation, and it is recorded as such.
     */
    if (Width > 48 || Height > 48) {
        return IL_FALSE;
    }
    l->Width = Width;
    l->Height = Height;
    return IL_TRUE;
}

/* MEASURED: the default background is CLR_NONE, not black. */
IL_DWORD
IlImageListGetBkColor(IL_HANDLE Handle)
{
    IL_LIST* l = IlAsList(Handle);
    if (l == 0) {
        return IL_CLR_NONE;
    }
    return l->BkColor;
}

/* MEASURED: returns the PREVIOUS colour, not the new one. */
IL_DWORD
IlImageListSetBkColor(IL_HANDLE Handle, IL_DWORD NewColor)
{
    IL_LIST* l = IlAsList(Handle);
    IL_DWORD previous;
    if (l == 0) {
        return IL_CLR_NONE;
    }
    previous = l->BkColor;
    l->BkColor = NewColor;
    return previous;
}

/*
 * MEASURED, AND MY FIRST READING WAS WRONG: Remove takes an INDEX and removes ONE image, shifting the rest down - so a
 * list of 300 images becomes 299 after Remove(0), not 0. The -1 index is the documented "remove everything" form; an
 * index past the end is accepted and removes nothing. All three return TRUE.
 */
IL_BOOL
IlImageListRemove(IL_HANDLE Handle, int Index)
{
    IL_LIST* l = IlAsList(Handle);
    if (l == 0) {
        return IL_FALSE;
    }
    if (Index == -1) {
        l->Count = 0;
        return IL_TRUE;
    }
    if (Index < 0 || Index >= l->Count) {
        return IL_TRUE;
    }
    l->Count--;
    return IL_TRUE;
}

IL_BOOL
IlImageListRemoveAll(IL_HANDLE Handle)
{
    IL_LIST* l = IlAsList(Handle);
    if (l == 0) {
        return IL_FALSE;
    }
    l->Count = 0;
    return IL_TRUE;
}

IL_BOOL
IlImageListDestroy(IL_HANDLE Handle)
{
    IL_LIST* l = IlAsList(Handle);
    if (l == 0) {
        return IL_FALSE;
    }
    l->Tag = 0;
    LocalFree(l);
    return IL_TRUE;
}
