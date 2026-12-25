/*
 * Raw user payload for the x86-64 -> 32-bit compatibility selftest.
 *
 * User layout filled by the kernel harness:
 *   0x400000 code page (this blob)
 *   0x500000 data page
 *   0x5ff000 main stack page (top 0x600000)
 *   0x6ff000 alternate signal stack page (top 0x700000)
 *
 * The 64-bit start path installs a 64-bit SIGTRAP handler and altstack,
 * performs Wine's int 0x80 modify_ldt(0x11) call from 64-bit mode with a
 * low 32-bit stack, then IRETQs to CS=0x23. The compat code loads an LDT FS
 * selector and executes INT3. The 64-bit handler verifies the saved
 * EIP/ESP/CS/SS/FS state, redirects the saved EIP, and returns via
 * rt_sigreturn. The compat continuation checks that EIP, RAX, FS and CS were
 * restored and exits.
 */

    .intel_syntax noprefix
    .section .rodata

    .code64
    .globl x86_wow64_compat_payload_blob
x86_wow64_compat_payload_blob:

start64:
    /* struct sigaction { handler, flags, restorer, mask } at 0x500100. */
    lea rax, [rip + sig_handler]
    mov qword ptr [0x500100], rax
    mov qword ptr [0x500108], 0x1c000004 /* SA_SIGINFO|RESTORER|ONSTACK|RESTART */
    lea rax, [rip + sig_restorer]
    mov qword ptr [0x500110], rax
    mov qword ptr [0x500118], 0
    mov eax, 13                 /* rt_sigaction(SIGTRAP,...) */
    mov edi, 5
    mov esi, 0x500100
    xor edx, edx
    mov r10d, 8
    syscall
    mov dword ptr [0x5001a0], eax
    test eax, eax
    jne start64_fail

    /* stack_t at 0x500140: sp=0x6ff000, flags=0, size=0x1000. */
    mov qword ptr [0x500140], 0x6ff000
    mov dword ptr [0x500148], 0
    mov qword ptr [0x500150], 0x1000
    mov eax, 131                /* sigaltstack */
    mov edi, 0x500140
    xor esi, esi
    syscall
    mov dword ptr [0x5001a4], eax
    test eax, eax
    jne start64_fail

    /* Wine's 64-bit signal handler reaches the TEB through GS.base. Set it
     * below and verify it survives compat signal delivery and rt_sigreturn. */
    mov eax, 158                /* arch_prctl */
    mov edi, 0x1001             /* ARCH_SET_GS */
    mov esi, 0x500000
    syscall
    mov dword ptr [0x5001b4], eax
    test eax, eax
    jne start64_fail

    /* struct user_desc at 0x500180: entry 1, base=data page, 4 KiB limit,
     * 32-bit present data segment with AVL/useable set. */
    mov dword ptr [0x500180], 1
    mov dword ptr [0x500184], 0x500000
    mov dword ptr [0x500188], 0xfff
    mov dword ptr [0x50018c], 0x41
    /* Wine's alloc_fs_sel/modify_ldt helpers use int 0x80 from 64-bit mode
     * with a low 32-bit stack. */
    mov r12, rsp
    mov esp, 0x5ff800
    mov eax, 123                /* i386 modify_ldt */
    mov ebx, 0x11               /* new-mode write */
    mov ecx, 0x500180
    mov edx, 16
    int 0x80
    mov rsp, r12
    mov dword ptr [0x5001a8], eax
    test eax, eax
    jne start64_fail

    /* Exercise the read path as well: modify_ldt(func=0, buf, 16) returns
     * entries 0 and 1. Entry 1 is the selector installed below. */
    mov r12, rsp
    mov esp, 0x5ff800
    mov eax, 123
    xor ebx, ebx
    mov ecx, 0x5001c0
    mov edx, 16
    int 0x80
    mov rsp, r12
    mov dword ptr [0x5001ac], eax

    /* Enter compatibility mode at CS=0x23 with a 32-bit stack. */
    lea rax, [rip + compat_entry]
    push 0x2b
    push 0x5ff800
    push 0x202
    push 0x23
    push rax
    iretq

start64_fail:
    mov dword ptr [0x5001b0], 0x0bad0001
    mov eax, 60                 /* exit(1) */
    mov edi, 1
    syscall

    .code64
sig_handler:
    /* RDI=signal, RSI=siginfo, RDX=ucontext (signal-frame-relative). */
    mov r8, rdx
    movzx eax, word ptr [r8 + 184]   /* ucontext->mcontext.cs */
    mov dword ptr [0x500000], eax
    movzx eax, word ptr [r8 + 190]   /* ss */
    mov dword ptr [0x500004], eax
    movzx eax, word ptr [r8 + 188]   /* fs */
    mov dword ptr [0x500008], eax
    movzx eax, word ptr [r8 + 186]   /* gs */
    mov dword ptr [0x50000c], eax
    mov eax, dword ptr [r8 + 168]    /* saved RIP (low) */
    mov dword ptr [0x500010], eax
    mov eax, dword ptr [r8 + 160]    /* saved RSP (low) */
    mov dword ptr [0x500014], eax
    mov eax, dword ptr [r8 + 144]    /* saved RAX */
    mov dword ptr [0x500018], eax
    mov dword ptr [0x50001c], 0x48484848
    /* The handler runs with GS.base = thread->gs_base (the Wine TEB). */
    mov r10d, 0x50
    mov eax, dword ptr gs:[r10]
    mov dword ptr [0x500030], eax
    mov r10d, 0x54
    mov dword ptr gs:[r10], 0x66667777
    /* Redirect only the compat context's saved RIP; the handler itself runs
     * as 64-bit code and returns through the restorer. */
    lea rax, [rip + compat_redirect]
    mov qword ptr [r8 + 168], rax
    mov qword ptr [r8 + 144], 0x12345678
    ret

sig_restorer:
    mov eax, 15                 /* rt_sigreturn */
    syscall
    mov eax, 60                 /* failure fallback */
    mov edi, 1
    syscall

    .code32
compat_entry:
    xor eax, eax
    mov ax, 0x0f                /* LDT entry 1, TI=1, RPL=3 */
    mov fs, ax
    mov dword ptr fs:[0x40], 0x11223344
    mov dword ptr fs:[0x44], 0x55667788
    mov dword ptr [0x500020], 0x51515151
    mov dword ptr [0x500050], 0x1234abcd
    int3
compat_after_int3:
    mov dword ptr [0x500024], 0xdead0001
compat_redirect:
    mov dword ptr fs:[0x48], 0x77777777
    mov dword ptr [0x500028], eax
    mov dword ptr [0x50002c], 0x33333333
    /* The kernel reads the result page while this thread is still alive; do
     * not exit until it has published the release flag. */
    mov dword ptr [0x500034], 0xc0de00d1
compat_wait_release:
    cmp dword ptr [0x500038], 0
    je compat_wait_release
    mov eax, 1                  /* i386 exit */
    xor ebx, ebx
    int 0x80
compat_spin:
    jmp compat_spin

    .code64
    .globl x86_wow64_compat_payload_blob_end
x86_wow64_compat_payload_blob_end:
