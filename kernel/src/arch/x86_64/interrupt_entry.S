/* Clear user-controlled DF before entering any C interrupt handler. The
 * hardware frame retains the original flags, which IRETQ restores. */
    .intel_syntax noprefix
    .text

    .macro ISR_ENTRY entry, handler, cs_offset
    .globl \entry
\entry:
    test byte ptr [rsp + \cs_offset], 3
    jz 1f
    swapgs                  /* user-origin exception: kernel GS is active */
1:
    pushfq
    and qword ptr [rsp], -262145 /* clear AC before any C code */
    popfq
    cld
    jmp \handler
    .endm

    /* NMI can arrive in a SWAPGS window, so its handler is GS-independent. */
    .macro ISR_NMI_ENTRY entry, handler
    .globl \entry
\entry:
    pushfq
    and qword ptr [rsp], -262145
    popfq
    cld
    jmp \handler
    .endm

    ISR_ENTRY isr_divide_error_entry, isr_divide_error_c, 8
    ISR_ENTRY isr_debug_entry, isr_debug_c, 8
    ISR_NMI_ENTRY isr_nmi_entry, isr_nmi_c
    ISR_ENTRY isr_unexpected_interrupt_entry, isr_unexpected_interrupt_c, 8
    ISR_ENTRY isr_breakpoint_entry, isr_breakpoint_c, 8
    ISR_ENTRY isr_overflow_entry, isr_overflow_c, 8
    ISR_ENTRY isr_bound_range_entry, isr_bound_range_c, 8
    ISR_ENTRY isr_invalid_opcode_entry, isr_invalid_opcode_c, 8
    ISR_ENTRY isr_device_not_available_entry, isr_device_not_available_c, 8
    ISR_ENTRY isr_double_fault_entry, isr_double_fault_c, 16
    ISR_ENTRY isr_machine_check_entry, isr_machine_check_c, 8
    ISR_ENTRY isr_invalid_tss_entry, isr_invalid_tss_c, 16
    ISR_ENTRY isr_segment_not_present_entry, isr_segment_not_present_c, 16
    ISR_ENTRY isr_stack_segment_entry, isr_stack_segment_c, 16
    ISR_ENTRY isr_general_protection_entry, isr_general_protection_c, 16
    ISR_ENTRY isr_page_fault_entry, isr_page_fault_c, 16
    ISR_ENTRY isr_x87_entry, isr_x87_c, 8
    ISR_ENTRY isr_alignment_check_entry, isr_alignment_check_c, 16
    ISR_ENTRY isr_simd_entry, isr_simd_c, 8
    ISR_ENTRY isr_control_protection_entry, isr_control_protection_c, 16
    ISR_ENTRY isr_virtualization_entry, isr_virtualization_c, 8
    ISR_ENTRY isr_vmm_communication_entry, isr_vmm_communication_c, 16
    ISR_ENTRY isr_security_exception_entry, isr_security_exception_c, 16

    ISR_ENTRY isr_reschedule_entry, isr_reschedule_c, 8
    ISR_ENTRY isr_timer_entry, isr_timer_c, 8
    ISR_ENTRY isr_spurious_entry, isr_spurious_c, 8
    ISR_ENTRY acpi_os_irq_entry_0, acpi_os_irq_interrupt_0, 8
    ISR_ENTRY acpi_os_irq_entry_1, acpi_os_irq_interrupt_1, 8
    ISR_ENTRY acpi_os_irq_entry_2, acpi_os_irq_interrupt_2, 8
    ISR_ENTRY acpi_os_irq_entry_3, acpi_os_irq_interrupt_3, 8
    ISR_ENTRY acpi_os_irq_entry_4, acpi_os_irq_interrupt_4, 8
    ISR_ENTRY acpi_os_irq_entry_5, acpi_os_irq_interrupt_5, 8
    ISR_ENTRY acpi_os_irq_entry_6, acpi_os_irq_interrupt_6, 8
    ISR_ENTRY acpi_os_irq_entry_7, acpi_os_irq_interrupt_7, 8

    .section .rodata
    .globl acpi_os_irq_stub_table
acpi_os_irq_stub_table:
    .quad acpi_os_irq_entry_0
    .quad acpi_os_irq_entry_1
    .quad acpi_os_irq_entry_2
    .quad acpi_os_irq_entry_3
    .quad acpi_os_irq_entry_4
    .quad acpi_os_irq_entry_5
    .quad acpi_os_irq_entry_6
    .quad acpi_os_irq_entry_7
