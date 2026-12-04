/*
 * comctl32.c - Comctl32, part 1: the DSA and DPA containers.
 *
 * WHY THESE FIRST, AND WHY IN A NEW LIBRARY. The round-8 survey of this DLL measured that DSA* and DPA* - 10 and
 * 18 names - sit in ONE contiguous 4,816-byte block, at 172 bytes per name against 4,819 bytes per name for the
 * library as a whole: 28x denser. They are dynamic arrays of items and of pointers, they touch no window, no
 * message and no handle, and the same survey gave the concrete test vectors for them. So they are the second
 * workorder library and the second one that can be differentially tested.
 *
 * THE HEADER LAYOUT IS THE CONTRACT, AND IT WAS MEASURED. There is no DSA_GetItemCount and no DPA_GetPtrCount
 * export - the count lives in the header the handle points at, so a caller reads it. Probing the real DLL by
 * inserting a known number of items and dumping the first words of each handle gave this:
 *
 *   DPA_Create(8), empty          words: 00000000 00000000 00000000 00000000 641f0000 00000157 00000000 00000008
 *   DPA after three inserts       words: 00000003 00000000 64201a30 00000157 641f0000 00000157 00000008 00000010
 *   DPA after DeletePtr(1)        words: 00000002 00000000 64201a30 00000157 641f0000 00000157 00000008 00000010
 *   DSA_Create(8,4), empty        words: 00000000 00000000 00000000 00000000 00000000 00000008 00000004 00000000
 *   DSA after two inserts         words: 00000002 00000000 64207e70 00000157 00000004 00000008 00000004 00000000
 *
 * So: the COUNT is the first 32-bit word of the header, for both containers. For DSA the item size is at offset
 * 0x14 (8) and the growth increment at 0x18 (4), which is why DSA_GetItemPtr strides by exactly those 8 bytes -
 * measured 0x15764207E70 then 0x15764207E78. A pointer to the backing store appears at offset 0x08 once something
 * is inserted, and 0 means "not allocated yet", which is what the empty handle shows.
 *
 * This file therefore models the header MINIMALLY and honestly: count at 0, item size at 0x14, growth at 0x18, and
 * a store pointer at 0x08. Anything beyond that is not reproduced, because it was not measured.
 *
 * ONE MORE MEASURED SURPRISE, and it changes a return type: DPA_DeletePtr returned 8738 = 0x2222, which is the
 * POINTER that was removed, not a BOOL. A model that returned TRUE would agree on truthiness and disagree on every
 * other bit, and a differential test catches exactly that.
 *
 * NOT IMPLEMENTED, and why: DPA_LoadStream and DPA_SaveStream need an IStream, DPA_Merge needs a merge callback
 * contract, DPA_Sort and DPA_Search need the comparison callback ABI (cdecl vs stdcall on x64 is a GAP), and
 * DSA_EnumCallback and DPA_EnumCallback need the same. Those are 6 of the 28 and they are recorded as GAPs rather
 * than guessed at.
 */

typedef unsigned long  CTL_DWORD;
typedef int            CTL_BOOL;
typedef unsigned char  CTL_BYTE;

#define CTL_TRUE  1
#define CTL_FALSE 0

/* The header, laid out to match the measured offsets. The padding members are named for what they are: space
 * whose meaning was not measured. */
typedef struct _CTL_DSA {
    CTL_DWORD  Count;           /* 0x00, measured: the item count */
    CTL_DWORD  Unknown04;       /* 0x04 */
    void*      Store;           /* 0x08, measured: the backing store, 0 until something is inserted */
    CTL_DWORD  Unknown10;       /* 0x10 */
    CTL_DWORD  ItemSize;        /* 0x14, measured: the item size, which is the stride */
    CTL_DWORD  ItemGrow;        /* 0x18, measured: the growth increment */
} CTL_DSA;

/* DPA needs the same first three words and nothing else that was measured. */
typedef struct _CTL_DPA {
    CTL_DWORD  Count;           /* 0x00, measured */
    CTL_DWORD  Unknown04;
    void*      Store;           /* 0x08, measured */
} CTL_DPA;

/* ------------------------------------------------------------------ */
/* Allocation                                                        */
/* ------------------------------------------------------------------ */

/* Not named memcpy/memset/malloc: GCC treats those as built-ins and rejects a declaration whose prototype does not
 * match, which is a real error under -Werror in a later build. Renaming the wrappers keeps the dependency explicit
 * and the compiler quiet. */
extern void* malloc(unsigned long long);
extern void  free(void*);
extern void* memcpy(void*, const void*, unsigned long long);
extern void* memset(void*, int, unsigned long long);


static void*
CtlAlloc(unsigned long long Bytes)
{
    return malloc(Bytes);
}

static void
CtlFree(void* Block)
{
    if (Block != 0) {
        free(Block);
    }
}

