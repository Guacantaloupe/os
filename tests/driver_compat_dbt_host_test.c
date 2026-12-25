#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver_compat_dbt.h"

static driver_compat_x64_instance_t *new_instance(void) {
    return (driver_compat_x64_instance_t *)calloc(1U, sizeof(driver_compat_x64_instance_t));
}

static int fail(const char *name, const char *reason) {
    fprintf(stderr, "FAIL %s: %s\n", name, reason);
    return 1;
}

static int run_to_halt(driver_compat_x64_instance_t *instance) {
    for (uint32_t step = 0; step < 128U; ++step) {
        driver_compat_x64_step_t result = driver_compat_x64_step(instance);
        if (result == DRIVER_COMPAT_X64_STEP_HALTED) return 0;
        if (result != DRIVER_COMPAT_X64_STEP_BLOCK) return -1;
    }
    return -1;
}

static int test_arithmetic_branch(void) {
    static const uint8_t code[] = {
        0xB8, 0x02, 0x00, 0x00, 0x00,       /* mov eax,2 */
        0x83, 0xC0, 0x03,                   /* add eax,3 */
        0x83, 0xF8, 0x05,                   /* cmp eax,5 */
        0x74, 0x06,                         /* jz taken */
        0xBB, 0x01, 0x00, 0x00, 0x00, 0xC3,
        0xBB, 0x02, 0x00, 0x00, 0x00, 0xC3,
    };
    const char *name = "arithmetic-and-conditional-branch";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result != 0 || run_to_halt(instance) != 0 ||
        instance->gpr[DRIVER_COMPAT_X64_RAX] != 5U ||
        instance->gpr[DRIVER_COMPAT_X64_RBX] != 2U) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "wrong result or guest did not halt cleanly");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS arithmetic-and-conditional-branch");
    return 0;
}

static int test_push_pop_flags_direction_flag(void) {
    static const uint8_t code[] = {
        0x48, 0xB8, 0x02, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x50,                   /* push rax: IF | DF | fixed bit */
        0x9D,                   /* popfq: set modeled IF and DF */
        0x9C,                   /* pushfq: capture modeled flags */
        0x5B,                   /* pop rbx */
        0x48, 0xB8, 0x02, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x50,                   /* push rax: IF | fixed bit, clear DF */
        0x9D,                   /* popfq: clear DF */
        0x9C,                   /* pushfq: capture restored flags */
        0x59,                   /* pop rcx */
        0xC3,
    };
    const char *name = "pushfq-popfq-direction-flag";
    const uint64_t direction_flag = UINT64_C(1) << 10U;
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result != 0 || run_to_halt(instance) != 0 ||
        !(instance->gpr[DRIVER_COMPAT_X64_RBX] & direction_flag) ||
        (instance->gpr[DRIVER_COMPAT_X64_RCX] & direction_flag) ||
        (instance->rflags & direction_flag) ||
        !(instance->rflags & DRIVER_COMPAT_X64_RFLAGS_IF) ||
        (instance->rflags & (UINT64_C(3) << 12U))) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "DF did not round-trip while privileged bits stayed masked");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS pushfq-popfq-direction-flag");
    return 0;
}

static int test_shift_counts_at_or_above_operand_width(void) {
    static const uint8_t code[] = {
        0x48, 0xB8, 0x03, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x50, 0x9D,             /* Seed IF and CF; keep other flags clear. */
        0xB0, 0x81,             /* mov al,0x81 */
        0xB1, 0x00,             /* mov cl,0 */
        0xD2, 0xE0,             /* shl al,cl: zero count preserves value/flags */
        0x41, 0x88, 0xC0,       /* mov r8b,al */
        0x9C, 0x5E,             /* pushfq; pop rsi */
        0xB1, 0x08,             /* mov cl,8 */
        0xD2, 0xE0,             /* shl al,cl: count equals 8-bit width */
        0x88, 0xC2,             /* mov dl,al */
        0x9C, 0x5B,             /* pushfq; pop rbx */
        0xB0, 0x80,             /* mov al,0x80 */
        0xB1, 0x09,             /* mov cl,9 */
        0xD2, 0xF8,             /* sar al,cl: count exceeds 8-bit width */
        0x41, 0x88, 0xC1,       /* mov r9b,al */
        0x9C, 0x5F,             /* pushfq; pop rdi */
        0xB0, 0x7F,             /* mov al,0x7f */
        0xD2, 0xF8,             /* sar al,cl: positive sign clears carry */
        0x9C, 0x59,             /* pushfq; pop rcx */
        0xC3,
    };
    const char *name = "shift-count-at-or-above-width";
    const uint64_t cf = UINT64_C(1) << 0U;
    const uint64_t zf = UINT64_C(1) << 6U;
    const uint64_t sf = UINT64_C(1) << 7U;
    const uint64_t iflag = DRIVER_COMPAT_X64_RFLAGS_IF;
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 128U);
    int run_result = result == 0 ? run_to_halt(instance) : -1;
    if (result != 0 || run_result != 0 ||
        (instance->gpr[DRIVER_COMPAT_X64_R8] & 0xFFU) != 0x81U ||
        (instance->gpr[DRIVER_COMPAT_X64_RSI] & (cf | zf | iflag)) !=
            (cf | iflag) ||
        (instance->gpr[DRIVER_COMPAT_X64_RDX] & 0xFFU) != 0U ||
        (instance->gpr[DRIVER_COMPAT_X64_RBX] & (cf | zf | iflag)) !=
            (cf | zf | iflag) ||
        (instance->gpr[DRIVER_COMPAT_X64_R9] & 0xFFU) != 0xFFU ||
        (instance->gpr[DRIVER_COMPAT_X64_RDI] & (cf | sf | iflag)) !=
            (cf | sf | iflag) ||
        (instance->gpr[DRIVER_COMPAT_X64_RDI] & zf) ||
        !(instance->gpr[DRIVER_COMPAT_X64_RDI] & iflag) ||
        (instance->gpr[DRIVER_COMPAT_X64_RAX] & 0xFFU) != 0U ||
        (instance->gpr[DRIVER_COMPAT_X64_RCX] & (cf | zf | sf | iflag)) !=
            (zf | iflag)) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "masked shift count, result, or modeled flags mismatch");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS shift-count-at-or-above-width");
    return 0;
}

static int test_rotate_masked_vs_effective_count(void) {
    static const uint8_t rol_full_width[] = {
        0x66, 0xB9, 0x10, 0x00, /* mov cx,16 */
        0x66, 0xD3, 0xC0,       /* rol ax,cl */
    };
    static const uint8_t rol_width_plus_one[] = {
        0x66, 0xB9, 0x11, 0x00, /* mov cx,17: effective count is 1 */
        0x66, 0xD3, 0xC0,       /* rol ax,cl */
    };
    static const uint8_t ror_width_plus_one[] = {
        0x66, 0xB9, 0x11, 0x00, /* mov cx,17: effective count is 1 */
        0x66, 0xD3, 0xC8,       /* ror ax,cl */
    };
    const char *name = "rotate-masked-vs-effective-count";
    const uint64_t carry = UINT64_C(1) << 0U;
    const uint64_t overflow = UINT64_C(1) << 11U;
    const uint64_t interrupt = UINT64_C(1) << 9U;
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");

    int result = driver_compat_x64_init(instance, rol_full_width,
                                        sizeof(rol_full_width), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result == 0) {
        instance->gpr[DRIVER_COMPAT_X64_RAX] = 0x8001U;
        instance->rflags = DRIVER_COMPAT_X64_RFLAGS_FIXED1 |
                           interrupt | overflow;
    }
    if (result != 0 || driver_compat_x64_step(instance) !=
            DRIVER_COMPAT_X64_STEP_BLOCK ||
        (instance->gpr[DRIVER_COMPAT_X64_RAX] & 0xFFFFU) != 0x8001U ||
        (instance->rflags & (carry | overflow | interrupt)) !=
            (carry | overflow | interrupt)) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "ROL by operand width missed CF or changed OF");
    }

    driver_compat_x64_destroy(instance);
    memset(instance, 0, sizeof(*instance));
    result = driver_compat_x64_init(instance, rol_width_plus_one,
                                    sizeof(rol_width_plus_one), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result == 0) {
        instance->gpr[DRIVER_COMPAT_X64_RAX] = 0xC000U;
        instance->rflags = DRIVER_COMPAT_X64_RFLAGS_FIXED1 |
                           interrupt | overflow;
    }
    if (result != 0 || driver_compat_x64_step(instance) !=
            DRIVER_COMPAT_X64_STEP_BLOCK ||
        (instance->gpr[DRIVER_COMPAT_X64_RAX] & 0xFFFFU) != 0x8001U ||
        (instance->rflags & (carry | overflow | interrupt)) !=
            (carry | overflow | interrupt)) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "ROL width-plus-one result or undefined OF mismatch");
    }

    driver_compat_x64_destroy(instance);
    memset(instance, 0, sizeof(*instance));
    result = driver_compat_x64_init(instance, ror_width_plus_one,
                                    sizeof(ror_width_plus_one), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result == 0) {
        instance->gpr[DRIVER_COMPAT_X64_RAX] = 0x0001U;
        instance->rflags = DRIVER_COMPAT_X64_RFLAGS_FIXED1 | interrupt;
    }
    if (result != 0 || driver_compat_x64_step(instance) !=
            DRIVER_COMPAT_X64_STEP_BLOCK ||
        (instance->gpr[DRIVER_COMPAT_X64_RAX] & 0xFFFFU) != 0x8000U ||
        (instance->rflags & (carry | overflow | interrupt)) !=
            (carry | interrupt)) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "ROR width-plus-one result or undefined OF mismatch");
    }

    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS rotate-masked-vs-effective-count");
    return 0;
}

static int test_cld_std_and_rep_movsb_backward(void) {
    uint8_t code[] = {
        0x48, 0xB8, 0x43, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x50, 0x9D,             /* Seed IF, ZF, and CF; keep DF clear. */
        0xBE, 0, 0, 0, 0,       /* mov esi, source */
        0xBF, 0, 0, 0, 0,       /* mov edi, destination */
        0xB9, 3, 0, 0, 0,       /* mov ecx,3 */
        0xFD,                   /* std */
        0x9C, 0x5B,             /* pushfq; pop rbx */
        0xF3, 0xA4,             /* rep movsb (copies from high to low) */
        0xFC,                   /* cld */
        0xBF, 0, 0, 0, 0,       /* mov edi, second destination */
        0xB9, 3, 0, 0, 0,       /* mov ecx,3 */
        0xB0, 0x5A,             /* mov al,0x5a */
        0xFD,                   /* std */
        0xF3, 0xAA,             /* rep stosb (fills from high to low) */
        0xFC,                   /* cld */
        0x9C, 0x5F,             /* pushfq; pop rdi */
        0xC3,
    };
    static const uint8_t data[] = {
        0xA1, 0xB2, 0xC3,       /* source */
        0, 0, 0, 0, 0,          /* gap */
        0, 0, 0,                /* first destination */
        0, 0, 0, 0, 0,          /* gap */
        0, 0, 0,                /* second destination */
    };
    static const uint8_t expected[] = {0xA1, 0xB2, 0xC3};
    static const uint8_t expected_fill[] = {0x5A, 0x5A, 0x5A};
    const char *name = "cld-std-rep-movs-backward";
    const uint32_t data_base = (uint32_t)sizeof(code);
    uint32_t source_pointer = data_base + 2U;
    uint32_t destination = data_base + 8U;
    uint32_t destination_pointer = destination + 2U;
    uint32_t fill_destination = data_base + 16U;
    uint32_t fill_pointer = fill_destination + 2U;
    uint8_t copied[sizeof(expected)] = {0};
    uint8_t filled[sizeof(expected_fill)] = {0};
    const uint64_t direction_flag = UINT64_C(1) << 10U;
    const uint64_t arithmetic_if_mask = (UINT64_C(1) << 0U) |
        (UINT64_C(1) << 6U) | DRIVER_COMPAT_X64_RFLAGS_IF;
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    code[13] = (uint8_t)source_pointer;
    code[14] = (uint8_t)(source_pointer >> 8U);
    code[15] = (uint8_t)(source_pointer >> 16U);
    code[16] = (uint8_t)(source_pointer >> 24U);
    code[18] = (uint8_t)destination_pointer;
    code[19] = (uint8_t)(destination_pointer >> 8U);
    code[20] = (uint8_t)(destination_pointer >> 16U);
    code[21] = (uint8_t)(destination_pointer >> 24U);
    code[34] = (uint8_t)fill_pointer;
    code[35] = (uint8_t)(fill_pointer >> 8U);
    code[36] = (uint8_t)(fill_pointer >> 16U);
    code[37] = (uint8_t)(fill_pointer >> 24U);
    int result = driver_compat_x64_init(instance, code, sizeof(code),
                                        data, sizeof(data));
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 128U);
    int run_result = result == 0 ? run_to_halt(instance) : -1;
    int copy_result = run_result == 0
        ? driver_compat_x64_guest_copy_from(
              instance, destination, copied, sizeof(copied))
        : -1;
    int fill_result = run_result == 0
        ? driver_compat_x64_guest_copy_from(
              instance, fill_destination, filled, sizeof(filled))
        : -1;
    if (result != 0 || run_result != 0 ||
        !(instance->gpr[DRIVER_COMPAT_X64_RBX] & direction_flag) ||
        (instance->gpr[DRIVER_COMPAT_X64_RBX] & arithmetic_if_mask) !=
            arithmetic_if_mask ||
        (instance->gpr[DRIVER_COMPAT_X64_RDI] & direction_flag) ||
        (instance->gpr[DRIVER_COMPAT_X64_RDI] & arithmetic_if_mask) !=
            arithmetic_if_mask ||
        (instance->rflags & direction_flag) ||
        instance->rflags != (DRIVER_COMPAT_X64_RFLAGS_FIXED1 |
                             arithmetic_if_mask) ||
        copy_result != 0 ||
        memcmp(copied, expected, sizeof(expected)) != 0 ||
        fill_result != 0 ||
        memcmp(filled, expected_fill, sizeof(expected_fill)) != 0) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "DF or backward REP MOVSB behavior mismatch");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS cld-std-rep-movs-backward");
    return 0;
}

