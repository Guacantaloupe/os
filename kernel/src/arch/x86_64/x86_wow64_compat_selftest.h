#ifndef KERNEL_X86_WOW64_COMPAT_SELFTEST_H
#define KERNEL_X86_WOW64_COMPAT_SELFTEST_H

/* Ring-3 Linux ABI self-test for the kernel surface Wine's new WoW64 needs:
 * int 0x80 modify_ldt from 64-bit code with a low 32-bit stack, LDT FS use,
 * a CS=0x23 synchronous exception delivered through a 64-bit rt_sigframe, and
 * rt_sigreturn restoring CS/EIP/ESP/RAX/FS and the alternate stack. Logs PASS
 * markers and panics on mismatch. */
void x86_wow64_compat_selftest(void);

#endif