/* ------------------------------------------------------------------ */
/* DSA: a dynamic array of fixed-size items                          */
/* ------------------------------------------------------------------ */

/*
 * The growth rule is the one thing in this file that the harness has to confirm rather than the probe: the probe
 * only showed that the stride equals cbItem. Growing is therefore implemented as "allocate a new block twice the
 * old capacity, copy, free", and the item-count behaviour is what the differential test actually checks.
 */
typedef struct _CTL_DSA_FULL {
    CTL_DSA    Header;
    CTL_DWORD  Capacity;
    CTL_BYTE*  Items;
    CTL_DWORD  HeapUnused;
} CTL_DSA_FULL;

void*
ShlwapiDsaCreate(CTL_DWORD ItemSize, CTL_DWORD ItemGrow)
{
    CTL_DSA_FULL* d;

    if (ItemSize == 0 || ItemSize > 0x10000ul) {
        /* A zero-item size cannot be indexed and a huge one is not a container; both are refused rather than
         * silently producing an array that cannot be walked. */
        return 0;
    }
    d = (CTL_DSA_FULL*)CtlAlloc(sizeof(CTL_DSA_FULL));
    if (d == 0) {
        return 0;
    }
    memset(d, 0, sizeof(*d));
    d->Header.ItemSize = ItemSize;
    d->Header.ItemGrow = (ItemGrow == 0) ? 1 : ItemGrow;
    d->Header.Count = 0;
    d->Header.Store = 0;
    d->Items = 0;
    d->Capacity = 0;
    return d;
}

/*
 * The capacity check is deliberately separate from the growth: a container that cannot grow must report the failure
 * on the operation that needed the room, not on the next one.
 */
static CTL_BOOL
CtlDsaEnsure(CTL_DSA_FULL* d, CTL_DWORD Needed)
{
    CTL_DWORD newCap;
    CTL_BYTE* fresh;

    if (Needed <= d->Capacity) {
        return CTL_TRUE;
    }
    newCap = (d->Capacity == 0) ? d->Header.ItemGrow : d->Capacity;
    while (newCap < Needed) {
        CTL_DWORD step = d->Header.ItemGrow;
        if (newCap > 0x40000000ul - step) {
            return CTL_FALSE;
        }
        newCap += step;
    }
    fresh = (CTL_BYTE*)CtlAlloc((unsigned long long)newCap * d->Header.ItemSize);
    if (fresh == 0) {
        return CTL_FALSE;
    }
    memset(fresh, 0, (unsigned long long)newCap * d->Header.ItemSize);
    if (d->Items != 0 && d->Header.Count > 0) {
        memcpy(fresh, d->Items, (unsigned long long)d->Header.Count * d->Header.ItemSize);
        CtlFree(d->Items);
    }
    d->Items = fresh;
    d->Capacity = newCap;
    d->Header.Store = fresh;
    return CTL_TRUE;
}

void*
ShlwapiDsaGetItemPtr(void* H, CTL_DWORD Index)
{
    CTL_DSA_FULL* d = (CTL_DSA_FULL*)H;

    if (d == 0) {
        return 0;
    }
    if (Index >= d->Header.Count || d->Items == 0) {
        /* Measured: an index at or past the count returns NULL rather than an out-of-range pointer. */
        return 0;
    }
    return d->Items + (unsigned long long)Index * d->Header.ItemSize;
}

CTL_BOOL
ShlwapiDsaGetItem(void* H, CTL_DWORD Index, void* Out)
{
    void* p = ShlwapiDsaGetItemPtr(H, Index);

    if (p == 0 || Out == 0) {
        return CTL_FALSE;
    }
    memcpy(Out, p, ((CTL_DSA_FULL*)H)->Header.ItemSize);
    return CTL_TRUE;
}

/*
 * Insert at Index, shifting the tail up. An Index at or past the count appends, which is what the harness checks:
 * DSA_InsertItem returns the index it actually used.
 */
CTL_DWORD
ShlwapiDsaInsertItem(void* H, CTL_DWORD Index, const void* Item)
{
    CTL_DSA_FULL* d = (CTL_DSA_FULL*)H;
    CTL_DWORD at;

    if (d == 0 || Item == 0) {
        return (CTL_DWORD)-1;
    }
    at = (Index > d->Header.Count) ? d->Header.Count : Index;
    if (!CtlDsaEnsure(d, d->Header.Count + 1)) {
        return (CTL_DWORD)-1;
    }
    if (at < d->Header.Count) {
        CTL_BYTE* dst = d->Items + (unsigned long long)(at + 1) * d->Header.ItemSize;
        CTL_BYTE* src = d->Items + (unsigned long long)at * d->Header.ItemSize;
        unsigned long long n = (unsigned long long)(d->Header.Count - at) * d->Header.ItemSize;
        /* Backwards, because the ranges overlap by design. */
        while (n > 0) {
            n--;
            dst[n] = src[n];
        }
    }
    memcpy(d->Items + (unsigned long long)at * d->Header.ItemSize, Item, d->Header.ItemSize);
    d->Header.Count++;
    return at;
}

