#ifndef KERNEL_IO_H
#define KERNEL_IO_H

#include <stdint.h>

#if defined(__aarch64__)

static inline uint64_t arch_irq_save(void) {
    uint64_t daif;
    __asm__ volatile("mrs %0, daif\n\tmsr daifset, #2" : "=r"(daif) :: "memory");
    return daif;
}
static inline void arch_irq_restore(uint64_t daif) {
    __asm__ volatile("msr daif, %0" :: "r"(daif) : "memory");
}
static inline void cpu_halt(void) { __asm__ volatile("wfi" ::: "memory"); }
static inline void interrupts_enable(void) { __asm__ volatile("msr daifclr, #2" ::: "memory"); }
static inline void interrupts_disable(void) { __asm__ volatile("msr daifset, #2" ::: "memory"); }
static inline void cpu_pause(void) { __asm__ volatile("yield" ::: "memory"); }
static inline void arch_set_address_space(uint64_t root) {
    __asm__ volatile("msr ttbr0_el1, %0\n\tisb\n\tdsb ish\n\ttlbi vmalle1is\n\tdsb ish\n\tisb" :: "r"(root) : "memory");
}

#else

static inline void outb(uint16_t port, uint8_t value) {
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline void outw(uint16_t port, uint16_t value) {
    __asm__ volatile("outw %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline uint16_t inw(uint16_t port) {
    uint16_t value;
    __asm__ volatile("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void outl(uint16_t port, uint32_t value) {
    __asm__ volatile("outl %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint32_t inl(uint16_t port) {
    uint32_t value;
    __asm__ volatile("inl %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

static inline void wrmsr(uint32_t msr, uint64_t value) {
    __asm__ volatile("wrmsr" : : "c"(msr), "a"((uint32_t)value), "d"((uint32_t)(value >> 32)));
}

static inline void cpu_halt(void) {
    __asm__ volatile("hlt");
}

static inline void interrupts_enable(void) {
    __asm__ volatile("sti");
}

static inline void interrupts_disable(void) {
    __asm__ volatile("cli");
}
static inline uint64_t arch_irq_save(void) {
    uint64_t flags;
    __asm__ volatile("pushfq\n\tpop %0\n\tcli" : "=r"(flags) :: "memory");
    return flags;
}
static inline void arch_irq_restore(uint64_t flags) {
    if (flags & 0x200) __asm__ volatile("sti" ::: "memory");
}
static inline void cpu_pause(void) { __asm__ volatile("pause"); }
static inline void arch_set_address_space(uint64_t root) {
    __asm__ volatile("mov %0, %%cr3" :: "r"(root) : "memory");
}

#endif

#endif