static int test_rep_scasb_prefix_direction_and_limits(void) {
    static const uint8_t repe_code[] = {0xF3, 0xAE, 0xC3};
    static const uint8_t repe_data[] = {0x41, 0x41, 0x42, 0x41};
    static const uint8_t repne_code[] = {0xF2, 0xAE, 0xC3};
    static const uint8_t repne_data[] = {0x11, 0x22, 0x41, 0x33};
    static const uint8_t backward_data[] = {0x41, 0x42, 0x41};
    static const uint8_t byte_data[] = {0x41, 0x41, 0x41};
    const char *name = "rep-scasb-prefix-direction-and-limits";
    const uint64_t if_df = (UINT64_C(1) << 9U) | (UINT64_C(1) << 10U);
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");

    int result = driver_compat_x64_init(instance, repe_code,
                                        sizeof(repe_code), repe_data,
                                        sizeof(repe_data));
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result == 0) {
        instance->gpr[DRIVER_COMPAT_X64_RAX] = 0x41U;
        instance->gpr[DRIVER_COMPAT_X64_RDI] = sizeof(repe_code);
        instance->gpr[DRIVER_COMPAT_X64_RCX] = 4U;
        instance->rflags = DRIVER_COMPAT_X64_RFLAGS_FIXED1 | if_df;
        instance->rflags &= ~ (UINT64_C(1) << 10U);
    }
    if (result != 0 || driver_compat_x64_step(instance) !=
            DRIVER_COMPAT_X64_STEP_BLOCK || instance->rip != 2U ||
        instance->gpr[DRIVER_COMPAT_X64_RDI] != sizeof(repe_code) + 3U ||
        instance->gpr[DRIVER_COMPAT_X64_RCX] != 1U ||
        (instance->rflags & ((UINT64_C(1) << 9U) |
                             (UINT64_C(1) << 10U) |
                             (UINT64_C(1) << 6U))) !=
            (UINT64_C(1) << 9U) ||
        (instance->rflags & ((UINT64_C(1) << 0U) |
                             (UINT64_C(1) << 2U) |
                             (UINT64_C(1) << 4U) |
                             (UINT64_C(1) << 7U) |
                             (UINT64_C(1) << 11U))) !=
            ((UINT64_C(1) << 0U) | (UINT64_C(1) << 2U) |
             (UINT64_C(1) << 4U) | (UINT64_C(1) << 7U))) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "F3 did not stop at first mismatch with CMP flags");
    }

    driver_compat_x64_destroy(instance);
    memset(instance, 0, sizeof(*instance));
    result = driver_compat_x64_init(instance, repne_code,
                                    sizeof(repne_code), repne_data,
                                    sizeof(repne_data));
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result == 0) {
        instance->gpr[DRIVER_COMPAT_X64_RAX] = 0x41U;
        instance->gpr[DRIVER_COMPAT_X64_RDI] = sizeof(repne_code);
        instance->gpr[DRIVER_COMPAT_X64_RCX] = 4U;
    }
    if (result != 0 || driver_compat_x64_step(instance) !=
            DRIVER_COMPAT_X64_STEP_BLOCK ||
        instance->gpr[DRIVER_COMPAT_X64_RDI] != sizeof(repne_code) + 3U ||
        instance->gpr[DRIVER_COMPAT_X64_RCX] != 1U ||
        !(instance->rflags & (UINT64_C(1) << 6U))) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "F2 did not stop on first match");
    }

    driver_compat_x64_destroy(instance);
    memset(instance, 0, sizeof(*instance));
    result = driver_compat_x64_init(instance, repe_code,
                                    sizeof(repe_code), backward_data,
                                    sizeof(backward_data));
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result == 0) {
        instance->gpr[DRIVER_COMPAT_X64_RAX] = 0x41U;
        instance->gpr[DRIVER_COMPAT_X64_RDI] = sizeof(repe_code) + 2U;
        instance->gpr[DRIVER_COMPAT_X64_RCX] = 3U;
        instance->rflags |= UINT64_C(1) << 10U;
    }
    if (result != 0 || driver_compat_x64_step(instance) !=
            DRIVER_COMPAT_X64_STEP_BLOCK ||
        instance->gpr[DRIVER_COMPAT_X64_RDI] != sizeof(repe_code) ||
        instance->gpr[DRIVER_COMPAT_X64_RCX] != 1U ||
        (instance->rflags & ((UINT64_C(1) << 9U) |
                             (UINT64_C(1) << 10U) |
                             (UINT64_C(1) << 6U))) !=
            ((UINT64_C(1) << 9U) | (UINT64_C(1) << 10U))) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "backward F3 scan or flags mismatch");
    }

    driver_compat_x64_destroy(instance);
    memset(instance, 0, sizeof(*instance));
    result = driver_compat_x64_init(instance, repe_code,
                                    sizeof(repe_code), byte_data,
                                    sizeof(byte_data));
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result == 0) {
        instance->gpr[DRIVER_COMPAT_X64_RAX] = 0x41U;
        instance->gpr[DRIVER_COMPAT_X64_RDI] = UINT64_MAX;
        instance->gpr[DRIVER_COMPAT_X64_RCX] = 0U;
        instance->rflags = DRIVER_COMPAT_X64_RFLAGS_FIXED1 |
                           (UINT64_C(1) << 9U) | (UINT64_C(1) << 0U);
    }
    if (result != 0 || driver_compat_x64_step(instance) !=
            DRIVER_COMPAT_X64_STEP_BLOCK ||
        instance->gpr[DRIVER_COMPAT_X64_RDI] != UINT64_MAX ||
        instance->gpr[DRIVER_COMPAT_X64_RCX] != 0U ||
        instance->rflags != (DRIVER_COMPAT_X64_RFLAGS_FIXED1 |
                             (UINT64_C(1) << 9U) | (UINT64_C(1) << 0U))) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "zero-count scan accessed data or changed state");
    }

    driver_compat_x64_destroy(instance);
    memset(instance, 0, sizeof(*instance));
    result = driver_compat_x64_init(instance, repe_code,
                                    sizeof(repe_code), byte_data,
                                    sizeof(byte_data));
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result == 0) {
        instance->gpr[DRIVER_COMPAT_X64_RAX] = 0x41U;
        instance->gpr[DRIVER_COMPAT_X64_RDI] = sizeof(repe_code);
        instance->gpr[DRIVER_COMPAT_X64_RCX] = sizeof(byte_data);
    }
    if (result != 0 || driver_compat_x64_step(instance) !=
            DRIVER_COMPAT_X64_STEP_BLOCK ||
        instance->gpr[DRIVER_COMPAT_X64_RDI] !=
            sizeof(repe_code) + sizeof(byte_data) ||
        instance->gpr[DRIVER_COMPAT_X64_RCX] != 0U ||
        !(instance->rflags & (UINT64_C(1) << 6U))) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "REPE did not complete at RCX zero");
    }

    driver_compat_x64_destroy(instance);
    memset(instance, 0, sizeof(*instance));
    result = driver_compat_x64_init(instance, repe_code,
                                    sizeof(repe_code), byte_data,
                                    sizeof(byte_data));
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 2U);
    if (result == 0) {
        instance->gpr[DRIVER_COMPAT_X64_RAX] = 0x41U;
        instance->gpr[DRIVER_COMPAT_X64_RDI] = sizeof(repe_code);
        instance->gpr[DRIVER_COMPAT_X64_RCX] = 3U;
    }
    if (result != 0 || driver_compat_x64_step(instance) !=
            DRIVER_COMPAT_X64_STEP_FAULTED ||
        instance->fault != DRIVER_COMPAT_X64_FAULT_FUEL_EXHAUSTED ||
        instance->gpr[DRIVER_COMPAT_X64_RDI] != sizeof(repe_code) + 1U ||
        instance->gpr[DRIVER_COMPAT_X64_RCX] != 2U) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "scan exceeded fuel or lost partial progress");
    }

    driver_compat_x64_destroy(instance);
    memset(instance, 0, sizeof(*instance));
    result = driver_compat_x64_init(instance, repe_code,
                                    sizeof(repe_code), byte_data,
                                    sizeof(byte_data));
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result == 0) {
        instance->gpr[DRIVER_COMPAT_X64_RAX] = 0x41U;
        instance->gpr[DRIVER_COMPAT_X64_RDI] = UINT64_MAX;
        instance->gpr[DRIVER_COMPAT_X64_RCX] = 3U;
    }
    if (result != 0 || driver_compat_x64_step(instance) !=
            DRIVER_COMPAT_X64_STEP_FAULTED ||
        instance->fault != DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS ||
        instance->gpr[DRIVER_COMPAT_X64_RCX] != 3U) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "unmapped scan address did not fail closed");
    }

    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS rep-scasb-prefix-direction-and-limits");
    return 0;
}

static int test_linux_crc8_instruction_subset(void) {
    static const uint8_t code[] = {
        0xB8, 0xFF, 0x00, 0x00, 0x00,       /* mov eax,0xff */
        0x3D, 0xFF, 0x00, 0x00, 0x00,       /* cmp eax,0xff */
        0x40, 0xB7, 0x80,                   /* mov dil,0x80 */
        0x40, 0xD0, 0xEF,                   /* shr dil,1 */
        0x32, 0x03,                         /* xor al,byte ptr [rbx] */
        0xC3,
    };
    static const uint8_t data[] = {0x0F};
    const char *name = "linux-crc8-byte-shift-cmp-xor";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code),
                                        data, sizeof(data));
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result == 0)
        instance->gpr[DRIVER_COMPAT_X64_RBX] = sizeof(code);
    if (result != 0 || run_to_halt(instance) != 0 ||
        (instance->gpr[DRIVER_COMPAT_X64_RAX] & 0xFFU) != 0xF0U ||
        (instance->gpr[DRIVER_COMPAT_X64_RDI] & 0xFFU) != 0x40U) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "instruction result mismatch or guest fault");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS linux-crc8-byte-shift-cmp-xor");
    return 0;
}

