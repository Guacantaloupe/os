OUTPUT_FORMAT(elf64-littleaarch64)
OUTPUT_ARCH(aarch64)
ENTRY(aarch64_entry)

PHDRS
{
    text PT_LOAD FLAGS(0x05);
    rodata PT_LOAD FLAGS(0x04);
    data PT_LOAD FLAGS(0x06);
}

SECTIONS
{
    KERNEL_VMA = 0xffffffff80000000;
    KERNEL_LMA = 0x200000;
    . = KERNEL_VMA;
    .text : AT(KERNEL_LMA) { *(.text .text.*) } :text
    . = ALIGN(4096);
    .rodata : AT(KERNEL_LMA + (ADDR(.rodata) - KERNEL_VMA)) { *(.rodata .rodata.*) } :rodata
    . = ALIGN(4096);
    .data : AT(KERNEL_LMA + (ADDR(.data) - KERNEL_VMA)) {
        KEEP(*(.requests_start))
        KEEP(*(.requests))
        KEEP(*(.requests_end))
        *(.data .data.*)
    } :data
    .bss : AT(KERNEL_LMA + (ADDR(.bss) - KERNEL_VMA)) { *(.bss .bss.*) *(COMMON) } :data
    . = ALIGN(4096);
    /DISCARD/ : { *(.eh_frame*) *(.note .note.*) *(.interp) *(.dynamic) *(.dynsym) *(.dynstr) *(.rela*) }
}