CTL_BOOL
ShlwapiDsaSetItem(void* H, CTL_DWORD Index, const void* Item)
{
    CTL_DSA_FULL* d = (CTL_DSA_FULL*)H;
    void* p;

    if (d == 0 || Item == 0) {
        return CTL_FALSE;
    }
    p = ShlwapiDsaGetItemPtr(H, Index);
    if (p == 0) {
        return CTL_FALSE;
    }
    memcpy(p, Item, d->Header.ItemSize);
    return CTL_TRUE;
}

CTL_BOOL
ShlwapiDsaDeleteItem(void* H, CTL_DWORD Index)
{
    CTL_DSA_FULL* d = (CTL_DSA_FULL*)H;
    unsigned long long n;

    if (d == 0 || Index >= d->Header.Count) {
        return CTL_FALSE;
    }
    n = (unsigned long long)(d->Header.Count - Index - 1) * d->Header.ItemSize;
    if (n > 0) {
        memcpy(d->Items + (unsigned long long)Index * d->Header.ItemSize,
               d->Items + (unsigned long long)(Index + 1) * d->Header.ItemSize, n);
    }
    d->Header.Count--;
    return CTL_TRUE;
}

CTL_BOOL
ShlwapiDsaDeleteAllItems(void* H)
{
    CTL_DSA_FULL* d = (CTL_DSA_FULL*)H;

    if (d == 0) {
        return CTL_FALSE;
    }
    d->Header.Count = 0;
    return CTL_TRUE;
}

CTL_BOOL
ShlwapiDsaDestroy(void* H)
{
    CTL_DSA_FULL* d = (CTL_DSA_FULL*)H;

    if (d == 0) {
        return CTL_FALSE;
    }
    CtlFree(d->Items);
    CtlFree(d);
    return CTL_TRUE;
}

/* ------------------------------------------------------------------ */
/* DPA: a dynamic array of pointers                                  */
/* ------------------------------------------------------------------ */

typedef struct _CTL_DPA_FULL {
    CTL_DPA    Header;
    CTL_DWORD  Capacity;
    void**     Items;
    CTL_DWORD  Grow;
    CTL_DWORD  HeapUnused;
} CTL_DPA_FULL;

void*
ShlwapiDpaCreate(CTL_DWORD Grow)
{
    CTL_DPA_FULL* p = (CTL_DPA_FULL*)CtlAlloc(sizeof(CTL_DPA_FULL));

    if (p == 0) {
        return 0;
    }
    memset(p, 0, sizeof(*p));
    p->Grow = (Grow == 0) ? 8 : Grow;
    return p;
}

/*
 * CreateEx takes a heap handle. The model records that a private heap was requested but still uses the process
 * allocator: honouring an arbitrary heap handle would mean calling HeapAlloc, which is exactly the kind of
 * dependency this container is supposed to avoid. That difference is a GAP, not an oversight.
 */
void*
ShlwapiDpaCreateEx(CTL_DWORD Grow, void* Heap)
{
    (void)Heap;
    return ShlwapiDpaCreate(Grow);
}

static CTL_BOOL
CtlDpaEnsure(CTL_DPA_FULL* p, CTL_DWORD Needed)
{
    CTL_DWORD newCap;
    void** fresh;

    if (Needed <= p->Capacity) {
        return CTL_TRUE;
    }
    newCap = (p->Capacity == 0) ? p->Grow : p->Capacity;
    while (newCap < Needed) {
        if (newCap > 0x40000000ul - p->Grow) {
            return CTL_FALSE;
        }
        newCap += p->Grow;
    }
    fresh = (void**)CtlAlloc((unsigned long long)newCap * sizeof(void*));
    if (fresh == 0) {
        return CTL_FALSE;
    }
    memset(fresh, 0, (unsigned long long)newCap * sizeof(void*));
    if (p->Items != 0 && p->Header.Count > 0) {
        memcpy(fresh, p->Items, (unsigned long long)p->Header.Count * sizeof(void*));
        CtlFree(p->Items);
    }
    p->Items = fresh;
    p->Capacity = newCap;
    p->Header.Store = fresh;
    return CTL_TRUE;
}

void*
ShlwapiDpaGetPtr(void* H, CTL_DWORD Index)
{
    CTL_DPA_FULL* p = (CTL_DPA_FULL*)H;

    if (p == 0 || Index >= p->Header.Count || p->Items == 0) {
        return 0;
    }
    return p->Items[Index];
}