static int test_windows_test_accumulator_immediate(void) {
    static const uint8_t code[] = {
        0xB8, 0xF6, 0x00, 0x00, 0x00,       /* mov eax,0xf6 */
        0xA8, 0xF6,                         /* test al,0xf6 */
        0x75, 0x06,                         /* jnz taken */
        0xBB, 0x01, 0x00, 0x00, 0x00, 0xC3,
        0xBB, 0x02, 0x00, 0x00, 0x00, 0xC3,
    };
    const char *name = "windows-test-accumulator-immediate";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result != 0 || run_to_halt(instance) != 0 ||
        instance->gpr[DRIVER_COMPAT_X64_RBX] != 2U ||
        (instance->gpr[DRIVER_COMPAT_X64_RAX] & 0xFFU) != 0xF6U) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "TEST flags or accumulator value mismatch");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS windows-test-accumulator-immediate");
    return 0;
}

static int test_windows_accumulator_alu_immediate(void) {
    static const uint8_t code[] = {
        0xB8, 0x34, 0x12, 0x00, 0x00,       /* mov eax,0x1234 */
        0x25, 0x00, 0x02, 0x00, 0x00,       /* and eax,0x200 */
        0x3D, 0x00, 0x02, 0x00, 0x00,       /* cmp eax,0x200 */
        0x75, 0x06,                         /* jnz failed */
        0xBB, 0x01, 0x00, 0x00, 0x00, 0xC3,
        0xBB, 0x02, 0x00, 0x00, 0x00, 0xC3,
    };
    const char *name = "windows-accumulator-alu-immediate";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result != 0 || run_to_halt(instance) != 0 ||
        instance->gpr[DRIVER_COMPAT_X64_RAX] != 0x200U ||
        instance->gpr[DRIVER_COMPAT_X64_RBX] != 1U) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "accumulator immediate result or flags mismatch");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS windows-accumulator-alu-immediate");
    return 0;
}

static int test_windows_16bit_conditional_move(void) {
    static const uint8_t code[] = {
        0xB8, 0x22, 0x22, 0x11, 0x11,       /* mov eax,0x11112222 */
        0xB9, 0x44, 0x44, 0x33, 0x33,       /* mov ecx,0x33334444 */
        0x39, 0xC0,                         /* cmp eax,eax */
        0x66, 0x0F, 0x44, 0xC8,             /* cmove cx,ax */
        0xC3,
    };
    const char *name = "windows-16bit-conditional-move";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result != 0 || run_to_halt(instance) != 0 ||
        instance->gpr[DRIVER_COMPAT_X64_RCX] != 0x33332222U) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "16-bit CMOV result mismatch or guest fault");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS windows-16bit-conditional-move");
    return 0;
}

static int test_windows_return_with_stack_cleanup(void) {
    static const uint8_t code[] = {
        0xE8, 0x01, 0x00, 0x00, 0x00,       /* call callee */
        0xC3,                                /* ret */
        0xC2, 0x08, 0x00,                   /* ret 8 */
    };
    const char *name = "windows-ret-immediate-stack-cleanup";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result != 0 || run_to_halt(instance) != 0 ||
        instance->state != DRIVER_COMPAT_X64_HALTED) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "RET imm16 did not clean the guest stack safely");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS windows-ret-immediate-stack-cleanup");
    return 0;
}

static int test_windows_psllq_immediate_group(void) {
    static const uint8_t shift_twelve[] = {
        0x66, 0x0F, 0x73, 0xF0, 0x0C,       /* psllq xmm0,12 */
        0xC3,
    };
    static const uint8_t shift_64[] = {
        0x66, 0x0F, 0x73, 0xF0, 0x40,       /* psllq xmm0,64 */
        0xC3,
    };
    static const uint8_t memory_form[] = {
        0x66, 0x0F, 0x73, 0x30, 0x01, 0xC3, /* invalid memory destination */
    };
    static const uint8_t wrong_group[] = {
        0x66, 0x0F, 0x73, 0xE8, 0x01, 0xC3, /* unsupported /5 */
    };
    const char *name = "windows-psllq-immediate-register-form";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, shift_twelve,
                                        sizeof(shift_twelve), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result == 0) {
        instance->xmm[0][0] = 0x0000000000001234ULL;
        instance->xmm[0][1] = 0xFEDCBA9876543210ULL;
        if (run_to_halt(instance) != 0 ||
            instance->xmm[0][0] != 0x0000000001234000ULL ||
            instance->xmm[0][1] != 0xCBA9876543210000ULL) {
            result = -1;
        }
    }
    if (result == 0) {
        driver_compat_x64_destroy(instance);
        memset(instance, 0, sizeof(*instance));
        result = driver_compat_x64_init(instance, shift_64,
                                        sizeof(shift_64), NULL, 0U);
        if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
        if (result == 0) {
            instance->xmm[0][0] = UINT64_MAX;
            instance->xmm[0][1] = UINT64_MAX;
        if (run_to_halt(instance) != 0 || instance->xmm[0][0] != 0U ||
                instance->xmm[0][1] != 0U) {
                result = -1;
        }
        }
    }
    if (result == 0) {
        driver_compat_x64_destroy(instance);
        memset(instance, 0, sizeof(*instance));
        if (driver_compat_x64_init(instance, memory_form,
                                   sizeof(memory_form), NULL, 0U) == 0)
            result = -1;
    }
    if (result == 0) {
        driver_compat_x64_destroy(instance);
        memset(instance, 0, sizeof(*instance));
        if (driver_compat_x64_init(instance, wrong_group,
                                   sizeof(wrong_group), NULL, 0U) == 0)
            result = -1;
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    if (result != 0)
        return fail(name, "PSLLQ result, shift saturation, or rejection mismatch");
    puts("PASS windows-psllq-immediate-register-form");
    return 0;
}

static int test_windows_imul_one_operand_64(void) {
    static const uint8_t code[] = {0x48, 0xF7, 0xE9, 0xC3}; /* imul rcx */
    static const uint8_t memory_source[] = {0x48, 0xF7, 0x28, 0xC3};
    static const uint8_t non_64bit[] = {0xF7, 0xE9, 0xC3};
    const char *name = "windows-imul-one-operand-register-64";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result == 0) {
        instance->gpr[DRIVER_COMPAT_X64_RAX] = 0x1234U;
        instance->gpr[DRIVER_COMPAT_X64_RCX] = 0x10U;
        if (run_to_halt(instance) != 0 ||
            instance->gpr[DRIVER_COMPAT_X64_RAX] != 0x12340U ||
            instance->gpr[DRIVER_COMPAT_X64_RDX] != 0U ||
            (instance->rflags & ((1ULL << 0) | (1ULL << 11))) != 0U)
            result = -1;
    }
    if (result == 0) {
        driver_compat_x64_destroy(instance);
        memset(instance, 0, sizeof(*instance));
        result = driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U);
        if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
        if (result == 0) {
            instance->gpr[DRIVER_COMPAT_X64_RAX] = (uint64_t)-3;
            instance->gpr[DRIVER_COMPAT_X64_RCX] = 7U;
            if (run_to_halt(instance) != 0 ||
                instance->gpr[DRIVER_COMPAT_X64_RAX] != (uint64_t)-21 ||
                instance->gpr[DRIVER_COMPAT_X64_RDX] != UINT64_MAX ||
                (instance->rflags & ((1ULL << 0) | (1ULL << 11))) != 0U)
                result = -1;
        }
    }
    if (result == 0) {
        driver_compat_x64_destroy(instance);
        memset(instance, 0, sizeof(*instance));
        result = driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U);
        if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
        if (result == 0) {
            instance->gpr[DRIVER_COMPAT_X64_RAX] = 1ULL << 63U;
            instance->gpr[DRIVER_COMPAT_X64_RCX] = UINT64_MAX;
            if (run_to_halt(instance) != 0 ||
                instance->gpr[DRIVER_COMPAT_X64_RAX] != (1ULL << 63U) ||
                instance->gpr[DRIVER_COMPAT_X64_RDX] != 0U ||
                (instance->rflags & ((1ULL << 0) | (1ULL << 11))) !=
                    ((1ULL << 0) | (1ULL << 11)))
                result = -1;
        }
    }
    if (result == 0) {
        driver_compat_x64_destroy(instance);
        memset(instance, 0, sizeof(*instance));
        if (driver_compat_x64_init(instance, memory_source,
                                   sizeof(memory_source), NULL, 0U) == 0)
            result = -1;
    }
    if (result == 0) {
        driver_compat_x64_destroy(instance);
        memset(instance, 0, sizeof(*instance));
        if (driver_compat_x64_init(instance, non_64bit,
                                   sizeof(non_64bit), NULL, 0U) == 0)
            result = -1;
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    if (result != 0)
        return fail(name, "product, signed high-half, flags, or rejection mismatch");
    puts("PASS windows-imul-one-operand-register-64");
    return 0;
}

static int test_windows_pslld_immediate_group(void) {
    static const uint8_t shift_twelve[] = {
        0x66, 0x0F, 0x72, 0xF2, 0x0C,       /* pslld xmm2,12 */
        0xC3,
    };
    static const uint8_t shift_32[] = {
        0x66, 0x0F, 0x72, 0xF2, 0x20,       /* pslld xmm2,32 */
        0xC3,
    };
    static const uint8_t wrong_group[] = {
        0x66, 0x0F, 0x72, 0xE2, 0x01, 0xC3, /* unimplemented /4 */
    };
    static const uint8_t memory_form[] = {
        0x66, 0x0F, 0x72, 0x30, 0x01, 0xC3, /* memory form rejected */
    };
    const char *name = "windows-pslld-immediate-register-form";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, shift_twelve,
                                        sizeof(shift_twelve), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result == 0) {
        instance->xmm[2][0] = 0x76543210FEDCBA98ULL;
        instance->xmm[2][1] = 0x89ABCDEF01234567ULL;
        if (run_to_halt(instance) != 0 ||
            instance->xmm[2][0] != 0x43210000CBA98000ULL ||
            instance->xmm[2][1] != 0xBCDEF00034567000ULL)
            result = -1;
    }
    if (result == 0) {
        driver_compat_x64_destroy(instance);
        memset(instance, 0, sizeof(*instance));
        result = driver_compat_x64_init(instance, shift_32,
                                        sizeof(shift_32), NULL, 0U);
        if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
        if (result == 0) {
            instance->xmm[2][0] = UINT64_MAX;
            instance->xmm[2][1] = UINT64_MAX;
            if (run_to_halt(instance) != 0 || instance->xmm[2][0] != 0U ||
                instance->xmm[2][1] != 0U)
                result = -1;
        }
    }
    if (result == 0) {
        driver_compat_x64_destroy(instance);
        memset(instance, 0, sizeof(*instance));
        if (driver_compat_x64_init(instance, wrong_group,
                                   sizeof(wrong_group), NULL, 0U) == 0)
            result = -1;
    }
    if (result == 0) {
        driver_compat_x64_destroy(instance);
        memset(instance, 0, sizeof(*instance));
        if (driver_compat_x64_init(instance, memory_form,
                                   sizeof(memory_form), NULL, 0U) == 0)
            result = -1;
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    if (result != 0)
        return fail(name, "PSLLD lane result, saturation, or rejection mismatch");
    puts("PASS windows-pslld-immediate-register-form");
    return 0;
}

static int test_windows_calling_convention(void) {
    static const uint8_t code[] = {
        0x48, 0x89, 0xC8,                   /* mov rax,rcx */
        0x48, 0x01, 0xD0,                   /* add rax,rdx */
        0xC3,
    };
    const char *name = "windows-x64-register-arguments";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U);
    if (result == 0)
        result = driver_compat_x64_start_windows_abi(
            instance, 0U, 7U, 9U, 0U, 0U, 64U);
    if (result != 0 || run_to_halt(instance) != 0 ||
        instance->gpr[DRIVER_COMPAT_X64_RAX] != 16U) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "RCX/RDX argument ABI result mismatch");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS windows-x64-register-arguments");
    return 0;
}

