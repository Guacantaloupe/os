OUTPUT_FORMAT(elf64-littleaarch64)
OUTPUT_ARCH(aarch64)
ENTRY(_os_app_start)

SECTIONS
{
    . = 0x400000;
    .text : {
        *(.text.startup)
        *(.text .text.*)
    }
    . = ALIGN(4096);
    .rodata : { *(.rodata .rodata.*) }
    . = ALIGN(4096);
    .data : { *(.data .data.*) }
    . = ALIGN(4096);
    .bss : { *(.bss .bss.*) *(COMMON) }
    /DISCARD/ : {
        *(.eh_frame*) *(.note .note.*) *(.interp) *(.dynamic)
        *(.dynsym) *(.dynstr) *(.got*) *(.rela*)
    }
}