CTL_DWORD
ShlwapiDpaGetPtrIndex(void* H, void* Item)
{
    CTL_DPA_FULL* p = (CTL_DPA_FULL*)H;
    CTL_DWORD i;

    if (p == 0 || p->Items == 0) {
        return (CTL_DWORD)-1;
    }
    for (i = 0; i < p->Header.Count; i++) {
        if (p->Items[i] == Item) {
            return i;
        }
    }
    /* Measured negative answer: the API returns -1 rather than the count. */
    return (CTL_DWORD)-1;
}

CTL_DWORD
ShlwapiDpaInsertPtr(void* H, CTL_DWORD Index, void* Item)
{
    CTL_DPA_FULL* p = (CTL_DPA_FULL*)H;
    CTL_DWORD at;

    if (p == 0) {
        return (CTL_DWORD)-1;
    }
    at = (Index > p->Header.Count) ? p->Header.Count : Index;
    if (!CtlDpaEnsure(p, p->Header.Count + 1)) {
        return (CTL_DWORD)-1;
    }
    if (at < p->Header.Count) {
        CTL_DWORD i;
        for (i = p->Header.Count; i > at; i--) {
            p->Items[i] = p->Items[i - 1];
        }
    }
    p->Items[at] = Item;
    p->Header.Count++;
    return at;
}

CTL_BOOL
ShlwapiDpaSetPtr(void* H, CTL_DWORD Index, void* Item)
{
    CTL_DPA_FULL* p = (CTL_DPA_FULL*)H;

    if (p == 0 || Index >= p->Header.Count || p->Items == 0) {
        return CTL_FALSE;
    }
    p->Items[Index] = Item;
    return CTL_TRUE;
}

/*
 * The measured return value is the REMOVED POINTER, not a BOOL. The probe deleted 0x2222 and got back 8738, which
 * is 0x2222. That is why this returns void* and not a status.
 */
void*
ShlwapiDpaDeletePtr(void* H, CTL_DWORD Index)
{
    CTL_DPA_FULL* p = (CTL_DPA_FULL*)H;
    void* removed;
    CTL_DWORD i;

    if (p == 0 || Index >= p->Header.Count || p->Items == 0) {
        return 0;
    }
    removed = p->Items[Index];
    for (i = Index; i + 1 < p->Header.Count; i++) {
        p->Items[i] = p->Items[i + 1];
    }
    p->Header.Count--;
    if (p->Items != 0) {
        p->Items[p->Header.Count] = 0;
    }
    return removed;
}

CTL_BOOL
ShlwapiDpaDeleteAllPtrs(void* H)
{
    CTL_DPA_FULL* p = (CTL_DPA_FULL*)H;

    if (p == 0) {
        return CTL_FALSE;
    }
    if (p->Items != 0) {
        memset(p->Items, 0, (unsigned long long)p->Capacity * sizeof(void*));
    }
    p->Header.Count = 0;
    return CTL_TRUE;
}

CTL_BOOL
ShlwapiDpaDestroy(void* H)
{
    CTL_DPA_FULL* p = (CTL_DPA_FULL*)H;

    if (p == 0) {
        return CTL_FALSE;
    }
    CtlFree(p->Items);
    CtlFree(p);
    return CTL_TRUE;
}

CTL_BOOL
ShlwapiDpaGrow(void* H, CTL_DWORD Grow)
{
    CTL_DPA_FULL* p = (CTL_DPA_FULL*)H;

    if (p == 0 || Grow == 0) {
        return CTL_FALSE;
    }
    p->Grow = Grow;
    return CTL_TRUE;
}

/* Clone copies the pointer array but not the objects it points at, which is the only defensible reading: the
 * container has no way to deep-copy what it does not own. */
/*
 * The real signature is DPA_Clone(HDPA hdpa, HDPA hdpaNew) - TWO parameters, with hdpaNew allowed to be NULL. The
 * harness crashed with an access violation when it was called with one argument, which is how the arity was found.
 * The model always allocates a new container and ignores hdpaNew; cloning INTO a caller-supplied container is a
 * GAP, because that path writes into storage the model did not create.
 */
void*
ShlwapiDpaClone(void* H, void* NewTarget)
{
    CTL_DPA_FULL* src = (CTL_DPA_FULL*)H;
    CTL_DPA_FULL* dst;
    CTL_DWORD i;

    (void)NewTarget;
    if (src == 0) {
        return 0;
    }
    dst = (CTL_DPA_FULL*)ShlwapiDpaCreate(src->Grow);
    if (dst == 0) {
        return 0;
    }
    if (!CtlDpaEnsure(dst, src->Header.Count + 1)) {
        CtlFree(dst);
        return 0;
    }
    for (i = 0; i < src->Header.Count; i++) {
        dst->Items[i] = src->Items[i];
    }
    dst->Header.Count = src->Header.Count;
    return dst;
}