static int test_locked_xadd(void) {
    static const uint8_t code[] = {
        0xB8, 0x01, 0x00, 0x00, 0x00,       /* mov eax,1 */
        0xF0, 0x0F, 0xC1, 0x05, 0x01, 0x00, 0x00, 0x00,
        0xC3,                                /* lock xadd [rip+1],eax; ret */
    };
    static const uint32_t initial = 0x78563412U;
    const char *name = "locked-xadd-private-guest-memory";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code),
                                         (const uint8_t *)&initial,
                                         sizeof(initial));
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result != 0 || run_to_halt(instance) != 0 ||
        instance->gpr[DRIVER_COMPAT_X64_RAX] != initial) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "atomic instruction faulted or returned wrong old value");
    }
    uint32_t final_value = 1U;
    if (driver_compat_x64_guest_copy_from(
            instance, sizeof(code), &final_value, sizeof(final_value)) != 0 ||
        final_value != initial + 1U) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "atomic update did not reach guest data");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS locked-xadd-private-guest-memory");
    return 0;
}

static int test_locked_cmpxchg_retry(void) {
    static const uint8_t code[] = {
        0xBB, 0x23, 0x00, 0x00, 0x00,       /* mov ebx,data offset */
        0xB8, 0x01, 0x00, 0x00, 0x00,       /* mov eax,1 (force mismatch) */
        0xBA, 0x02, 0x00, 0x00, 0x00,       /* mov edx,2 */
        0xF0, 0x0F, 0xB1, 0x13,             /* lock cmpxchg [rbx],edx */
        0x75, 0x05,                         /* jne retry with actual EAX */
        0xB8, 0xEF, 0xBE, 0xAD, 0xDE,       /* unexpected success marker */
        0x8B, 0x03,                         /* retry: mov eax,[rbx] */
        0xF0, 0x0F, 0xB1, 0x13,             /* lock cmpxchg [rbx],edx */
        0x75, 0xF8,                         /* jne retry on interference */
        0xC3,
    };
    static const uint32_t initial = 0U;
    const char *name = "locked-cmpxchg-mismatch-and-retry";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code),
                                        (const uint8_t *)&initial,
                                        sizeof(initial));
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result == 0)
        instance->gpr[DRIVER_COMPAT_X64_RBX] = sizeof(code);
    if (result != 0 || run_to_halt(instance) != 0 ||
        instance->gpr[DRIVER_COMPAT_X64_RAX] != 0U) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "mismatch/retry flags or accumulator are incorrect");
    }
    uint32_t final_value = 0U;
    if (driver_compat_x64_guest_copy_from(
            instance, sizeof(code), &final_value, sizeof(final_value)) != 0 ||
        final_value != 2U) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "locked compare-exchange did not commit replacement");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS locked-cmpxchg-mismatch-and-retry");
    return 0;
}

static int test_storahci_locked_or_and_lea(void) {
    static const uint8_t code[] = {
        0xBB, 0x00, 0x03, 0x00, 0x00,             /* mov ebx,0x300 */
        0x49, 0xBE, 0x00, 0x02, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,                 /* mov r14,0x200 */
        0x45, 0x33, 0xC9,                       /* xor r9d,r9d */
        0xF0, 0x44, 0x09, 0x0C, 0x24,           /* lock or [rsp],r9d */
        0x49, 0x8D, 0x46, 0x08,                 /* lea rax,[r14+8] */
        0x48, 0x89, 0x83, 0xA0, 0x01, 0x00, 0x00,
        0x45, 0x84, 0xED,                       /* test r13b,r13b */
        0x75, 0x05,                             /* jne past nop and load */
        0x90,
        0x41, 0x8B, 0x46, 0x0C,                 /* mov eax,[r14+0xc] */
        0x89, 0x83, 0x80, 0x01, 0x00, 0x00,    /* mov [rbx+0x180],eax */
        0xC3,
    };
    const char *name = "storahci-locked-or-and-rex-lea";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result != 0 || run_to_halt(instance) != 0 ||
        memcmp((const uint8_t *)(uintptr_t)instance->guest_memory + 0x4A0U,
               &(const uint64_t){0x208U}, sizeof(uint64_t)) != 0) {
        fprintf(stderr, "  init=%d state=%u fault=%u rip=%u rax=%" PRIu64
                " stored=%02x%02x%02x%02x%02x%02x%02x%02x\n",
                result, instance->state, instance->fault, instance->rip,
                instance->gpr[DRIVER_COMPAT_X64_RAX],
                instance->guest_memory[0x4A7U], instance->guest_memory[0x4A6U],
                instance->guest_memory[0x4A5U], instance->guest_memory[0x4A4U],
                instance->guest_memory[0x4A3U], instance->guest_memory[0x4A2U],
                instance->guest_memory[0x4A1U], instance->guest_memory[0x4A0U]);
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "instruction pair did not complete with expected address");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS storahci-locked-or-and-rex-lea");
    return 0;
}

static int test_bounds_and_wx(void) {
    static const uint8_t out_of_bounds[] = {
        0x48, 0xBB, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0x48, 0x8B, 0x03,                   /* mov rax,[rbx] */
        0xC3,
    };
    static const uint8_t write_code[] = {
        0xC6, 0x05, 0xF9, 0xFF, 0xFF, 0xFF, 0x90, /* mov byte [rip-7],90h */
        0xC3,
    };
    const char *name = "guest-memory-bounds-and-wx";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, out_of_bounds,
                                         sizeof(out_of_bounds), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result != 0 || driver_compat_x64_step(instance) !=
            DRIVER_COMPAT_X64_STEP_FAULTED ||
        instance->fault != DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "out-of-range guest read was not rejected");
    }
    driver_compat_x64_destroy(instance);
    memset(instance, 0, sizeof(*instance));
    result = driver_compat_x64_init(instance, write_code, sizeof(write_code),
                                     NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result != 0 || driver_compat_x64_step(instance) !=
            DRIVER_COMPAT_X64_STEP_FAULTED ||
        instance->fault != DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "write into guest code was not rejected");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS guest-memory-bounds-and-wx");
    return 0;
}

static int test_reject_native_syscall_and_bad_branch(void) {
    static const uint8_t native_syscall[] = {0x0F, 0x05, 0xC3};
    static const uint8_t branch_into_immediate[] = {
        0xEB, 0x01,                         /* jump into mov immediate */
        0xB8, 0x00, 0x00, 0x00, 0x00, 0xC3,
    };
    const char *name = "reject-syscall-and-branch-into-instruction";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    if (driver_compat_x64_init(instance, native_syscall,
                               sizeof(native_syscall), NULL, 0U) == 0) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "guest SYSCALL unexpectedly accepted");
    }
    memset(instance, 0, sizeof(*instance));
    if (driver_compat_x64_init(instance, branch_into_immediate,
                               sizeof(branch_into_immediate), NULL, 0U) == 0) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "branch into an instruction unexpectedly accepted");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS reject-syscall-and-branch-into-instruction");
    return 0;
}

static int test_fuel_limit(void) {
    static const uint8_t code[] = {
        0xB8, 0x01, 0x00, 0x00, 0x00, 0xC3,
    };
    const char *name = "per-entry-fuel-limit";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 1U);
    if (result != 0 || driver_compat_x64_step(instance) !=
            DRIVER_COMPAT_X64_STEP_FAULTED ||
        instance->fault != DRIVER_COMPAT_X64_FAULT_FUEL_EXHAUSTED) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "insufficient fuel did not fail closed");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS per-entry-fuel-limit");
    return 0;
}

static int test_native_block(void) {
    static const uint8_t code[] = {
        0xB8, 0x07, 0x00, 0x00, 0x00,       /* mov eax,7 */
        0xB9, 0x05, 0x00, 0x00, 0x00,       /* mov ecx,5 */
        0x01, 0xC8,                         /* add eax,ecx */
        0xEB, 0x00,                         /* jmp to ret */
        0xC3,
    };
    typedef uint64_t (__attribute__((sysv_abi)) *native_entry_t)(
        driver_compat_x64_instance_t *);
    const char *name = "native-dbt-block-execution";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    uint8_t *executable = (uint8_t *)VirtualAlloc(
        NULL, DRIVER_COMPAT_X64_NATIVE_BLOCK_MAX,
        MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint32_t executable_size = 0U;
    if (result != 0 || !executable || driver_compat_x64_compile_block(
            instance, executable, DRIVER_COMPAT_X64_NATIVE_BLOCK_MAX,
            &executable_size) != 0 || executable_size == 0U) {
        if (executable) VirtualFree(executable, 0U, MEM_RELEASE);
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "native block compilation failed");
    }
    DWORD previous_protection = 0U;
    if (!VirtualProtect(executable, executable_size, PAGE_EXECUTE_READ,
                        &previous_protection)) {
        VirtualFree(executable, 0U, MEM_RELEASE);
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "W^X transition to execute-only page failed");
    }
    FlushInstructionCache(GetCurrentProcess(), executable, executable_size);
    native_entry_t entry = (native_entry_t)(void *)executable;
    uint64_t step_result = entry(instance);
    VirtualFree(executable, 0U, MEM_RELEASE);
    if (step_result != DRIVER_COMPAT_X64_STEP_BLOCK ||
        instance->gpr[DRIVER_COMPAT_X64_RAX] != 12U ||
        instance->rip != 14U || instance->state != DRIVER_COMPAT_X64_RUNNING) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "emitted native block produced the wrong state");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS native-dbt-block-execution");
    return 0;
}

static int test_shared_guest_pointer_identity(void) {
    static const uint8_t writer_code[] = {
        0x48, 0xB8, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00,
        /* mov rax,0x20000000 */
        0x48, 0xC7, 0x00, 0x78, 0x56, 0x34, 0x12,
        /* mov qword ptr [rax],0x12345678 */
        0xC3,
    };
    static const uint8_t reader_code[] = {
        0x48, 0xB8, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00,
        /* mov rax,0x20000000 */
        0x48, 0x8B, 0x18,                   /* mov rbx,[rax] */
        0xC3,
    };
    const char *name = "shared-guest-pointer-identity";
    const uint64_t shared_guest_address = 0x20000000ULL;
    uint64_t shared_word = 0U;
    driver_compat_x64_instance_t *writer = new_instance();
    driver_compat_x64_instance_t *reader = new_instance();
    if (!writer || !reader) {
        free(writer);
        free(reader);
        return fail(name, "instance allocation failed");
    }

    int result = driver_compat_x64_init(writer, writer_code,
                                         sizeof(writer_code), NULL, 0U);
    if (result == 0)
        result = driver_compat_x64_init(reader, reader_code,
                                        sizeof(reader_code), NULL, 0U);
    if (result == 0)
        result = driver_compat_x64_shared_data_region_install(
            writer, shared_guest_address, sizeof(shared_word), &shared_word,
            DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE);
    if (result == 0)
        result = driver_compat_x64_shared_data_region_install(
            reader, shared_guest_address, sizeof(shared_word), &shared_word,
            DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE);
    if (result == 0)
        result = driver_compat_x64_debug_guest_write_trace_configure(
            writer, shared_guest_address, sizeof(shared_word), 0U, 0U);
    if (result == 0) result = driver_compat_x64_start(writer, 0U, 64U);
    if (result == 0 && run_to_halt(writer) != 0) result = -1;
    if (result == 0 && shared_word != 0x12345678U) result = -1;
    if (result == 0) {
        uint64_t value = 0x12345678U;
        if (driver_compat_x64_guest_copy_to(writer, shared_guest_address,
                                            &value, sizeof(value)) != 0 ||
            writer->debug_guest_write_trace_count < 2U)
            result = -1;
    }
    if (result == 0) result = driver_compat_x64_start(reader, 0U, 64U);
    if (result == 0 && run_to_halt(reader) != 0) result = -1;
    if (result != 0 || reader->gpr[DRIVER_COMPAT_X64_RBX] != 0x12345678U) {
        driver_compat_x64_destroy(writer);
        driver_compat_x64_destroy(reader);
        free(writer);
        free(reader);
        return fail(name, "shared guest pointer did not resolve to common backing");
    }

    driver_compat_x64_destroy(writer);
    driver_compat_x64_destroy(reader);
    free(writer);
    free(reader);
    puts("PASS shared-guest-pointer-identity");
    return 0;
}

