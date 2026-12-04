__declspec(dllimport) int pe_smoke_dll_export(int value);
__declspec(dllimport) int pe_smoke_dll_export_twice(int value);
__declspec(dllimport) int pe_smoke_dll_export_ordinal(int value);

static void pe_smoke_relocation_anchor(void) {
    __asm__ volatile("nop");
}

__attribute__((used)) void (* volatile pe_smoke_relocation_probe)(void) =
    pe_smoke_relocation_anchor;

__declspec(dllexport) volatile unsigned long long pe_smoke_result = 0;

__attribute__((naked)) void pe_smoke_entry(void) {
    __asm__ volatile(
        "subq $40, %rsp\n\t"
        "movl $20, %ecx\n\t"
        "callq pe_smoke_dll_export\n\t"
        "movl %eax, %ecx\n\t"
        "callq pe_smoke_dll_export_twice\n\t"
        "movl %eax, %ecx\n\t"
        "callq pe_smoke_dll_export_ordinal\n\t"
        "addq $40, %rsp\n\t"
        "movq %rax, pe_smoke_result(%rip)\n\t"
        "1: pause\n\t"
        "jmp 1b\n\t");
}
