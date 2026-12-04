typedef unsigned long long win_size_t;

/* The MSVC ABI uses this marker when a module contains floating-point code.
 * It carries no runtime state, but must be defined when linking the freestanding
 * CRT without the toolchain's default libraries. */
int _fltused = 0;

extern void *GetProcessHeap(void);
extern void *HeapAlloc(void *heap, unsigned int flags, win_size_t bytes);
extern int HeapFree(void *heap, unsigned int flags, void *memory);

void *malloc(win_size_t bytes) {
    return HeapAlloc(GetProcessHeap(), 0, bytes);
}

void free(void *memory) {
    if (memory) (void)HeapFree(GetProcessHeap(), 0, memory);
}