typedef struct {
    driver_compat_x64_shared_heap_t *heap;
    uint64_t address;
    uint64_t size;
    uint32_t alignment;
    int release;
    int result;
} shared_heap_call_t;

static int shared_heap_test_hostcall(
    void *context, uint32_t shim_id,
    const driver_compat_x64_instance_t *guest, uint64_t *return_value) {
    shared_heap_call_t *call = (shared_heap_call_t *)context;
    if (!call || shim_id != 1U || !return_value) return -1;
    call->result = call->release
        ? driver_compat_x64_shared_heap_free(call->heap, guest, call->address)
        : driver_compat_x64_shared_heap_alloc(
            call->heap, guest, call->size, call->alignment, &call->address);
    *return_value = 0U;
    return 0;
}

static int shared_heap_test_call(driver_compat_x64_instance_t *guest,
                                 shared_heap_call_t *call) {
    int result = guest->state == DRIVER_COMPAT_X64_READY
        ? driver_compat_x64_start(guest, 0U, 64U)
        : driver_compat_x64_restart(guest, 0U, 64U);
    if (result != 0 ||
        driver_compat_x64_step(guest) != DRIVER_COMPAT_X64_STEP_HOSTCALL ||
        driver_compat_x64_dispatch_hostcall(
            guest, shared_heap_test_hostcall, call) != 0 ||
        run_to_halt(guest) != 0)
        return -1;
    return 0;
}

typedef struct {
    driver_compat_x64_instance_t *guest;
    driver_compat_x64_shared_heap_t *heap;
    HANDLE start;
} shared_heap_worker_t;

static DWORD WINAPI shared_heap_worker(void *argument) {
    shared_heap_worker_t *worker = (shared_heap_worker_t *)argument;
    if (WaitForSingleObject(worker->start, INFINITE) != WAIT_OBJECT_0)
        return 1U;
    shared_heap_call_t call = {
        .heap = worker->heap, .size = 48U, .alignment = 64U
    };
    for (uint32_t i = 0; i < 2000U; ++i) {
        call.release = 0;
        if (shared_heap_test_call(worker->guest, &call) || call.result ||
            (call.address & 63U))
            return 1U;
        call.release = 1;
        if (shared_heap_test_call(worker->guest, &call) || call.result)
            return 1U;
    }
    return 0U;
}

static int test_shared_heap_lifecycle(void) {
    static const uint8_t code[] = {0x0F, 0x0B, 1, 0, 0, 0, 0xC3};
    static const uint32_t imports[] = {1U};
    static uint8_t backing[4096];
    const char *name = "shared-heap-lifecycle";
    driver_compat_x64_shared_heap_t heap = DRIVER_COMPAT_X64_SHARED_HEAP_INIT;
    driver_compat_x64_instance_t *a = new_instance(), *b = new_instance();
    if (!a || !b) {
        free(a);
        free(b);
        return fail(name, "instance allocation failed");
    }
    int result = driver_compat_x64_init_protected(
        a, code, sizeof(code), NULL, 0U, 0U, imports, 1U);
    if (!result) result = driver_compat_x64_init_protected(
        b, code, sizeof(code), NULL, 0U, 0U, imports, 1U);
    if (!result) result = driver_compat_x64_shared_heap_init(
        &heap, UINT64_C(0xffff888000000010), backing, sizeof(backing));
    if (!result) result = driver_compat_x64_shared_heap_attach(&heap, a, 128U);
    if (!result) result = driver_compat_x64_shared_heap_attach(&heap, b, 256U);
    shared_heap_call_t call = {.heap = &heap, .size = 48U, .alignment = 64U};
    if (!result && (driver_compat_x64_shared_heap_attach(&heap, a, 128U) == 0 ||
                    driver_compat_x64_shared_heap_destroy(&heap) == 0 ||
                    driver_compat_x64_shared_heap_alloc(
                        &heap, a, 16U, 16U, &call.address) != -1))
        result = -1;
    if (!result && (shared_heap_test_call(a, &call) || call.result ||
                    (call.address & 63U)))
        result = -1;
    uint64_t address = call.address;
    uint64_t written = UINT64_C(0x123456789abcdef0), read = 0U;
    if (!result && (driver_compat_x64_guest_copy_to(
                        a, address, &written, sizeof(written)) ||
                    driver_compat_x64_guest_copy_from(
                        b, address, &read, sizeof(read)) || read != written ||
                    driver_compat_x64_shared_heap_detach(&heap, a) == 0))
        result = -1;
    if (!result) {
        call.size = 96U;
        call.alignment = 16U;
        if (shared_heap_test_call(a, &call) || call.result != 1)
            result = -1;
    }
    if (!result) {
        call.release = 1;
        call.address = address + 1U;
        if (shared_heap_test_call(b, &call) || call.result != -1)
            result = -1;
        call.address = address;
        if (shared_heap_test_call(b, &call) || call.result ||
            shared_heap_test_call(b, &call) || call.result != -1)
            result = -1;
        read = UINT64_MAX;
        if (driver_compat_x64_guest_copy_from(
                a, address, &read, sizeof(read)) || read)
            result = -1;
    }
    if (!result) {
        call.release = 0;
        call.size = 0U;
        if (shared_heap_test_call(a, &call) || call.result ||
            call.address != DRIVER_COMPAT_X64_ZERO_SIZE_PTR)
            result = -1;
        call.alignment = 24U;
        if (shared_heap_test_call(a, &call) || call.result != -1)
            result = -1;
    }
    if (!result) {
        HANDLE start = CreateEvent(NULL, TRUE, FALSE, NULL);
        shared_heap_worker_t workers[2] = {{a, &heap, start}, {b, &heap, start}};
        HANDLE threads[2] = {NULL, NULL};
        if (start) {
            threads[0] = CreateThread(NULL, 0, shared_heap_worker,
                                      &workers[0], 0, NULL);
            threads[1] = CreateThread(NULL, 0, shared_heap_worker,
                                      &workers[1], 0, NULL);
            SetEvent(start);
        }
        if (!threads[0] || !threads[1]) result = -1;
        for (uint32_t i = 0; i < 2U; ++i) {
            if (!threads[i]) continue;
            DWORD exit_code = 1U;
            if (WaitForSingleObject(threads[i], INFINITE) != WAIT_OBJECT_0 ||
                !GetExitCodeThread(threads[i], &exit_code) || exit_code)
                result = -1;
            CloseHandle(threads[i]);
        }
        if (start) CloseHandle(start);
    }
    if (!result && (driver_compat_x64_shared_heap_detach(&heap, a) ||
                    driver_compat_x64_shared_heap_detach(&heap, b) ||
                    driver_compat_x64_shared_heap_destroy(&heap)))
        result = -1;
    driver_compat_x64_destroy(a);
    driver_compat_x64_destroy(b);
    free(a);
    free(b);
    if (result) return fail(name, "shared allocation or lifecycle invariant failed");
    puts("PASS shared-heap-lifecycle-and-concurrency");
    return 0;
}

typedef struct {
    driver_compat_x64_instance_t *instance;
    HANDLE start_event;
} shared_atomic_worker_t;

static DWORD WINAPI run_shared_atomic_worker(void *argument) {
    shared_atomic_worker_t *worker = (shared_atomic_worker_t *)argument;
    if (WaitForSingleObject(worker->start_event, INFINITE) != WAIT_OBJECT_0)
        return 1U;
    for (uint32_t step = 0; step < 100000U; ++step) {
        driver_compat_x64_step_t result = driver_compat_x64_step(worker->instance);
        if (result == DRIVER_COMPAT_X64_STEP_HALTED) return 0U;
        if (result != DRIVER_COMPAT_X64_STEP_BLOCK) return 1U;
    }
    return 1U;
}

static int test_shared_locked_xadd_concurrent(void) {
    static const uint8_t code[] = {
        0xB9, 0xA0, 0x0F, 0x00, 0x00,       /* mov ecx,4000 */
        0xB8, 0x01, 0x00, 0x00, 0x00,       /* loop: mov eax,1 */
        0xF0, 0x0F, 0xC1, 0x03,             /* lock xadd [rbx],eax */
        0xFF, 0xC9,                         /* dec ecx */
        0x75, 0xF3,                         /* jne loop */
        0xC3,
    };
    const char *name = "shared-locked-xadd-concurrent";
    const uint64_t address = 0x20000000ULL;
    uint32_t shared_word = 0U;
    shared_atomic_worker_t workers[2] = {{0}};
    HANDLE threads[2] = {NULL, NULL};
    HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
    int result = event ? 0 : -1;
    for (uint32_t i = 0; i < 2U && result == 0; ++i) {
        workers[i].instance = new_instance();
        workers[i].start_event = event;
        if (!workers[i].instance ||
            driver_compat_x64_init(workers[i].instance, code, sizeof(code),
                                  NULL, 0U) != 0 ||
            driver_compat_x64_shared_data_region_install(
                workers[i].instance, address, sizeof(shared_word), &shared_word,
                DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE) != 0 ||
            driver_compat_x64_start(workers[i].instance, 0U, 100000U) != 0) {
            result = -1;
            break;
        }
        workers[i].instance->gpr[DRIVER_COMPAT_X64_RBX] = address;
        threads[i] = CreateThread(NULL, 0U, run_shared_atomic_worker,
                                  &workers[i], 0U, NULL);
        if (!threads[i]) result = -1;
    }
    if (event) SetEvent(event);
    for (uint32_t i = 0; i < 2U; ++i) {
        if (threads[i]) {
            DWORD exit_code = 1U;
            if (WaitForSingleObject(threads[i], INFINITE) != WAIT_OBJECT_0 ||
                !GetExitCodeThread(threads[i], &exit_code) || exit_code != 0U)
                result = -1;
            CloseHandle(threads[i]);
        }
    }
    if (result == 0 && shared_word != 8000U) result = -1;
    for (uint32_t i = 0; i < 2U; ++i) {
        if (workers[i].instance) {
            driver_compat_x64_destroy(workers[i].instance);
            free(workers[i].instance);
        }
    }
    if (event) CloseHandle(event);
    if (result != 0) return fail(name, "concurrent updates were lost or faulted");
    puts("PASS shared-locked-xadd-concurrent");
    return 0;
}

static int test_shared_cmpxchg16b(void) {
    static const uint8_t locked[] = {0xF0, 0x48, 0x0F, 0xC7, 0x0F, 0xC3};
    static const uint8_t unlocked[] = {0x48, 0x0F, 0xC7, 0x0F, 0xC3};
    const uint64_t address = 0x20000000ULL;
    const char *name = "shared-cmpxchg16b";
    uint64_t words[2] = {7U, 9U};
    for (uint32_t test = 0; test < 6U; ++test) {
        driver_compat_x64_instance_t *instance = new_instance();
        const uint8_t *code = test == 1U ? unlocked : locked;
        uint32_t size = test == 1U ? sizeof(unlocked) : sizeof(locked);
        uint8_t permissions = DRIVER_COMPAT_X64_MEMORY_READ |
            (test == 3U ? 0U : DRIVER_COMPAT_X64_MEMORY_WRITE);
        uint32_t span = test == 4U ? 8U : 16U;
        if (!instance || driver_compat_x64_init(instance, code, size, NULL, 0U) ||
            driver_compat_x64_shared_data_region_install(
                instance, address, span, words, permissions) ||
            driver_compat_x64_start(instance, 0U, 64U)) {
            free(instance);
            return fail(name, "initialization failed");
        }
        instance->gpr[DRIVER_COMPAT_X64_RDI] = address + (test == 5U ? 1U : 0U);
        instance->gpr[DRIVER_COMPAT_X64_RAX] = test == 1U ? 0U : words[0];
        instance->gpr[DRIVER_COMPAT_X64_RDX] = test == 1U ? 0U : words[1];
        instance->gpr[DRIVER_COMPAT_X64_RBX] = 11U;
        instance->gpr[DRIVER_COMPAT_X64_RCX] = 13U;
        int halted = run_to_halt(instance) == 0;
        int valid;
        if (test == 0U)
            valid = halted && (instance->rflags & 0x40U) && words[0] == 11U && words[1] == 13U;
        else if (test == 1U)
            valid = halted && !(instance->rflags & 0x40U) && words[0] == 11U && words[1] == 13U &&
                instance->gpr[DRIVER_COMPAT_X64_RAX] == words[0] &&
                instance->gpr[DRIVER_COMPAT_X64_RDX] == words[1];
        else if (test == 2U) /* Repeat a successful locked operation. */
            valid = halted && (instance->rflags & 0x40U) && words[0] == 11U && words[1] == 13U;
        else
            valid = !halted && instance->fault == DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS &&
                !instance->shared_atomic_active && words[0] == 11U && words[1] == 13U;
        driver_compat_x64_destroy(instance);
        free(instance);
        if (!valid) return fail(name, "result, permissions, span, or alignment incorrect");
    }
    puts("PASS shared-cmpxchg16b-results-and-permissions");
    return 0;
}

static int test_mapped_cmpxchg16b(void) {
    static const uint8_t image[32] = {
        [0] = 0xB8, 1, 0, 0, 0, 0x0F, 0xA2, 0xC3, /* CPUID leaf 1 */
        [8] = 0xF0, 0x48, 0x0F, 0xC7, 0x0F, 0xC3,  /* lock cmpxchg16b [rdi] */
        [16] = 7, [24] = 9,
    };
    static const driver_compat_x64_code_range_t code[] = {{0, 8}, {8, 6}};
    static const driver_compat_x64_memory_region_t regions[] = {
        {.guest_offset = 0, .size = 16, .permissions = DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_EXECUTE},
        {.guest_offset = 16, .size = 16, .permissions = DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE},
    };
    const char *name = "mapped-cmpxchg16b";
    driver_compat_x64_instance_t *instance = new_instance();
    uint8_t *storage = calloc(1U, DRIVER_COMPAT_X64_MEMORY_MAX);
    uint8_t boundaries[4] = {0};
    uint64_t words[2] = {0};
    int result = !instance || !storage ? -1 : driver_compat_x64_init_mapped_with_storage(
        instance, storage, DRIVER_COMPAT_X64_MEMORY_MAX, boundaries, sizeof(boundaries),
        image, sizeof(image), code, 2, regions, 2, NULL, 0);
    if (!result && (driver_compat_x64_start(instance, 0, 64) || run_to_halt(instance) ||
        !(instance->gpr[DRIVER_COMPAT_X64_RCX] & (1U << 13)))) result = -1;
    if (!result && driver_compat_x64_restart(instance, 8, 64)) result = -1;
    if (!result) {
        instance->gpr[DRIVER_COMPAT_X64_RDI] = 16;
        instance->gpr[DRIVER_COMPAT_X64_RAX] = 7;
        instance->gpr[DRIVER_COMPAT_X64_RDX] = 9;
        instance->gpr[DRIVER_COMPAT_X64_RBX] = 11;
        instance->gpr[DRIVER_COMPAT_X64_RCX] = 13;
        if (run_to_halt(instance) || !(instance->rflags & 0x40U) ||
            driver_compat_x64_guest_copy_from(instance, 16, words, sizeof(words)) ||
            words[0] != 11 || words[1] != 13) result = -1;
    }
    if (instance) driver_compat_x64_destroy(instance);
    free(storage);
    free(instance);
    if (result) return fail(name, "mapped RAM or CPUID failed");
    puts("PASS mapped-cmpxchg16b-and-cpuid");
    return 0;
}

static int test_shared_cmpxchg16b_concurrent(void) {
    static const uint8_t code[] = {
        0x41,0xB8,0xA0,0x0F,0x00,0x00, /* mov r8d,4000 */
        0x31,0xC0, 0x31,0xD2,          /* xor eax,eax; xor edx,edx */
        0x48,0x89,0xC3,                 /* retry: mov rbx,rax */
        0x48,0x83,0xC3,0x01,            /* add rbx,1 */
        0x48,0x89,0xD1,                 /* mov rcx,rdx */
        0xF0,0x48,0x0F,0xC7,0x0F,      /* lock cmpxchg16b [rdi] */
        0x75,0xEF,                      /* jne retry */
        0x41,0xFF,0xC8,                 /* dec r8d */
        0x75,0xEA, 0xC3                 /* jne retry; ret */
    };
    const char *name = "shared-cmpxchg16b-concurrent";
    const uint64_t address = 0x20000000ULL;
    uint64_t words[2] = {0U, 0U};
    shared_atomic_worker_t workers[2] = {{0}};
    HANDLE threads[2] = {NULL, NULL};
    HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
    int result = event ? 0 : -1;
    for (uint32_t i = 0; i < 2U && result == 0; ++i) {
        workers[i].instance = new_instance();
        workers[i].start_event = event;
        if (!workers[i].instance || driver_compat_x64_init(workers[i].instance,
                code, sizeof(code), NULL, 0U) ||
            driver_compat_x64_shared_data_region_install(workers[i].instance,
                address, sizeof(words), words,
                DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE) ||
            driver_compat_x64_start(workers[i].instance, 0U, 500000U)) {
            result = -1;
            break;
        }
        workers[i].instance->gpr[DRIVER_COMPAT_X64_RDI] = address;
        threads[i] = CreateThread(NULL, 0U, run_shared_atomic_worker, &workers[i], 0U, NULL);
        if (!threads[i]) result = -1;
    }
    if (event) SetEvent(event);
    for (uint32_t i = 0; i < 2U; ++i) {
        if (threads[i]) {
            DWORD exit_code = 1U;
            if (WaitForSingleObject(threads[i], INFINITE) != WAIT_OBJECT_0 ||
                !GetExitCodeThread(threads[i], &exit_code) || exit_code != 0U)
                result = -1;
            CloseHandle(threads[i]);
        }
    }
    if (result == 0 && (words[0] != 8000U || words[1] != 0U)) result = -1;
    for (uint32_t i = 0; i < 2U; ++i) if (workers[i].instance) {
        driver_compat_x64_destroy(workers[i].instance);
        free(workers[i].instance);
    }
    if (event) CloseHandle(event);
    if (result != 0) return fail(name, "concurrent updates were lost or faulted");
    puts("PASS shared-cmpxchg16b-concurrent");
    return 0;
}

static int test_shared_locked_bit_and_exchange(void) {
    static const uint8_t code[] = {
        0xB9, 0x20, 0x00, 0x00, 0x00,       /* mov ecx,32 */
        0xF0, 0x0F, 0xAB, 0x0B,             /* lock bts [rbx],ecx */
        0x48, 0x83, 0xC3, 0x04,             /* add rbx,4 */
        0xB8, 0x01, 0x00, 0x00, 0x00,       /* mov eax,1 */
        0xBA, 0x02, 0x00, 0x00, 0x00,       /* mov edx,2 */
        0xF0, 0x0F, 0xB1, 0x13,             /* lock cmpxchg [rbx],edx */
        0xB9, 0x03, 0x00, 0x00, 0x00,       /* mov ecx,3 */
        0x87, 0x0B,                         /* xchg [rbx],ecx */
        0xC3,
    };
    const char *name = "shared-locked-bit-and-exchange";
    const uint64_t address = 0x20000000ULL;
    uint32_t shared_word = 0U, copied = 0U;
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "instance allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U);
    if (result == 0)
        result = driver_compat_x64_shared_data_region_install(
            instance, address, sizeof(shared_word), &shared_word,
            DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 128U);
    if (result == 0) instance->gpr[DRIVER_COMPAT_X64_RBX] = address - 4U;
    if (result == 0 && run_to_halt(instance) != 0) result = -1;
    if (result == 0 &&
        (driver_compat_x64_guest_copy_from(instance, address, &copied,
                                           sizeof(copied)) != 0 ||
         copied != 3U || instance->gpr[DRIVER_COMPAT_X64_RCX] != 2U))
        result = -1;
    driver_compat_x64_destroy(instance);
    free(instance);
    if (result != 0) return fail(name, "bit addressing or exchange failed");
    puts("PASS shared-locked-bit-and-exchange");
    return 0;
}

static int test_shared_atomic_rejects_invalid_target(void) {
    static const uint8_t code[] = {
        0xB9, 0x20, 0x00, 0x00, 0x00,       /* mov ecx,32 */
        0xF0, 0x0F, 0xAB, 0x0B,             /* lock bts [rbx],ecx */
        0xC3,
    };
    const char *name = "shared-atomic-permissions-and-span";
    const uint64_t address = 0x20000000ULL;
    uint32_t shared_word = 0x12345678U;
    int result = 0;
    for (uint32_t test = 0; test < 2U && result == 0; ++test) {
        driver_compat_x64_instance_t *instance = new_instance();
        if (!instance) return fail(name, "instance allocation failed");
        /* Case zero resolves into a read-only alias. Case one resolves past
         * the writable alias even though the base address is inside it. */
        uint8_t permissions = DRIVER_COMPAT_X64_MEMORY_READ |
            (test ? DRIVER_COMPAT_X64_MEMORY_WRITE : 0U);
        if (driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U) != 0 ||
            driver_compat_x64_shared_data_region_install(
                instance, address, sizeof(shared_word), &shared_word,
                permissions) != 0 ||
            driver_compat_x64_start(instance, 0U, 64U) != 0) {
            result = -1;
        } else {
            instance->gpr[DRIVER_COMPAT_X64_RBX] = test ? address : address - 4U;
            if (driver_compat_x64_step(instance) != DRIVER_COMPAT_X64_STEP_FAULTED ||
                instance->fault != DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS ||
                instance->shared_atomic_active || shared_word != 0x12345678U)
                result = -1;
        }
        driver_compat_x64_destroy(instance);
        free(instance);
    }
    if (result != 0) return fail(name, "invalid atomic target was accepted");
    puts("PASS shared-atomic-permissions-and-span");
    return 0;
}

static int test_push_immediate_and_cs_call(void) {
    static const uint8_t code[] = {
        0x6A, 0x80,                         /* pushq $-128 (sign-extended) */
        0x58,                               /* popq %rax */
        0x68, 0x00, 0x00, 0x00, 0x80,       /* pushq $-2147483648 */
        0x59,                               /* popq %rcx */
        0x2E, 0xE8, 0x01, 0x00, 0x00, 0x00, /* cs call rel32 +1 */
        0x90,                               /* nop (call return target) */
        0xC3,                               /* ret */
    };
    const char *name = "push-immediate-and-cs-call";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U);
    if (result == 0) result = driver_compat_x64_start(instance, 0U, 64U);
    if (result != 0 || run_to_halt(instance) != 0 ||
        instance->gpr[DRIVER_COMPAT_X64_RAX] != UINT64_C(0xffffffffffffff80) ||
        instance->gpr[DRIVER_COMPAT_X64_RCX] != UINT64_C(0xffffffff80000000)) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "immediate push sign extension or CS-prefixed call failed");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS push-immediate-and-cs-call");
    return 0;
}

static int dbt_test_hostcall_handler(void *context, uint32_t shim_id,
                                     const driver_compat_x64_instance_t *guest,
                                     uint64_t *return_value) {
    uint32_t *seen = (uint32_t *)context;
    (void)guest;
    if (seen) *seen = shim_id;
    if (return_value) *return_value = UINT64_C(0x55);
    return 0;
}

static int test_explicit_hostcall_thunk_start(void) {
    static const uint8_t code[] = {
        0xEB, 0x06,                         /* jmp short +6 -> offset 8 */
        0x90, 0x90, 0x90, 0x90, 0x90, 0x90, /* padding instruction boundaries */
        0x0F, 0x0B, 0x78, 0x56, 0x34, 0x12, /* hostcall thunk id 0x12345678 */
        0xC3,                               /* ret after thunk */
        0xC3,                               /* trailing executable byte */
    };
    const uint32_t ids[] = {0x12345678U};
    const uint32_t expected_id = 0x12345678U;
    const char *name = "explicit-hostcall-thunk-start";
    driver_compat_x64_instance_t *instance = new_instance();
    uint32_t seen = 0U;
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init_protected_with_hostcall_start(
        instance, code, sizeof(code), NULL, 0U, 0U, ids, 1U, 8U);
    if (result != 0 || instance->hostcall_thunk_start != 8U) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "explicit thunk start rejected");
    }
    result = driver_compat_x64_start(instance, 0U, 64U);
    driver_compat_x64_step_t step = DRIVER_COMPAT_X64_STEP_BAD_STATE;
    for (uint32_t i = 0; i < 16U; ++i) {
        step = driver_compat_x64_step(instance);
        if (step == DRIVER_COMPAT_X64_STEP_HOSTCALL) break;
    }
    if (result != 0 || step != DRIVER_COMPAT_X64_STEP_HOSTCALL ||
        instance->pending_hostcall_id != expected_id ||
        driver_compat_x64_dispatch_hostcall(instance, dbt_test_hostcall_handler,
                                           &seen) != 0 ||
        seen != expected_id ||
        driver_compat_x64_step(instance) != DRIVER_COMPAT_X64_STEP_HALTED) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "thunk outside the image tail was not dispatched");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS explicit-hostcall-thunk-start");
    return 0;
}

static int test_nested_callback_heap_stack(void) {
    static const uint8_t code[] = {
        0x6A, 0x2A,                         /* pushq $0x2a */
        0x58,                               /* popq %rax */
        0xC3,                               /* ret to nested callback sentinel */
    };
    const char *name = "nested-callback-heap-stack";
    driver_compat_x64_instance_t *instance = new_instance();
    uint64_t stack_address = 0U;
    uint64_t result_value = 0U;
    if (!instance) return fail(name, "allocation failed");
    int result = driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U);
    if (result == 0) result = driver_compat_x64_guest_heap_alloc_staged(
        instance, 16384U, &stack_address);
    if (result != 0 || !stack_address) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "guest heap stack allocation failed");
    }
    instance->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
    instance->pending_hostcall_id = 0x13572468U;
    result = driver_compat_x64_call_nested(
        instance, 0U, NULL, (uint32_t)stack_address, 16384U, 64U, 0U,
        dbt_test_hostcall_handler, NULL, &result_value);
    if (result != 0 || result_value != 0x2AU) {
        driver_compat_x64_destroy(instance);
        free(instance);
        return fail(name, "nested callback did not push/pop on its heap stack");
    }
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS nested-callback-heap-stack");
    return 0;
}

static int test_interrupt_frame_resume(void) {
    static const uint8_t code[] = {
        0xB8, 0x2A, 0, 0, 0, 0xC3,             /* interrupted entry */
        0xC7, 0x01, 0x78, 0x56, 0x34, 0x12, 0xC3 /* ISR writes [rcx] */
    };
    const char *name = "interrupt-frame-resume";
    driver_compat_x64_instance_t *instance = new_instance();
    driver_compat_x64_interrupt_frame_t frame = {0};
    uint32_t data = 0, initial = 0;
    if (!instance) return fail(name, "allocation failed");
    if (driver_compat_x64_init(instance, code, sizeof(code),
                                (const uint8_t *)&initial, sizeof(initial)) ||
        driver_compat_x64_start_windows_abi(instance, 0, 17, 23, 0, 0, 64))
        goto failed;
    uint64_t original_rsp = instance->gpr[DRIVER_COMPAT_X64_RSP];
    instance->xmm[3][1] = 0x12345678U;
    instance->rflags &= ~DRIVER_COMPAT_X64_RFLAGS_IF;
    if (driver_compat_x64_interrupt_enter(instance, &frame, 6, sizeof(code), 64) == 0)
        goto failed;
    instance->rflags |= DRIVER_COMPAT_X64_RFLAGS_IF;
    if (driver_compat_x64_interrupt_enter(instance, &frame, 6, sizeof(code), 64) ||
        run_to_halt(instance) || driver_compat_x64_interrupt_resume(instance, &frame) ||
        instance->rip != 0 || instance->gpr[DRIVER_COMPAT_X64_RSP] != original_rsp ||
        instance->gpr[DRIVER_COMPAT_X64_RCX] != 17 || instance->xmm[3][1] != 0x12345678U ||
        driver_compat_x64_guest_copy_from(instance, sizeof(code), &data, sizeof(data)) ||
        data != 0x12345678U || driver_compat_x64_interrupt_resume(instance, &frame) == 0 ||
        run_to_halt(instance) || instance->gpr[DRIVER_COMPAT_X64_RAX] != 42)
        goto failed;
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS interrupt-frame-resume");
    return 0;
failed:
    driver_compat_x64_destroy(instance);
    free(instance);
    return fail(name, "interrupt did not preserve CPU state and shared memory");
}


#define ALIAS_TEST_VA 0xFFFF800000400000ULL
#define ALIAS_TEST_VA2 0xFFFF800000500000ULL

static int run_alias_slice(driver_compat_x64_instance_t *instance,
                           uint32_t rip_offset, uint64_t rsp0) {
    instance->rip = rip_offset;
    instance->state = DRIVER_COMPAT_X64_RUNNING;
    instance->fault = DRIVER_COMPAT_X64_FAULT_NONE;
    instance->fuel_remaining = 64U;
    instance->gpr[DRIVER_COMPAT_X64_RSP] = rsp0;
    for (uint32_t i = 0; i < 64U; ++i) {
        driver_compat_x64_step_t s = driver_compat_x64_step(instance);
        if (s == DRIVER_COMPAT_X64_STEP_HALTED) return 0;
        if (s == DRIVER_COMPAT_X64_STEP_FAULTED) return 1;
        if (s != DRIVER_COMPAT_X64_STEP_BLOCK) return -1;
    }
    return -2;
}

static uint64_t read_backing_u64(driver_compat_x64_instance_t *instance,
                                 uint64_t addr) {
    uint8_t b[8];
    if (driver_compat_x64_guest_copy_from(instance, addr, b, 8U) != 0) return 0U;
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= (uint64_t)b[i] << (i * 8);
    return v;
}

static int test_backing_alias_wrappers(void) {
    static const uint8_t code[] = {
        0x48, 0x89, 0x01, 0xC3, /* 0: mov [rcx], rax; ret */
        0x48, 0x8B, 0x01, 0xC3, /* 4: mov rax, [rcx]; ret */
    };
    const char *name = "backing-alias-install-remove-wrappers";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance || driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U) != 0)
        return fail(name, "init failed");

    instance->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
    uint64_t backing = 0, backing2 = 0, tmp_b = 0;
    if (driver_compat_x64_guest_heap_alloc_tagged(instance, 4096U, 0x544C5441U, &backing) != 0 ||
        driver_compat_x64_guest_heap_alloc_tagged(instance, 64U, 0x544C5432U, &backing2) != 0 ||
        driver_compat_x64_guest_heap_alloc_tagged(instance, 64U, 0x544C5433U, &tmp_b) != 0 ||
        driver_compat_x64_guest_heap_free_tagged(instance, tmp_b, 0x544C5433U) != 0)
        return fail(name, "pool setup failed");

    instance->state = DRIVER_COMPAT_X64_READY;
    if (driver_compat_x64_start(instance, 0U, 64U) != 0) return fail(name, "start failed");
    uint64_t rsp0 = instance->gpr[DRIVER_COMPAT_X64_RSP];
    instance->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;

    /* 1. Invalid install cases (no mapping created on failure). */
    if (instance->alias_ever_mapped != 0U || instance->alias_region_count != 0U ||
        driver_compat_x64_guest_backing_alias_install(instance, backing + 8U, ALIAS_TEST_VA, 16U, 3U) == 0 ||
        driver_compat_x64_guest_backing_alias_install(instance, tmp_b, ALIAS_TEST_VA, 16U, 3U) == 0 ||
        driver_compat_x64_guest_backing_alias_install(instance, 0U, ALIAS_TEST_VA, 16U, 3U) == 0 ||
        driver_compat_x64_guest_backing_alias_install(instance, backing, ALIAS_TEST_VA, 0U, 3U) == 0 ||
        driver_compat_x64_guest_backing_alias_install(instance, backing, ALIAS_TEST_VA, 4097U, 3U) == 0 ||
        driver_compat_x64_guest_backing_alias_install(instance, backing2, ALIAS_TEST_VA, 65U, 3U) == 0 ||
        driver_compat_x64_guest_backing_alias_install(instance, backing, ALIAS_TEST_VA + 8U, 16U, 3U) == 0 ||
        driver_compat_x64_guest_backing_alias_install(instance, backing, ALIAS_TEST_VA + 0x100U, 16U, 3U) == 0 ||
        driver_compat_x64_guest_backing_alias_install(instance, backing, 0x40000000ULL, 16U, 3U) == 0 ||
        driver_compat_x64_guest_backing_alias_install(instance, backing, 0x8000000000000000ULL, 16U, 3U) == 0 ||
        driver_compat_x64_guest_backing_alias_install(instance, backing, ALIAS_TEST_VA, 16U, 0U) == 0 ||
        driver_compat_x64_guest_backing_alias_install(instance, backing, ALIAS_TEST_VA, 16U, 2U) == 0 ||
        driver_compat_x64_guest_backing_alias_install(instance, backing, ALIAS_TEST_VA, 16U, 7U) == 0)
        return fail(name, "invalid install accepted");

    instance->state = DRIVER_COMPAT_X64_READY;
    if (driver_compat_x64_guest_backing_alias_install(instance, backing, ALIAS_TEST_VA, 16U, 3U) == 0)
        return fail(name, "install in READY state accepted");

    /* HALTED state is allowed by wrapper contract; remove leaves backing2 alive. */
    instance->state = DRIVER_COMPAT_X64_HALTED;
    if (driver_compat_x64_guest_backing_alias_install(instance, backing2, ALIAS_TEST_VA + 0x80000ULL, 64U, 3U) != 0 ||
        driver_compat_x64_guest_backing_alias_remove(instance, ALIAS_TEST_VA + 0x80000ULL) != 0 ||
        !driver_compat_x64_guest_range_accessible(instance, backing2, 64U, DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_range_accessible(instance, ALIAS_TEST_VA + 0x80000ULL, 8U, DRIVER_COMPAT_X64_MEMORY_READ))
        return fail(name, "HALTED install/remove failed");

    /* Restore clean alias table / flag via fresh instance for strict ever_mapped checks. */
    driver_compat_x64_destroy(instance);
    free(instance);
    instance = new_instance();
    if (!instance || driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U) != 0)
        return fail(name, "re-init failed");
    instance->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
    if (driver_compat_x64_guest_heap_alloc_tagged(instance, 4096U, 0x544C5441U, &backing) != 0 ||
        driver_compat_x64_guest_heap_alloc_tagged(instance, 64U, 0x544C5432U, &backing2) != 0)
        return fail(name, "re-alloc backing failed");
    instance->state = DRIVER_COMPAT_X64_READY;
    if (driver_compat_x64_start(instance, 0U, 64U) != 0) return fail(name, "re-start failed");
    rsp0 = instance->gpr[DRIVER_COMPAT_X64_RSP];
    instance->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;

    /* 2. Real installs on backing (4096B, RW) and backing2 (64B, READ-only). */
    if (driver_compat_x64_guest_backing_alias_install(instance, backing, ALIAS_TEST_VA, 4096U,
            DRIVER_COMPAT_X64_MEMORY_READ | DRIVER_COMPAT_X64_MEMORY_WRITE) != 0 ||
        driver_compat_x64_guest_backing_alias_install(instance, backing2, ALIAS_TEST_VA2, 64U,
            DRIVER_COMPAT_X64_MEMORY_READ) != 0)
        return fail(name, "valid install failed");
    if (instance->alias_region_count != 2U || instance->alias_ever_mapped != 1U)
        return fail(name, "alias count/ever_mapped wrong after install");

    if (driver_compat_x64_guest_backing_alias_install(instance, backing, ALIAS_TEST_VA, 64U, 1U) == 0 ||
        driver_compat_x64_guest_backing_alias_install(instance, backing, ALIAS_TEST_VA + 0x800ULL, 4096U, 1U) == 0 ||
        driver_compat_x64_guest_backing_alias_install(instance, backing, ALIAS_TEST_VA + 0x1000ULL, 8192U, 1U) == 0)
        return fail(name, "overlapping alias accepted");
    if (instance->alias_region_count != 2U)
        return fail(name, "failed overlap changed alias count");

    if (driver_compat_x64_guest_heap_free_tagged(instance, backing, 0x544C5441U) == 0 ||
        !driver_compat_x64_guest_range_accessible(instance, backing, 4096U, DRIVER_COMPAT_X64_MEMORY_READ))
        return fail(name, "aliased backing was freed prematurely");

    /* 3. Guest CPU instruction store via high alias VA, load via original low VA. */
    instance->gpr[DRIVER_COMPAT_X64_RCX] = ALIAS_TEST_VA + 0x40U;
    instance->gpr[DRIVER_COMPAT_X64_RAX] = 0x1122334455667788ULL;
    if (run_alias_slice(instance, 0U, rsp0) != 0)
        return fail(name, "guest store through alias VA faulted");
    if (read_backing_u64(instance, backing + 0x40U) != 0x1122334455667788ULL)
        return fail(name, "alias store did not reach original backing");

    instance->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
    instance->gpr[DRIVER_COMPAT_X64_RCX] = backing + 0x40U;
    if (run_alias_slice(instance, 4U, rsp0) != 0 || instance->gpr[DRIVER_COMPAT_X64_RAX] != 0x1122334455667788ULL)
        return fail(name, "guest load from original VA did not see alias write");

    if (!driver_compat_x64_guest_range_accessible(instance, ALIAS_TEST_VA2, 8U, DRIVER_COMPAT_X64_MEMORY_READ) ||
        driver_compat_x64_guest_range_accessible(instance, ALIAS_TEST_VA2, 8U, DRIVER_COMPAT_X64_MEMORY_WRITE))
        return fail(name, "READ-only alias permissions wrong");

    /* 4. Remove validation (nonexistent / low VA / bad state). */
    if (driver_compat_x64_guest_backing_alias_remove(instance, 0x1000U) == 0 ||
        driver_compat_x64_guest_backing_alias_remove(instance, ALIAS_TEST_VA + 0x10000ULL) == 0)
        return fail(name, "remove nonexistent alias succeeded");
    instance->state = DRIVER_COMPAT_X64_READY;
    if (driver_compat_x64_guest_backing_alias_remove(instance, ALIAS_TEST_VA) == 0)
        return fail(name, "remove in READY state succeeded");
    instance->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;

    /* 5. Remove first alias (index compaction): backing kept, other alias alive. */
    if (driver_compat_x64_guest_backing_alias_remove(instance, ALIAS_TEST_VA) != 0)
        return fail(name, "valid remove failed");
    if (instance->alias_region_count != 1U || instance->alias_ever_mapped != 1U)
        return fail(name, "alias count/ever_mapped wrong after remove");
    {
        uint8_t scratch8[8];
        if (driver_compat_x64_guest_range_accessible(instance, ALIAS_TEST_VA, 8U, DRIVER_COMPAT_X64_MEMORY_READ) ||
            driver_compat_x64_guest_copy_from(instance, ALIAS_TEST_VA + 0x40U, scratch8, 8U) == 0)
            return fail(name, "unmapped VA still accessible via copy API");
    }

    if (!driver_compat_x64_guest_range_accessible(instance, backing, 4096U, DRIVER_COMPAT_X64_MEMORY_READ))
        return fail(name, "backing no longer accessible after unmap");
    instance->gpr[DRIVER_COMPAT_X64_RCX] = backing + 0x40U;
    if (run_alias_slice(instance, 4U, rsp0) != 0 || instance->gpr[DRIVER_COMPAT_X64_RAX] != 0x1122334455667788ULL)
        return fail(name, "backing content lost after unmap");

    /* Unmap后旧 VA guest 指令读取产生 guest memory fault，且地址精确记录。 */
    instance->gpr[DRIVER_COMPAT_X64_RCX] = ALIAS_TEST_VA + 0x40U;
    if (run_alias_slice(instance, 4U, rsp0) != 1 ||
        instance->fault != DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS ||
        instance->debug_memory_fault_address != ALIAS_TEST_VA + 0x40U)
        return fail(name, "unmapped old VA guest load did not fault with memory access fault");

    /* Surviving second alias (backing2) intact after compaction. */
    uint8_t v2b[8];
    for (int i = 0; i < 8; ++i) v2b[i] = (uint8_t)(0xABCDULL >> (i * 8));
    instance->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
    if (driver_compat_x64_guest_copy_to(instance, backing2, v2b, 8U) != 0)
        return fail(name, "write backing2 failed");
    instance->gpr[DRIVER_COMPAT_X64_RCX] = ALIAS_TEST_VA2;
    if (run_alias_slice(instance, 4U, rsp0) != 0 || instance->gpr[DRIVER_COMPAT_X64_RAX] != 0xABCDULL)
        return fail(name, "surviving alias after compaction not readable");

    /* Re-install at same VA after remove works; final cleanup removes all, then backing frees normally. */
    instance->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
    if (driver_compat_x64_guest_backing_alias_install(instance, backing, ALIAS_TEST_VA, 4096U, 3U) != 0 ||
        driver_compat_x64_guest_backing_alias_remove(instance, ALIAS_TEST_VA) != 0 ||
        driver_compat_x64_guest_backing_alias_remove(instance, ALIAS_TEST_VA2) != 0 ||
        instance->alias_region_count != 0U)
        return fail(name, "reinstall or final cleanup remove failed");

    if (driver_compat_x64_guest_heap_free_tagged(instance, backing, 0x544C5441U) != 0 ||
        driver_compat_x64_guest_heap_free_tagged(instance, backing2, 0x544C5432U) != 0)
        return fail(name, "backing free after unmap failed");
    if (driver_compat_x64_guest_backing_alias_install(instance, backing, ALIAS_TEST_VA, 64U, 3U) == 0)
        return fail(name, "freed backing accepted new alias install");

    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS backing-alias-install-remove-wrappers");
    return 0;
}

#if defined(__x86_64__)
static int test_backing_alias_native_flag_unchanged(void) {
    static const uint8_t code[] = {
        0xB8, 0x07, 0x00, 0x00, 0x00,       /* mov eax,7 */
        0xB9, 0x05, 0x00, 0x00, 0x00,       /* mov ecx,5 */
        0x01, 0xC8,                         /* add eax,ecx */
        0xEB, 0x00,                         /* jmp to ret */
        0xC3,
    };
    const char *name = "backing-alias-native-disable-unchanged";
    driver_compat_x64_instance_t *instance = new_instance();
    if (!instance || driver_compat_x64_init(instance, code, sizeof(code), NULL, 0U) != 0)
        return fail(name, "init failed");
    instance->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
    uint64_t backing = 0;
    if (driver_compat_x64_guest_heap_alloc_tagged(instance, 4096U, 0x544C5441U, &backing) != 0)
        return fail(name, "alloc failed");
    instance->state = DRIVER_COMPAT_X64_READY;
    if (driver_compat_x64_start(instance, 0U, 64U) != 0) return fail(name, "start failed");

    uint8_t *native_buf = (uint8_t *)calloc(1U, DRIVER_COMPAT_X64_NATIVE_BLOCK_MAX);
    if (!native_buf) return fail(name, "native buf alloc failed");
    uint32_t native_sz = 0U;

    instance->state = DRIVER_COMPAT_X64_RUNNING;
    instance->rip = 0U;
    instance->fuel_remaining = 64U;
    if (driver_compat_x64_compile_block(instance, native_buf,
            DRIVER_COMPAT_X64_NATIVE_BLOCK_MAX, &native_sz) != 0 || !native_sz) {
        return fail(name, "compile_block failed before alias install");
    }

    instance->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
    if (driver_compat_x64_guest_backing_alias_install(instance, backing, ALIAS_TEST_VA, 4096U, 3U) != 0)
        return fail(name, "install failed");
    instance->state = DRIVER_COMPAT_X64_RUNNING;
    instance->rip = 0U;
    instance->fuel_remaining = 64U;
    if (driver_compat_x64_compile_block(instance, native_buf,
            DRIVER_COMPAT_X64_NATIVE_BLOCK_MAX, &native_sz) == 0)
        return fail(name, "compile_block succeeded despite alias_ever_mapped");

    instance->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
    if (driver_compat_x64_guest_backing_alias_remove(instance, ALIAS_TEST_VA) != 0 ||
        instance->alias_ever_mapped != 1U)
        return fail(name, "remove failed or cleared alias_ever_mapped");
    instance->state = DRIVER_COMPAT_X64_RUNNING;
    instance->rip = 0U;
    instance->fuel_remaining = 64U;
    if (driver_compat_x64_compile_block(instance, native_buf,
            DRIVER_COMPAT_X64_NATIVE_BLOCK_MAX, &native_sz) == 0)
        return fail(name, "remove reset native/JIT disable behavior");

    free(native_buf);
    driver_compat_x64_destroy(instance);
    free(instance);
    puts("PASS backing-alias-native-disable-unchanged");
    return 0;
}
#endif

int main(void) {
    int failures = 0;
    failures += test_backing_alias_wrappers();
#if defined(__x86_64__)
    failures += test_backing_alias_native_flag_unchanged();
#endif
    failures += test_arithmetic_branch();
    failures += test_push_pop_flags_direction_flag();
    failures += test_push_immediate_and_cs_call();
    failures += test_explicit_hostcall_thunk_start();
    failures += test_nested_callback_heap_stack();
    failures += test_interrupt_frame_resume();
    failures += test_shift_counts_at_or_above_operand_width();
    failures += test_rotate_masked_vs_effective_count();
    failures += test_cld_std_and_rep_movsb_backward();
    failures += test_rep_scasb_prefix_direction_and_limits();
    failures += test_linux_crc8_instruction_subset();
    failures += test_windows_test_accumulator_immediate();
    failures += test_windows_accumulator_alu_immediate();
    failures += test_windows_16bit_conditional_move();
    failures += test_windows_return_with_stack_cleanup();
    failures += test_windows_psllq_immediate_group();
    failures += test_windows_imul_one_operand_64();
    failures += test_windows_pslld_immediate_group();
    failures += test_windows_calling_convention();
    failures += test_locked_xadd();
    failures += test_locked_cmpxchg_retry();
    failures += test_storahci_locked_or_and_lea();
    failures += test_bounds_and_wx();
    failures += test_reject_native_syscall_and_bad_branch();
    failures += test_fuel_limit();
    failures += test_shared_guest_pointer_identity();
    failures += test_shared_heap_lifecycle();
    failures += test_shared_locked_xadd_concurrent();
    failures += test_shared_cmpxchg16b();
    failures += test_shared_cmpxchg16b_concurrent();
    failures += test_mapped_cmpxchg16b();
    failures += test_shared_locked_bit_and_exchange();
    failures += test_shared_atomic_rejects_invalid_target();
#if defined(__x86_64__)
    failures += test_native_block();
#else
    puts("SKIP native-dbt-block-execution (host is not x86-64)");
#endif
    if (failures) {
        fprintf(stderr, "DBT host validation failed: %d case(s)\n", failures);
        return 1;
    }
    puts("DBT host validation passed");
    return 0;
}
