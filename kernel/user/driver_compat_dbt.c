#include "driver_compat_dbt.h"

#include <stddef.h>

#include "../include/abi/syscall.h"

#define X64_RFLAGS_CF (1ULL << 0)
#define X64_RFLAGS_PF (1ULL << 2)
#define X64_RFLAGS_AF (1ULL << 4)
#define X64_RFLAGS_ZF (1ULL << 6)
#define X64_RFLAGS_SF (1ULL << 7)
#define X64_RFLAGS_IF DRIVER_COMPAT_X64_RFLAGS_IF
#define X64_RFLAGS_FIXED1 DRIVER_COMPAT_X64_RFLAGS_FIXED1
#define X64_RFLAGS_OF (1ULL << 11)
#define X64_RFLAGS_DF (1ULL << 10)
#define DRIVER_COMPAT_X64_STRING_WORK_MAX (1U << 20)
#define X64_RFLAGS_ARITH_MASK (X64_RFLAGS_CF | X64_RFLAGS_PF | \
                               X64_RFLAGS_AF | X64_RFLAGS_ZF | \
                               X64_RFLAGS_SF | X64_RFLAGS_OF)
#define X64_MSR_TSC 0x00000010U
#define X64_MSR_FS_BASE 0xC0000100U
#define X64_MSR_GS_BASE 0xC0000101U
#define X64_MSR_KERNEL_GS_BASE 0xC0000102U

typedef enum {
    DBT_OP_NOP = 0,
    DBT_OP_MOV_IMM,
    DBT_OP_MOV_REG,
    DBT_OP_MOVSXD,
    DBT_OP_CWDE,
    DBT_OP_CWD,
    DBT_OP_MOVZX,
    DBT_OP_MOVSX,
    DBT_OP_XMM_MOVE,
    DBT_OP_XMM_STORE,
    DBT_OP_MOVSD_LOAD_MEM,
    DBT_OP_XMM_MOVE_LOW64,
    DBT_OP_XMM_STORE_LOW64,
    DBT_OP_MOVD_TO_XMM,
    DBT_OP_MOVD_FROM_XMM,
    DBT_OP_MOVQ_TO_XMM,
    DBT_OP_MOVQ_FROM_XMM,
    DBT_OP_XMM_ALU,
    DBT_OP_DIV,
    DBT_OP_IDIV,
    DBT_OP_MUL,
    DBT_OP_PAUSE,
    DBT_OP_LFENCE,
    DBT_OP_SFENCE,
    DBT_OP_MFENCE,
    DBT_OP_INC,
    DBT_OP_DEC,
    DBT_OP_CPUID,
    DBT_OP_RDTSC,
    DBT_OP_RDMSR,
    DBT_OP_WRMSR,
    DBT_OP_SWAPGS,
    DBT_OP_XGETBV,
    DBT_OP_REP_MOVS,
    DBT_OP_REP_STOS,
    DBT_OP_GUEST_TRAP,
    DBT_OP_PUSH_FLAGS,
    DBT_OP_POP_FLAGS,
    DBT_OP_CLI,
    DBT_OP_STI,
    DBT_OP_IN_PORT,
    DBT_OP_OUT_PORT,
    DBT_OP_BT,
    DBT_OP_BTS,
    DBT_OP_BTR,
    DBT_OP_BTC,
    DBT_OP_BSF,
    DBT_OP_BSR,
    DBT_OP_BSWAP,
    DBT_OP_POPCNT,
    DBT_OP_LEA,
    DBT_OP_LOAD,
    DBT_OP_STORE,
    DBT_OP_STORE_IMM,
    DBT_OP_ADD_IMM,
    DBT_OP_SUB_IMM,
    DBT_OP_ADC_IMM,
    DBT_OP_SBB_IMM,
    DBT_OP_IMUL,
    DBT_OP_OR_IMM,
    DBT_OP_AND_IMM,
    DBT_OP_XOR_IMM,
    DBT_OP_CMP_IMM,
    DBT_OP_SHL,
    DBT_OP_ROL,
    DBT_OP_ROR,
    DBT_OP_RCL,
    DBT_OP_RCR,
    DBT_OP_SHR,
    DBT_OP_SAR,
    DBT_OP_NOT,
    DBT_OP_NEG,
    DBT_OP_PUSH_REG,
    DBT_OP_POP_REG,
    DBT_OP_LEAVE,
    DBT_OP_ADD,
    DBT_OP_SUB,
    DBT_OP_ADC,
    DBT_OP_SBB,
    DBT_OP_OR,
    DBT_OP_AND,
    DBT_OP_XOR,
    DBT_OP_XCHG,
    DBT_OP_CMPXCHG,
    DBT_OP_CMPXCHG8B,
    DBT_OP_CMPXCHG16B,
    DBT_OP_XADD,
    DBT_OP_CMP,
    DBT_OP_TEST,
    DBT_OP_SETCC,
    DBT_OP_CMOVCC,
    DBT_OP_JMP,
    DBT_OP_JZ,
    DBT_OP_JNZ,
    DBT_OP_JCC,
    DBT_OP_CALL,
    DBT_OP_CALL_REG,
    DBT_OP_CALL_MEM,
    DBT_OP_JMP_REG,
    DBT_OP_JMP_MEM,
    DBT_OP_RET,
    DBT_OP_HOSTCALL,
} dbt_opcode_t;

enum {
    DBT_ADDRESS_HAS_BASE = 1U << 0,
    DBT_ADDRESS_HAS_INDEX = 1U << 1,
    DBT_ADDRESS_RIP_RELATIVE = 1U << 2,
    DBT_ADDRESS_SEGMENT_FS = 1U << 3,
    DBT_ADDRESS_SEGMENT_GS = 1U << 4,
};

enum {
    DBT_XMM_PADD_D = 1,
    DBT_XMM_PADD_Q,
    DBT_XMM_UNPACK_LOW_D,
    DBT_XMM_UNPACK_HIGH_D,
    DBT_XMM_UNPACK_LOW_Q,
    DBT_XMM_PCMPEQ_D,
    DBT_XMM_PSRLD,
    DBT_XMM_PSRLDQ,
    DBT_XMM_PSHUFD,
    DBT_XMM_PXOR,
    DBT_XMM_POR,
    DBT_XMM_MOVLHPS,
};

typedef struct {
    uint8_t opcode;
    uint8_t dst;
    uint8_t src;
    uint8_t width;
    uint8_t source_width;
    uint8_t source_is_xmm;
    uint8_t source_high_byte;
    uint8_t dst_high_byte;
    uint8_t src_high_byte;
    uint8_t count_from_cl;
    uint8_t immediate_source;
    uint8_t has_memory;
    uint8_t memory_is_lhs;
    uint8_t atomic_memory;
    uint8_t vector_operation;
    uint8_t vector_alignment;
    uint8_t address_base;
    uint8_t address_index;
    uint8_t address_scale;
    uint8_t address_flags;
    uint32_t next_offset;
    uint32_t target_offset;
    uint64_t immediate;
    int64_t displacement;
} dbt_op_t;

typedef struct {
    dbt_op_t ops[DRIVER_COMPAT_X64_BLOCK_OP_MAX];
    uint32_t count;
    uint32_t next_offset;
} dbt_block_t;

typedef struct {
    uint64_t lane[2];
} dbt_xmm_value_t;

static uint64_t next_instance_generation;

static int host_buffer_overlaps_instance(
    const driver_compat_x64_instance_t *instance,
    const void *buffer, uint64_t length);
static const driver_compat_x64_dma_region_t *dma_region_for_access(
    const driver_compat_x64_instance_t *instance, uint64_t address,
    uint32_t length, int write_access);
static const driver_compat_x64_alias_region_t *alias_region_for_access(
    const driver_compat_x64_instance_t *instance, uint64_t address,
    uint32_t length, int write_access);
static int guest_range_overlaps_alias(
    const driver_compat_x64_instance_t *instance, uint64_t address,
    uint32_t length);
static int host_span_overlaps_instance_object(
    const driver_compat_x64_instance_t *instance,
    const void *buffer, uint64_t length);
static int host_spans_overlap(const void *a, uint64_t a_length,
                              const void *b, uint64_t b_length);
static int guest_heap_free_for_state(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address,
    uint32_t allocation_tag, int require_tag, uint8_t required_state);

static uint64_t allocate_instance_generation(void) {
    uint64_t generation = __atomic_add_fetch(&next_instance_generation, 1,
                                              __ATOMIC_RELAXED);
    if (generation == 0)
        generation = __atomic_add_fetch(&next_instance_generation, 1,
                                        __ATOMIC_RELAXED);
    return generation;
}

static uint32_t read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t read_u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint64_t read_u64_le(const uint8_t *p) {
    return (uint64_t)read_u32_le(p) |
           ((uint64_t)read_u32_le(p + 4) << 32);
}

static int64_t sign_extend_8(uint8_t value) {
    return (value & 0x80U) ? (int64_t)value - 0x100 : (int64_t)value;
}

static int64_t sign_extend_32(uint32_t value) {
    return (value & 0x80000000U)
        ? (int64_t)value - 0x100000000LL
        : (int64_t)value;
}

static uint64_t x64_mask_for_width(uint8_t width) {
    switch (width) {
    case 8: return UINT8_MAX;
    case 16: return UINT16_MAX;
    case 32: return UINT32_MAX;
    case 64: return UINT64_MAX;
    default: return 0;
    }
}

static int branch_target(uint32_t next, int64_t displacement,
                         uint32_t code_size, uint32_t *target_out) {
    int64_t target;
    if (!target_out || next > code_size) return -1;
    target = (int64_t)next + displacement;
    if (target < 0 || (uint64_t)target >= code_size) return -1;
    *target_out = (uint32_t)target;
    return 0;
}

/* Decode a 64-bit effective address without executing it. REX-extended base
 * and index registers are accepted; address-size overrides and malformed or
 * truncated SIB/displacement fields are rejected. */
static int decode_memory_address(const uint8_t *code, uint32_t code_size,
                                 uint32_t *cursor_io, uint8_t modrm,
                                 uint8_t rex,
                                 dbt_op_t *op) {
    uint8_t mod = (uint8_t)(modrm >> 6);
    uint8_t rm = (uint8_t)(modrm & 7U);
    uint8_t base = rm;
    uint8_t needs_disp32 = 0;
    uint32_t cursor;
    if (!code || !cursor_io || !op || mod == 3) return -1;
    op->has_memory = 1;
    cursor = *cursor_io;

    if (rm == 4) {
        uint8_t sib;
        if (cursor >= code_size) return -1;
        sib = code[cursor++];
        op->address_scale = (uint8_t)(sib >> 6);
        uint8_t index = (uint8_t)((sib >> 3) & 7U);
        base = (uint8_t)(sib & 7U);
        if (index != 4 || (rex & 0x02U)) {
            op->address_index = (uint8_t)(index |
                ((rex & 0x02U) ? 8U : 0U));
            op->address_flags |= DBT_ADDRESS_HAS_INDEX;
        }
        if (mod == 0 && base == 5) {
            needs_disp32 = 1;
        } else {
            op->address_base = (uint8_t)(base |
                ((rex & 0x01U) ? 8U : 0U));
            op->address_flags |= DBT_ADDRESS_HAS_BASE;
        }
    } else if (mod == 0 && rm == 5) {
        op->address_flags |= DBT_ADDRESS_RIP_RELATIVE;
        needs_disp32 = 1;
    } else {
        op->address_base = (uint8_t)(base |
            ((rex & 0x01U) ? 8U : 0U));
        op->address_flags |= DBT_ADDRESS_HAS_BASE;
    }

    if (mod == 1) {
        if (cursor >= code_size) return -1;
        op->displacement = sign_extend_8(code[cursor++]);
    } else if (mod == 2 || needs_disp32) {
        if (code_size - cursor < 4U) return -1;
        op->displacement = sign_extend_32(read_u32_le(&code[cursor]));
        cursor += 4;
    }
    if (cursor - *cursor_io > 5U) return -1;
    *cursor_io = cursor;
    return 0;
}

static int sse_instruction_uses_66(uint8_t opcode) {
    switch (opcode) {
    case 0x10: case 0x11: case 0x28: case 0x29:
    case 0x62: case 0x6A: case 0x6C: case 0x6E: case 0x6F:
    case 0x70: case 0x72: case 0x73: case 0x76: case 0x7E: case 0x7F:
    case 0xD2: case 0xD4: case 0xD6: case 0xEB: case 0xEF: case 0xFE:
        return 1;
    default:
        return 0;
    }
}

static int decode_xmm_modrm(const uint8_t *code, uint32_t code_size,
                            uint32_t *cursor_io, uint8_t rex,
                            dbt_op_t *op, uint8_t *mod_out,
                            uint8_t *reg_out, uint8_t *rm_out) {
    uint8_t modrm;
    uint8_t mod;
    if (!code || !cursor_io || !op || !mod_out || !reg_out || !rm_out ||
        *cursor_io >= code_size)
        return -1;
    modrm = code[(*cursor_io)++];
    mod = (uint8_t)(modrm >> 6);
    *mod_out = mod;
    *reg_out = (uint8_t)(((modrm >> 3) & 7U) |
                         ((rex & 0x04U) ? 8U : 0U));
    *rm_out = (uint8_t)((modrm & 7U) | ((rex & 0x01U) ? 8U : 0U));
    if (mod != 3 && decode_memory_address(code, code_size, cursor_io,
                                           modrm, rex, op) != 0)
        return -1;
    return 0;
}

/* Decode only the supported software-guest subset. Unsupported prefixes,
 * unmodeled privileged effects, and unknown semantics are rejected. TSC and
 * FS/GS system registers are virtual guest state; scalar IN/OUT run through
 * the x86 Ring 3 TSS bitmap. LOCK is admitted below only for memory-destination
 * RMW operations; callers serialize guest operations, and LOCK stays off the
 * native path. */
static int decode_one(const driver_compat_x64_instance_t *instance,
                      const uint8_t *code, uint32_t code_size,
                      uint32_t offset, dbt_op_t *out) {
    uint32_t cursor = offset;
    uint32_t next;
    uint8_t rex = 0;
    uint8_t rex_w;
    uint8_t operand_size_override = 0;
    uint8_t segment_override = 0;
    uint8_t rep_prefix = 0;
    uint8_t repne_prefix = 0;
    uint8_t lock_prefix = 0;
    uint8_t legacy_prefix_count = 0;
    uint8_t opcode;
    if (!code || !out || offset >= code_size) return -1;

    while (cursor < code_size &&
           (code[cursor] == 0x66U || code[cursor] == 0x2EU ||
            code[cursor] == 0x64U || code[cursor] == 0x65U ||
            code[cursor] == 0xF2U || code[cursor] == 0xF3U ||
            code[cursor] == 0xF0U)) {
        if (legacy_prefix_count >= 14U) return -1;
        if (code[cursor] == 0x66U)
            operand_size_override = 1;
        else if (code[cursor] == 0x2EU)
            segment_override = 1U;
        else if (code[cursor] == 0x64U)
            segment_override = 2U;
        else if (code[cursor] == 0x65U)
            segment_override = 3U;
        else if (code[cursor] == 0xF3U)
            rep_prefix = 1;
        else if (code[cursor] == 0xF2U)
            repne_prefix = 1;
        else
            lock_prefix = 1;
        legacy_prefix_count++;
        cursor++;
    }
    if (cursor >= code_size) return -1;
    if ((code[cursor] & 0xF0U) == 0x40U) {
        rex = code[cursor];
        if (++cursor >= code_size) return -1;
    }
    rex_w = (uint8_t)((rex & 0x08U) != 0);
    opcode = code[cursor++];
    if (legacy_prefix_count != 0) {
        uint8_t extended_opcode = opcode == 0x0F && cursor < code_size
            ? code[cursor] : 0;
        uint8_t is_prefixed_nop = !lock_prefix &&
            !repne_prefix &&
            ((!rep_prefix &&
              (opcode == 0x90 ||
               (opcode == 0x0F && extended_opcode == 0x1F))) ||
             (rep_prefix && legacy_prefix_count == 1U && rex == 0 &&
              !operand_size_override && !segment_override &&
              opcode == 0x90));
        uint8_t is_endbr64 = legacy_prefix_count == 1U &&
            rep_prefix && !lock_prefix && !repne_prefix &&
            !operand_size_override && !segment_override && rex == 0 &&
            opcode == 0x0F && extended_opcode == 0x1E &&
            cursor + 1U < code_size && code[cursor + 1U] == 0xFAU;
        uint8_t is_supported_width_override =
            legacy_prefix_count == 1U && operand_size_override &&
            !lock_prefix &&
            !segment_override && !rep_prefix && !repne_prefix &&
            (opcode == 0x01 || opcode == 0x03 || opcode == 0x09 ||
             opcode == 0x0B || opcode == 0x11 || opcode == 0x13 ||
             opcode == 0x19 || opcode == 0x1B || opcode == 0x21 ||
             opcode == 0x23 || opcode == 0x29 || opcode == 0x2B ||
             opcode == 0x31 || opcode == 0x33 || opcode == 0x80 || opcode == 0x81 ||
             opcode == 0x83 || opcode == 0x89 || opcode == 0x8B ||
             opcode == 0x86 || opcode == 0x87 || opcode == 0xC7 ||
             opcode == 0xFF || opcode == 0x98 || opcode == 0x99 ||
             opcode == 0xC1 || opcode == 0xD1 || opcode == 0xD3 ||
             (opcode >= 0xB8 && opcode <= 0xBF) ||
             opcode == 0xF6 || opcode == 0xF7 || opcode == 0x38 ||
             opcode == 0x39 || opcode == 0x3A || opcode == 0x3B ||
             opcode == 0x69 || opcode == 0x6B || opcode == 0x84 ||
             opcode == 0x85 || opcode == 0xE5 || opcode == 0xE7 ||
             opcode == 0xED || opcode == 0xEF ||
             (opcode == 0x0F &&
              (extended_opcode == 0xA3 || extended_opcode == 0xAF ||
               extended_opcode == 0xBC || extended_opcode == 0xBD ||
               extended_opcode == 0xAB || extended_opcode == 0xB1 ||
               extended_opcode == 0xB3 || extended_opcode == 0xBA ||
               extended_opcode == 0xBB || extended_opcode == 0xC1)));
        uint8_t is_supported_sse_66 = operand_size_override &&
            !lock_prefix && !segment_override && !rep_prefix &&
            opcode == 0x0F &&
            !repne_prefix &&
            sse_instruction_uses_66(extended_opcode);
        uint8_t is_supported_sse_f3 = legacy_prefix_count == 1U &&
            rep_prefix && !lock_prefix && !operand_size_override &&
            !segment_override &&
            !repne_prefix &&
            opcode == 0x0F &&
            (extended_opcode == 0x6F || extended_opcode == 0x7E ||
             extended_opcode == 0x7F);
        uint8_t is_supported_sse_f2 = legacy_prefix_count == 1U &&
            repne_prefix && !lock_prefix && !operand_size_override &&
            !segment_override && !rep_prefix && opcode == 0x0F &&
            (extended_opcode == 0x10 || extended_opcode == 0x11);
        uint8_t is_supported_popcnt = rep_prefix && !repne_prefix &&
            !lock_prefix &&
            (segment_override == 0U || segment_override == 2U ||
             segment_override == 3U) &&
            legacy_prefix_count == 1U +
                (uint8_t)operand_size_override +
                (uint8_t)(segment_override != 0U) &&
            opcode == 0x0F && extended_opcode == 0xB8U;
        uint8_t is_supported_rep_stos = rep_prefix &&
            legacy_prefix_count == 1U + (uint8_t)operand_size_override &&
            !lock_prefix && !segment_override && !repne_prefix &&
            ((opcode == 0xAAU && !operand_size_override) ||
             opcode == 0xABU);
        uint8_t is_supported_rep_movs = rep_prefix &&
            legacy_prefix_count == 1U + (uint8_t)operand_size_override &&
            !lock_prefix && !segment_override && !repne_prefix &&
            ((opcode == 0xA4U && !operand_size_override) ||
             opcode == 0xA5U);
        uint8_t is_supported_lock_prefix = lock_prefix &&
            legacy_prefix_count == 1U + (uint8_t)operand_size_override &&
            !segment_override && !rep_prefix && !repne_prefix &&
            (opcode == 0x01 || opcode == 0x09 || opcode == 0x11 ||
             opcode == 0x19 || opcode == 0x21 || opcode == 0x29 ||
             opcode == 0x31 || opcode == 0x80 || opcode == 0x81 ||
             opcode == 0x83 || opcode == 0x86 || opcode == 0x87 ||
             opcode == 0xFE || opcode == 0xFF ||
             (opcode == 0x0F &&
              (extended_opcode == 0xAB || extended_opcode == 0xB0 ||
               extended_opcode == 0xB1 || extended_opcode == 0xB3 ||
               extended_opcode == 0xBA || extended_opcode == 0xBB ||
               extended_opcode == 0xC0 || extended_opcode == 0xC1 ||
               extended_opcode == 0xC7)));
        uint8_t is_supported_segment_override =
            (segment_override == 2U || segment_override == 3U) &&
            legacy_prefix_count == 1U && !operand_size_override &&
            !lock_prefix && !rep_prefix && !repne_prefix;
        if (!is_prefixed_nop && !is_endbr64 && !is_supported_popcnt &&
            !is_supported_width_override &&
            !is_supported_sse_66 && !is_supported_sse_f3 &&
            !is_supported_sse_f2 && !is_supported_rep_stos &&
            !is_supported_rep_movs && !is_supported_segment_override &&
            !is_supported_lock_prefix)
            return -1;
    }

    dbt_op_t op = {0};
    op.width = rex_w ? 64 : (operand_size_override ? 16 : 32);

    if (opcode == 0x98U || opcode == 0x99U) {
        op.opcode = opcode == 0x98U ? DBT_OP_CWDE : DBT_OP_CWD;
        goto decoded;
    }
    if (opcode == 0xA4U || opcode == 0xA5U) {
        if (!rep_prefix ||
            legacy_prefix_count != 1U + (uint8_t)operand_size_override ||
            (opcode == 0xA4U && operand_size_override))
            return -1;
        op.opcode = DBT_OP_REP_MOVS;
        if (opcode == 0xA4U) op.width = 8U;
        goto decoded;
    }
    if (opcode == 0xAAU || opcode == 0xABU) {
        if (!rep_prefix ||
            legacy_prefix_count != 1U + (uint8_t)operand_size_override ||
            (opcode == 0xAAU && operand_size_override))
            return -1;
        op.opcode = DBT_OP_REP_STOS;
        if (opcode == 0xAAU) op.width = 8U;
        goto decoded;
    }
    if (opcode == 0xCCU || opcode == 0xCDU) {
        if (legacy_prefix_count || rex) return -1;
        op.opcode = DBT_OP_GUEST_TRAP;
        if (opcode == 0xCDU) {
            if (cursor >= code_size) return -1;
            op.immediate = code[cursor++];
        } else {
            op.immediate = 3U;
        }
        goto decoded;
    }

    if (opcode == 0xE4 || opcode == 0xE5 ||
        opcode == 0xE6 || opcode == 0xE7 ||
        (opcode >= 0xEC && opcode <= 0xEF)) {
#if !defined(__x86_64__)
        /* AArch64 has no architectural port-I/O instruction or backend yet. */
        return -1;
#else
        if (rex != 0) return -1;
        op.opcode = (opcode == 0xE4 || opcode == 0xE5 ||
                     opcode == 0xEC || opcode == 0xED)
            ? DBT_OP_IN_PORT : DBT_OP_OUT_PORT;
        op.width = (opcode == 0xE4 || opcode == 0xE6)
            ? 8U : (operand_size_override ? 16U : 32U);
        op.immediate_source = (opcode >= 0xE4 && opcode <= 0xE7);
        if (op.immediate_source) {
            if (cursor >= code_size) return -1;
            op.immediate = code[cursor++];
        }
        goto decoded;
#endif
    } else if (opcode == 0x90 && (rex & 0x07U) == 0) {
        op.opcode = rep_prefix ? DBT_OP_PAUSE : DBT_OP_NOP;
    } else if ((opcode == 0x9CU || opcode == 0x9DU) && rex == 0) {
        /* PUSHFQ/POPFQ operate only on the guest's modeled flags. */
        op.opcode = opcode == 0x9CU ? DBT_OP_PUSH_FLAGS : DBT_OP_POP_FLAGS;
        op.width = 64U;
    } else if ((opcode == 0xFAU || opcode == 0xFBU) && rex == 0) {
        /* CLI/STI change virtual guest IF; the host CPU never executes them. */
        op.opcode = opcode == 0xFAU ? DBT_OP_CLI : DBT_OP_STI;
    } else if ((opcode & 0xF8U) == 0xB0U) {
        uint8_t register_code = (uint8_t)(opcode & 7U);
        if (cursor >= code_size) return -1;
        op.opcode = DBT_OP_MOV_IMM;
        op.width = 8;
        op.dst = (uint8_t)(register_code | ((rex & 0x01U) ? 8U : 0U));
        if (rex == 0 && register_code >= 4U) {
            op.dst = (uint8_t)(register_code - 4U);
            op.dst_high_byte = 1;
        }
        op.immediate = code[cursor++];
    } else if ((opcode & 0xF8U) == 0xB8U) {
        uint32_t reg = (opcode & 7U) | ((rex & 0x01U) ? 8U : 0U);
        op.width = rex_w ? 64 : (operand_size_override ? 16 : 32);
        uint32_t immediate_size = op.width == 64 ? 8U :
            (op.width == 16 ? 2U : 4U);
        if (immediate_size > code_size - cursor) return -1;
        op.opcode = DBT_OP_MOV_IMM;
        op.dst = (uint8_t)reg;
        op.immediate = op.width == 64 ? read_u64_le(&code[cursor]) :
            (op.width == 16 ? read_u16_le(&code[cursor])
                            : read_u32_le(&code[cursor]));
        cursor += immediate_size;
    } else if ((opcode & 0xF8U) == 0x50U) {
        op.opcode = DBT_OP_PUSH_REG;
        op.dst = (uint8_t)((opcode & 7U) | ((rex & 0x01U) ? 8U : 0U));
        op.width = 64;
    } else if ((opcode & 0xF8U) == 0x58U) {
        op.opcode = DBT_OP_POP_REG;
        op.dst = (uint8_t)((opcode & 7U) | ((rex & 0x01U) ? 8U : 0U));
        op.width = 64;
    } else if (opcode == 0x63) {
        uint8_t modrm;
        uint8_t mod;
        uint8_t reg;
        uint8_t rm;
        if (cursor >= code_size) return -1;
        modrm = code[cursor++];
        mod = (uint8_t)(modrm >> 6);
        reg = (uint8_t)(((modrm >> 3) & 7U) |
                        ((rex & 0x04U) ? 8U : 0U));
        rm = (uint8_t)((modrm & 7U) | ((rex & 0x01U) ? 8U : 0U));
        op.opcode = DBT_OP_MOVSXD;
        op.dst = reg;
        if (mod == 3) {
            op.src = rm;
        } else if (decode_memory_address(code, code_size, &cursor,
                                         modrm, rex, &op) != 0) {
            return -1;
        }
    } else if (opcode == 0xC6 || opcode == 0xC7) {
        uint8_t modrm;
        uint8_t mod;
        uint8_t rm;
        uint32_t immediate_size = opcode == 0xC6 ? 1U : 4U;
        if (cursor >= code_size) return -1;
        modrm = code[cursor++];
        mod = (uint8_t)(modrm >> 6);
        if (((modrm >> 3) & 7U) != 0 || (rex & 0x04U)) return -1;
        op.width = opcode == 0xC6 ? 8 :
            (rex_w ? 64 : (operand_size_override ? 16 : 32));
        if (opcode == 0xC7 && op.width == 16) immediate_size = 2U;
        rm = (uint8_t)((modrm & 7U) | ((rex & 0x01U) ? 8U : 0U));
        if (mod == 3) {
            op.opcode = DBT_OP_MOV_IMM;
            op.dst = rm;
            if (opcode == 0xC6 && rex == 0 && (modrm & 7U) >= 4U) {
                op.dst = (uint8_t)((modrm & 7U) - 4U);
                op.dst_high_byte = 1;
            }
        } else {
            if (decode_memory_address(code, code_size, &cursor,
                                      modrm, rex, &op) != 0)
                return -1;
            op.opcode = DBT_OP_STORE_IMM;
        }
        if (immediate_size > code_size - cursor) return -1;
        if (opcode == 0xC6) {
            op.immediate = code[cursor];
        } else {
            uint32_t immediate = op.width == 16
                ? read_u16_le(&code[cursor]) : read_u32_le(&code[cursor]);
            op.immediate = rex_w ? (uint64_t)sign_extend_32(immediate)
                : (op.width == 16 ? (uint16_t)immediate : immediate);
        }
        cursor += immediate_size;
    } else if (opcode == 0x69 || opcode == 0x6B) {
        uint8_t modrm;
        uint8_t mod;
        uint8_t reg;
        uint8_t rm;
        uint32_t immediate_size = opcode == 0x6B ? 1U : 4U;
        if (cursor >= code_size) return -1;
        modrm = code[cursor++];
        mod = (uint8_t)(modrm >> 6);
        reg = (uint8_t)(((modrm >> 3) & 7U) |
                        ((rex & 0x04U) ? 8U : 0U));
        rm = (uint8_t)((modrm & 7U) | ((rex & 0x01U) ? 8U : 0U));
        op.opcode = DBT_OP_IMUL;
        op.dst = reg;
        op.width = rex_w ? 64 : (operand_size_override ? 16 : 32);
        op.immediate_source = 1;
        if (mod == 3) {
            op.src = rm;
        } else if (decode_memory_address(code, code_size, &cursor,
                                         modrm, rex, &op) != 0) {
            return -1;
        }
        if (opcode == 0x6B) {
            if (cursor >= code_size) return -1;
            op.immediate = (uint64_t)sign_extend_8(code[cursor++]);
        } else {
            if (op.width == 16) immediate_size = 2U;
            if (code_size - cursor < immediate_size) return -1;
            uint32_t immediate = op.width == 16
                ? read_u16_le(&code[cursor]) : read_u32_le(&code[cursor]);
            op.immediate = rex_w ? (uint64_t)sign_extend_32(immediate)
                : (op.width == 16 ? (uint16_t)immediate : immediate);
            cursor += immediate_size;
        }
    } else if (opcode == 0x80 || opcode == 0x81 || opcode == 0x83) {
        uint8_t modrm;
        uint8_t group;
        uint8_t mod;
        uint8_t rm_code;
        if (cursor >= code_size) return -1;
        modrm = code[cursor++];
        mod = (uint8_t)(modrm >> 6);
        group = (uint8_t)((modrm >> 3) & 7U);
        if (rex & 0x04U) return -1;
        switch (group) {
        case 0: op.opcode = DBT_OP_ADD_IMM; break;
        case 1: op.opcode = DBT_OP_OR_IMM; break;
        case 2: op.opcode = DBT_OP_ADC_IMM; break;
        case 3: op.opcode = DBT_OP_SBB_IMM; break;
        case 4: op.opcode = DBT_OP_AND_IMM; break;
        case 5: op.opcode = DBT_OP_SUB_IMM; break;
        case 6: op.opcode = DBT_OP_XOR_IMM; break;
        case 7: op.opcode = DBT_OP_CMP_IMM; break;
        default: return -1;
        }
        op.width = opcode == 0x80 ? 8 :
            (rex_w ? 64 : (operand_size_override ? 16 : 32));
        rm_code = (uint8_t)(modrm & 7U);
        op.dst = (uint8_t)(rm_code | ((rex & 0x01U) ? 8U : 0U));
        if (mod == 3 && opcode == 0x80 && rex == 0 && rm_code >= 4U) {
            op.dst = (uint8_t)(rm_code - 4U);
            op.dst_high_byte = 1;
        } else if (mod != 3) {
            if (decode_memory_address(code, code_size, &cursor,
                                      modrm, rex, &op) != 0)
                return -1;
            op.memory_is_lhs = 1;
        }
        if (opcode == 0x83) {
            if (cursor >= code_size) return -1;
            op.immediate = (uint64_t)sign_extend_8(code[cursor++]);
        } else if (opcode == 0x80) {
            if (cursor >= code_size) return -1;
            op.immediate = code[cursor++];
        } else {
            uint32_t immediate_size = op.width == 16 ? 2U : 4U;
            if (code_size - cursor < immediate_size) return -1;
            uint32_t immediate = op.width == 16
                ? read_u16_le(&code[cursor]) : read_u32_le(&code[cursor]);
            op.immediate = rex_w ? (uint64_t)sign_extend_32(immediate)
                                 : (op.width == 16 ? (uint16_t)immediate
                                                   : immediate);
            cursor += immediate_size;
        }
    } else if (opcode == 0xF6 || opcode == 0xF7) {
        uint8_t modrm;
        uint8_t mod;
        uint8_t group;
        uint8_t rm_code;
        if (cursor >= code_size) return -1;
        modrm = code[cursor++];
        mod = (uint8_t)(modrm >> 6);
        group = (uint8_t)((modrm >> 3) & 7U);
        if ((rex & 0x04U) ||
            (group != 0 && group != 2 && group != 3 && group != 4 &&
             !(group == 6 && opcode == 0xF7) && group != 7))
            return -1;
        op.width = opcode == 0xF6 ? 8 :
            (rex_w ? 64 : (operand_size_override ? 16 : 32));
        op.opcode = group == 0 ? DBT_OP_TEST :
                    group == 2 ? DBT_OP_NOT :
                    group == 3 ? DBT_OP_NEG :
                    group == 4 ? DBT_OP_MUL :
                    group == 7 ? DBT_OP_IDIV : DBT_OP_DIV;
        if (group == 0) op.immediate_source = 1;
        rm_code = (uint8_t)(modrm & 7U);
        op.dst = (uint8_t)(rm_code | ((rex & 0x01U) ? 8U : 0U));
        op.src = op.dst;
        if (mod == 3 && opcode == 0xF6 && rex == 0 && rm_code >= 4U) {
            op.dst = (uint8_t)(rm_code - 4U);
            op.src = op.dst;
            op.dst_high_byte = 1;
        } else if (mod != 3) {
            if (decode_memory_address(code, code_size, &cursor,
                                      modrm, rex, &op) != 0)
                return -1;
            op.memory_is_lhs = 1;
        }
        if (group == 6 && op.width == 8) return -1;
        if (group == 0) {
            uint32_t immediate_size = op.width == 8 ? 1U :
                (op.width == 16 ? 2U : 4U);
            if (immediate_size > code_size - cursor) return -1;
            if (op.width == 8) {
                op.immediate = code[cursor];
            } else {
                uint32_t immediate = op.width == 16
                    ? read_u16_le(&code[cursor]) : read_u32_le(&code[cursor]);
                op.immediate = rex_w ? (uint64_t)sign_extend_32(immediate)
                    : (op.width == 16 ? (uint16_t)immediate : immediate);
            }
            cursor += immediate_size;
        }
    } else if (opcode == 0xC0 || opcode == 0xC1 || opcode == 0xD0 ||
               opcode == 0xD1 || opcode == 0xD2 || opcode == 0xD3) {
        uint8_t modrm;
        uint8_t group;
        uint8_t rm_code;
        uint8_t byte_width =
            opcode == 0xC0 || opcode == 0xD0 || opcode == 0xD2;
        if (cursor >= code_size) return -1;
        modrm = code[cursor++];
        group = (uint8_t)((modrm >> 3) & 7U);
        /* The first implementation handles register destinations only. */
        if ((modrm >> 6) != 3) return -1;
        if (byte_width && group != 2U && group != 3U) return -1;
        switch (group) {
        case 0: op.opcode = DBT_OP_ROL; break;
        case 1: op.opcode = DBT_OP_ROR; break;
        case 2: op.opcode = DBT_OP_RCL; break;
        case 3: op.opcode = DBT_OP_RCR; break;
        case 4: op.opcode = DBT_OP_SHL; break; /* SHL / SAL */
        case 5: op.opcode = DBT_OP_SHR; break;
        case 7: op.opcode = DBT_OP_SAR; break;
        default: return -1;
        }
        rm_code = (uint8_t)(modrm & 7U);
        op.width = byte_width ? 8U :
            (rex_w ? 64U : (operand_size_override ? 16U : 32U));
        op.dst = (uint8_t)(rm_code | ((rex & 0x01U) ? 8U : 0U));
        if (byte_width && rex == 0U && rm_code >= 4U) {
            op.dst = (uint8_t)(rm_code - 4U);
            op.dst_high_byte = 1U;
        }
        if (opcode == 0xD2 || opcode == 0xD3) {
            op.count_from_cl = 1;
        } else if (opcode == 0xD0 || opcode == 0xD1) {
            op.immediate = 1;
        } else {
            if (cursor >= code_size) return -1;
            op.immediate = code[cursor++];
        }
    } else if (opcode == 0xFE || opcode == 0xFF) {
        uint8_t modrm;
        uint8_t group;
        uint8_t mod;
        uint8_t rm_code;
        if (cursor >= code_size) return -1;
        modrm = code[cursor++];
        mod = (uint8_t)(modrm >> 6);
        group = (uint8_t)((modrm >> 3) & 7U);
        if ((rex & 0x04U) ||
            (opcode == 0xFE ? (group != 0U && group != 1U) :
             (group != 0U && group != 1U && group != 2U && group != 4U)))
            return -1;
        rm_code = (uint8_t)(modrm & 7U);
        if (group <= 1U) {
            op.width = opcode == 0xFE ? 8U :
                (rex_w ? 64U : (operand_size_override ? 16U : 32U));
            op.opcode = group == 0U ? DBT_OP_INC : DBT_OP_DEC;
            op.dst = (uint8_t)(rm_code | ((rex & 0x01U) ? 8U : 0U));
            op.memory_is_lhs = 1U;
            if (opcode == 0xFE && mod == 3U && rex == 0U && rm_code >= 4U) {
                op.dst = (uint8_t)(rm_code - 4U);
                op.dst_high_byte = 1U;
            }
            if (mod != 3U &&
                decode_memory_address(code, code_size, &cursor, modrm,
                                      rex, &op) != 0)
                return -1;
        } else if (opcode == 0xFF && !operand_size_override) {
            op.width = 64U;
            if (mod == 3U) {
                op.dst = (uint8_t)(rm_code |
                                   ((rex & 0x01U) ? 8U : 0U));
                op.opcode = group == 2U ? DBT_OP_CALL_REG : DBT_OP_JMP_REG;
            } else {
                if (decode_memory_address(code, code_size, &cursor,
                                          modrm, rex, &op) != 0)
                    return -1;
                op.opcode = group == 2U ? DBT_OP_CALL_MEM : DBT_OP_JMP_MEM;
            }
        } else {
            return -1;
        }
    } else if (opcode == 0xC9) {
        op.opcode = DBT_OP_LEAVE;
    } else if (opcode == 0x86 || opcode == 0x87) {
        uint8_t modrm;
        uint8_t mod;
        uint8_t reg_code;
        uint8_t rm_code;
        uint8_t reg;
        uint8_t rm;
        uint8_t reg_high_byte = 0;
        uint8_t rm_high_byte = 0;
        uint8_t is_byte = opcode == 0x86;
        if (cursor >= code_size) return -1;
        modrm = code[cursor++];
        mod = (uint8_t)(modrm >> 6);
        reg_code = (uint8_t)((modrm >> 3) & 7U);
        rm_code = (uint8_t)(modrm & 7U);
        reg = (uint8_t)(reg_code | ((rex & 0x04U) ? 8U : 0U));
        rm = (uint8_t)(rm_code | ((rex & 0x01U) ? 8U : 0U));
        if (is_byte && rex == 0 && reg_code >= 4U) {
            reg = (uint8_t)(reg_code - 4U);
            reg_high_byte = 1;
        }
        if (is_byte && mod == 3 && rex == 0 && rm_code >= 4U) {
            rm = (uint8_t)(rm_code - 4U);
            rm_high_byte = 1;
        }
        op.opcode = DBT_OP_XCHG;
        op.width = is_byte ? 8U :
            (rex_w ? 64U : (operand_size_override ? 16U : 32U));
        op.dst = rm;
        op.src = reg;
        op.dst_high_byte = rm_high_byte;
        op.src_high_byte = reg_high_byte;
        if (mod != 3) {
            if (decode_memory_address(code, code_size, &cursor,
                                      modrm, rex, &op) != 0)
                return -1;
            op.memory_is_lhs = 1;
        }
    } else if (opcode == 0x88 || opcode == 0x89 || opcode == 0x8A ||
               opcode == 0x8B || opcode == 0x8D ||
               opcode == 0x09 || opcode == 0x0B ||
               opcode == 0x11 || opcode == 0x13 ||
               opcode == 0x19 || opcode == 0x1B ||
               opcode == 0x21 || opcode == 0x23 ||
               opcode == 0x01 || opcode == 0x03 ||
               opcode == 0x29 || opcode == 0x2B ||
               opcode == 0x31 || opcode == 0x33 ||
               opcode == 0x38 || opcode == 0x39 || opcode == 0x3A ||
               opcode == 0x3B || opcode == 0x84 || opcode == 0x85) {
        uint8_t modrm;
        uint8_t reg;
        uint8_t mod;
        if (cursor >= code_size) return -1;
        modrm = code[cursor++];
        mod = (uint8_t)(modrm >> 6);
        reg = (uint8_t)(((modrm >> 3) & 7U) |
                        ((rex & 0x04U) ? 8U : 0U));
        if (opcode == 0x8D) {
            if (mod == 3 ||
                decode_memory_address(code, code_size, &cursor,
                                      modrm, rex, &op) != 0)
                return -1;
            op.opcode = DBT_OP_LEA;
            op.dst = reg;
        } else if (opcode == 0x88 || opcode == 0x89 ||
                   opcode == 0x8A || opcode == 0x8B) {
            uint8_t is_byte = opcode == 0x88 || opcode == 0x8A;
            uint8_t register_code = (uint8_t)((modrm >> 3) & 7U);
            uint8_t rm_code = (uint8_t)(modrm & 7U);
            uint8_t rm = (uint8_t)(rm_code |
                                   ((rex & 0x01U) ? 8U : 0U));
            uint8_t byte_reg = (uint8_t)(register_code |
                                         ((rex & 0x04U) ? 8U : 0U));
            uint8_t reg_high_byte = 0;
            uint8_t rm_high_byte = 0;
            op.width = is_byte ? 8 :
                (rex_w ? 64 : (operand_size_override ? 16 : 32));
            if (is_byte && rex == 0 && register_code >= 4U) {
                byte_reg = (uint8_t)(register_code - 4U);
                reg_high_byte = 1;
            }
            if (is_byte && mod == 3 && rex == 0 && rm_code >= 4U) {
                rm = (uint8_t)(rm_code - 4U);
                rm_high_byte = 1;
            }
            if (mod == 3) {
                op.opcode = DBT_OP_MOV_REG;
                if (opcode == 0x88 || opcode == 0x89) {
                    op.dst = rm;
                    op.src = byte_reg;
                    op.dst_high_byte = rm_high_byte;
                    op.src_high_byte = reg_high_byte;
                } else {
                    op.dst = byte_reg;
                    op.src = rm;
                    op.dst_high_byte = reg_high_byte;
                    op.src_high_byte = rm_high_byte;
                }
            } else {
                if (decode_memory_address(code, code_size, &cursor,
                                          modrm, rex, &op) != 0)
                    return -1;
                if (opcode == 0x88 || opcode == 0x89) {
                    op.opcode = DBT_OP_STORE;
                    op.dst = byte_reg;
                    op.dst_high_byte = reg_high_byte;
                } else {
                    op.opcode = DBT_OP_LOAD;
                    op.dst = byte_reg;
                    op.dst_high_byte = reg_high_byte;
                }
            }
        } else {
            uint8_t rm_code = (uint8_t)(modrm & 7U);
            uint8_t reg_code = (uint8_t)((modrm >> 3) & 7U);
            uint8_t rm = (uint8_t)(rm_code |
                                   ((rex & 0x01U) ? 8U : 0U));
            uint8_t reg_high_byte = 0;
            uint8_t rm_high_byte = 0;
            uint8_t is_byte = opcode == 0x38 || opcode == 0x3A ||
                              opcode == 0x84;
            uint8_t is_compare = opcode == 0x38 || opcode == 0x39 ||
                                 opcode == 0x3A || opcode == 0x3B;
            uint8_t reg_is_lhs = opcode == 0x3A || opcode == 0x3B;
            if (is_byte && rex == 0 && reg_code >= 4U) {
                reg = (uint8_t)(reg_code - 4U);
                reg_high_byte = 1;
            }
            if (is_byte && mod == 3 && rex == 0 && rm_code >= 4U) {
                rm = (uint8_t)(rm_code - 4U);
                rm_high_byte = 1;
            }
            if (is_compare || opcode == 0x84 || opcode == 0x85) {
                op.opcode = is_compare ? DBT_OP_CMP : DBT_OP_TEST;
                op.width = is_byte ? 8 :
                    (rex_w ? 64 : (operand_size_override ? 16 : 32));
                if (reg_is_lhs) {
                    op.dst = reg;
                    op.dst_high_byte = reg_high_byte;
                    op.src = rm;
                    op.src_high_byte = rm_high_byte;
                } else {
                    op.dst = rm;
                    op.dst_high_byte = rm_high_byte;
                    op.src = reg;
                    op.src_high_byte = reg_high_byte;
                }
                if (mod != 3) {
                    if (decode_memory_address(code, code_size, &cursor,
                                              modrm, rex, &op) != 0)
                        return -1;
                    op.memory_is_lhs = !reg_is_lhs;
                }
                goto decoded;
            }
            if (mod != 3) {
                if (decode_memory_address(code, code_size, &cursor,
                                          modrm, rex, &op) != 0)
                    return -1;
                op.memory_is_lhs = opcode == 0x01 || opcode == 0x09 ||
                                   opcode == 0x11 || opcode == 0x19 ||
                                   opcode == 0x21 || opcode == 0x29 ||
                                   opcode == 0x31;
            }
            switch (opcode) {
            case 0x01: op.opcode = DBT_OP_ADD; op.dst = rm; op.src = reg; break;
            case 0x03: op.opcode = DBT_OP_ADD; op.dst = reg; op.src = rm; break;
            case 0x09: op.opcode = DBT_OP_OR; op.dst = rm; op.src = reg; break;
            case 0x0B: op.opcode = DBT_OP_OR; op.dst = reg; op.src = rm; break;
            case 0x11: op.opcode = DBT_OP_ADC; op.dst = rm; op.src = reg; break;
            case 0x13: op.opcode = DBT_OP_ADC; op.dst = reg; op.src = rm; break;
            case 0x19: op.opcode = DBT_OP_SBB; op.dst = rm; op.src = reg; break;
            case 0x1B: op.opcode = DBT_OP_SBB; op.dst = reg; op.src = rm; break;
            case 0x21: op.opcode = DBT_OP_AND; op.dst = rm; op.src = reg; break;
            case 0x23: op.opcode = DBT_OP_AND; op.dst = reg; op.src = rm; break;
            case 0x29: op.opcode = DBT_OP_SUB; op.dst = rm; op.src = reg; break;
            case 0x2B: op.opcode = DBT_OP_SUB; op.dst = reg; op.src = rm; break;
            case 0x31: op.opcode = DBT_OP_XOR; op.dst = rm; op.src = reg; break;
            case 0x33: op.opcode = DBT_OP_XOR; op.dst = reg; op.src = rm; break;
            case 0x39: op.opcode = DBT_OP_CMP; op.dst = rm; op.src = reg; break;
            case 0x3B: op.opcode = DBT_OP_CMP; op.dst = reg; op.src = rm; break;
            case 0x85: op.opcode = DBT_OP_TEST; op.dst = rm; op.src = reg; break;
            default: return -1;
            }
        }
    } else if (opcode == 0x0F) {
        uint8_t extended_opcode;
        uint8_t condition;
        int64_t displacement;
        if (cursor >= code_size) return -1;
        extended_opcode = code[cursor++];
        if (extended_opcode == 0x1F) {
            uint8_t modrm;
            uint8_t mod;
            if (cursor >= code_size) return -1;
            modrm = code[cursor++];
            mod = (uint8_t)(modrm >> 6);
            /* NOP r/m is encoded with the /0 extension. Address bytes are
             * consumed for boundary validation but are never dereferenced. */
            if (mod == 3 || ((modrm >> 3) & 7U) != 0 || (rex & 0x04U))
                return -1;
            if (decode_memory_address(code, code_size, &cursor, modrm,
                                     rex, &op) != 0)
                return -1;
            op.opcode = DBT_OP_NOP;
            goto decoded;
        }
        if (extended_opcode == 0x1E) {
            /* CET is not exposed by the synthetic guest CPUID. Accept only
             * the 64-bit ENDBR encoding as a non-branching NOP; reject the
             * 32-bit form and every other 0F 1E encoding. */
            if (legacy_prefix_count != 1U || !rep_prefix ||
                lock_prefix || repne_prefix || operand_size_override ||
                segment_override || rex != 0 || cursor >= code_size ||
                code[cursor++] != 0xFAU)
                return -1;
            op.opcode = DBT_OP_NOP;
            goto decoded;
        }
        if (extended_opcode == 0xA2) {
            op.opcode = DBT_OP_CPUID;
            op.width = 32U;
            goto decoded;
        }
        if (extended_opcode == 0x31U) {
            op.opcode = DBT_OP_RDTSC;
            op.width = 64U;
            goto decoded;
        }
        if (extended_opcode == 0x30U || extended_opcode == 0x32U) {
            if (rex != 0) return -1;
            op.opcode = extended_opcode == 0x32U
                ? DBT_OP_RDMSR : DBT_OP_WRMSR;
            op.width = 64U;
            goto decoded;
        }
        if (extended_opcode == 0x01U) {
            uint8_t modrm;
            if (rex != 0 || cursor >= code_size) return -1;
            modrm = code[cursor++];
            if (modrm == 0xD0U)
                op.opcode = DBT_OP_XGETBV;
            else if (modrm == 0xF8U)
                op.opcode = DBT_OP_SWAPGS;
            else
                return -1;
            goto decoded;
        }
        if (extended_opcode == 0x0DU) {
            uint8_t modrm;
            if (cursor >= code_size) return -1;
            modrm = code[cursor++];
            /* PREFETCH /0 and PREFETCHW /1 are hints. Decode their bounded
             * effective address, but never read guest or host memory. */
            if ((modrm >> 6) == 3U ||
                (((modrm >> 3) & 7U) != 0U &&
                 ((modrm >> 3) & 7U) != 1U) ||
                (rex & 0x04U) ||
                decode_memory_address(code, code_size, &cursor, modrm,
                                      rex, &op) != 0)
                return -1;
            op.opcode = DBT_OP_NOP;
            goto decoded;
        }
        if (extended_opcode == 0x18U) {
            uint8_t modrm;
            if (cursor >= code_size) return -1;
            modrm = code[cursor++];
            if ((modrm >> 6) == 3U || ((modrm >> 3) & 7U) > 3U ||
                (rex & 0x04U) ||
                decode_memory_address(code, code_size, &cursor, modrm,
                                      rex, &op) != 0)
                return -1;
            /* PREFETCH hints never read or translate the guest address. */
            op.opcode = DBT_OP_NOP;
            goto decoded;
        }
        if (extended_opcode == 0xAEU) {
            if (rex != 0 || cursor >= code_size) return -1;
            uint8_t fence_encoding = code[cursor++];
            if (fence_encoding == 0xE8U)
                op.opcode = DBT_OP_LFENCE;
            else if (fence_encoding == 0xF0U)
                op.opcode = DBT_OP_MFENCE;
            else if (fence_encoding == 0xF8U)
                op.opcode = DBT_OP_SFENCE;
            else
                return -1;
            goto decoded;
        }
        if (extended_opcode == 0xA3 || extended_opcode == 0xAB ||
            extended_opcode == 0xB3 || extended_opcode == 0xBB) {
            uint8_t modrm;
            uint8_t mod;
            uint8_t reg;
            uint8_t rm;
            if (cursor >= code_size) return -1;
            modrm = code[cursor++];
            mod = (uint8_t)(modrm >> 6);
            reg = (uint8_t)(((modrm >> 3) & 7U) |
                            ((rex & 0x04U) ? 8U : 0U));
            rm = (uint8_t)((modrm & 7U) | ((rex & 0x01U) ? 8U : 0U));
            op.opcode = extended_opcode == 0xA3 ? DBT_OP_BT :
                        extended_opcode == 0xAB ? DBT_OP_BTS :
                        extended_opcode == 0xB3 ? DBT_OP_BTR : DBT_OP_BTC;
            op.src = reg;
            op.width = rex_w ? 64 :
                (operand_size_override ? 16 : 32);
            if (mod == 3) {
                op.dst = rm;
            } else if (decode_memory_address(code, code_size, &cursor,
                                              modrm, rex, &op) != 0) {
                return -1;
            } else {
                op.memory_is_lhs = 1U;
            }
            goto decoded;
        }
        if (extended_opcode == 0xBC || extended_opcode == 0xBD) {
            uint8_t modrm;
            uint8_t mod;
            uint8_t reg;
            uint8_t rm;
            if (cursor >= code_size) return -1;
            modrm = code[cursor++];
            mod = (uint8_t)(modrm >> 6);
            reg = (uint8_t)(((modrm >> 3) & 7U) |
                            ((rex & 0x04U) ? 8U : 0U));
            rm = (uint8_t)((modrm & 7U) | ((rex & 0x01U) ? 8U : 0U));
            op.opcode = extended_opcode == 0xBC ? DBT_OP_BSF : DBT_OP_BSR;
            op.dst = reg;
            op.width = rex_w ? 64U :
                (operand_size_override ? 16U : 32U);
            if (mod == 3U) {
                op.src = rm;
            } else if (decode_memory_address(code, code_size, &cursor,
                                             modrm, rex, &op) != 0) {
                return -1;
            }
            goto decoded;
        }
        if (extended_opcode == 0xB8U) {
            uint8_t modrm;
            uint8_t mod;
            uint8_t reg;
            uint8_t rm;
            if (!rep_prefix || repne_prefix || lock_prefix ||
                cursor >= code_size)
                return -1;
            modrm = code[cursor++];
            mod = (uint8_t)(modrm >> 6);
            reg = (uint8_t)(((modrm >> 3) & 7U) |
                            ((rex & 0x04U) ? 8U : 0U));
            rm = (uint8_t)((modrm & 7U) | ((rex & 0x01U) ? 8U : 0U));
            op.opcode = DBT_OP_POPCNT;
            op.dst = reg;
            op.width = rex_w ? 64U :
                (operand_size_override ? 16U : 32U);
            if (mod == 3U) {
                op.src = rm;
            } else if (decode_memory_address(code, code_size, &cursor,
                                             modrm, rex, &op) != 0) {
                return -1;
            }
            goto decoded;
        }
        if (extended_opcode >= 0xC8 && extended_opcode <= 0xCF) {
            if (operand_size_override || (rex & 0x06U)) return -1;
            op.opcode = DBT_OP_BSWAP;
            op.width = rex_w ? 64U : 32U;
            op.dst = (uint8_t)((extended_opcode & 7U) |
                               ((rex & 0x01U) ? 8U : 0U));
            goto decoded;
        }
        if (extended_opcode == 0xBA) {
            uint8_t modrm;
            uint8_t mod;
            uint8_t group;
            uint8_t rm;
            if (cursor >= code_size) return -1;
            modrm = code[cursor++];
            mod = (uint8_t)(modrm >> 6);
            group = (uint8_t)((modrm >> 3) & 7U);
            if ((rex & 0x04U) || group < 4U)
                return -1;
            rm = (uint8_t)((modrm & 7U) | ((rex & 0x01U) ? 8U : 0U));
            op.opcode = group == 4U ? DBT_OP_BT :
                        group == 5U ? DBT_OP_BTS :
                        group == 6U ? DBT_OP_BTR : DBT_OP_BTC;
            op.width = rex_w ? 64U :
                (operand_size_override ? 16U : 32U);
            op.dst = rm;
            op.immediate_source = 1U;
            if (mod != 3) {
                if (decode_memory_address(code, code_size, &cursor,
                                          modrm, rex, &op) != 0)
                    return -1;
                op.memory_is_lhs = 1U;
            }
            if (cursor >= code_size) return -1;
            op.immediate = code[cursor++];
            goto decoded;
        }
        if (extended_opcode == 0xC7) {
            uint8_t modrm;
            uint8_t mod;
            uint8_t group;
            if (cursor >= code_size) return -1;
            modrm = code[cursor++];
            mod = (uint8_t)(modrm >> 6);
            group = (uint8_t)((modrm >> 3) & 7U);
            if (group != 1U || mod == 3U ||
                operand_size_override || segment_override || rep_prefix ||
                (rex & 0x04U))
                return -1;
            if (decode_memory_address(code, code_size, &cursor, modrm,
                                      rex, &op) != 0)
                return -1;
            op.opcode = rex_w ? DBT_OP_CMPXCHG16B : DBT_OP_CMPXCHG8B;
            op.width = rex_w ? 128U : 64U;
            op.memory_is_lhs = 1U;
            goto decoded;
        }
        if (extended_opcode == 0x0B && rex == 0 && instance &&
            offset >= instance->hostcall_thunk_start &&
            instance->hostcall_count != 0) {
            uint32_t relative = offset - instance->hostcall_thunk_start;
            uint32_t thunk_index =
                relative / DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
            if (relative % DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE != 0 ||
                thunk_index >= instance->hostcall_count ||
                code_size - cursor < 5U ||
                read_u32_le(&code[cursor]) !=
                    instance->hostcall_ids[thunk_index] ||
                code[cursor + 4U] != 0xC3U)
                return -1;
            op.opcode = DBT_OP_HOSTCALL;
            op.immediate = read_u32_le(&code[cursor]);
            cursor += 4;
            goto decoded;
        }
        if (extended_opcode == 0x0B) {
            /* UD2 is a guest #UD trap. Decode it so unreachable compiler
             * trap paths do not reject an otherwise valid whole image. */
            if (legacy_prefix_count != 0 || rex != 0) return -1;
            op.opcode = DBT_OP_GUEST_TRAP;
            op.immediate = 6U;
            goto decoded;
        }
        if (extended_opcode == 0x7E && rep_prefix) {
            uint8_t mod;
            uint8_t reg;
            uint8_t rm;
            if (decode_xmm_modrm(code, code_size, &cursor, rex, &op,
                                 &mod, &reg, &rm) != 0)
                return -1;
            op.opcode = DBT_OP_MOVQ_TO_XMM;
            op.dst = reg;
            if (mod == 3) {
                op.src = rm;
                op.source_is_xmm = 1;
            }
            goto decoded;
        }
        if (extended_opcode == 0xD6) {
            uint8_t mod;
            uint8_t reg;
            uint8_t rm;
            if (!operand_size_override ||
                decode_xmm_modrm(code, code_size, &cursor, rex, &op,
                                 &mod, &reg, &rm) != 0)
                return -1;
            op.opcode = DBT_OP_MOVQ_FROM_XMM;
            op.src = reg;
            if (mod == 3) op.dst = rm;
            goto decoded;
        }
        if (repne_prefix &&
            (extended_opcode == 0x10 || extended_opcode == 0x11)) {
            uint8_t mod;
            uint8_t reg;
            uint8_t rm;
            if (decode_xmm_modrm(code, code_size, &cursor, rex, &op,
                                 &mod, &reg, &rm) != 0)
                return -1;
            op.width = 64U;
            if (extended_opcode == 0x10) {
                if (mod == 3) {
                    op.opcode = DBT_OP_XMM_MOVE_LOW64;
                    op.dst = reg;
                    op.src = rm;
                } else {
                    op.opcode = DBT_OP_MOVSD_LOAD_MEM;
                    op.dst = reg;
                }
            } else if (mod == 3) {
                op.opcode = DBT_OP_XMM_MOVE_LOW64;
                op.dst = rm;
                op.src = reg;
            } else {
                op.opcode = DBT_OP_XMM_STORE_LOW64;
                op.src = reg;
            }
            goto decoded;
        }
        if (extended_opcode == 0x2BU) {
            uint8_t mod;
            uint8_t reg;
            uint8_t rm;
            if (decode_xmm_modrm(code, code_size, &cursor, rex, &op,
                                 &mod, &reg, &rm) != 0 || mod == 3U)
                return -1;
            op.opcode = DBT_OP_XMM_STORE;
            op.src = reg;
            op.vector_alignment = 1U;
            goto decoded;
        }
        if (extended_opcode == 0x10 || extended_opcode == 0x11 ||
            extended_opcode == 0x28 || extended_opcode == 0x29 ||
            extended_opcode == 0x6F || extended_opcode == 0x7F) {
            uint8_t mod;
            uint8_t reg;
            uint8_t rm;
            uint8_t load_from_rm = extended_opcode == 0x10 ||
                extended_opcode == 0x28 || extended_opcode == 0x6F;
            uint8_t is_aligned = extended_opcode == 0x28 ||
                extended_opcode == 0x29 ||
                ((extended_opcode == 0x6F || extended_opcode == 0x7F) &&
                 operand_size_override);
            if ((extended_opcode == 0x6F || extended_opcode == 0x7F) &&
                !operand_size_override && !rep_prefix)
                return -1;
            if (decode_xmm_modrm(code, code_size, &cursor, rex, &op,
                                 &mod, &reg, &rm) != 0)
                return -1;
            op.vector_alignment = is_aligned;
            if (load_from_rm) {
                op.opcode = DBT_OP_XMM_MOVE;
                op.dst = reg;
                if (mod == 3) {
                    op.src = rm;
                }
            } else if (mod == 3) {
                op.opcode = DBT_OP_XMM_MOVE;
                op.dst = rm;
                op.src = reg;
            } else {
                op.opcode = DBT_OP_XMM_STORE;
                op.src = reg;
            }
            goto decoded;
        }
        if (extended_opcode == 0x6E || extended_opcode == 0x7E) {
            uint8_t mod;
            uint8_t reg;
            uint8_t rm;
            if (!operand_size_override ||
                decode_xmm_modrm(code, code_size, &cursor, rex, &op,
                                 &mod, &reg, &rm) != 0)
                return -1;
            op.width = rex_w ? 64 : 32;
            if (extended_opcode == 0x6E) {
                op.opcode = rex_w ? DBT_OP_MOVQ_TO_XMM :
                                   DBT_OP_MOVD_TO_XMM;
                op.dst = reg;
                if (mod == 3) op.src = rm;
            } else {
                op.opcode = DBT_OP_MOVD_FROM_XMM;
                op.src = reg;
                if (mod == 3) op.dst = rm;
            }
            goto decoded;
        }
        if (extended_opcode == 0x70 || extended_opcode == 0x72 ||
            extended_opcode == 0x73 || extended_opcode == 0x62 ||
            extended_opcode == 0x6A || extended_opcode == 0x6C ||
            extended_opcode == 0x76 || extended_opcode == 0xD2 ||
            extended_opcode == 0xD4 || extended_opcode == 0x16 ||
            extended_opcode == 0x57 ||
            extended_opcode == 0xEB ||
            extended_opcode == 0xEF || extended_opcode == 0xFE) {
            uint8_t mod;
            uint8_t reg;
            uint8_t rm;
            uint8_t modrm;
            if (extended_opcode != 0x57U && extended_opcode != 0x16U &&
                !operand_size_override)
                return -1;
            if (extended_opcode == 0x72 || extended_opcode == 0x73) {
                uint8_t required_group = extended_opcode == 0x72 ? 2U : 3U;
                if (cursor >= code_size) return -1;
                modrm = code[cursor++];
                if ((modrm >> 6) != 3 ||
                    ((modrm >> 3) & 7U) != required_group ||
                    (rex & 0x04U) || cursor >= code_size)
                    return -1;
                op.opcode = DBT_OP_XMM_ALU;
                op.dst = (uint8_t)((modrm & 7U) |
                                   ((rex & 0x01U) ? 8U : 0U));
                op.vector_operation = extended_opcode == 0x72
                    ? DBT_XMM_PSRLD : DBT_XMM_PSRLDQ;
                op.immediate_source = 1;
                op.immediate = code[cursor++];
                goto decoded;
            }
            if (decode_xmm_modrm(code, code_size, &cursor, rex, &op,
                                 &mod, &reg, &rm) != 0)
                return -1;
            if (extended_opcode == 0x16U) {
                /* 0F 16 /r is MOVLHPS only for a register source here.
                 * The memory form is MOVHPS and has separate semantics. */
                if (mod != 3U || operand_size_override)
                    return -1;
                op.opcode = DBT_OP_XMM_ALU;
                op.dst = reg;
                op.src = rm;
                op.vector_operation = DBT_XMM_MOVLHPS;
                goto decoded;
            }
            op.opcode = DBT_OP_XMM_ALU;
            op.dst = reg;
            op.src = rm;
            switch (extended_opcode) {
            /* XORPS is a bitwise operation over the full 128-bit register;
             * its floating-point element interpretation has no effect. */
            case 0x57: op.vector_operation = DBT_XMM_PXOR; break;
            case 0x70:
                op.vector_operation = DBT_XMM_PSHUFD;
                op.immediate_source = 1;
                if (cursor >= code_size) return -1;
                op.immediate = code[cursor++];
                break;
            case 0x62: op.vector_operation = DBT_XMM_UNPACK_LOW_D; break;
            case 0x6A: op.vector_operation = DBT_XMM_UNPACK_HIGH_D; break;
            case 0x6C: op.vector_operation = DBT_XMM_UNPACK_LOW_Q; break;
            case 0x76: op.vector_operation = DBT_XMM_PCMPEQ_D; break;
            case 0xD2: op.vector_operation = DBT_XMM_PSRLD; break;
            case 0xD4: op.vector_operation = DBT_XMM_PADD_Q; break;
            case 0xEB: op.vector_operation = DBT_XMM_POR; break;
            case 0xEF: op.vector_operation = DBT_XMM_PXOR; break;
            case 0xFE: op.vector_operation = DBT_XMM_PADD_D; break;
            default: return -1;
            }
            goto decoded;
        }
        if (extended_opcode == 0xAF) {
            uint8_t modrm;
            uint8_t mod;
            uint8_t reg;
            uint8_t rm;
            if (cursor >= code_size) return -1;
            modrm = code[cursor++];
            mod = (uint8_t)(modrm >> 6);
            reg = (uint8_t)(((modrm >> 3) & 7U) |
                            ((rex & 0x04U) ? 8U : 0U));
            rm = (uint8_t)((modrm & 7U) | ((rex & 0x01U) ? 8U : 0U));
            op.opcode = DBT_OP_IMUL;
            op.dst = reg;
            op.width = rex_w ? 64 : (operand_size_override ? 16 : 32);
            if (mod == 3) {
                op.src = rm;
            } else if (decode_memory_address(code, code_size, &cursor,
                                             modrm, rex, &op) != 0) {
                return -1;
            }
            goto decoded;
        }
        if (extended_opcode == 0xB0 || extended_opcode == 0xB1 ||
            extended_opcode == 0xC0 || extended_opcode == 0xC1) {
            uint8_t modrm;
            uint8_t mod;
            uint8_t reg_code;
            uint8_t rm_code;
            uint8_t reg;
            uint8_t rm;
            uint8_t reg_high_byte = 0;
            uint8_t rm_high_byte = 0;
            uint8_t is_byte = extended_opcode == 0xB0 ||
                              extended_opcode == 0xC0;
            if (cursor >= code_size) return -1;
            modrm = code[cursor++];
            mod = (uint8_t)(modrm >> 6);
            reg_code = (uint8_t)((modrm >> 3) & 7U);
            rm_code = (uint8_t)(modrm & 7U);
            reg = (uint8_t)(reg_code | ((rex & 0x04U) ? 8U : 0U));
            rm = (uint8_t)(rm_code | ((rex & 0x01U) ? 8U : 0U));
            if (is_byte && rex == 0 && reg_code >= 4U) {
                reg = (uint8_t)(reg_code - 4U);
                reg_high_byte = 1;
            }
            if (is_byte && mod == 3 && rex == 0 && rm_code >= 4U) {
                rm = (uint8_t)(rm_code - 4U);
                rm_high_byte = 1;
            }
            op.opcode = (extended_opcode == 0xB0 ||
                         extended_opcode == 0xB1)
                ? DBT_OP_CMPXCHG : DBT_OP_XADD;
            op.width = is_byte ? 8U :
                (rex_w ? 64U : (operand_size_override ? 16U : 32U));
            op.dst = rm;
            op.src = reg;
            op.dst_high_byte = rm_high_byte;
            op.src_high_byte = reg_high_byte;
            if (mod != 3) {
                if (decode_memory_address(code, code_size, &cursor,
                                          modrm, rex, &op) != 0)
                    return -1;
                op.memory_is_lhs = 1;
            }
            goto decoded;
        }
        if (extended_opcode == 0xB6 || extended_opcode == 0xB7 ||
            extended_opcode == 0xBE || extended_opcode == 0xBF) {
            uint8_t modrm;
            uint8_t mod;
            uint8_t reg;
            uint8_t rm;
            if (cursor >= code_size) return -1;
            modrm = code[cursor++];
            mod = (uint8_t)(modrm >> 6);
            reg = (uint8_t)(((modrm >> 3) & 7U) |
                            ((rex & 0x04U) ? 8U : 0U));
            rm = (uint8_t)((modrm & 7U) |
                           ((rex & 0x01U) ? 8U : 0U));
            op.opcode = (extended_opcode == 0xBE ||
                         extended_opcode == 0xBF)
                ? DBT_OP_MOVSX : DBT_OP_MOVZX;
            op.dst = reg;
            op.width = rex_w ? 64 : 32;
            op.source_width = (extended_opcode == 0xB6 ||
                               extended_opcode == 0xBE) ? 8 : 16;
            if (mod == 3) {
                if (op.source_width == 8 && rex == 0 && rm >= 4 && rm <= 7) {
                    op.src = (uint8_t)(rm - 4U);
                    op.source_high_byte = 1;
                } else {
                    op.src = rm;
                }
            } else if (decode_memory_address(code, code_size, &cursor,
                                             modrm, rex, &op) != 0) {
                return -1;
            }
        } else if (extended_opcode >= 0x40 && extended_opcode <= 0x4F) {
            uint8_t modrm;
            uint8_t mod;
            uint8_t reg;
            uint8_t rm;
            if (cursor >= code_size) return -1;
            modrm = code[cursor++];
            mod = (uint8_t)(modrm >> 6);
            reg = (uint8_t)(((modrm >> 3) & 7U) |
                            ((rex & 0x04U) ? 8U : 0U));
            rm = (uint8_t)((modrm & 7U) |
                           ((rex & 0x01U) ? 8U : 0U));
            op.opcode = DBT_OP_CMOVCC;
            op.dst = reg;
            op.immediate = extended_opcode & 0x0FU;
            if (mod == 3) {
                op.src = rm;
            } else if (decode_memory_address(code, code_size, &cursor,
                                             modrm, rex, &op) != 0) {
                return -1;
            }
        } else if (extended_opcode >= 0x90 && extended_opcode <= 0x9F) {
            uint8_t modrm;
            uint8_t mod;
            uint8_t rm_code;
            uint8_t rm;
            if (cursor >= code_size) return -1;
            modrm = code[cursor++];
            mod = (uint8_t)(modrm >> 6);
            rm_code = (uint8_t)(modrm & 7U);
            rm = (uint8_t)(rm_code | ((rex & 0x01U) ? 8U : 0U));
            op.opcode = DBT_OP_SETCC;
            op.width = 8;
            op.immediate = extended_opcode & 0x0FU;
            if (mod == 3) {
                if (rex == 0 && rm_code >= 4U) {
                    op.dst = (uint8_t)(rm_code - 4U);
                    op.dst_high_byte = 1;
                } else {
                    op.dst = rm;
                }
            } else if (decode_memory_address(code, code_size, &cursor,
                                             modrm, rex, &op) != 0) {
                return -1;
            }
        } else {
            if (extended_opcode < 0x80 || extended_opcode > 0x8F)
                return -1;
            condition = (uint8_t)(extended_opcode & 0x0FU);
            if (code_size - cursor < 4U) return -1;
            displacement = sign_extend_32(read_u32_le(&code[cursor]));
            cursor += 4;
            next = cursor;
            if (branch_target(next, displacement, code_size,
                              &op.target_offset) != 0) return -1;
            op.opcode = condition == 4 ? DBT_OP_JZ :
                        condition == 5 ? DBT_OP_JNZ : DBT_OP_JCC;
            op.dst = condition;
        }
    } else if (!rex_w && (opcode == 0xEB ||
                          (opcode >= 0x70 && opcode <= 0x7F))) {
        int64_t displacement;
        if (cursor >= code_size) return -1;
        displacement = sign_extend_8(code[cursor++]);
        next = cursor;
        if (branch_target(next, displacement, code_size,
                          &op.target_offset) != 0) return -1;
        if (opcode == 0xEB) {
            op.opcode = DBT_OP_JMP;
        } else {
            uint8_t condition = (uint8_t)(opcode & 0x0FU);
            op.opcode = condition == 4 ? DBT_OP_JZ :
                        condition == 5 ? DBT_OP_JNZ : DBT_OP_JCC;
            op.dst = condition;
        }
    } else if (!rex_w && opcode == 0xE9) {
        int64_t displacement;
        if (code_size - cursor < 4U) return -1;
        displacement = sign_extend_32(read_u32_le(&code[cursor]));
        cursor += 4;
        next = cursor;
        if (branch_target(next, displacement, code_size,
                          &op.target_offset) != 0) return -1;
        op.opcode = DBT_OP_JMP;
    } else if (!rex_w && opcode == 0xE8) {
        int64_t displacement;
        if (code_size - cursor < 4U) return -1;
        displacement = sign_extend_32(read_u32_le(&code[cursor]));
        cursor += 4;
        next = cursor;
        if (branch_target(next, displacement, code_size,
                          &op.target_offset) != 0) return -1;
        op.opcode = DBT_OP_CALL;
    } else if (opcode == 0xC3) {
        op.opcode = DBT_OP_RET;
    } else {
        return -1;
    }

decoded:
    if (cursor <= offset || cursor - offset > 15U) return -1;
    if (segment_override == 2U || segment_override == 3U) {
        if (!op.has_memory) return -1;
        op.address_flags |= segment_override == 2U
            ? DBT_ADDRESS_SEGMENT_FS : DBT_ADDRESS_SEGMENT_GS;
    }
    if (lock_prefix) {
        switch ((dbt_opcode_t)op.opcode) {
        case DBT_OP_ADD:
        case DBT_OP_SUB:
        case DBT_OP_ADC:
        case DBT_OP_SBB:
        case DBT_OP_OR:
        case DBT_OP_AND:
        case DBT_OP_XOR:
        case DBT_OP_XCHG:
        case DBT_OP_CMPXCHG:
        case DBT_OP_CMPXCHG8B:
        case DBT_OP_XADD:
        case DBT_OP_BTS:
        case DBT_OP_BTR:
        case DBT_OP_BTC:
        case DBT_OP_INC:
        case DBT_OP_DEC:
            if (!op.has_memory || !op.memory_is_lhs) return -1;
            break;
        case DBT_OP_ADD_IMM:
        case DBT_OP_SUB_IMM:
        case DBT_OP_ADC_IMM:
        case DBT_OP_SBB_IMM:
        case DBT_OP_OR_IMM:
        case DBT_OP_AND_IMM:
        case DBT_OP_XOR_IMM:
            if (!op.has_memory || !op.memory_is_lhs) return -1;
            break;
        default:
            return -1;
        }
    }
    /* XCHG with a memory operand is implicitly locked even without F0. */
    op.atomic_memory = (uint8_t)(lock_prefix ||
        (op.opcode == DBT_OP_XCHG && op.has_memory));
    op.next_offset = cursor;
    *out = op;
    return 0;
}

static uint8_t *guest_memory_bytes(
    const driver_compat_x64_instance_t *instance) {
    if (!instance) return NULL;
    return instance->external_guest_memory
        ? instance->external_guest_memory
        : (uint8_t *)(uintptr_t)instance->guest_memory;
}

static uint8_t *boundary_bytes(
    const driver_compat_x64_instance_t *instance) {
    if (!instance) return NULL;
    return instance->external_instruction_boundaries
        ? instance->external_instruction_boundaries
        : (uint8_t *)(uintptr_t)instance->instruction_boundaries;
}

static uint32_t guest_memory_capacity(
    const driver_compat_x64_instance_t *instance) {
    return instance && instance->external_guest_memory
        ? instance->external_guest_memory_capacity
        : DRIVER_COMPAT_X64_MEMORY_MAX;
}

static uint32_t boundary_capacity(
    const driver_compat_x64_instance_t *instance) {
    return instance && instance->external_instruction_boundaries
        ? instance->external_instruction_boundary_capacity
        : DRIVER_COMPAT_X64_BOUNDARY_BYTES;
}

static int boundary_get(const driver_compat_x64_instance_t *instance,
                        uint32_t offset) {
    const uint8_t *boundaries = boundary_bytes(instance);
    if (!instance || !boundaries || (offset >> 3) >=
            boundary_capacity(instance)) return 0;
    return (boundaries[offset >> 3] &
            (uint8_t)(1U << (offset & 7U))) != 0;
}

static void boundary_set(driver_compat_x64_instance_t *instance,
                         uint32_t offset) {
    uint8_t *boundaries = boundary_bytes(instance);
    if (!instance || !boundaries || (offset >> 3) >=
            boundary_capacity(instance)) return;
    boundaries[offset >> 3] |=
        (uint8_t)(1U << (offset & 7U));
}

static int is_branch(uint8_t opcode) {
    return opcode == DBT_OP_JMP || opcode == DBT_OP_JZ ||
           opcode == DBT_OP_JNZ || opcode == DBT_OP_JCC ||
           opcode == DBT_OP_POP_FLAGS || opcode == DBT_OP_CLI ||
           opcode == DBT_OP_STI || opcode == DBT_OP_CALL ||
           opcode == DBT_OP_CALL_REG || opcode == DBT_OP_CALL_MEM ||
           opcode == DBT_OP_JMP_REG || opcode == DBT_OP_JMP_MEM;
}

static int has_static_branch_target(uint8_t opcode) {
    return opcode == DBT_OP_JMP || opcode == DBT_OP_JZ ||
           opcode == DBT_OP_JNZ || opcode == DBT_OP_JCC ||
           opcode == DBT_OP_CALL;
}

static uint32_t guest_heap_base(const driver_compat_x64_instance_t *instance) {
    uint64_t data_end = (uint64_t)instance->code_size + instance->data_size;
    uint32_t aligned = (uint32_t)((data_end + 15U) & ~15ULL);
    return aligned <= DRIVER_COMPAT_X64_ZERO_SIZE_PTR
        ? DRIVER_COMPAT_X64_ZERO_SIZE_PTR + 16U : aligned;
}

static uint32_t guest_heap_capacity(
    const driver_compat_x64_instance_t *instance) {
    return instance && instance->guest_heap_size
        ? instance->guest_heap_size : DRIVER_COMPAT_X64_HEAP_SIZE;
}

static uint32_t guest_stack_base(const driver_compat_x64_instance_t *instance) {
    return guest_heap_base(instance) + guest_heap_capacity(instance);
}

static int hostcall_id_allowed(const driver_compat_x64_instance_t *instance,
                               uint32_t shim_id) {
    if (!instance || shim_id == DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID)
        return 0;
    for (uint32_t i = 0; i < instance->hostcall_count; ++i)
        if (instance->hostcall_ids[i] == shim_id) return 1;
    return 0;
}

static int reset_for_image_init(driver_compat_x64_instance_t *instance) {
    if (!instance ||
        instance->mmio_region_count != 0 ||
        instance->dma_region_count != 0 ||
        instance->alias_region_count != 0 ||
        (instance->state != DRIVER_COMPAT_X64_EMPTY &&
         instance->state != DRIVER_COMPAT_X64_READY &&
         instance->state != DRIVER_COMPAT_X64_HALTED &&
         instance->state != DRIVER_COMPAT_X64_FAULTED))
        return -1;

    instance->image_generation = allocate_instance_generation();
    instance->state = DRIVER_COMPAT_X64_EMPTY;
    instance->fault = DRIVER_COMPAT_X64_FAULT_NONE;
    instance->reserved = 0;
    instance->mapped_memory_layout = 0;
    instance->hostcall_count = 0;
    instance->hostcall_thunk_start = 0;
    instance->hostcall_profile_id = 0;
    instance->pending_hostcall_id = DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID;
    instance->pending_hostcall_next_rip = 0;
    instance->heap_allocation_count = 0;
    instance->code_size = 0;
    instance->data_size = 0;
    instance->readonly_data_size = 0;
    instance->guest_memory_size = 0;
    instance->memory_region_count = 0;
    instance->alias_region_count = 0;
    instance->alias_ever_mapped = 0;
    instance->rip = 0;
    instance->rflags = 0;
    instance->fuel_remaining = 0;
    instance->instructions_executed = 0;
    instance->virtual_tsc = 0;
    instance->fs_base = 0;
    instance->gs_base = 0;
    instance->kernel_gs_base = 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_X64_HOSTCALL_MAX; ++i)
        instance->hostcall_ids[i] = 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_X64_MEMORY_REGION_MAX; ++i)
        instance->memory_regions[i] =
            (driver_compat_x64_memory_region_t){0};
    for (uint32_t i = 0; i < DRIVER_COMPAT_X64_DMA_REGION_MAX; ++i)
        instance->dma_regions[i] =
            (driver_compat_x64_dma_region_t){0};
    for (uint32_t i = 0; i < DRIVER_COMPAT_X64_ALIAS_REGION_MAX; ++i)
        instance->alias_regions[i] =
            (driver_compat_x64_alias_region_t){0};
    for (uint32_t i = 0; i < DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX; ++i) {
        instance->heap_allocations[i].guest_offset = 0;
        instance->heap_allocations[i].size = 0;
        instance->heap_allocations[i].allocation_tag = 0;
    }
    for (uint32_t i = 0; i < 16; ++i) {
        instance->gpr[i] = 0;
        instance->xmm[i][0] = 0;
        instance->xmm[i][1] = 0;
    }
    volatile uint8_t *guest_bytes = guest_memory_bytes(instance);
    for (uint32_t i = 0; i < guest_memory_capacity(instance); ++i)
        guest_bytes[i] = 0;
    if (instance->external_guest_memory)
        for (uint32_t i = 0; i < DRIVER_COMPAT_X64_MEMORY_MAX; ++i)
            instance->guest_memory[i] = 0;
    volatile uint8_t *boundaries = boundary_bytes(instance);
    for (uint32_t i = 0; i < boundary_capacity(instance); ++i)
        boundaries[i] = 0;
    if (instance->external_instruction_boundaries)
        for (uint32_t i = 0; i < DRIVER_COMPAT_X64_BOUNDARY_BYTES; ++i)
            instance->instruction_boundaries[i] = 0;
    return 0;
}

int driver_compat_x64_init_protected(
    driver_compat_x64_instance_t *instance, const uint8_t *code,
    uint32_t code_size, const uint8_t *data, uint32_t data_size,
    uint32_t readonly_data_size, const uint32_t *hostcall_ids,
    uint32_t hostcall_count) {
    uint64_t data_end;
    uint64_t heap_base;
    uint64_t stack_base;
    uint64_t memory_size;
    uint32_t heap_size;
    uint32_t max_code_size;
    uint32_t max_data_size;
    int external_storage;
    if (!instance) return -1;
    if ((code && code_size &&
         host_buffer_overlaps_instance(instance, code, code_size)) ||
        (data && data_size &&
         host_buffer_overlaps_instance(instance, data, data_size)) ||
        (hostcall_ids && hostcall_count &&
         host_buffer_overlaps_instance(instance, hostcall_ids,
             (uint64_t)hostcall_count * sizeof(*hostcall_ids))))
        return -1;
    external_storage = instance->external_guest_memory != NULL;
    if (external_storage &&
        (instance->external_guest_memory_capacity >
             DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX +
                 DRIVER_COMPAT_X64_HEAP_MAX +
                 DRIVER_COMPAT_X64_STACK_SIZE + 32U ||
         instance->external_instruction_boundary_capacity >
             DRIVER_COMPAT_X64_MAPPED_BOUNDARY_MAX))
        return -1;
    max_code_size = external_storage ? DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX
                                     : DRIVER_COMPAT_X64_CODE_MAX;
    max_data_size = external_storage ? DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX
                                     : DRIVER_COMPAT_X64_DATA_MAX;
    heap_size = guest_heap_capacity(instance);
    if (heap_size < DRIVER_COMPAT_X64_HEAP_SIZE ||
        heap_size > DRIVER_COMPAT_X64_HEAP_MAX ||
        reset_for_image_init(instance) != 0)
        return -1;
    instance->guest_heap_size = heap_size;
    if (!code || code_size == 0 ||
        code_size > max_code_size || data_size > max_data_size ||
        readonly_data_size > data_size ||
        (uint64_t)code_size + data_size >
            (external_storage ? DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX
                               : (uint64_t)DRIVER_COMPAT_X64_CODE_MAX +
                                     DRIVER_COMPAT_X64_DATA_MAX) ||
        (external_storage && code_size > DRIVER_COMPAT_X64_CODE_MAX &&
         (!instance->external_instruction_boundaries ||
          boundary_capacity(instance) >
              DRIVER_COMPAT_X64_MAPPED_BOUNDARY_MAX ||
          (code_size + 7U) / 8U > boundary_capacity(instance))) ||
        hostcall_count > DRIVER_COMPAT_X64_HOSTCALL_MAX ||
        hostcall_count > code_size /
                             DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE ||
        (hostcall_count && !hostcall_ids) ||
        (data_size && !data)) {
        instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_IMAGE;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        return -1;
    }
    for (uint32_t i = 0; i < hostcall_count; ++i) {
        if (hostcall_ids[i] == DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_IMAGE;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            return -1;
        }
        for (uint32_t j = 0; j < i; ++j) {
            if (hostcall_ids[i] == hostcall_ids[j]) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_IMAGE;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                return -1;
            }
        }
        instance->hostcall_ids[i] = hostcall_ids[i];
        instance->hostcall_count++;
    }
    if (hostcall_count)
        instance->hostcall_thunk_start = code_size -
            hostcall_count * DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
    data_end = (uint64_t)code_size + data_size;
    heap_base = (data_end + 15U) & ~15ULL;
    if (heap_base <= DRIVER_COMPAT_X64_ZERO_SIZE_PTR)
        heap_base = DRIVER_COMPAT_X64_ZERO_SIZE_PTR + 16U;
    stack_base = heap_base + heap_size;
    memory_size = stack_base + DRIVER_COMPAT_X64_STACK_SIZE;
    if (memory_size > guest_memory_capacity(instance)) {
        instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_IMAGE;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        return -1;
    }
    for (uint32_t i = 0; i < code_size; ++i)
        guest_memory_bytes(instance)[i] = code[i];
    for (uint32_t i = 0; i < data_size; ++i)
        guest_memory_bytes(instance)[code_size + i] = data ? data[i] : 0;
    for (uint32_t i = (uint32_t)data_end; i < (uint32_t)memory_size; ++i)
        guest_memory_bytes(instance)[i] = 0;
    instance->code_size = code_size;
    instance->data_size = data_size;
    instance->readonly_data_size = readonly_data_size;
    instance->guest_memory_size = (uint32_t)memory_size;

    /* First pass records the sole legal entry set. */
    uint32_t offset = 0;
    while (offset < code_size) {
        dbt_op_t op;
        boundary_set(instance, offset);
        if (decode_one(instance, guest_memory_bytes(instance), code_size,
                       offset, &op) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            return -1;
        }
        if (op.opcode == DBT_OP_HOSTCALL &&
            (op.immediate > UINT32_MAX ||
             !hostcall_id_allowed(instance, (uint32_t)op.immediate))) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_IMAGE;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            return -1;
        }
        offset = op.next_offset;
    }
    if (offset != code_size) {
        instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_IMAGE;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        return -1;
    }

    /* Second pass rejects branches into immediates or other instruction bytes. */
    for (offset = 0; offset < code_size;) {
        dbt_op_t op;
        if (decode_one(instance, guest_memory_bytes(instance), code_size,
                       offset, &op) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            return -1;
        }
        if (op.opcode == DBT_OP_HOSTCALL &&
            (op.immediate > UINT32_MAX ||
             !hostcall_id_allowed(instance, (uint32_t)op.immediate))) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_IMAGE;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            return -1;
        }
        if (has_static_branch_target(op.opcode) &&
            !boundary_get(instance, op.target_offset)) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_BRANCH;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            return -1;
        }
        offset = op.next_offset;
    }
    instance->state = DRIVER_COMPAT_X64_READY;
    return 0;
}

int driver_compat_x64_set_guest_heap_size(
    driver_compat_x64_instance_t *instance, uint32_t heap_size) {
    uint64_t minimum_capacity = (uint64_t)DRIVER_COMPAT_X64_CODE_MAX +
        DRIVER_COMPAT_X64_DATA_MAX + heap_size +
        DRIVER_COMPAT_X64_STACK_SIZE + 15U;
    if (!instance || instance->state != DRIVER_COMPAT_X64_EMPTY ||
        !instance->external_guest_memory ||
        heap_size < DRIVER_COMPAT_X64_HEAP_SIZE ||
        heap_size > DRIVER_COMPAT_X64_HEAP_MAX ||
        minimum_capacity > instance->external_guest_memory_capacity)
        return -1;
    instance->guest_heap_size = heap_size;
    return 0;
}

static int mapped_regions_cover(
    const driver_compat_x64_memory_region_t *regions, uint32_t region_count,
    uint32_t start, uint32_t size, uint8_t required_permissions) {
    uint64_t cursor = start;
    uint64_t end = (uint64_t)start + size;
    uint32_t i = 0;
    if (!regions || !region_count || !size) return 0;
    while (cursor < end) {
        while (i < region_count &&
               (uint64_t)regions[i].guest_offset + regions[i].size <= cursor)
            ++i;
        if (i >= region_count) return 0;
        const driver_compat_x64_memory_region_t *region = &regions[i];
        uint64_t region_end = (uint64_t)region->guest_offset + region->size;
        if (cursor < region->guest_offset || cursor >= region_end ||
            (region->permissions & required_permissions) !=
                required_permissions)
            return 0;
        cursor = region_end < end ? region_end : end;
        if (cursor < end) {
            ++i;
            if (i >= region_count ||
                regions[i].guest_offset != cursor) return 0;
        }
    }
    return 1;
}

static int mapped_image_fail(driver_compat_x64_instance_t *instance,
                             driver_compat_x64_fault_t fault) {
    instance->fault = (uint8_t)fault;
    instance->state = DRIVER_COMPAT_X64_FAULTED;
    return -1;
}

static int driver_compat_x64_init_mapped_internal(
    driver_compat_x64_instance_t *instance,
    uint8_t *guest_storage, uint32_t guest_storage_capacity,
    uint8_t *boundary_storage, uint32_t boundary_storage_capacity,
    const uint8_t *image,
    uint32_t image_size, const driver_compat_x64_code_range_t *code_ranges,
    uint32_t code_range_count,
    const driver_compat_x64_memory_region_t *memory_regions,
    uint32_t memory_region_count, const uint32_t *hostcall_ids,
    uint32_t hostcall_count) {
    uint64_t code_size64;
    uint64_t heap_base;
    uint64_t stack_base;
    uint64_t memory_size;
    uint32_t code_size;
    uint32_t heap_size;
    uint32_t region_count;
    int image_is_guest_storage = guest_storage && image == guest_storage &&
        image_size <= guest_storage_capacity;
    if (!instance || !image || !image_size || !code_ranges ||
        !code_range_count || code_range_count > DRIVER_COMPAT_X64_CODE_RANGE_MAX ||
        !memory_regions || !memory_region_count ||
        memory_region_count > DRIVER_COMPAT_X64_MEMORY_REGION_MAX ||
        hostcall_count > DRIVER_COMPAT_X64_HOSTCALL_MAX ||
        (hostcall_count && !hostcall_ids) ||
        ((guest_storage != NULL) != (boundary_storage != NULL)) ||
        ((guest_storage != NULL) != (guest_storage_capacity != 0)) ||
        ((boundary_storage != NULL) != (boundary_storage_capacity != 0)) ||
        guest_storage_capacity > DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX +
                                     DRIVER_COMPAT_X64_HEAP_MAX +
                                     DRIVER_COMPAT_X64_STACK_SIZE + 32U ||
        boundary_storage_capacity >
            (DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX + 7U) / 8U)
        return -1;
    if (host_buffer_overlaps_instance(instance, image, image_size) ||
        host_buffer_overlaps_instance(
            instance, code_ranges,
            (uint64_t)code_range_count * sizeof(*code_ranges)) ||
        host_buffer_overlaps_instance(
            instance, memory_regions,
            (uint64_t)memory_region_count * sizeof(*memory_regions)) ||
        (hostcall_ids && hostcall_count && host_buffer_overlaps_instance(
            instance, hostcall_ids,
            (uint64_t)hostcall_count * sizeof(*hostcall_ids))) ||
        (guest_storage &&
         (host_span_overlaps_instance_object(instance, guest_storage,
                                             guest_storage_capacity) ||
          host_span_overlaps_instance_object(instance, boundary_storage,
                                             boundary_storage_capacity) ||
          host_spans_overlap(guest_storage, guest_storage_capacity,
                             boundary_storage,
                             boundary_storage_capacity) ||
          (host_spans_overlap(guest_storage, guest_storage_capacity,
                              image, image_size) &&
           !image_is_guest_storage) ||
          host_spans_overlap(boundary_storage,
                             boundary_storage_capacity, image,
                             image_size) ||
          host_spans_overlap(guest_storage, guest_storage_capacity,
                             code_ranges,
                             (uint64_t)code_range_count *
                                 sizeof(*code_ranges)) ||
          host_spans_overlap(boundary_storage,
                             boundary_storage_capacity, code_ranges,
                             (uint64_t)code_range_count *
                                 sizeof(*code_ranges)) ||
          host_spans_overlap(guest_storage, guest_storage_capacity,
                             memory_regions,
                             (uint64_t)memory_region_count *
                                 sizeof(*memory_regions)) ||
          host_spans_overlap(boundary_storage,
                             boundary_storage_capacity, memory_regions,
                             (uint64_t)memory_region_count *
                                 sizeof(*memory_regions)) ||
          (hostcall_ids && hostcall_count &&
           (host_spans_overlap(guest_storage, guest_storage_capacity,
                               hostcall_ids,
                               (uint64_t)hostcall_count *
                                   sizeof(*hostcall_ids)) ||
            host_spans_overlap(boundary_storage,
                               boundary_storage_capacity, hostcall_ids,
                               (uint64_t)hostcall_count *
                                   sizeof(*hostcall_ids)))))))
        return -1;
    heap_size = guest_heap_capacity(instance);
    if (heap_size < DRIVER_COMPAT_X64_HEAP_SIZE ||
        heap_size > DRIVER_COMPAT_X64_HEAP_MAX ||
        reset_for_image_init(instance) != 0)
        return -1;
    instance->guest_heap_size = heap_size;

    instance->external_guest_memory = guest_storage;
    instance->external_instruction_boundaries = boundary_storage;
    instance->external_guest_memory_capacity = guest_storage_capacity;
    instance->external_instruction_boundary_capacity =
        boundary_storage_capacity;
    if (guest_storage) {
        volatile uint8_t *bytes = guest_storage;
        volatile uint8_t *boundaries = boundary_storage;
        if (!image_is_guest_storage) {
            for (uint32_t i = 0; i < guest_storage_capacity; ++i)
                bytes[i] = 0;
        } else {
            for (uint32_t i = image_size; i < guest_storage_capacity; ++i)
                bytes[i] = 0;
        }
        for (uint32_t i = 0; i < boundary_storage_capacity; ++i)
            boundaries[i] = 0;
    }

    code_size64 = (uint64_t)image_size +
        (uint64_t)hostcall_count * DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
    region_count = memory_region_count + (hostcall_count ? 1U : 0U) + 2U;
    if (image_size > DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX ||
        code_size64 > DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX ||
        (!guest_storage && code_size64 > DRIVER_COMPAT_X64_CODE_MAX) ||
        hostcall_count > code_size64 /
                             DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE ||
        region_count > DRIVER_COMPAT_X64_MEMORY_REGION_MAX)
        return mapped_image_fail(instance, DRIVER_COMPAT_X64_FAULT_BAD_IMAGE);
    code_size = (uint32_t)code_size64;

    for (uint32_t i = 0; i < memory_region_count; ++i) {
        const driver_compat_x64_memory_region_t *region = &memory_regions[i];
        uint8_t allowed = DRIVER_COMPAT_X64_MEMORY_READ |
                          DRIVER_COMPAT_X64_MEMORY_WRITE |
                          DRIVER_COMPAT_X64_MEMORY_EXECUTE;
        uint64_t end = (uint64_t)region->guest_offset + region->size;
        if (!region->size || end > image_size ||
            !region->permissions || (region->permissions & ~allowed) ||
            ((region->permissions & DRIVER_COMPAT_X64_MEMORY_WRITE) &&
             (region->permissions & DRIVER_COMPAT_X64_MEMORY_EXECUTE)) ||
            region->reserved[0] || region->reserved[1] ||
            region->reserved[2] ||
            (i && region->guest_offset <
                      (uint64_t)memory_regions[i - 1U].guest_offset +
                          memory_regions[i - 1U].size))
            return mapped_image_fail(instance,
                                     DRIVER_COMPAT_X64_FAULT_BAD_IMAGE);
    }
    for (uint32_t i = 0; i < code_range_count; ++i) {
        const driver_compat_x64_code_range_t *range = &code_ranges[i];
        uint64_t end = (uint64_t)range->guest_offset + range->size;
        if (!range->size || end > image_size ||
            (i && range->guest_offset <
                      (uint64_t)code_ranges[i - 1U].guest_offset +
                          code_ranges[i - 1U].size) ||
            !mapped_regions_cover(memory_regions, memory_region_count,
                                  range->guest_offset, range->size,
                                  DRIVER_COMPAT_X64_MEMORY_EXECUTE))
            return mapped_image_fail(instance,
                                     DRIVER_COMPAT_X64_FAULT_BAD_IMAGE);
    }
    for (uint32_t i = 0; i < hostcall_count; ++i) {
        if (hostcall_ids[i] == DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID)
            return mapped_image_fail(instance,
                                     DRIVER_COMPAT_X64_FAULT_BAD_IMAGE);
        for (uint32_t j = 0; j < i; ++j)
            if (hostcall_ids[i] == hostcall_ids[j])
                return mapped_image_fail(
                    instance, DRIVER_COMPAT_X64_FAULT_BAD_IMAGE);
        instance->hostcall_ids[i] = hostcall_ids[i];
        instance->hostcall_count++;
    }

    heap_base = (code_size64 + 15U) & ~15ULL;
    if (heap_base <= DRIVER_COMPAT_X64_ZERO_SIZE_PTR)
        heap_base = DRIVER_COMPAT_X64_ZERO_SIZE_PTR + 16U;
    stack_base = heap_base + heap_size;
    memory_size = stack_base + DRIVER_COMPAT_X64_STACK_SIZE;
    if (memory_size > UINT32_MAX ||
        (guest_storage &&
         (memory_size > guest_storage_capacity ||
          (code_size64 + 7U) / 8U > boundary_storage_capacity)) ||
        (!guest_storage && memory_size > DRIVER_COMPAT_X64_MEMORY_MAX))
        return mapped_image_fail(instance, DRIVER_COMPAT_X64_FAULT_BAD_IMAGE);

    for (uint32_t i = 0; i < image_size; ++i)
        guest_memory_bytes(instance)[i] = image[i];
    instance->hostcall_thunk_start = hostcall_count ? image_size : 0;
    for (uint32_t i = 0; i < hostcall_count; ++i) {
        uint32_t offset = image_size +
            i * DRIVER_COMPAT_X64_HOSTCALL_THUNK_SIZE;
        uint32_t shim_id = hostcall_ids[i];
        guest_memory_bytes(instance)[offset] = 0x0FU;
        guest_memory_bytes(instance)[offset + 1U] = 0x0BU;
        for (uint32_t byte = 0; byte < 4U; ++byte)
            guest_memory_bytes(instance)[offset + 2U + byte] =
                (uint8_t)(shim_id >> (byte * 8U));
        guest_memory_bytes(instance)[offset + 6U] = 0xC3U;
    }
    instance->code_size = code_size;
    instance->data_size = 0;
    instance->readonly_data_size = 0;
    instance->guest_memory_size = (uint32_t)memory_size;
    instance->guest_heap_size = heap_size;
    instance->mapped_memory_layout = 1;
    instance->memory_region_count = 0;
    for (uint32_t i = 0; i < memory_region_count; ++i)
        instance->memory_regions[instance->memory_region_count++] =
            memory_regions[i];
    if (hostcall_count) {
        instance->memory_regions[instance->memory_region_count++] =
            (driver_compat_x64_memory_region_t){
                .guest_offset = image_size,
                .size = code_size - image_size,
                .permissions = DRIVER_COMPAT_X64_MEMORY_READ |
                               DRIVER_COMPAT_X64_MEMORY_EXECUTE,
            };
    }
    instance->memory_regions[instance->memory_region_count++] =
        (driver_compat_x64_memory_region_t){
            .guest_offset = (uint32_t)heap_base,
            .size = heap_size,
            .permissions = DRIVER_COMPAT_X64_MEMORY_READ |
                           DRIVER_COMPAT_X64_MEMORY_WRITE,
        };
    instance->memory_regions[instance->memory_region_count++] =
        (driver_compat_x64_memory_region_t){
            .guest_offset = (uint32_t)stack_base,
            .size = DRIVER_COMPAT_X64_STACK_SIZE,
            .permissions = DRIVER_COMPAT_X64_MEMORY_READ |
                           DRIVER_COMPAT_X64_MEMORY_WRITE,
        };

    for (uint32_t pass = 0; pass < 2U; ++pass) {
        uint32_t total_ranges = code_range_count + (hostcall_count ? 1U : 0U);
        for (uint32_t range_index = 0; range_index < total_ranges;
             ++range_index) {
            uint32_t offset;
            uint32_t end;
            if (range_index < code_range_count) {
                offset = code_ranges[range_index].guest_offset;
                end = offset + code_ranges[range_index].size;
            } else {
                offset = image_size;
                end = code_size;
            }
            while (offset < end) {
                dbt_op_t op;
                if (pass == 0) boundary_set(instance, offset);
                if (decode_one(instance, guest_memory_bytes(instance), code_size,
                               offset, &op) != 0 ||
                    op.next_offset <= offset || op.next_offset > end)
                    return mapped_image_fail(
                        instance,
                        DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION);
                if (op.opcode == DBT_OP_HOSTCALL &&
                    (op.immediate > UINT32_MAX ||
                     !hostcall_id_allowed(instance,
                                          (uint32_t)op.immediate)))
                    return mapped_image_fail(
                        instance, DRIVER_COMPAT_X64_FAULT_BAD_IMAGE);
                if (pass == 1 && has_static_branch_target(op.opcode) &&
                    !boundary_get(instance, op.target_offset))
                    return mapped_image_fail(
                        instance, DRIVER_COMPAT_X64_FAULT_BAD_BRANCH);
                offset = op.next_offset;
            }
            if (offset != end)
                return mapped_image_fail(
                    instance, DRIVER_COMPAT_X64_FAULT_BAD_IMAGE);
        }
    }
    instance->state = DRIVER_COMPAT_X64_READY;
    return 0;
}

int driver_compat_x64_init_mapped(
    driver_compat_x64_instance_t *instance, const uint8_t *image,
    uint32_t image_size, const driver_compat_x64_code_range_t *code_ranges,
    uint32_t code_range_count,
    const driver_compat_x64_memory_region_t *memory_regions,
    uint32_t memory_region_count, const uint32_t *hostcall_ids,
    uint32_t hostcall_count) {
    return driver_compat_x64_init_mapped_internal(
        instance, NULL, 0, NULL, 0, image, image_size, code_ranges,
        code_range_count, memory_regions, memory_region_count,
        hostcall_ids, hostcall_count);
}

int driver_compat_x64_init_mapped_with_storage(
    driver_compat_x64_instance_t *instance,
    uint8_t *guest_storage, uint32_t guest_storage_capacity,
    uint8_t *boundary_storage, uint32_t boundary_storage_capacity,
    const uint8_t *image, uint32_t image_size,
    const driver_compat_x64_code_range_t *code_ranges,
    uint32_t code_range_count,
    const driver_compat_x64_memory_region_t *memory_regions,
    uint32_t memory_region_count, const uint32_t *hostcall_ids,
    uint32_t hostcall_count) {
    if (!guest_storage || !boundary_storage) return -1;
    return driver_compat_x64_init_mapped_internal(
        instance, guest_storage, guest_storage_capacity,
        boundary_storage, boundary_storage_capacity, image, image_size,
        code_ranges, code_range_count, memory_regions, memory_region_count,
        hostcall_ids, hostcall_count);
}

int driver_compat_x64_init(driver_compat_x64_instance_t *instance,
                           const uint8_t *code, uint32_t code_size,
                           const uint8_t *data, uint32_t data_size) {
    return driver_compat_x64_init_protected(instance, code, code_size,
                                             data, data_size, 0, 0, 0);
}

static int start_entry_from_state_ex(
    driver_compat_x64_instance_t *instance, uint8_t required_state,
    uint32_t entry_offset, uint64_t fuel,
    const uint64_t windows_arguments[4],
    const uint64_t *windows_stack_arguments,
    uint32_t windows_stack_argument_count) {
    uint32_t entry_stack_bytes;
    if (!instance || instance->state != required_state ||
        entry_offset >= instance->code_size ||
        !boundary_get(instance, entry_offset) || fuel == 0 ||
        fuel > DRIVER_COMPAT_X64_FUEL_MAX ||
        windows_stack_argument_count > 2U ||
        (windows_stack_argument_count &&
         (!windows_arguments || !windows_stack_arguments)) ||
        (!windows_arguments && windows_stack_argument_count)) {
        if (instance && instance->state == required_state) {
            instance->fault = fuel == 0 || fuel > DRIVER_COMPAT_X64_FUEL_MAX
                ? DRIVER_COMPAT_X64_FAULT_FUEL_EXHAUSTED
                : DRIVER_COMPAT_X64_FAULT_BAD_STATE;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
        }
        return -1;
    }
    entry_stack_bytes = windows_arguments
        ? 40U + windows_stack_argument_count * (uint32_t)sizeof(uint64_t)
        : 8U;
    for (uint32_t i = 0; i < 16; ++i) {
        instance->gpr[i] = 0;
        instance->xmm[i][0] = 0;
        instance->xmm[i][1] = 0;
    }
    uint32_t stack_base = guest_stack_base(instance);
    for (uint32_t i = stack_base; i < instance->guest_memory_size; ++i)
        guest_memory_bytes(instance)[i] = 0;
    if (instance->guest_memory_size < stack_base + entry_stack_bytes) {
        instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_IMAGE;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        return -1;
    }
    uint32_t return_slot = instance->guest_memory_size - entry_stack_bytes;
    uint64_t return_sentinel = instance->code_size;
    for (uint32_t i = 0; i < 8U; ++i)
        guest_memory_bytes(instance)[return_slot + i] =
            (uint8_t)(return_sentinel >> (i * 8U));
    /* Function entry follows CALL: RSP is 8 mod 16. Windows callers also
     * reserve 32 bytes of shadow space after the return address. RET consumes
     * the synthetic code-end sentinel to halt this lifecycle entry. */
    instance->gpr[4] = return_slot;
    if (windows_arguments) {
        instance->gpr[DRIVER_COMPAT_X64_RCX] = windows_arguments[0];
        instance->gpr[DRIVER_COMPAT_X64_RDX] = windows_arguments[1];
        instance->gpr[DRIVER_COMPAT_X64_R8] = windows_arguments[2];
        instance->gpr[DRIVER_COMPAT_X64_R9] = windows_arguments[3];
        for (uint32_t i = 0; i < windows_stack_argument_count; ++i) {
            uint64_t value = windows_stack_arguments[i];
            uint32_t address = return_slot + 40U + i * 8U;
            for (uint32_t byte = 0; byte < sizeof(value); ++byte)
                guest_memory_bytes(instance)[address + byte] =
                    (uint8_t)(value >> (byte * 8U));
        }
    }
    instance->rip = entry_offset;
    instance->rflags = X64_RFLAGS_FIXED1 | X64_RFLAGS_IF;
    instance->pending_hostcall_id = DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID;
    instance->pending_hostcall_next_rip = 0;
    instance->fuel_remaining = fuel;
    instance->instructions_executed = 0;
    instance->fault = DRIVER_COMPAT_X64_FAULT_NONE;
    instance->state = DRIVER_COMPAT_X64_RUNNING;
    return 0;
}

static int start_entry_from_state(driver_compat_x64_instance_t *instance,
                                  uint8_t required_state,
                                  uint32_t entry_offset, uint64_t fuel,
                                  const uint64_t windows_arguments[4]) {
    return start_entry_from_state_ex(instance, required_state, entry_offset,
                                     fuel, windows_arguments, 0, 0);
}

int driver_compat_x64_start(driver_compat_x64_instance_t *instance,
                            uint32_t entry_offset, uint64_t fuel) {
    return start_entry_from_state(instance, DRIVER_COMPAT_X64_READY,
                                  entry_offset, fuel, NULL);
}

int driver_compat_x64_start_windows_abi(
    driver_compat_x64_instance_t *instance, uint32_t entry_offset,
    uint64_t argument1, uint64_t argument2, uint64_t argument3,
    uint64_t argument4, uint64_t fuel) {
    const uint64_t arguments[4] = {
        argument1, argument2, argument3, argument4,
    };
    return start_entry_from_state(instance, DRIVER_COMPAT_X64_READY,
                                  entry_offset, fuel, arguments);
}

int driver_compat_x64_restart(driver_compat_x64_instance_t *instance,
                              uint32_t entry_offset, uint64_t fuel) {
    return start_entry_from_state(instance, DRIVER_COMPAT_X64_HALTED,
                                  entry_offset, fuel, NULL);
}

int driver_compat_x64_restart_windows_abi(
    driver_compat_x64_instance_t *instance, uint32_t entry_offset,
    uint64_t argument1, uint64_t argument2, uint64_t argument3,
    uint64_t argument4, uint64_t fuel) {
    const uint64_t arguments[4] = {
        argument1, argument2, argument3, argument4,
    };
    return start_entry_from_state(instance, DRIVER_COMPAT_X64_HALTED,
                                  entry_offset, fuel, arguments);
}

int driver_compat_x64_restart_windows_abi6(
    driver_compat_x64_instance_t *instance, uint32_t entry_offset,
    uint64_t argument1, uint64_t argument2, uint64_t argument3,
    uint64_t argument4, uint64_t argument5, uint64_t argument6,
    uint64_t fuel) {
    const uint64_t arguments[4] = {
        argument1, argument2, argument3, argument4,
    };
    const uint64_t stack_arguments[2] = {argument5, argument6};
    return start_entry_from_state_ex(
        instance, DRIVER_COMPAT_X64_HALTED, entry_offset, fuel, arguments,
        stack_arguments, 2U);
}

int driver_compat_x64_is_verified_entry(
    const driver_compat_x64_instance_t *instance, uint64_t entry_offset) {
    if (!instance || !instance->code_size || entry_offset > UINT32_MAX ||
        entry_offset >= instance->code_size)
        return 0;
    return boundary_get(instance, (uint32_t)entry_offset);
}

int driver_compat_x64_set_virtual_irq_enabled(
    driver_compat_x64_instance_t *instance, int enabled) {
    if (!instance || (enabled != 0 && enabled != 1) ||
        (instance->state != DRIVER_COMPAT_X64_SERVICING_HOSTCALL &&
         !(instance->state == DRIVER_COMPAT_X64_RUNNING &&
           instance->instructions_executed == 0)))
        return -1;
    instance->rflags |= X64_RFLAGS_FIXED1;
    if (enabled)
        instance->rflags |= X64_RFLAGS_IF;
    else
        instance->rflags &= ~X64_RFLAGS_IF;
    return 0;
}

void driver_compat_x64_destroy(driver_compat_x64_instance_t *instance) {
    if (!instance) return;
    volatile uint8_t *guest_bytes = guest_memory_bytes(instance);
    volatile uint8_t *boundaries = boundary_bytes(instance);
    for (uint32_t i = 0; i < guest_memory_capacity(instance); ++i)
        guest_bytes[i] = 0;
    if (instance->external_guest_memory)
        for (uint32_t i = 0; i < DRIVER_COMPAT_X64_MEMORY_MAX; ++i)
            instance->guest_memory[i] = 0;
    for (uint32_t i = 0; i < boundary_capacity(instance); ++i)
        boundaries[i] = 0;
    if (instance->external_instruction_boundaries)
        for (uint32_t i = 0; i < DRIVER_COMPAT_X64_BOUNDARY_BYTES; ++i)
            instance->instruction_boundaries[i] = 0;
    for (uint32_t i = 0; i < 16; ++i) {
        instance->gpr[i] = 0;
        instance->xmm[i][0] = 0;
        instance->xmm[i][1] = 0;
    }
    for (uint32_t i = 0; i < DRIVER_COMPAT_X64_HOSTCALL_MAX; ++i)
        instance->hostcall_ids[i] = 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_X64_MEMORY_REGION_MAX; ++i)
        instance->memory_regions[i] =
            (driver_compat_x64_memory_region_t){0};
    for (uint32_t i = 0; i < DRIVER_COMPAT_X64_MMIO_REGION_MAX; ++i)
        instance->mmio_regions[i] =
            (driver_compat_x64_mmio_region_t){0};
    for (uint32_t i = 0; i < DRIVER_COMPAT_X64_DMA_REGION_MAX; ++i)
        instance->dma_regions[i] =
            (driver_compat_x64_dma_region_t){0};
    instance->alias_region_count = 0;
    instance->alias_ever_mapped = 0;
    for (uint32_t i = 0; i < DRIVER_COMPAT_X64_ALIAS_REGION_MAX; ++i)
        instance->alias_regions[i] =
            (driver_compat_x64_alias_region_t){0};
    instance->heap_allocation_count = 0;
    for (uint32_t i = 0;
         i < DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX; ++i) {
        instance->heap_allocations[i].guest_offset = 0;
        instance->heap_allocations[i].size = 0;
        instance->heap_allocations[i].allocation_tag = 0;
    }
    instance->rflags = 0;
    instance->fuel_remaining = 0;
    instance->instructions_executed = 0;
    instance->virtual_tsc = 0;
    instance->fs_base = 0;
    instance->gs_base = 0;
    instance->kernel_gs_base = 0;
    instance->code_size = 0;
    instance->data_size = 0;
    instance->readonly_data_size = 0;
    instance->guest_memory_size = 0;
    instance->rip = 0;
    instance->fault = DRIVER_COMPAT_X64_FAULT_NONE;
    instance->reserved = 0;
    instance->image_generation = 0;
    instance->hostcall_count = 0;
    instance->hostcall_thunk_start = 0;
    instance->memory_region_count = 0;
    instance->mmio_region_count = 0;
    instance->mmio_ever_mapped = 0;
    instance->dma_region_count = 0;
    instance->external_memory_ever_mapped = 0;
    instance->mapped_memory_layout = 0;
    instance->hostcall_profile_id = 0;
    instance->pending_hostcall_id = DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID;
    instance->pending_hostcall_next_rip = 0;
    instance->state = DRIVER_COMPAT_X64_EMPTY;
    instance->external_guest_memory = NULL;
    instance->external_instruction_boundaries = NULL;
    instance->external_guest_memory_capacity = 0;
    instance->external_instruction_boundary_capacity = 0;
    instance->guest_heap_size = 0;
}

static uint64_t read_register(const driver_compat_x64_instance_t *instance,
                              uint8_t reg, uint8_t width) {
    uint64_t value = instance->gpr[reg];
    if (width == 8) return (uint8_t)value;
    if (width == 16) return (uint16_t)value;
    return width == 32 ? (uint32_t)value : value;
}

static uint64_t read_operand_register(
    const driver_compat_x64_instance_t *instance, uint8_t reg,
    uint8_t width, uint8_t high_byte) {
    if (width == 8 && high_byte)
        return (instance->gpr[reg] >> 8) & 0xFFU;
    return read_register(instance, reg, width);
}

static void write_register(driver_compat_x64_instance_t *instance,
                           uint8_t reg, uint8_t width, uint64_t value) {
    if (width == 16) {
        instance->gpr[reg] = (instance->gpr[reg] & ~0xFFFFULL) |
                             (value & 0xFFFFULL);
    } else {
        instance->gpr[reg] = width == 32 ? (uint64_t)(uint32_t)value : value;
    }
}

static void write_operand_register(
    driver_compat_x64_instance_t *instance, uint8_t reg, uint8_t width,
    uint8_t high_byte, uint64_t value) {
    if (width == 8) {
        uint32_t shift = high_byte ? 8U : 0U;
        uint64_t mask = 0xFFULL << shift;
        instance->gpr[reg] = (instance->gpr[reg] & ~mask) |
                             ((value & 0xFFU) << shift);
        return;
    }
    write_register(instance, reg, width, value);
}

static uint64_t logic_flags(uint64_t result, uint8_t width) {
    uint64_t mask = x64_mask_for_width(width);
    if (!mask) return 0;
    uint64_t sign_bit = 1ULL << (width - 1U);
    uint8_t low = (uint8_t)result;
    low ^= (uint8_t)(low >> 4);
    low &= 0x0FU;
    uint64_t flags = 0;
    result &= mask;
    if (result == 0) flags |= X64_RFLAGS_ZF;
    if (result & sign_bit) flags |= X64_RFLAGS_SF;
    if (((0x6996U >> low) & 1U) == 0) flags |= X64_RFLAGS_PF;
    return flags;
}

static void write_logic_flags(driver_compat_x64_instance_t *instance,
                              uint64_t result, uint8_t width) {
    uint64_t flags = logic_flags(result, width);
    instance->rflags = (instance->rflags & ~X64_RFLAGS_ARITH_MASK) | flags;
}

static void write_arithmetic_flags(driver_compat_x64_instance_t *instance,
                                   uint64_t lhs, uint64_t rhs,
                                   uint64_t raw_result, uint8_t width,
                                   int is_subtract) {
    uint64_t mask = x64_mask_for_width(width);
    if (!mask) return;
    uint64_t sign_bit = 1ULL << (width - 1U);
    uint64_t result = raw_result & mask;
    uint64_t flags = logic_flags(result, width);
    lhs &= mask;
    rhs &= mask;
    if ((is_subtract && lhs < rhs) ||
        (!is_subtract && rhs > mask - lhs))
        flags |= X64_RFLAGS_CF;
    if ((lhs ^ rhs ^ result) & 0x10U) flags |= X64_RFLAGS_AF;
    if (is_subtract) {
        if (((lhs ^ rhs) & (lhs ^ result) & sign_bit) != 0)
            flags |= X64_RFLAGS_OF;
    } else if (((~(lhs ^ rhs)) & (lhs ^ result) & sign_bit) != 0) {
        flags |= X64_RFLAGS_OF;
    }
    instance->rflags = (instance->rflags & ~X64_RFLAGS_ARITH_MASK) | flags;
}

static void write_carry_arithmetic_flags(
    driver_compat_x64_instance_t *instance, uint64_t lhs, uint64_t rhs,
    uint64_t raw_result, uint8_t width, int is_subtract,
    uint8_t carry_in) {
    uint64_t mask = x64_mask_for_width(width);
    if (!mask) return;
    uint64_t sign_bit = 1ULL << (width - 1U);
    uint64_t result = raw_result & mask;
    uint64_t flags = logic_flags(result, width);
    lhs &= mask;
    rhs &= mask;
    if (is_subtract) {
        uint64_t partial = (lhs - rhs) & mask;
        if (lhs < rhs || (carry_in && partial == 0))
            flags |= X64_RFLAGS_CF;
        if (((lhs ^ rhs ^ result) & 0x10U) != 0)
            flags |= X64_RFLAGS_AF;
        if (((lhs ^ rhs) & (lhs ^ result) & sign_bit) != 0)
            flags |= X64_RFLAGS_OF;
    } else {
        uint64_t partial = (lhs + rhs) & mask;
        if (lhs > mask - rhs || (carry_in && partial == mask))
            flags |= X64_RFLAGS_CF;
        if (((lhs ^ rhs ^ result) & 0x10U) != 0)
            flags |= X64_RFLAGS_AF;
        if (((~(lhs ^ rhs)) & (lhs ^ result) & sign_bit) != 0)
            flags |= X64_RFLAGS_OF;
    }
    instance->rflags = (instance->rflags & ~X64_RFLAGS_ARITH_MASK) | flags;
}

static int imul_signed_overflow(uint64_t lhs, uint64_t rhs, uint8_t width) {
    uint64_t mask = x64_mask_for_width(width);
    uint64_t sign_bit;
    uint64_t lhs_magnitude;
    uint64_t rhs_magnitude;
    uint64_t product_magnitude;
    uint64_t limit;
    int negative;
    if (!mask) return 1;
    sign_bit = 1ULL << (width - 1U);
    lhs &= mask;
    rhs &= mask;
    negative = ((lhs & sign_bit) != 0) != ((rhs & sign_bit) != 0);
    lhs_magnitude = (lhs & sign_bit) ? ((~lhs + 1U) & mask) : lhs;
    rhs_magnitude = (rhs & sign_bit) ? ((~rhs + 1U) & mask) : rhs;
    if (rhs_magnitude != 0 &&
        lhs_magnitude > UINT64_MAX / rhs_magnitude)
        return 1;
    product_magnitude = lhs_magnitude * rhs_magnitude;
    limit = negative ? sign_bit : sign_bit - 1U;
    return product_magnitude > limit;
}

static int divide_u128_by_u64(uint64_t high, uint64_t low,
                              uint64_t divisor, uint64_t *quotient_out,
                              uint64_t *remainder_out) {
    uint64_t remainder;
    uint64_t quotient = 0;
    if (divisor == 0 || high >= divisor || !quotient_out || !remainder_out)
        return -1;
    remainder = high;
    for (int bit = 63; bit >= 0; --bit) {
        uint8_t carry = (uint8_t)(remainder >> 63);
        remainder = (remainder << 1) | ((low >> (uint32_t)bit) & 1U);
        if (carry || remainder >= divisor) {
            remainder -= divisor;
            quotient |= 1ULL << (uint32_t)bit;
        }
    }
    *quotient_out = quotient;
    *remainder_out = remainder;
    return 0;
}

static int divide_signed_guest(uint8_t width, uint64_t dividend_high,
                               uint64_t dividend_low, uint64_t divisor,
                               uint64_t *quotient_out,
                               uint64_t *remainder_out) {
    uint64_t mask = x64_mask_for_width(width);
    uint64_t sign_bit;
    uint64_t divisor_magnitude;
    uint64_t quotient_magnitude;
    uint64_t remainder_magnitude;
    int dividend_negative;
    int divisor_negative;
    int quotient_negative;
    if (!mask || !quotient_out || !remainder_out ||
        (width != 8U && width != 16U && width != 32U && width != 64U))
        return -1;
    sign_bit = 1ULL << (width - 1U);
    divisor &= mask;
    dividend_low &= mask;
    dividend_high &= mask;
    if (divisor == 0) return -1;
    divisor_negative = (divisor & sign_bit) != 0;
    divisor_magnitude = divisor_negative
        ? ((~divisor + 1U) & mask) : divisor;
    if (width == 64U) {
        uint64_t magnitude_high;
        uint64_t magnitude_low;
        dividend_negative = (dividend_high & sign_bit) != 0;
        if (dividend_negative) {
            magnitude_low = ~dividend_low + 1U;
            magnitude_high = ~dividend_high +
                (uint64_t)(magnitude_low == 0U);
        } else {
            magnitude_high = dividend_high;
            magnitude_low = dividend_low;
        }
        if (divide_u128_by_u64(magnitude_high, magnitude_low,
                               divisor_magnitude, &quotient_magnitude,
                               &remainder_magnitude) != 0)
            return -1;
    } else {
        uint8_t double_width = (uint8_t)(width * 2U);
        uint64_t double_mask = x64_mask_for_width(double_width);
        uint64_t dividend = ((dividend_high << width) | dividend_low) &
                            double_mask;
        uint64_t double_sign = 1ULL << (double_width - 1U);
        uint64_t dividend_magnitude;
        dividend_negative = (dividend & double_sign) != 0;
        dividend_magnitude = dividend_negative
            ? ((~dividend + 1U) & double_mask) : dividend;
        quotient_magnitude = dividend_magnitude / divisor_magnitude;
        remainder_magnitude = dividend_magnitude % divisor_magnitude;
    }
    quotient_negative = dividend_negative != divisor_negative;
    if (quotient_magnitude >
        (quotient_negative ? sign_bit : sign_bit - 1U))
        return -1;
    *quotient_out = (quotient_negative
        ? 0U - quotient_magnitude : quotient_magnitude) & mask;
    *remainder_out = (dividend_negative
        ? 0U - remainder_magnitude : remainder_magnitude) & mask;
    return 0;
}

static void guest_pause(void) {
#if defined(__aarch64__)
    __asm__ volatile("yield" ::: "memory");
#elif defined(__x86_64__)
    __asm__ volatile("pause" ::: "memory");
#else
    __atomic_signal_fence(__ATOMIC_SEQ_CST);
#endif
}

static void guest_load_fence(void) {
#if defined(__aarch64__)
    __asm__ volatile("dmb oshld" ::: "memory");
#elif defined(__x86_64__)
    __asm__ volatile("lfence" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
#endif
}

static void guest_store_fence(void) {
#if defined(__aarch64__)
    /* Order guest writes before later writes visible to an I/O device. */
    __asm__ volatile("dmb oshst" ::: "memory");
#elif defined(__x86_64__)
    __asm__ volatile("sfence" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_RELEASE);
#endif
}

static void guest_full_fence(void) {
#if defined(__aarch64__)
    __asm__ volatile("dmb osh" ::: "memory");
#elif defined(__x86_64__)
    __asm__ volatile("mfence" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

static void multiply_u64_full(uint64_t left, uint64_t right,
                              uint64_t *high_out, uint64_t *low_out) {
    uint64_t left_low = (uint32_t)left;
    uint64_t left_high = left >> 32;
    uint64_t right_low = (uint32_t)right;
    uint64_t right_high = right >> 32;
    uint64_t low_product = left_low * right_low;
    uint64_t cross_left = left_low * right_high;
    uint64_t cross_right = left_high * right_low;
    uint64_t middle = (low_product >> 32) + (uint32_t)cross_left +
                      (uint32_t)cross_right;
    *low_out = (low_product & UINT32_MAX) | (middle << 32);
    *high_out = left_high * right_high + (cross_left >> 32) +
                (cross_right >> 32) + (middle >> 32);
}

static int evaluate_condition(const driver_compat_x64_instance_t *instance,
                              uint8_t condition) {
    uint64_t flags = instance->rflags;
    int cf = (flags & X64_RFLAGS_CF) != 0;
    int pf = (flags & X64_RFLAGS_PF) != 0;
    int zf = (flags & X64_RFLAGS_ZF) != 0;
    int sf = (flags & X64_RFLAGS_SF) != 0;
    int of = (flags & X64_RFLAGS_OF) != 0;
    switch (condition & 0x0FU) {
    case 0: return of;
    case 1: return !of;
    case 2: return cf;
    case 3: return !cf;
    case 4: return zf;
    case 5: return !zf;
    case 6: return cf || zf;
    case 7: return !cf && !zf;
    case 8: return sf;
    case 9: return !sf;
    case 10: return pf;
    case 11: return !pf;
    case 12: return sf != of;
    case 13: return sf == of;
    case 14: return zf || (sf != of);
    case 15: return !zf && (sf == of);
    default: return 0;
    }
}

static int effective_guest_address(
    const driver_compat_x64_instance_t *instance, const dbt_op_t *op,
    uint64_t *address_out) {
    uint64_t address = 0;
    uint64_t segment_base = 0;
    if (!instance || !op || !address_out) return -1;
    if ((op->address_flags & DBT_ADDRESS_SEGMENT_FS) &&
        (op->address_flags & DBT_ADDRESS_SEGMENT_GS))
        return -1;
    if (op->address_flags & DBT_ADDRESS_RIP_RELATIVE)
        address = op->next_offset;
    else if (op->address_flags & DBT_ADDRESS_HAS_BASE)
        address = instance->gpr[op->address_base];
    if (op->address_flags & DBT_ADDRESS_HAS_INDEX) {
        uint64_t index = instance->gpr[op->address_index];
        if (op->address_scale &&
            index > (UINT64_MAX >> op->address_scale)) return -1;
        index <<= op->address_scale;
        if (address > UINT64_MAX - index) return -1;
        address += index;
    }
    if (op->displacement < 0) {
        uint64_t magnitude = (uint64_t)(-(op->displacement + 1)) + 1U;
        if (address < magnitude) return -1;
        address -= magnitude;
    } else {
        uint64_t displacement = (uint64_t)op->displacement;
        if (address > UINT64_MAX - displacement) return -1;
        address += displacement;
    }
    /* LEA computes the effective offset and ignores FS/GS bases. For actual
     * memory operands, keep the segment base inside the guest address space. */
    if (op->opcode != DBT_OP_LEA) {
        if (op->address_flags & DBT_ADDRESS_SEGMENT_FS)
            segment_base = instance->fs_base;
        else if (op->address_flags & DBT_ADDRESS_SEGMENT_GS)
            segment_base = instance->gs_base;
        if (address > UINT64_MAX - segment_base) return -1;
        address += segment_base;
    }
    *address_out = address;
    return 0;
}

static int guest_memory_range_ok(
    const driver_compat_x64_instance_t *instance, uint64_t address,
    uint32_t length, int write_access) {
    if (!instance || !length) return 0;
    if (address > instance->guest_memory_size ||
        length > (uint64_t)instance->guest_memory_size - address)
        return dma_region_for_access(
                   instance, address, length, write_access) != NULL ||
               alias_region_for_access(
                   instance, address, length, write_access) != NULL;
    if (instance->mapped_memory_layout) {
        uint64_t cursor = address;
        uint64_t end = address + length;
        uint8_t required = write_access
            ? DRIVER_COMPAT_X64_MEMORY_WRITE
            : DRIVER_COMPAT_X64_MEMORY_READ;
        uint32_t i = 0;
        while (cursor < end) {
            while (i < instance->memory_region_count) {
                const driver_compat_x64_memory_region_t *region =
                    &instance->memory_regions[i];
                uint64_t region_end =
                    (uint64_t)region->guest_offset + region->size;
                if (cursor < region_end) break;
                ++i;
            }
            if (i >= instance->memory_region_count) return 0;
            const driver_compat_x64_memory_region_t *region =
                &instance->memory_regions[i];
            uint64_t region_end =
                (uint64_t)region->guest_offset + region->size;
            if (cursor < region->guest_offset || cursor >= region_end ||
                !(region->permissions & required)) return 0;
            cursor = region_end < end ? region_end : end;
            if (cursor < end) {
                ++i;
                if (i >= instance->memory_region_count ||
                    instance->memory_regions[i].guest_offset != cursor)
                    return 0;
            }
        }
        return 1;
    }
    if (write_access &&
        address < (uint64_t)instance->code_size +
                      instance->readonly_data_size)
        return 0;
    return 1;
}

static const driver_compat_x64_mmio_region_t *mmio_region_for_access(
    const driver_compat_x64_instance_t *instance, uint64_t address,
    uint32_t length, int write_access) {
    uint64_t end;
    uint8_t required = write_access
        ? DRIVER_COMPAT_X64_MEMORY_WRITE
        : DRIVER_COMPAT_X64_MEMORY_READ;
    if (!instance || !length || address > UINT64_MAX - length) return 0;
    end = address + length;
    for (uint32_t i = 0; i < instance->mmio_region_count; ++i) {
        const driver_compat_x64_mmio_region_t *region =
            &instance->mmio_regions[i];
        uint64_t region_end = region->guest_base + region->size;
        if (address >= region->guest_base && end <= region_end &&
            (region->permissions & required))
            return region;
    }
    return 0;
}

static int guest_range_overlaps_mmio(
    const driver_compat_x64_instance_t *instance, uint64_t address,
    uint32_t length) {
    uint64_t end;
    if (!instance || !length || address > UINT64_MAX - length) return 0;
    end = address + length;
    for (uint32_t i = 0; i < instance->mmio_region_count; ++i) {
        const driver_compat_x64_mmio_region_t *region =
            &instance->mmio_regions[i];
        uint64_t region_end = region->guest_base + region->size;
        if (address < region_end && region->guest_base < end) return 1;
    }
    return 0;
}

static const driver_compat_x64_dma_region_t *dma_region_for_access(
    const driver_compat_x64_instance_t *instance, uint64_t address,
    uint32_t length, int write_access) {
    uint64_t end;
    uint8_t required = write_access
        ? DRIVER_COMPAT_X64_MEMORY_WRITE
        : DRIVER_COMPAT_X64_MEMORY_READ;
    if (!instance || !length || address > UINT64_MAX - length) return NULL;
    end = address + length;
    for (uint32_t i = 0; i < instance->dma_region_count; ++i) {
        const driver_compat_x64_dma_region_t *region =
            &instance->dma_regions[i];
        if (address >= region->guest_base &&
            end <= region->guest_base + region->size &&
            (region->permissions & required))
            return region;
    }
    return NULL;
}

static int guest_range_overlaps_dma(
    const driver_compat_x64_instance_t *instance, uint64_t address,
    uint32_t length) {
    uint64_t end;
    if (!instance || !length || address > UINT64_MAX - length) return 0;
    end = address + length;
    for (uint32_t i = 0; i < instance->dma_region_count; ++i) {
        const driver_compat_x64_dma_region_t *region =
            &instance->dma_regions[i];
        uint64_t region_end = region->guest_base + region->size;
        if (address < region_end && region->guest_base < end) return 1;
    }
    return 0;
}

static const driver_compat_x64_alias_region_t *alias_region_for_access(
    const driver_compat_x64_instance_t *instance, uint64_t address,
    uint32_t length, int write_access) {
    uint64_t end;
    uint8_t required = write_access
        ? DRIVER_COMPAT_X64_MEMORY_WRITE
        : DRIVER_COMPAT_X64_MEMORY_READ;
    if (!instance || !length || address > UINT64_MAX - length ||
        instance->alias_region_count > DRIVER_COMPAT_X64_ALIAS_REGION_MAX)
        return NULL;
    end = address + length;
    for (uint32_t i = 0; i < instance->alias_region_count; ++i) {
        const driver_compat_x64_alias_region_t *region =
            &instance->alias_regions[i];
        if (address >= region->guest_base &&
            end <= region->guest_base + region->size &&
            (region->permissions & required))
            return region;
    }
    return NULL;
}

static int guest_range_overlaps_alias(
    const driver_compat_x64_instance_t *instance, uint64_t address,
    uint32_t length) {
    uint64_t end;
    if (!instance || !length || address > UINT64_MAX - length ||
        instance->alias_region_count > DRIVER_COMPAT_X64_ALIAS_REGION_MAX)
        return 0;
    end = address + length;
    for (uint32_t i = 0; i < instance->alias_region_count; ++i) {
        const driver_compat_x64_alias_region_t *region =
            &instance->alias_regions[i];
        uint64_t region_end = region->guest_base + region->size;
        if (address < region_end && region->guest_base < end) return 1;
    }
    return 0;
}

static int guest_address_canonical_x64(uint64_t address) {
    uint64_t upper48 = address >> 48;
    uint64_t upper57 = address >> 57;
    int canonical48 = (address & (1ULL << 47))
        ? upper48 == 0xFFFFU : upper48 == 0U;
    int canonical57 = (address & (1ULL << 56))
        ? upper57 == 0x7FU : upper57 == 0U;
    return canonical48 || canonical57;
}

static int guest_heap_alias_install(
    driver_compat_x64_instance_t *instance, uint64_t guest_base,
    uint32_t backing_offset, uint32_t size, uint8_t permissions) {
    uint64_t end;
    int allocation_found = 0;
    if (!instance ||
        (instance->state != DRIVER_COMPAT_X64_SERVICING_HOSTCALL &&
         instance->state != DRIVER_COMPAT_X64_HALTED) ||
        instance->alias_region_count > DRIVER_COMPAT_X64_ALIAS_REGION_MAX ||
        instance->alias_region_count >= DRIVER_COMPAT_X64_ALIAS_REGION_MAX ||
        !size || guest_base <= UINT32_MAX ||
        guest_base < instance->guest_memory_size ||
        guest_base > UINT64_MAX - size ||
        (permissions & ~(DRIVER_COMPAT_X64_MEMORY_READ |
                         DRIVER_COMPAT_X64_MEMORY_WRITE)) ||
        !(permissions & DRIVER_COMPAT_X64_MEMORY_READ))
        return -1;
    end = guest_base + size;
    if (!guest_address_canonical_x64(guest_base) ||
        !guest_address_canonical_x64(end - 1U) ||
        guest_range_overlaps_mmio(instance, guest_base, size) ||
        guest_range_overlaps_dma(instance, guest_base, size) ||
        guest_range_overlaps_alias(instance, guest_base, size))
        return -1;
    for (uint32_t i = 0; i < instance->heap_allocation_count; ++i) {
        const driver_compat_x64_heap_allocation_t *allocation =
            &instance->heap_allocations[i];
        if (allocation->guest_offset == backing_offset &&
            size <= allocation->size) {
            allocation_found = 1;
            break;
        }
    }
    if (!allocation_found) return -1;
    instance->alias_regions[instance->alias_region_count++] =
        (driver_compat_x64_alias_region_t){
            .guest_base = guest_base,
            .size = size,
            .backing_offset = backing_offset,
            .permissions = permissions,
        };
    instance->alias_ever_mapped = 1U;
    return 0;
}

static int guest_heap_alias_remove(
    driver_compat_x64_instance_t *instance, uint32_t alias_index) {
    if (!instance || alias_index >= instance->alias_region_count ||
        instance->alias_region_count > DRIVER_COMPAT_X64_ALIAS_REGION_MAX ||
        (instance->state != DRIVER_COMPAT_X64_SERVICING_HOSTCALL &&
         instance->state != DRIVER_COMPAT_X64_HALTED))
        return -1;
    for (uint32_t i = alias_index + 1U;
         i < instance->alias_region_count; ++i)
        instance->alias_regions[i - 1U] = instance->alias_regions[i];
    instance->alias_region_count--;
    instance->alias_regions[instance->alias_region_count] =
        (driver_compat_x64_alias_region_t){0};
    return 0;
}

int driver_compat_x64_mmio_region_install(
    driver_compat_x64_instance_t *instance, uint64_t guest_base,
    uint64_t size, volatile void *host_base, uint8_t permissions) {
    uintptr_t host_start = (uintptr_t)host_base;
    if (!instance ||
        (instance->state != DRIVER_COMPAT_X64_SERVICING_HOSTCALL &&
         instance->state != DRIVER_COMPAT_X64_HALTED) ||
        instance->mmio_region_count > DRIVER_COMPAT_X64_MMIO_REGION_MAX ||
        instance->mmio_region_count >= DRIVER_COMPAT_X64_MMIO_REGION_MAX ||
        instance->dma_region_count > DRIVER_COMPAT_X64_DMA_REGION_MAX ||
        instance->alias_region_count > DRIVER_COMPAT_X64_ALIAS_REGION_MAX ||
        !size || !host_base || guest_base > UINT64_MAX - size ||
        size > UINTPTR_MAX - host_start ||
        ((guest_base | (uint64_t)host_start | size) &
         (DRIVER_COMPAT_X64_MMIO_PAGE_SIZE - 1U)) ||
        (permissions & ~(DRIVER_COMPAT_X64_MEMORY_READ |
                         DRIVER_COMPAT_X64_MEMORY_WRITE)) ||
        !(permissions & DRIVER_COMPAT_X64_MEMORY_READ) ||
        guest_base < instance->guest_memory_size ||
        host_buffer_overlaps_instance(instance, (const void *)host_start,
                                      size))
        return -1;

    for (uint32_t i = 0; i < instance->mmio_region_count; ++i) {
        const driver_compat_x64_mmio_region_t *region =
            &instance->mmio_regions[i];
        if (guest_base < region->guest_base + region->size &&
            region->guest_base < guest_base + size)
            return -1;
        if (host_spans_overlap((const void *)host_start, size,
                               (const void *)(uintptr_t)region->host_base,
                               region->size))
            return -1;
    }
    for (uint32_t i = 0; i < instance->dma_region_count; ++i) {
        const driver_compat_x64_dma_region_t *region =
            &instance->dma_regions[i];
        if (guest_base < region->guest_base + region->size &&
            region->guest_base < guest_base + size)
            return -1;
        if (host_spans_overlap((const void *)host_start, size,
                               (const void *)(uintptr_t)region->host_base,
                               region->size))
            return -1;
    }
    for (uint32_t i = 0; i < instance->alias_region_count; ++i) {
        const driver_compat_x64_alias_region_t *region =
            &instance->alias_regions[i];
        if (guest_base < region->guest_base + region->size &&
            region->guest_base < guest_base + size)
            return -1;
    }

    instance->mmio_regions[instance->mmio_region_count++] =
        (driver_compat_x64_mmio_region_t){
            .guest_base = guest_base,
            .size = size,
            .host_base = (volatile uint8_t *)host_base,
            .permissions = permissions,
        };
    instance->mmio_ever_mapped = 1;
    return 0;
}

int driver_compat_x64_mmio_region_remove(
    driver_compat_x64_instance_t *instance, uint64_t guest_base) {
    if (!instance ||
        instance->mmio_region_count > DRIVER_COMPAT_X64_MMIO_REGION_MAX ||
        (instance->state != DRIVER_COMPAT_X64_SERVICING_HOSTCALL &&
         instance->state != DRIVER_COMPAT_X64_HALTED))
        return -1;
    for (uint32_t i = 0; i < instance->mmio_region_count; ++i) {
        if (instance->mmio_regions[i].guest_base != guest_base) continue;
        for (uint32_t j = i + 1U; j < instance->mmio_region_count; ++j)
            instance->mmio_regions[j - 1U] = instance->mmio_regions[j];
        instance->mmio_region_count--;
        instance->mmio_regions[instance->mmio_region_count] =
            (driver_compat_x64_mmio_region_t){0};
        return 0;
    }
    return -1;
}

int driver_compat_x64_dma_region_install(
    driver_compat_x64_instance_t *instance, uint64_t guest_base,
    uint64_t size, volatile void *host_base, uint8_t permissions) {
    uintptr_t host_start = (uintptr_t)host_base;
    if (!instance ||
        (instance->state != DRIVER_COMPAT_X64_SERVICING_HOSTCALL &&
         instance->state != DRIVER_COMPAT_X64_HALTED) ||
        instance->dma_region_count > DRIVER_COMPAT_X64_DMA_REGION_MAX ||
        instance->dma_region_count >= DRIVER_COMPAT_X64_DMA_REGION_MAX ||
        instance->mmio_region_count > DRIVER_COMPAT_X64_MMIO_REGION_MAX ||
        instance->alias_region_count > DRIVER_COMPAT_X64_ALIAS_REGION_MAX ||
        !size || !host_base || guest_base > UINT64_MAX - size ||
        size > UINTPTR_MAX - host_start ||
        ((guest_base | (uint64_t)host_start | size) &
         (DRIVER_COMPAT_X64_MMIO_PAGE_SIZE - 1U)) ||
        (permissions & ~(DRIVER_COMPAT_X64_MEMORY_READ |
                         DRIVER_COMPAT_X64_MEMORY_WRITE)) ||
        !(permissions & DRIVER_COMPAT_X64_MEMORY_READ) ||
        !(permissions & DRIVER_COMPAT_X64_MEMORY_WRITE) ||
        guest_base < instance->guest_memory_size ||
        host_buffer_overlaps_instance(instance, (const void *)host_start,
                                      size))
        return -1;

    for (uint32_t i = 0; i < instance->dma_region_count; ++i) {
        const driver_compat_x64_dma_region_t *region =
            &instance->dma_regions[i];
        if (guest_base < region->guest_base + region->size &&
            region->guest_base < guest_base + size)
            return -1;
        if (host_spans_overlap((const void *)host_start, size,
                               (const void *)(uintptr_t)region->host_base,
                               region->size))
            return -1;
    }
    for (uint32_t i = 0; i < instance->mmio_region_count; ++i) {
        const driver_compat_x64_mmio_region_t *region =
            &instance->mmio_regions[i];
        if (guest_base < region->guest_base + region->size &&
            region->guest_base < guest_base + size)
            return -1;
        if (host_spans_overlap((const void *)host_start, size,
                               (const void *)(uintptr_t)region->host_base,
                               region->size))
            return -1;
    }
    for (uint32_t i = 0; i < instance->alias_region_count; ++i) {
        const driver_compat_x64_alias_region_t *region =
            &instance->alias_regions[i];
        if (guest_base < region->guest_base + region->size &&
            region->guest_base < guest_base + size)
            return -1;
    }

    instance->dma_regions[instance->dma_region_count++] =
        (driver_compat_x64_dma_region_t){
            .guest_base = guest_base,
            .size = size,
            .host_base = (volatile uint8_t *)host_base,
            .permissions = permissions,
        };
    instance->external_memory_ever_mapped = 1U;
    return 0;
}

int driver_compat_x64_dma_region_remove(
    driver_compat_x64_instance_t *instance, uint64_t guest_base) {
    if (!instance ||
        instance->dma_region_count > DRIVER_COMPAT_X64_DMA_REGION_MAX ||
        (instance->state != DRIVER_COMPAT_X64_SERVICING_HOSTCALL &&
         instance->state != DRIVER_COMPAT_X64_HALTED))
        return -1;
    for (uint32_t i = 0; i < instance->dma_region_count; ++i) {
        if (instance->dma_regions[i].guest_base != guest_base) continue;
        for (uint32_t j = i + 1U; j < instance->dma_region_count; ++j)
            instance->dma_regions[j - 1U] = instance->dma_regions[j];
        instance->dma_region_count--;
        instance->dma_regions[instance->dma_region_count] =
            (driver_compat_x64_dma_region_t){0};
        return 0;
    }
    return -1;
}

static uint64_t mmio_read_value(
    const driver_compat_x64_mmio_region_t *region, uint64_t address,
    uint8_t width) {
    volatile uint8_t *bytes =
        region->host_base + (address - region->guest_base);
    uint64_t value = 0;
    /* Preserve the guest's strongly ordered x86 MMIO behavior on weakly
     * ordered hosts, and keep surrounding RAM accesses on the safe side of
     * device register reads. */
    guest_full_fence();
    switch (width) {
    case 8: value = *bytes; break;
    case 16: value = *(volatile uint16_t *)(void *)bytes; break;
    case 32: value = *(volatile uint32_t *)(void *)bytes; break;
    case 64: value = *(volatile uint64_t *)(void *)bytes; break;
    default: break;
    }
    guest_full_fence();
    return value;
}

static void mmio_write_value(
    const driver_compat_x64_mmio_region_t *region, uint64_t address,
    uint8_t width, uint64_t value) {
    volatile uint8_t *bytes =
        region->host_base + (address - region->guest_base);
    /* Complete prior descriptor/data writes before notifying the device and
     * prevent subsequent guest memory operations from passing this MMIO. */
    guest_full_fence();
    switch (width) {
    case 8: *bytes = (uint8_t)value; break;
    case 16: *(volatile uint16_t *)(void *)bytes = (uint16_t)value; break;
    case 32: *(volatile uint32_t *)(void *)bytes = (uint32_t)value; break;
    case 64: *(volatile uint64_t *)(void *)bytes = value; break;
    default: break;
    }
    guest_full_fence();
}

static int guest_memory_read(const driver_compat_x64_instance_t *instance,
                             uint64_t address, uint8_t width,
                             uint64_t *value_out) {
    uint32_t length = width / 8U;
    uint64_t value = 0;
    const driver_compat_x64_mmio_region_t *mmio;
    const driver_compat_x64_dma_region_t *dma;
    const driver_compat_x64_alias_region_t *alias;
    if ((width != 8 && width != 16 && width != 32 && width != 64) ||
        !value_out) return -1;
    mmio = mmio_region_for_access(instance, address, length, 0);
    if (mmio) {
        if (instance->state != DRIVER_COMPAT_X64_RUNNING ||
            (address & (length - 1U)) != 0)
            return -1;
        *value_out = mmio_read_value(mmio, address, width);
        return 0;
    }
    dma = dma_region_for_access(instance, address, length, 0);
    if (dma) {
        if (instance->state != DRIVER_COMPAT_X64_RUNNING) return -1;
        volatile uint8_t *bytes =
            dma->host_base + (address - dma->guest_base);
        for (uint32_t i = 0; i < length; ++i)
            value |= (uint64_t)bytes[i] << (i * 8U);
        *value_out = value;
        return 0;
    }
    alias = alias_region_for_access(instance, address, length, 0);
    if (alias) {
        uint64_t backing = alias->backing_offset +
                           (address - alias->guest_base);
        for (uint32_t i = 0; i < length; ++i)
            value |= (uint64_t)guest_memory_bytes(instance)[backing + i]
                     << (i * 8U);
        *value_out = value;
        return 0;
    }
    if (guest_range_overlaps_mmio(instance, address, length) ||
        guest_range_overlaps_dma(instance, address, length) ||
        guest_range_overlaps_alias(instance, address, length) ||
        !guest_memory_range_ok(instance, address, length, 0))
        return -1;
    for (uint32_t i = 0; i < length; ++i)
        value |= (uint64_t)guest_memory_bytes(instance)[address + i] << (i * 8U);
    *value_out = value;
    return 0;
}

static int guest_memory_write(driver_compat_x64_instance_t *instance,
                              uint64_t address, uint8_t width,
                              uint64_t value) {
    uint32_t length = width / 8U;
    const driver_compat_x64_mmio_region_t *mmio;
    const driver_compat_x64_dma_region_t *dma;
    const driver_compat_x64_alias_region_t *alias;
    if ((width != 8 && width != 16 && width != 32 && width != 64) ||
        !instance) return -1;
    mmio = mmio_region_for_access(instance, address, length, 1);
    if (mmio) {
        if (instance->state != DRIVER_COMPAT_X64_RUNNING ||
            (address & (length - 1U)) != 0)
            return -1;
        mmio_write_value(mmio, address, width, value);
        return 0;
    }
    dma = dma_region_for_access(instance, address, length, 1);
    if (dma) {
        if (instance->state != DRIVER_COMPAT_X64_RUNNING) return -1;
        volatile uint8_t *bytes =
            dma->host_base + (address - dma->guest_base);
        for (uint32_t i = 0; i < length; ++i)
            bytes[i] = (uint8_t)(value >> (i * 8U));
        return 0;
    }
    alias = alias_region_for_access(instance, address, length, 1);
    if (alias) {
        uint64_t backing = alias->backing_offset +
                           (address - alias->guest_base);
        for (uint32_t i = 0; i < length; ++i)
            guest_memory_bytes(instance)[backing + i] =
                (uint8_t)(value >> (i * 8U));
        return 0;
    }
    if (guest_range_overlaps_mmio(instance, address, length) ||
        guest_range_overlaps_dma(instance, address, length) ||
        guest_range_overlaps_alias(instance, address, length) ||
        !guest_memory_range_ok(instance, address, length, 1))
        return -1;
    for (uint32_t i = 0; i < length; ++i)
        guest_memory_bytes(instance)[address + i] = (uint8_t)(value >> (i * 8U));
    return 0;
}

static int guest_cx16_private_storage(
    const driver_compat_x64_instance_t *instance) {
    return instance && !instance->mapped_memory_layout &&
        !instance->external_guest_memory;
}

static int guest_private_rmw128_range_ok(
    const driver_compat_x64_instance_t *instance, uint64_t address) {
    const uint32_t length = 16U;
    return guest_cx16_private_storage(instance) && !(address & 15U) &&
        address <= UINT64_MAX - length &&
        !guest_range_overlaps_mmio(instance, address, length) &&
        !guest_range_overlaps_dma(instance, address, length) &&
        !guest_range_overlaps_alias(instance, address, length) &&
        guest_memory_range_ok(instance, address, length, 0) &&
        guest_memory_range_ok(instance, address, length, 1);
}

/* The interpreter implements guest LOCK/XCHG operations as a serialized
 * read-modify-write sequence. That is safe only for ordinary guest RAM: an
 * MMIO access has device side effects, and a device can concurrently access
 * DMA memory outside the guest's single-vCPU serialization. */
static int guest_atomic_memory_range_ok(
    const driver_compat_x64_instance_t *instance, uint64_t address,
    uint32_t length) {
    return instance && length && address <= UINT64_MAX - length &&
        !guest_range_overlaps_mmio(instance, address, length) &&
        !guest_range_overlaps_dma(instance, address, length) &&
        guest_memory_range_ok(instance, address, length, 0) &&
        guest_memory_range_ok(instance, address, length, 1);
}

static int guest_atomic_memory_operand_ok(
    const driver_compat_x64_instance_t *instance, const dbt_op_t *op) {
    uint32_t length;
    uint64_t address;
    if (!instance || !op || !op->atomic_memory || !op->has_memory ||
        !op->memory_is_lhs || effective_guest_address(instance, op,
                                                       &address) != 0)
        return 0;
    if (op->opcode == DBT_OP_CMPXCHG8B)
        length = 8U;
    else if (op->opcode == DBT_OP_CMPXCHG16B)
        length = 16U;
    else if (op->width == 8U || op->width == 16U || op->width == 32U ||
             op->width == 64U)
        length = op->width / 8U;
    else
        return 0;
    return guest_atomic_memory_range_ok(instance, address, length);
}

/* CMPXCHG16B is intentionally confined to serialized guest RAM embedded in
 * the DBT instance. Caller-owned mapped storage has no exclusivity contract. */
static int guest_private_rmw128_read(
    const driver_compat_x64_instance_t *instance, uint64_t address,
    uint64_t *low_out, uint64_t *high_out) {
    volatile uint8_t *bytes;
    uint64_t low = 0;
    uint64_t high = 0;
    if (!low_out || !high_out ||
        !guest_private_rmw128_range_ok(instance, address))
        return -1;
    bytes = guest_memory_bytes(instance);
    for (uint32_t i = 0; i < 8U; ++i) {
        low |= (uint64_t)bytes[address + i] << (i * 8U);
        high |= (uint64_t)bytes[address + 8U + i] << (i * 8U);
    }
    *low_out = low;
    *high_out = high;
    return 0;
}

static int guest_private_rmw128_write(
    driver_compat_x64_instance_t *instance, uint64_t address,
    uint64_t low, uint64_t high) {
    volatile uint8_t *bytes;
    if (!guest_private_rmw128_range_ok(instance, address)) return -1;
    bytes = guest_memory_bytes(instance);
    for (uint32_t i = 0; i < 8U; ++i) {
        bytes[address + i] = (uint8_t)(low >> (i * 8U));
        bytes[address + 8U + i] = (uint8_t)(high >> (i * 8U));
    }
    return 0;
}

static int guest_span_accessible(
    const driver_compat_x64_instance_t *instance, uint64_t address,
    uint32_t length, int write_access) {
    if (!instance || !length || address > UINT64_MAX - length) return 0;
    if (mmio_region_for_access(instance, address, length, write_access) ||
        dma_region_for_access(instance, address, length, write_access) ||
        alias_region_for_access(instance, address, length, write_access))
        return 1;
    if (guest_range_overlaps_mmio(instance, address, length) ||
        guest_range_overlaps_dma(instance, address, length) ||
        guest_range_overlaps_alias(instance, address, length))
        return 0;
    return guest_memory_range_ok(instance, address, length, write_access);
}

static int read_xmm_operand(const driver_compat_x64_instance_t *instance,
                            const dbt_op_t *op, uint8_t reg,
                            dbt_xmm_value_t *value_out) {
    if (!instance || !op || !value_out || reg >= 16U) return -1;
    if (!op->has_memory) {
        value_out->lane[0] = instance->xmm[reg][0];
        value_out->lane[1] = instance->xmm[reg][1];
        return 0;
    }
    uint64_t address;
    if (effective_guest_address(instance, op, &address) != 0 ||
        (op->vector_alignment && (address & 15U) != 0) ||
        !guest_memory_range_ok(instance, address, 16U, 0) ||
        guest_memory_read(instance, address, 64, &value_out->lane[0]) != 0 ||
        guest_memory_read(instance, address + 8U, 64,
                          &value_out->lane[1]) != 0)
        return -1;
    return 0;
}

static int write_xmm_memory(driver_compat_x64_instance_t *instance,
                            const dbt_op_t *op,
                            const dbt_xmm_value_t *value) {
    uint64_t address;
    if (!instance || !op || !value || !op->has_memory ||
        effective_guest_address(instance, op, &address) != 0 ||
        (op->vector_alignment && (address & 15U) != 0) ||
        !guest_memory_range_ok(instance, address, 16U, 1) ||
        guest_memory_write(instance, address, 64, value->lane[0]) != 0 ||
        guest_memory_write(instance, address + 8U, 64,
                           value->lane[1]) != 0)
        return -1;
    return 0;
}

static int host_buffer_overlaps_instance(
    const driver_compat_x64_instance_t *instance,
    const void *buffer, uint64_t length) {
    if (host_span_overlaps_instance_object(instance, buffer, length))
        return 1;
    if (!length) return 0;
    return (instance->external_guest_memory &&
            host_spans_overlap(buffer, length,
                               instance->external_guest_memory,
                               instance->external_guest_memory_capacity)) ||
           (instance->external_instruction_boundaries &&
            host_spans_overlap(
                buffer, length, instance->external_instruction_boundaries,
                instance->external_instruction_boundary_capacity));
}

static int host_span_overlaps_instance_object(
    const driver_compat_x64_instance_t *instance,
    const void *buffer, uint64_t length) {
    uintptr_t buffer_start = (uintptr_t)buffer;
    uintptr_t instance_start = (uintptr_t)instance;
    if (!length) return 0;
    if (!instance || !buffer || length > UINTPTR_MAX - buffer_start ||
        sizeof(*instance) > UINTPTR_MAX - instance_start)
        return 1;
    return buffer_start < instance_start + sizeof(*instance) &&
           instance_start < buffer_start + length;
}

static int host_spans_overlap(const void *a, uint64_t a_length,
                              const void *b, uint64_t b_length) {
    uintptr_t a_start = (uintptr_t)a;
    uintptr_t b_start = (uintptr_t)b;
    if (!a_length || !b_length) return 0;
    if (!a || !b || a_length > UINTPTR_MAX - a_start ||
        b_length > UINTPTR_MAX - b_start)
        return 1;
    return a_start < b_start + b_length && b_start < a_start + a_length;
}

int driver_compat_x64_guest_copy_from(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address,
    void *destination, uint32_t length) {
    if (!instance) return -1;
    if (!length) return 0;
    if (!destination || host_buffer_overlaps_instance(
                            instance, destination, length) ||
        !guest_memory_range_ok(instance, guest_address, length, 0))
        return -1;
    uint8_t *output = (uint8_t *)destination;
    const driver_compat_x64_dma_region_t *dma = dma_region_for_access(
        instance, guest_address, length, 0);
    const driver_compat_x64_alias_region_t *alias = alias_region_for_access(
        instance, guest_address, length, 0);
    if (dma) {
        volatile uint8_t *input =
            dma->host_base + (guest_address - dma->guest_base);
        for (uint32_t i = 0; i < length; ++i) output[i] = input[i];
        return 0;
    }
    if (alias) {
        const volatile uint8_t *input = guest_memory_bytes(instance) +
            alias->backing_offset +
            (guest_address - alias->guest_base);
        for (uint32_t i = 0; i < length; ++i) output[i] = input[i];
        return 0;
    }
    if (guest_range_overlaps_dma(instance, guest_address, length) ||
        guest_range_overlaps_mmio(instance, guest_address, length) ||
        guest_range_overlaps_alias(instance, guest_address, length))
        return -1;
    for (uint32_t i = 0; i < length; ++i)
        output[i] = guest_memory_bytes(instance)[guest_address + i];
    return 0;
}

int driver_compat_x64_guest_copy_to(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address,
    const void *source, uint32_t length) {
    if (!instance) return -1;
    if (!length) return 0;
    if (!source || host_buffer_overlaps_instance(
                       instance, source, length) ||
        !guest_memory_range_ok(instance, guest_address, length, 1))
        return -1;
    const uint8_t *input = (const uint8_t *)source;
    const driver_compat_x64_dma_region_t *dma = dma_region_for_access(
        instance, guest_address, length, 1);
    const driver_compat_x64_alias_region_t *alias = alias_region_for_access(
        instance, guest_address, length, 1);
    if (dma) {
        volatile uint8_t *output =
            dma->host_base + (guest_address - dma->guest_base);
        for (uint32_t i = 0; i < length; ++i) output[i] = input[i];
        return 0;
    }
    if (alias) {
        volatile uint8_t *output = guest_memory_bytes(instance) +
            alias->backing_offset +
            (guest_address - alias->guest_base);
        for (uint32_t i = 0; i < length; ++i) output[i] = input[i];
        return 0;
    }
    if (guest_range_overlaps_dma(instance, guest_address, length) ||
        guest_range_overlaps_mmio(instance, guest_address, length) ||
        guest_range_overlaps_alias(instance, guest_address, length))
        return -1;
    uint8_t *guest_memory = (uint8_t *)(void *)guest_memory_bytes(instance);
    for (uint32_t i = 0; i < length; ++i)
        guest_memory[guest_address + i] = input[i];
    return 0;
}

int driver_compat_x64_guest_range_accessible(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address,
    uint32_t length, uint8_t required_permission) {
    if (!instance ||
        (required_permission != DRIVER_COMPAT_X64_MEMORY_READ &&
         required_permission != DRIVER_COMPAT_X64_MEMORY_WRITE))
        return 0;
    if (!length) return guest_address <= instance->guest_memory_size;
    return guest_memory_range_ok(
        instance, guest_address, length,
        required_permission == DRIVER_COMPAT_X64_MEMORY_WRITE);
}

static int guest_segment_base_valid(
    const driver_compat_x64_instance_t *instance, uint64_t base) {
    return base == 0U ||
        (guest_memory_range_ok(instance, base, 1U, 0) &&
         !guest_range_overlaps_dma(instance, base, 1U) &&
         !guest_range_overlaps_mmio(instance, base, 1U));
}

int driver_compat_x64_set_segment_bases(
    driver_compat_x64_instance_t *instance, uint64_t fs_base,
    uint64_t gs_base, uint64_t kernel_gs_base) {
    if (!instance ||
        (instance->state != DRIVER_COMPAT_X64_READY &&
         instance->state != DRIVER_COMPAT_X64_HALTED &&
         instance->state != DRIVER_COMPAT_X64_SERVICING_HOSTCALL &&
         !(instance->state == DRIVER_COMPAT_X64_RUNNING &&
           instance->instructions_executed == 0U)) ||
        !guest_segment_base_valid(instance, fs_base) ||
        !guest_segment_base_valid(instance, gs_base) ||
        !guest_segment_base_valid(instance, kernel_gs_base))
        return -1;
    instance->fs_base = fs_base;
    instance->gs_base = gs_base;
    instance->kernel_gs_base = kernel_gs_base;
    return 0;
}

static int guest_heap_state_valid(
    const driver_compat_x64_instance_t *instance,
    uint8_t required_state) {
    uint32_t heap_start;
    uint32_t heap_end;
    uint32_t previous_end;
    uint32_t max_code_size;
    uint32_t max_data_size;
    uint64_t image_size;
    if (!instance) return 0;
    max_code_size =
        (instance->mapped_memory_layout || instance->external_guest_memory)
            ? DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX
            : DRIVER_COMPAT_X64_CODE_MAX;
    max_data_size = instance->external_guest_memory
        ? DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX
        : DRIVER_COMPAT_X64_DATA_MAX;
    image_size = (uint64_t)instance->code_size + instance->data_size;
    if (instance->state != required_state ||
        instance->code_size == 0 ||
        instance->code_size > max_code_size ||
        instance->data_size > max_data_size ||
        image_size >
            ((instance->mapped_memory_layout ||
              instance->external_guest_memory)
                 ? DRIVER_COMPAT_X64_MAPPED_IMAGE_MAX
                 : (uint64_t)DRIVER_COMPAT_X64_CODE_MAX +
                       DRIVER_COMPAT_X64_DATA_MAX) ||
        instance->readonly_data_size > instance->data_size ||
        instance->mmio_region_count > DRIVER_COMPAT_X64_MMIO_REGION_MAX ||
        instance->dma_region_count > DRIVER_COMPAT_X64_DMA_REGION_MAX ||
        instance->heap_allocation_count >
            DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX)
        return 0;
    heap_start = guest_heap_base(instance);
    heap_end = guest_stack_base(instance);
    if (heap_end < heap_start ||
        heap_end - heap_start != guest_heap_capacity(instance) ||
        instance->guest_memory_size !=
            heap_end + DRIVER_COMPAT_X64_STACK_SIZE ||
        instance->alias_region_count > DRIVER_COMPAT_X64_ALIAS_REGION_MAX)
        return 0;
    previous_end = heap_start;
    for (uint32_t i = 0; i < instance->heap_allocation_count; ++i) {
        const driver_compat_x64_heap_allocation_t *allocation =
            &instance->heap_allocations[i];
        if (allocation->size == 0 || (allocation->guest_offset & 15U) != 0 ||
            (allocation->size & 15U) != 0 ||
            allocation->guest_offset < previous_end ||
            allocation->guest_offset > heap_end ||
            allocation->size > heap_end - allocation->guest_offset)
            return 0;
        previous_end = allocation->guest_offset + allocation->size;
    }
    for (uint32_t i = 0; i < instance->alias_region_count; ++i) {
        const driver_compat_x64_alias_region_t *alias =
            &instance->alias_regions[i];
        uint64_t alias_end;
        int allocation_found = 0;
        if (!alias->size || alias->guest_base <= UINT32_MAX ||
            alias->guest_base < instance->guest_memory_size ||
            alias->guest_base > UINT64_MAX - alias->size ||
            !guest_address_canonical_x64(alias->guest_base) ||
            !guest_address_canonical_x64(alias->guest_base + alias->size - 1U) ||
            (alias->permissions & ~(DRIVER_COMPAT_X64_MEMORY_READ |
                                    DRIVER_COMPAT_X64_MEMORY_WRITE)) ||
            !(alias->permissions & DRIVER_COMPAT_X64_MEMORY_READ))
            return 0;
        alias_end = alias->guest_base + alias->size;
        for (uint32_t j = 0; j < instance->heap_allocation_count; ++j) {
            const driver_compat_x64_heap_allocation_t *allocation =
                &instance->heap_allocations[j];
            if (allocation->guest_offset == alias->backing_offset &&
                alias->size <= allocation->size) {
                allocation_found = 1;
                break;
            }
        }
        if (!allocation_found ||
            guest_range_overlaps_mmio(instance, alias->guest_base,
                                      (uint32_t)alias->size) ||
            guest_range_overlaps_dma(instance, alias->guest_base,
                                     (uint32_t)alias->size))
            return 0;
        for (uint32_t j = i + 1U; j < instance->alias_region_count; ++j) {
            const driver_compat_x64_alias_region_t *other =
                &instance->alias_regions[j];
            if (alias->guest_base < other->guest_base + other->size &&
                other->guest_base < alias_end)
                return 0;
        }
    }
    return 1;
}

static int guest_heap_alloc_for_state(
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint32_t allocation_tag, uint64_t *guest_address_out,
    uint32_t alignment, uint8_t required_state) {
    driver_compat_x64_instance_t *mutable_instance;
    uint64_t rounded_size;
    uint32_t heap_start;
    uint32_t heap_end;
    uint32_t position;
    uint32_t insertion_index;
    if (!instance || !guest_address_out || alignment < 16U ||
        alignment > guest_heap_capacity(instance) ||
        (alignment & (alignment - 1U)) != 0 ||
        host_buffer_overlaps_instance(instance, guest_address_out,
                                      sizeof(*guest_address_out)) ||
        !guest_heap_state_valid(instance, required_state))
        return -1;
    if (size == 0) {
        *guest_address_out = DRIVER_COMPAT_X64_ZERO_SIZE_PTR;
        return 0;
    }
    if (size > UINT64_MAX - 15U) return 1;
    rounded_size = (size + 15U) & ~15ULL;
    if (rounded_size > guest_heap_capacity(instance) ||
        instance->heap_allocation_count >=
            DRIVER_COMPAT_X64_HEAP_ALLOCATION_MAX)
        return 1;

    heap_start = guest_heap_base(instance);
    heap_end = guest_stack_base(instance);
    position = heap_start;
    insertion_index = instance->heap_allocation_count;
    for (uint32_t i = 0; i < instance->heap_allocation_count; ++i) {
        const driver_compat_x64_heap_allocation_t *allocation =
            &instance->heap_allocations[i];
        uint64_t aligned_position =
            ((uint64_t)position + alignment - 1U) &
            ~((uint64_t)alignment - 1U);
        if (aligned_position <= allocation->guest_offset &&
            rounded_size <= allocation->guest_offset - aligned_position) {
            position = (uint32_t)aligned_position;
            insertion_index = i;
            break;
        }
        position = allocation->guest_offset + allocation->size;
    }
    position = (uint32_t)(((uint64_t)position + alignment - 1U) &
                          ~((uint64_t)alignment - 1U));
    if (position > heap_end || rounded_size > heap_end - position)
        return 1;

    mutable_instance = (driver_compat_x64_instance_t *)(uintptr_t)instance;
    volatile uint8_t *heap_bytes = guest_memory_bytes(mutable_instance);
    for (uint32_t i = 0; i < (uint32_t)rounded_size; ++i)
        heap_bytes[position + i] = 0;
    for (uint32_t i = mutable_instance->heap_allocation_count;
         i > insertion_index; --i)
        mutable_instance->heap_allocations[i] =
            mutable_instance->heap_allocations[i - 1U];
    mutable_instance->heap_allocations[insertion_index].guest_offset =
        position;
    mutable_instance->heap_allocations[insertion_index].size =
        (uint32_t)rounded_size;
    mutable_instance->heap_allocations[insertion_index].allocation_tag =
        allocation_tag;
    mutable_instance->heap_allocation_count++;
    *guest_address_out = position;
    return 0;
}

int driver_compat_x64_guest_heap_alloc(
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint64_t *guest_address_out) {
    return guest_heap_alloc_for_state(
        instance, size, 0U, guest_address_out, 16U,
        DRIVER_COMPAT_X64_SERVICING_HOSTCALL);
}

int driver_compat_x64_guest_heap_alloc_alias_aligned(
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint64_t alias_base, uint8_t permissions, uint32_t alignment,
    uint64_t *guest_address_out) {
    driver_compat_x64_instance_t *mutable_instance;
    uint64_t backing_address = 0;
    uint64_t alias_address;
    uint32_t allocation_size = 0;
    int result;
    if (!instance || !guest_address_out ||
        !guest_heap_state_valid(
            instance, DRIVER_COMPAT_X64_SERVICING_HOSTCALL) ||
        (alias_base & (DRIVER_COMPAT_X64_MMIO_PAGE_SIZE - 1U)) ||
        alias_base <= UINT32_MAX ||
        !guest_address_canonical_x64(alias_base) ||
        (permissions & ~(DRIVER_COMPAT_X64_MEMORY_READ |
                         DRIVER_COMPAT_X64_MEMORY_WRITE)) ||
        !(permissions & DRIVER_COMPAT_X64_MEMORY_READ) ||
        host_buffer_overlaps_instance(instance, guest_address_out,
                                      sizeof(*guest_address_out)))
        return -1;
    if (size == 0) {
        *guest_address_out = DRIVER_COMPAT_X64_ZERO_SIZE_PTR;
        return 0;
    }
    result = guest_heap_alloc_for_state(
        instance, size, 0U, &backing_address, alignment,
        DRIVER_COMPAT_X64_SERVICING_HOSTCALL);
    if (result != 0) return result;
    if (backing_address > UINT32_MAX ||
        backing_address > UINT64_MAX - alias_base) {
        (void)guest_heap_free_for_state(
            instance, backing_address, 0U, 0,
            DRIVER_COMPAT_X64_SERVICING_HOSTCALL);
        return -1;
    }
    mutable_instance = (driver_compat_x64_instance_t *)(uintptr_t)instance;
    for (uint32_t i = 0; i < mutable_instance->heap_allocation_count; ++i) {
        const driver_compat_x64_heap_allocation_t *allocation =
            &mutable_instance->heap_allocations[i];
        if (allocation->guest_offset == (uint32_t)backing_address) {
            allocation_size = allocation->size;
            break;
        }
    }
    alias_address = alias_base + backing_address;
    if (!allocation_size || guest_heap_alias_install(
            mutable_instance, alias_address, (uint32_t)backing_address,
            allocation_size, permissions) != 0) {
        (void)guest_heap_free_for_state(
            instance, backing_address, 0U, 0,
            DRIVER_COMPAT_X64_SERVICING_HOSTCALL);
        return -1;
    }
    *guest_address_out = alias_address;
    return 0;
}

int driver_compat_x64_guest_heap_alloc_alias(
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint64_t alias_base, uint8_t permissions, uint64_t *guest_address_out) {
    return driver_compat_x64_guest_heap_alloc_alias_aligned(
        instance, size, alias_base, permissions, 16U, guest_address_out);
}

int driver_compat_x64_guest_heap_alloc_alias_at(
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint64_t guest_base, uint8_t permissions, uint32_t alignment,
    uint64_t *guest_address_out) {
    driver_compat_x64_instance_t *mutable_instance;
    uint64_t backing_address = 0;
    int result;
    if (!instance || !guest_address_out || !size || size > UINT32_MAX ||
        !guest_heap_state_valid(
            instance, DRIVER_COMPAT_X64_SERVICING_HOSTCALL) ||
        guest_base <= UINT32_MAX ||
        guest_base < instance->guest_memory_size ||
        guest_base > UINT64_MAX - size ||
        !guest_address_canonical_x64(guest_base) ||
        !guest_address_canonical_x64(guest_base + size - 1U) ||
        (permissions & ~(DRIVER_COMPAT_X64_MEMORY_READ |
                         DRIVER_COMPAT_X64_MEMORY_WRITE)) ||
        !(permissions & DRIVER_COMPAT_X64_MEMORY_READ) ||
        host_buffer_overlaps_instance(instance, guest_address_out,
                                      sizeof(*guest_address_out)))
        return -1;
    result = guest_heap_alloc_for_state(
        instance, size, 0U, &backing_address, alignment,
        DRIVER_COMPAT_X64_SERVICING_HOSTCALL);
    if (result != 0) return result;
    if (backing_address > UINT32_MAX) {
        (void)guest_heap_free_for_state(
            instance, backing_address, 0U, 0,
            DRIVER_COMPAT_X64_SERVICING_HOSTCALL);
        return -1;
    }
    mutable_instance = (driver_compat_x64_instance_t *)(uintptr_t)instance;
    if (guest_heap_alias_install(
            mutable_instance, guest_base, (uint32_t)backing_address,
            (uint32_t)size, permissions) != 0) {
        (void)guest_heap_free_for_state(
            instance, backing_address, 0U, 0,
            DRIVER_COMPAT_X64_SERVICING_HOSTCALL);
        return -1;
    }
    *guest_address_out = guest_base;
    return 0;
}

int driver_compat_x64_guest_heap_alias_size(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address,
    uint64_t *size_out) {
    if (!instance || !size_out ||
        host_buffer_overlaps_instance(instance, size_out, sizeof(*size_out)) ||
        !guest_heap_state_valid(
            instance, DRIVER_COMPAT_X64_SERVICING_HOSTCALL))
        return -1;
    for (uint32_t i = 0; i < instance->alias_region_count; ++i) {
        if (instance->alias_regions[i].guest_base != guest_address) continue;
        *size_out = instance->alias_regions[i].size;
        return 0;
    }
    return -1;
}

int driver_compat_x64_guest_heap_alloc_tagged(
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint32_t allocation_tag, uint64_t *guest_address_out) {
    if (!allocation_tag) return -1;
    return guest_heap_alloc_for_state(
        instance, size, allocation_tag, guest_address_out, 16U,
        DRIVER_COMPAT_X64_SERVICING_HOSTCALL);
}

int driver_compat_x64_guest_heap_alloc_staged(
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint64_t *guest_address_out) {
    return guest_heap_alloc_for_state(
        instance, size, 0U, guest_address_out, 16U,
        DRIVER_COMPAT_X64_READY);
}

int driver_compat_x64_guest_heap_alloc_quiescent(
    const driver_compat_x64_instance_t *instance, uint64_t size,
    uint64_t *guest_address_out) {
    return guest_heap_alloc_for_state(
        instance, size, 0U, guest_address_out, 16U,
        DRIVER_COMPAT_X64_HALTED);
}

static int guest_heap_free_for_state(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address,
    uint32_t allocation_tag, int require_tag, uint8_t required_state) {
    driver_compat_x64_instance_t *mutable_instance;
    uint64_t backing_address = guest_address;
    uint32_t alias_index = UINT32_MAX;
    if (!guest_heap_state_valid(instance, required_state)) return -1;
    if (guest_address == 0 && !require_tag)
        return 0;
    if (guest_address == DRIVER_COMPAT_X64_ZERO_SIZE_PTR)
        return require_tag ? -1 : 0;
    mutable_instance = (driver_compat_x64_instance_t *)(uintptr_t)instance;
    if (guest_address > UINT32_MAX) {
        if (mutable_instance->alias_region_count >
            DRIVER_COMPAT_X64_ALIAS_REGION_MAX)
            return -1;
        for (uint32_t i = 0; i < mutable_instance->alias_region_count; ++i) {
            if (mutable_instance->alias_regions[i].guest_base !=
                guest_address)
                continue;
            alias_index = i;
            backing_address =
                mutable_instance->alias_regions[i].backing_offset;
            break;
        }
        if (alias_index == UINT32_MAX) return -1;
    } else {
        for (uint32_t i = 0; i < mutable_instance->alias_region_count; ++i)
            if (mutable_instance->alias_regions[i].backing_offset ==
                (uint32_t)guest_address)
                return -1;
    }
    if (backing_address > UINT32_MAX) return -1;
    for (uint32_t i = 0; i < mutable_instance->heap_allocation_count; ++i) {
        driver_compat_x64_heap_allocation_t *allocation =
            &mutable_instance->heap_allocations[i];
        if (allocation->guest_offset != (uint32_t)backing_address) continue;
        if (require_tag && allocation->allocation_tag != allocation_tag)
            return -1;
        if (alias_index != UINT32_MAX &&
            guest_heap_alias_remove(mutable_instance, alias_index) != 0)
            return -1;
        volatile uint8_t *heap_bytes = guest_memory_bytes(mutable_instance);
        for (uint32_t j = 0; j < allocation->size; ++j)
            heap_bytes[allocation->guest_offset + j] = 0;
        for (uint32_t j = i + 1U;
             j < mutable_instance->heap_allocation_count; ++j)
            mutable_instance->heap_allocations[j - 1U] =
                mutable_instance->heap_allocations[j];
        mutable_instance->heap_allocation_count--;
        mutable_instance->heap_allocations[
            mutable_instance->heap_allocation_count].guest_offset = 0;
        mutable_instance->heap_allocations[
            mutable_instance->heap_allocation_count].size = 0;
        mutable_instance->heap_allocations[
            mutable_instance->heap_allocation_count].allocation_tag = 0;
        return 0;
    }
    return -1;
}

int driver_compat_x64_guest_heap_free(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address) {
    return guest_heap_free_for_state(
        instance, guest_address, 0U, 0,
        DRIVER_COMPAT_X64_SERVICING_HOSTCALL);
}

int driver_compat_x64_guest_heap_free_alias(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address) {
    if (!guest_address || guest_address == DRIVER_COMPAT_X64_ZERO_SIZE_PTR)
        return guest_heap_free_for_state(
            instance, guest_address, 0U, 0,
            DRIVER_COMPAT_X64_SERVICING_HOSTCALL);
    if (guest_address <= UINT32_MAX) return -1;
    return guest_heap_free_for_state(
        instance, guest_address, 0U, 0,
        DRIVER_COMPAT_X64_SERVICING_HOSTCALL);
}

int driver_compat_x64_guest_heap_free_alias_quiescent(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address) {
    if (!guest_address || guest_address == DRIVER_COMPAT_X64_ZERO_SIZE_PTR)
        return guest_heap_free_for_state(
            instance, guest_address, 0U, 0, DRIVER_COMPAT_X64_HALTED);
    if (guest_address <= UINT32_MAX) return -1;
    return guest_heap_free_for_state(
        instance, guest_address, 0U, 0, DRIVER_COMPAT_X64_HALTED);
}

int driver_compat_x64_guest_heap_free_tagged(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address,
    uint32_t allocation_tag) {
    if (!allocation_tag) return -1;
    return guest_heap_free_for_state(
        instance, guest_address, allocation_tag, 1,
        DRIVER_COMPAT_X64_SERVICING_HOSTCALL);
}

int driver_compat_x64_guest_heap_free_staged(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address) {
    return guest_heap_free_for_state(
        instance, guest_address, 0U, 0, DRIVER_COMPAT_X64_READY);
}

int driver_compat_x64_guest_heap_free_quiescent(
    const driver_compat_x64_instance_t *instance, uint64_t guest_address) {
    return guest_heap_free_for_state(
        instance, guest_address, 0U, 0, DRIVER_COMPAT_X64_HALTED);
}

static int guest_stack_push(driver_compat_x64_instance_t *instance,
                            uint64_t value) {
    uint64_t stack_pointer = instance->gpr[4];
    uint32_t stack_base = guest_stack_base(instance);
    if (stack_pointer > instance->guest_memory_size ||
        stack_pointer < (uint64_t)stack_base + sizeof(uint64_t) ||
        guest_memory_write(instance, stack_pointer - sizeof(uint64_t), 64,
                           value) != 0)
        return -1;
    instance->gpr[4] = stack_pointer - sizeof(uint64_t);
    return 0;
}

static int guest_stack_pop(driver_compat_x64_instance_t *instance,
                           uint64_t *value_out) {
    uint64_t stack_pointer = instance->gpr[4];
    uint32_t stack_base = guest_stack_base(instance);
    uint64_t value;
    if (!value_out || stack_pointer < stack_base ||
        stack_pointer > instance->guest_memory_size - sizeof(uint64_t) ||
        guest_memory_read(instance, stack_pointer, 64, &value) != 0)
        return -1;
    instance->gpr[4] = stack_pointer + sizeof(uint64_t);
    *value_out = value;
    return 0;
}

static int guest_indirect_target(driver_compat_x64_instance_t *instance,
                                 const dbt_op_t *op, uint32_t *target_out) {
    uint64_t target;
    if (op->opcode == DBT_OP_CALL_REG || op->opcode == DBT_OP_JMP_REG) {
        target = instance->gpr[op->dst];
    } else {
        uint64_t address;
        if (effective_guest_address(instance, op, &address) != 0 ||
            guest_memory_read(instance, address, 64, &target) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            return -1;
        }
    }
    if (target >= instance->code_size ||
        !boundary_get(instance, (uint32_t)target)) {
        instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_BRANCH;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        return -1;
    }
    *target_out = (uint32_t)target;
    return 0;
}

static int translate_block(const driver_compat_x64_instance_t *instance,
                           dbt_block_t *block) {
    if (!instance || !block || instance->rip >= instance->code_size ||
        !boundary_get(instance, instance->rip)) return -1;
    block->count = 0;
    uint32_t offset = instance->rip;
    while (offset < instance->code_size &&
           block->count < DRIVER_COMPAT_X64_BLOCK_OP_MAX) {
        dbt_op_t *op = &block->ops[block->count];
        if (!boundary_get(instance, offset) ||
            decode_one(instance, guest_memory_bytes(instance),
                       instance->code_size, offset, op) != 0)
            return -1;
        block->count++;
        offset = op->next_offset;
        if (is_branch(op->opcode) || op->opcode == DBT_OP_RET ||
            op->opcode == DBT_OP_HOSTCALL ||
            op->opcode == DBT_OP_REP_MOVS ||
            op->opcode == DBT_OP_REP_STOS)
            break;
    }
    block->next_offset = offset;
    return block->count ? 0 : -1;
}

static int read_alu_operands(const driver_compat_x64_instance_t *instance,
                             const dbt_op_t *op, int immediate_rhs,
                             uint64_t *lhs_out, uint64_t *rhs_out) {
    uint64_t lhs;
    uint64_t rhs;
    if (!instance || !op || !lhs_out || !rhs_out) return -1;
    if (op->has_memory) {
        uint64_t address;
        uint64_t memory_value;
        if (effective_guest_address(instance, op, &address) != 0 ||
            guest_memory_read(instance, address, op->width,
                              &memory_value) != 0)
            return -1;
        if (op->memory_is_lhs) {
            lhs = memory_value;
            rhs = immediate_rhs ? op->immediate :
                read_operand_register(instance, op->src, op->width,
                                      op->src_high_byte);
        } else {
            if (immediate_rhs) return -1;
            lhs = read_operand_register(instance, op->dst, op->width,
                                        op->dst_high_byte);
            rhs = memory_value;
        }
    } else {
        lhs = read_operand_register(instance, op->dst, op->width,
                                    op->dst_high_byte);
        rhs = immediate_rhs ? op->immediate :
            read_operand_register(instance, op->src, op->width,
                                  op->src_high_byte);
    }
    *lhs_out = lhs;
    *rhs_out = rhs;
    return 0;
}

static int write_alu_lhs(driver_compat_x64_instance_t *instance,
                         const dbt_op_t *op, uint64_t value) {
    if (!instance || !op) return -1;
    if (op->has_memory && op->memory_is_lhs) {
        uint64_t address;
        if (effective_guest_address(instance, op, &address) != 0 ||
            guest_memory_write(instance, address, op->width, value) != 0)
            return -1;
    } else {
        write_operand_register(instance, op->dst, op->width,
                               op->dst_high_byte, value);
    }
    return 0;
}

/* Guest port I/O is only allowed to reach the host hardware from the x86-64
 * Ring 3 runner. The active thread's TSS I/O bitmap is the hardware-enforced
 * capability boundary; an unauthorized access raises #GP and is contained by
 * the user-fault path. Never let a caller running in host Ring 0 use this
 * compatibility helper. */
#if defined(__x86_64__)
static int host_is_ring3(void) {
    uint16_t cs;
    uint64_t rflags;
    __asm__ volatile("mov %%cs, %0" : "=r"(cs));
    __asm__ volatile("pushfq; popq %0" : "=r"(rflags));
    return (cs & 3U) == 3U && (rflags & (3ULL << 12)) == 0;
}
#endif

static int host_port_read(uint16_t port, uint8_t width,
                          uint64_t *value_out) {
#if defined(__x86_64__)
    if (!value_out || !host_is_ring3()) return -1;
    switch (width) {
    case 8: {
        uint8_t value;
        __asm__ volatile("inb %%dx, %%al" : "=a"(value) : "d"(port)
                         : "memory");
        *value_out = value;
        return 0;
    }
    case 16: {
        uint16_t value;
        __asm__ volatile("inw %%dx, %%ax" : "=a"(value) : "d"(port)
                         : "memory");
        *value_out = value;
        return 0;
    }
    case 32: {
        uint32_t value;
        __asm__ volatile("inl %%dx, %%eax" : "=a"(value) : "d"(port)
                         : "memory");
        *value_out = value;
        return 0;
    }
    default:
        return -1;
    }
#else
    (void)port;
    (void)width;
    (void)value_out;
    return -1;
#endif
}

static int host_port_write(uint16_t port, uint8_t width, uint64_t value) {
#if defined(__x86_64__)
    if (!host_is_ring3()) return -1;
    switch (width) {
    case 8:
        __asm__ volatile("outb %%al, %%dx" : : "a"((uint8_t)value),
                         "d"(port) : "memory");
        return 0;
    case 16:
        __asm__ volatile("outw %%ax, %%dx" : : "a"((uint16_t)value),
                         "d"(port) : "memory");
        return 0;
    case 32:
        __asm__ volatile("outl %%eax, %%dx" : : "a"((uint32_t)value),
                         "d"(port) : "memory");
        return 0;
    default:
        return -1;
    }
#else
    (void)port;
    (void)width;
    (void)value;
    return -1;
#endif
}

static int mmio_opcode_allowed(uint8_t opcode) {
    switch ((dbt_opcode_t)opcode) {
    case DBT_OP_LOAD:
    case DBT_OP_STORE:
    case DBT_OP_STORE_IMM:
    case DBT_OP_MOVSXD:
    case DBT_OP_MOVZX:
    case DBT_OP_MOVSX:
    case DBT_OP_CMP:
    case DBT_OP_TEST:
    case DBT_OP_SETCC:
    case DBT_OP_CMOVCC:
    case DBT_OP_POPCNT:
        return 1;
    default:
        return 0;
    }
}

static void execute_op(driver_compat_x64_instance_t *instance,
                       const dbt_op_t *op) {
    if (op->has_memory) {
        uint64_t address;
        uint32_t length = op->width / 8U;
        if (effective_guest_address(instance, op, &address) == 0 &&
            length && length <= 8U &&
            guest_range_overlaps_mmio(instance, address, length) &&
            op->opcode != DBT_OP_NOP &&
            !mmio_opcode_allowed(op->opcode)) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            return;
        }
    }
    uint64_t lhs = read_register(instance, op->dst, op->width);
    uint64_t rhs = read_register(instance, op->src, op->width);
    uint64_t result;
    switch ((dbt_opcode_t)op->opcode) {
    case DBT_OP_NOP:
        instance->rip = op->next_offset;
        break;
    case DBT_OP_IN_PORT: {
        uint16_t port = op->immediate_source
            ? (uint16_t)(uint8_t)op->immediate
            : (uint16_t)instance->gpr[DRIVER_COMPAT_X64_RDX];
        uint64_t value;
        if (host_port_read(port, op->width, &value) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        write_operand_register(instance, DRIVER_COMPAT_X64_RAX, op->width,
                               0, value);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_OUT_PORT: {
        uint16_t port = op->immediate_source
            ? (uint16_t)(uint8_t)op->immediate
            : (uint16_t)instance->gpr[DRIVER_COMPAT_X64_RDX];
        uint64_t value = read_operand_register(
            instance, DRIVER_COMPAT_X64_RAX, op->width, 0);
        if (host_port_write(port, op->width, value) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_MOV_IMM:
        write_operand_register(instance, op->dst, op->width,
                               op->dst_high_byte, op->immediate);
        instance->rip = op->next_offset;
        break;
    case DBT_OP_MOV_REG:
        write_operand_register(
            instance, op->dst, op->width, op->dst_high_byte,
            read_operand_register(instance, op->src, op->width,
                                  op->src_high_byte));
        instance->rip = op->next_offset;
        break;
    case DBT_OP_MOVSXD: {
        uint64_t source;
        if (op->has_memory) {
            uint64_t address;
            if (effective_guest_address(instance, op, &address) != 0 ||
                guest_memory_read(instance, address, 32, &source) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else {
            source = read_register(instance, op->src, 32);
        }
        if (op->width == 64 && (source & 0x80000000ULL))
            source |= 0xFFFFFFFF00000000ULL;
        write_register(instance, op->dst, op->width, source);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_CWDE: {
        uint8_t source_width = op->width >> 1U;
        uint64_t source_mask = x64_mask_for_width(source_width);
        uint64_t source = read_register(
            instance, DRIVER_COMPAT_X64_RAX, source_width) & source_mask;
        if (source & (1ULL << (source_width - 1U)))
            source |= ~source_mask;
        write_register(instance, DRIVER_COMPAT_X64_RAX, op->width, source);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_CWD: {
        uint64_t source = read_register(
            instance, DRIVER_COMPAT_X64_RAX, op->width);
        uint64_t source_sign = 1ULL << (op->width - 1U);
        uint64_t high = (source & source_sign)
            ? x64_mask_for_width(op->width) : 0U;
        /* CWD/CDQ/CQO only update the high half; the accumulator is read-only. */
        write_register(instance, DRIVER_COMPAT_X64_RDX, op->width, high);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_MOVZX:
    case DBT_OP_MOVSX: {
        uint64_t source;
        uint64_t source_mask = (1ULL << op->source_width) - 1U;
        if (op->has_memory) {
            uint64_t address;
            if (effective_guest_address(instance, op, &address) != 0 ||
                guest_memory_read(instance, address, op->source_width,
                                  &source) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else if (op->source_high_byte) {
            source = (instance->gpr[op->src] >> 8) & source_mask;
        } else {
            source = read_register(instance, op->src, op->source_width);
        }
        source &= source_mask;
        if (op->opcode == DBT_OP_MOVSX &&
            (source & (1ULL << (op->source_width - 1U))))
            source |= ~source_mask;
        write_register(instance, op->dst, op->width, source);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_XMM_MOVE: {
        dbt_xmm_value_t value;
        if (read_xmm_operand(instance, op, op->src, &value) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        instance->xmm[op->dst][0] = value.lane[0];
        instance->xmm[op->dst][1] = value.lane[1];
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_MOVSD_LOAD_MEM: {
        uint64_t address;
        uint64_t value;
        if (!op->has_memory ||
            effective_guest_address(instance, op, &address) != 0 ||
            guest_memory_read(instance, address, 64U, &value) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        instance->xmm[op->dst][0] = value;
        instance->xmm[op->dst][1] = 0;
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_XMM_MOVE_LOW64:
        instance->xmm[op->dst][0] = instance->xmm[op->src][0];
        /* Register-source MOVSD preserves the destination's high qword. */
        instance->rip = op->next_offset;
        break;
    case DBT_OP_XMM_STORE_LOW64: {
        uint64_t address;
        if (!op->has_memory ||
            effective_guest_address(instance, op, &address) != 0 ||
            guest_memory_write(instance, address, 64U,
                               instance->xmm[op->src][0]) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_XMM_STORE: {
        dbt_xmm_value_t value = {
            { instance->xmm[op->src][0], instance->xmm[op->src][1] }
        };
        if (write_xmm_memory(instance, op, &value) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_MOVD_TO_XMM: {
        uint64_t value;
        if (op->has_memory) {
            uint64_t address;
            if (effective_guest_address(instance, op, &address) != 0 ||
                guest_memory_read(instance, address, 32, &value) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else {
            value = read_register(instance, op->src, 32);
        }
        instance->xmm[op->dst][0] = (uint32_t)value;
        instance->xmm[op->dst][1] = 0;
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_MOVQ_TO_XMM: {
        uint64_t value;
        if (op->has_memory) {
            uint64_t address;
            if (effective_guest_address(instance, op, &address) != 0 ||
                guest_memory_read(instance, address, 64, &value) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else {
            value = op->source_is_xmm
                ? instance->xmm[op->src][0]
                : read_register(instance, op->src, 64);
        }
        instance->xmm[op->dst][0] = value;
        instance->xmm[op->dst][1] = 0;
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_MOVD_FROM_XMM: {
        uint64_t value = op->width == 64
            ? instance->xmm[op->src][0]
            : (uint32_t)instance->xmm[op->src][0];
        if (op->has_memory) {
            uint64_t address;
            if (effective_guest_address(instance, op, &address) != 0 ||
                guest_memory_write(instance, address, op->width, value) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else {
            write_register(instance, op->dst, op->width, value);
        }
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_MOVQ_FROM_XMM: {
        uint64_t value = instance->xmm[op->src][0];
        if (op->has_memory) {
            uint64_t address;
            if (effective_guest_address(instance, op, &address) != 0 ||
                guest_memory_write(instance, address, 64, value) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else {
            instance->xmm[op->dst][0] = value;
            instance->xmm[op->dst][1] = 0;
        }
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_XMM_ALU: {
        dbt_xmm_value_t destination = {
            { instance->xmm[op->dst][0], instance->xmm[op->dst][1] }
        };
        dbt_xmm_value_t source = {{0, 0}};
        uint32_t destination_dwords[4];
        uint32_t source_dwords[4];
        uint32_t result_dwords[4];
        uint32_t count = (uint32_t)op->immediate & 0xFFU;
        if (op->vector_operation != DBT_XMM_PSRLDQ &&
            !(op->vector_operation == DBT_XMM_PSRLD &&
              op->immediate_source) &&
            read_xmm_operand(instance, op, op->src, &source) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        destination_dwords[0] = (uint32_t)destination.lane[0];
        destination_dwords[1] = (uint32_t)(destination.lane[0] >> 32);
        destination_dwords[2] = (uint32_t)destination.lane[1];
        destination_dwords[3] = (uint32_t)(destination.lane[1] >> 32);
        source_dwords[0] = (uint32_t)source.lane[0];
        source_dwords[1] = (uint32_t)(source.lane[0] >> 32);
        source_dwords[2] = (uint32_t)source.lane[1];
        source_dwords[3] = (uint32_t)(source.lane[1] >> 32);
        for (uint32_t i = 0; i < 4U; ++i)
            result_dwords[i] = destination_dwords[i];

        switch (op->vector_operation) {
        case DBT_XMM_PADD_D:
            for (uint32_t i = 0; i < 4U; ++i)
                result_dwords[i] += source_dwords[i];
            destination.lane[0] = (uint64_t)result_dwords[0] |
                ((uint64_t)result_dwords[1] << 32);
            destination.lane[1] = (uint64_t)result_dwords[2] |
                ((uint64_t)result_dwords[3] << 32);
            break;
        case DBT_XMM_PADD_Q:
            destination.lane[0] += source.lane[0];
            destination.lane[1] += source.lane[1];
            break;
        case DBT_XMM_UNPACK_LOW_D:
            destination.lane[0] = (uint64_t)destination_dwords[0] |
                ((uint64_t)source_dwords[0] << 32);
            destination.lane[1] = (uint64_t)destination_dwords[1] |
                ((uint64_t)source_dwords[1] << 32);
            break;
        case DBT_XMM_UNPACK_HIGH_D:
            destination.lane[0] = (uint64_t)destination_dwords[2] |
                ((uint64_t)source_dwords[2] << 32);
            destination.lane[1] = (uint64_t)destination_dwords[3] |
                ((uint64_t)source_dwords[3] << 32);
            break;
        case DBT_XMM_UNPACK_LOW_Q:
            destination.lane[1] = source.lane[0];
            break;
        case DBT_XMM_PCMPEQ_D:
            for (uint32_t i = 0; i < 4U; ++i)
                result_dwords[i] = destination_dwords[i] == source_dwords[i]
                    ? UINT32_MAX : 0;
            destination.lane[0] = (uint64_t)result_dwords[0] |
                ((uint64_t)result_dwords[1] << 32);
            destination.lane[1] = (uint64_t)result_dwords[2] |
                ((uint64_t)result_dwords[3] << 32);
            break;
        case DBT_XMM_PSRLD:
            if (!op->immediate_source)
                count = source.lane[0] >= 32U
                    ? 32U : (uint32_t)source.lane[0];
            for (uint32_t i = 0; i < 4U; ++i)
                result_dwords[i] = count >= 32U ? 0 :
                    (destination_dwords[i] >> count);
            destination.lane[0] = (uint64_t)result_dwords[0] |
                ((uint64_t)result_dwords[1] << 32);
            destination.lane[1] = (uint64_t)result_dwords[2] |
                ((uint64_t)result_dwords[3] << 32);
            break;
        case DBT_XMM_PSRLDQ:
            if (count >= 16U) {
                destination.lane[0] = 0;
                destination.lane[1] = 0;
            } else if (count != 0) {
                uint32_t shift = count * 8U;
                if (shift < 64U) {
                    destination.lane[0] =
                        (destination.lane[0] >> shift) |
                        (destination.lane[1] << (64U - shift));
                    destination.lane[1] >>= shift;
                } else {
                    destination.lane[0] =
                        destination.lane[1] >> (shift - 64U);
                    destination.lane[1] = 0;
                }
            }
            break;
        case DBT_XMM_PSHUFD:
            for (uint32_t i = 0; i < 4U; ++i) {
                uint32_t source_index =
                    (uint32_t)((op->immediate >> (i * 2U)) & 3U);
                result_dwords[i] = source_dwords[source_index];
            }
            destination.lane[0] = (uint64_t)result_dwords[0] |
                ((uint64_t)result_dwords[1] << 32);
            destination.lane[1] = (uint64_t)result_dwords[2] |
                ((uint64_t)result_dwords[3] << 32);
            break;
        case DBT_XMM_PXOR:
            destination.lane[0] ^= source.lane[0];
            destination.lane[1] ^= source.lane[1];
            break;
        case DBT_XMM_POR:
            destination.lane[0] |= source.lane[0];
            destination.lane[1] |= source.lane[1];
            break;
        case DBT_XMM_MOVLHPS:
            destination.lane[1] = source.lane[0];
            break;
        default:
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        if (instance->state == DRIVER_COMPAT_X64_FAULTED) break;
        instance->xmm[op->dst][0] = destination.lane[0];
        instance->xmm[op->dst][1] = destination.lane[1];
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_MUL: {
        uint64_t source;
        uint64_t accumulator;
        uint64_t low;
        uint64_t high;
        if (op->has_memory) {
            uint64_t address;
            if (effective_guest_address(instance, op, &address) != 0 ||
                guest_memory_read(instance, address, op->width, &source) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else {
            source = read_operand_register(instance, op->src, op->width,
                                           op->dst_high_byte);
        }
        accumulator = read_register(instance, DRIVER_COMPAT_X64_RAX,
                                    op->width);
        if (op->width == 8U || op->width == 16U || op->width == 32U) {
            uint64_t product = accumulator * source;
            low = product & x64_mask_for_width(op->width);
            high = product >> op->width;
        } else if (op->width == 64U) {
            multiply_u64_full(accumulator, source, &high, &low);
        } else {
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        if (op->width == 8U) {
            /* Byte MUL writes the complete double-width product to AX. */
            write_register(instance, DRIVER_COMPAT_X64_RAX, 16U,
                           low | (high << 8U));
        } else {
            write_register(instance, DRIVER_COMPAT_X64_RAX, op->width, low);
            write_register(instance, DRIVER_COMPAT_X64_RDX, op->width, high);
        }
        /* CF and OF report whether the high half is nonzero. SF/ZF/AF/PF are
         * architecturally undefined for MUL, so the guest model preserves
         * their prior values instead of inventing host-dependent results. */
        instance->rflags &= ~(X64_RFLAGS_CF | X64_RFLAGS_OF);
        if (high != 0)
            instance->rflags |= X64_RFLAGS_CF | X64_RFLAGS_OF;
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_DIV: {
        uint64_t divisor;
        uint64_t quotient;
        uint64_t remainder;
        if (op->has_memory) {
            uint64_t address;
            if (effective_guest_address(instance, op, &address) != 0 ||
                guest_memory_read(instance, address, op->width, &divisor) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else {
            divisor = read_register(instance, op->src, op->width);
        }
        if (divisor == 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_DIVIDE_ERROR;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        if (op->width == 16) {
            uint32_t dividend =
                ((uint32_t)(uint16_t)instance->gpr[DRIVER_COMPAT_X64_RDX]
                 << 16) |
                (uint16_t)instance->gpr[DRIVER_COMPAT_X64_RAX];
            quotient = dividend / (uint16_t)divisor;
            remainder = dividend % (uint16_t)divisor;
            if (quotient > UINT16_MAX) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_DIVIDE_ERROR;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
            write_register(instance, DRIVER_COMPAT_X64_RAX, 16, quotient);
            write_register(instance, DRIVER_COMPAT_X64_RDX, 16, remainder);
        } else if (op->width == 32) {
            uint64_t dividend =
                ((uint64_t)(uint32_t)instance->gpr[DRIVER_COMPAT_X64_RDX]
                 << 32) |
                (uint32_t)instance->gpr[DRIVER_COMPAT_X64_RAX];
            quotient = dividend / (uint32_t)divisor;
            remainder = dividend % (uint32_t)divisor;
            if (quotient > UINT32_MAX) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_DIVIDE_ERROR;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
            write_register(instance, DRIVER_COMPAT_X64_RAX, 32, quotient);
            write_register(instance, DRIVER_COMPAT_X64_RDX, 32, remainder);
        } else if (op->width == 64) {
            if (divide_u128_by_u64(
                    instance->gpr[DRIVER_COMPAT_X64_RDX],
                    instance->gpr[DRIVER_COMPAT_X64_RAX], divisor,
                    &quotient, &remainder) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_DIVIDE_ERROR;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
            write_register(instance, DRIVER_COMPAT_X64_RAX, 64, quotient);
            write_register(instance, DRIVER_COMPAT_X64_RDX, 64, remainder);
        } else {
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_IDIV: {
        uint64_t divisor;
        uint64_t dividend_high;
        uint64_t quotient;
        uint64_t remainder;
        if (op->has_memory) {
            uint64_t address;
            if (effective_guest_address(instance, op, &address) != 0 ||
                guest_memory_read(instance, address, op->width, &divisor) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else {
            divisor = read_operand_register(instance, op->src, op->width,
                                            op->dst_high_byte);
        }
        dividend_high = op->width == 8U
            ? (read_register(instance, DRIVER_COMPAT_X64_RAX, 16U) >> 8U)
            : instance->gpr[DRIVER_COMPAT_X64_RDX];
        if (divide_signed_guest(
                op->width, dividend_high,
                instance->gpr[DRIVER_COMPAT_X64_RAX], divisor,
                &quotient, &remainder) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_DIVIDE_ERROR;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        if (op->width == 8U) {
            write_register(instance, DRIVER_COMPAT_X64_RAX, 16U,
                           (quotient & 0xFFU) | ((remainder & 0xFFU) << 8U));
        } else {
            write_register(instance, DRIVER_COMPAT_X64_RAX,
                           op->width, quotient);
            write_register(instance, DRIVER_COMPAT_X64_RDX,
                           op->width, remainder);
        }
        /* IDIV leaves arithmetic flags undefined; retain the guest's prior
         * values instead of leaking host flag state into the emulation. */
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_PAUSE:
        guest_pause();
        instance->rip = op->next_offset;
        break;
    case DBT_OP_LFENCE:
        guest_load_fence();
        instance->rip = op->next_offset;
        break;
    case DBT_OP_SFENCE:
        guest_store_fence();
        instance->rip = op->next_offset;
        break;
    case DBT_OP_MFENCE:
        guest_full_fence();
        instance->rip = op->next_offset;
        break;
    case DBT_OP_CPUID: {
        uint32_t leaf = (uint32_t)read_register(
            instance, DRIVER_COMPAT_X64_RAX, 32U);
        uint32_t eax = 0;
        uint32_t ebx = 0;
        uint32_t ecx = 0;
        uint32_t edx = 0;
        if (leaf == 0U) {
            /* Expose only the synthetic basic leaf implemented below. */
            eax = 1U;
            ebx = 0x4244534FU; /* "OSDB" */
            edx = 0x4F432054U; /* "T CO" */
            ecx = 0x5441504DU; /* "MPAT" */
        } else if (leaf == 1U) {
            /* Family 6, synthetic model 0. CX16 is exposed only when the
             * guest backing is private storage embedded in this instance. */
            eax = 0x00000600U;
            ecx = (1U << 23);
            if (guest_cx16_private_storage(instance)) ecx |= (1U << 13);
            edx = (1U << 4) | (1U << 5);
        }
        write_register(instance, DRIVER_COMPAT_X64_RAX, 32U, eax);
        write_register(instance, DRIVER_COMPAT_X64_RBX, 32U, ebx);
        write_register(instance, DRIVER_COMPAT_X64_RCX, 32U, ecx);
        write_register(instance, DRIVER_COMPAT_X64_RDX, 32U, edx);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_RDTSC: {
        uint64_t value = instance->virtual_tsc;
        write_register(instance, DRIVER_COMPAT_X64_RAX, 32U,
                       (uint32_t)value);
        write_register(instance, DRIVER_COMPAT_X64_RDX, 32U,
                       (uint32_t)(value >> 32));
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_RDMSR: {
        uint32_t index = (uint32_t)read_register(
            instance, DRIVER_COMPAT_X64_RCX, 32U);
        uint64_t value;
        switch (index) {
        case X64_MSR_TSC: value = instance->virtual_tsc; break;
        case X64_MSR_FS_BASE: value = instance->fs_base; break;
        case X64_MSR_GS_BASE: value = instance->gs_base; break;
        case X64_MSR_KERNEL_GS_BASE:
            value = instance->kernel_gs_base;
            break;
        default:
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        if (instance->state == DRIVER_COMPAT_X64_FAULTED) break;
        write_register(instance, DRIVER_COMPAT_X64_RAX, 32U,
                       (uint32_t)value);
        write_register(instance, DRIVER_COMPAT_X64_RDX, 32U,
                       (uint32_t)(value >> 32));
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_WRMSR: {
        uint32_t index = (uint32_t)read_register(
            instance, DRIVER_COMPAT_X64_RCX, 32U);
        uint64_t value =
            ((uint64_t)(uint32_t)instance->gpr[DRIVER_COMPAT_X64_RDX] << 32) |
            (uint32_t)instance->gpr[DRIVER_COMPAT_X64_RAX];
        switch (index) {
        case X64_MSR_TSC:
            instance->virtual_tsc = value;
            break;
        case X64_MSR_FS_BASE:
            if (!guest_segment_base_valid(instance, value)) goto bad_msr_base;
            instance->fs_base = value;
            break;
        case X64_MSR_GS_BASE:
            if (!guest_segment_base_valid(instance, value)) goto bad_msr_base;
            instance->gs_base = value;
            break;
        case X64_MSR_KERNEL_GS_BASE:
            if (!guest_segment_base_valid(instance, value)) goto bad_msr_base;
            instance->kernel_gs_base = value;
            break;
        default:
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        if (instance->state == DRIVER_COMPAT_X64_FAULTED) break;
        instance->rip = op->next_offset;
        break;
bad_msr_base:
        instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        break;
    }
    case DBT_OP_SWAPGS: {
        uint64_t old_gs_base = instance->gs_base;
        instance->gs_base = instance->kernel_gs_base;
        instance->kernel_gs_base = old_gs_base;
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_XGETBV: {
        /* CPUID advertises no OSXSAVE bit, and this guest has no virtual
         * CR4.OSXSAVE state. Decode XGETBV so feature-dispatch functions can
         * be validated, but fail closed if guest control flow reaches it. */
        instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        break;
    }
    case DBT_OP_REP_MOVS: {
        uint64_t count = instance->gpr[DRIVER_COMPAT_X64_RCX];
        uint64_t source = instance->gpr[DRIVER_COMPAT_X64_RSI];
        uint64_t destination = instance->gpr[DRIVER_COMPAT_X64_RDI];
        uint32_t element_bytes = op->width / 8U;
        uint64_t byte_count;
        if (instance->rflags & X64_RFLAGS_DF) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        if (!count) {
            instance->rip = op->next_offset;
            break;
        }
        if ((op->width != 8U && op->width != 16U &&
             op->width != 32U && op->width != 64U) ||
            count > UINT64_MAX / element_bytes) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        byte_count = count * element_bytes;
        if (byte_count > DRIVER_COMPAT_X64_STRING_WORK_MAX ||
            byte_count > instance->fuel_remaining ||
            byte_count > UINT32_MAX) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_FUEL_EXHAUSTED;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        if (source > UINT64_MAX - byte_count ||
            destination > UINT64_MAX - byte_count ||
            !guest_span_accessible(instance, source,
                                   (uint32_t)byte_count, 0) ||
            !guest_span_accessible(instance, destination,
                                   (uint32_t)byte_count, 1) ||
            (element_bytes > 1U &&
             ((guest_range_overlaps_mmio(instance, source,
                                         (uint32_t)byte_count) &&
               (source & (element_bytes - 1U))) ||
              (guest_range_overlaps_mmio(instance, destination,
                                         (uint32_t)byte_count) &&
               (destination & (element_bytes - 1U)))))) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        /* REP MOVS is copied element by element, preserving forward overlap
         * semantics. Validate both complete spans before the first write. */
        instance->fuel_remaining -= byte_count;
        for (uint64_t offset = 0; offset < byte_count;
             offset += element_bytes) {
            uint64_t value;
            if (guest_memory_read(instance, source + offset, op->width,
                                  &value) != 0 ||
                guest_memory_write(instance, destination + offset,
                                   op->width, value) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        }
        if (instance->state == DRIVER_COMPAT_X64_FAULTED) break;
        instance->gpr[DRIVER_COMPAT_X64_RSI] = source + byte_count;
        instance->gpr[DRIVER_COMPAT_X64_RDI] = destination + byte_count;
        instance->gpr[DRIVER_COMPAT_X64_RCX] = 0U;
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_REP_STOS: {
        uint64_t count = instance->gpr[DRIVER_COMPAT_X64_RCX];
        uint64_t address = instance->gpr[DRIVER_COMPAT_X64_RDI];
        uint32_t element_bytes = op->width / 8U;
        uint64_t byte_count;
        uint64_t value = read_register(
            instance, DRIVER_COMPAT_X64_RAX, op->width);
        const driver_compat_x64_mmio_region_t *mmio;
        const driver_compat_x64_dma_region_t *dma;
        const driver_compat_x64_alias_region_t *alias;
        if (instance->rflags & X64_RFLAGS_DF) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        if (!count) {
            instance->rip = op->next_offset;
            break;
        }
        if ((op->width != 8U && op->width != 16U &&
             op->width != 32U && op->width != 64U) ||
            count > UINT64_MAX / element_bytes) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        byte_count = count * element_bytes;
        if (byte_count > DRIVER_COMPAT_X64_STRING_WORK_MAX ||
            byte_count > instance->fuel_remaining ||
            byte_count > UINT32_MAX) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_FUEL_EXHAUSTED;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        if (address > UINT64_MAX - byte_count) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        mmio = mmio_region_for_access(
            instance, address, (uint32_t)byte_count, 1);
        dma = dma_region_for_access(
            instance, address, (uint32_t)byte_count, 1);
        alias = alias_region_for_access(
            instance, address, (uint32_t)byte_count, 1);
        if (!mmio && !dma && !alias &&
            (guest_range_overlaps_mmio(instance, address,
                                       (uint32_t)byte_count) ||
             guest_range_overlaps_dma(instance, address,
                                      (uint32_t)byte_count) ||
             guest_range_overlaps_alias(instance, address,
                                        (uint32_t)byte_count) ||
             !guest_memory_range_ok(instance, address,
                                    (uint32_t)byte_count, 1))) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        if (mmio && (address & (element_bytes - 1U))) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        /* Charge one extra unit for each byte so REP cannot bypass fuel. The
         * range is validated in full before the first externally visible byte. */
        instance->fuel_remaining -= byte_count;
        if (mmio) {
            for (uint64_t offset = 0; offset < byte_count;
                 offset += element_bytes)
                mmio_write_value(mmio, address + offset, op->width, value);
        } else if (dma) {
            volatile uint8_t *bytes = dma->host_base +
                                      (address - dma->guest_base);
            for (uint64_t offset = 0; offset < byte_count;
                 offset += element_bytes) {
                for (uint32_t byte = 0; byte < element_bytes; ++byte)
                    bytes[offset + byte] =
                        (uint8_t)(value >> (byte * 8U));
            }
        } else if (alias) {
            /* Aliases are high guest virtual addresses whose bytes live at
             * backing_offset in the private guest image; translate them instead
             * of indexing the image with the guest-visible address. */
            uint8_t *bytes = guest_memory_bytes(instance) +
                             alias->backing_offset +
                             (address - alias->guest_base);
            for (uint64_t offset = 0; offset < byte_count;
                 offset += element_bytes) {
                for (uint32_t byte = 0; byte < element_bytes; ++byte)
                    bytes[offset + byte] =
                        (uint8_t)(value >> (byte * 8U));
            }
        } else {
            uint8_t *bytes = guest_memory_bytes(instance);
            for (uint64_t offset = 0; offset < byte_count;
                 offset += element_bytes) {
                for (uint32_t byte = 0; byte < element_bytes; ++byte)
                    bytes[address + offset + byte] =
                        (uint8_t)(value >> (byte * 8U));
            }
        }
        instance->gpr[DRIVER_COMPAT_X64_RDI] = address + byte_count;
        instance->gpr[DRIVER_COMPAT_X64_RCX] = 0U;
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_GUEST_TRAP:
        /* Guest traps, including INT/INT3/UD2, never reach host handlers. */
        instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        break;
    case DBT_OP_PUSH_FLAGS: {
        uint64_t guest_flags =
            (instance->rflags & (X64_RFLAGS_ARITH_MASK | X64_RFLAGS_IF)) |
            X64_RFLAGS_FIXED1;
        if (guest_stack_push(instance, guest_flags) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_POP_FLAGS: {
        uint64_t guest_flags;
        uint64_t writable_flags = X64_RFLAGS_ARITH_MASK | X64_RFLAGS_IF;
        if (guest_stack_pop(instance, &guest_flags) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        /* Guest CPL0 may restore virtual IF and arithmetic flags. IOPL, VM,
         * RF, and every unmodeled/reserved bit remain inaccessible. */
        instance->rflags = (instance->rflags & ~writable_flags) |
                           (guest_flags & writable_flags) |
                           X64_RFLAGS_FIXED1;
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_CLI:
        instance->rflags &= ~X64_RFLAGS_IF;
        instance->rip = op->next_offset;
        break;
    case DBT_OP_STI:
        instance->rflags |= X64_RFLAGS_IF | X64_RFLAGS_FIXED1;
        instance->rip = op->next_offset;
        break;
    case DBT_OP_BT:
    case DBT_OP_BTS:
    case DBT_OP_BTR:
    case DBT_OP_BTC: {
        uint64_t bit_offset;
        uint64_t bit_index;
        uint64_t value;
        uint64_t carry;
        uint64_t memory_address = 0;
        if (op->width != 16 && op->width != 32 && op->width != 64) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        bit_offset = op->immediate_source ? op->immediate :
            read_register(instance, op->src, op->width);
        if (!op->has_memory) {
            value = read_register(instance, op->dst, op->width);
            bit_index = bit_offset & (op->width - 1U);
        } else {
            uint64_t byte_delta;
            uint64_t word_index;
            uint64_t width_mask = x64_mask_for_width(op->width);
            uint8_t bit_shift = op->width == 16 ? 4U :
                                op->width == 32 ? 5U : 6U;
            uint8_t negative;
            if (effective_guest_address(instance, op,
                                        &memory_address) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
            if (op->immediate_source) {
                /* The immediate contributes only the in-word bit index;
                 * assemblers encode any higher bit-string offset in the
                 * memory displacement. */
                bit_index = bit_offset & (op->width - 1U);
            } else {
                bit_offset &= width_mask;
                bit_index = bit_offset & (op->width - 1U);
                negative = (uint8_t)(
                    (bit_offset >> (op->width - 1U)) != 0);
                if (negative) {
                    uint64_t magnitude = (0ULL - bit_offset) & width_mask;
                    word_index = (magnitude >> bit_shift) +
                        ((magnitude & (op->width - 1U)) != 0 ? 1U : 0U);
                    byte_delta = word_index * (op->width / 8U);
                    if (memory_address < byte_delta) {
                        instance->fault =
                            DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                        instance->state = DRIVER_COMPAT_X64_FAULTED;
                        break;
                    }
                    memory_address -= byte_delta;
                } else {
                    word_index = bit_offset >> bit_shift;
                    byte_delta = word_index * (op->width / 8U);
                    if (memory_address > UINT64_MAX - byte_delta) {
                        instance->fault =
                            DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                        instance->state = DRIVER_COMPAT_X64_FAULTED;
                        break;
                    }
                    memory_address += byte_delta;
                }
            }
            if (guest_memory_read(instance, memory_address, op->width,
                                  &value) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        }
        carry = (value >> bit_index) & 1U;
        instance->rflags = (instance->rflags & ~X64_RFLAGS_CF) |
                           (carry ? X64_RFLAGS_CF : 0);
        if (op->opcode != DBT_OP_BT) {
            uint64_t bit_mask = 1ULL << bit_index;
            if (op->opcode == DBT_OP_BTS) value |= bit_mask;
            else if (op->opcode == DBT_OP_BTR) value &= ~bit_mask;
            else value ^= bit_mask;
            if (op->has_memory) {
                if (guest_memory_write(instance, memory_address, op->width,
                                       value) != 0) {
                    instance->fault =
                        DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                    instance->state = DRIVER_COMPAT_X64_FAULTED;
                    break;
                }
            } else {
                write_register(instance, op->dst, op->width, value);
            }
        }
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_BSF:
    case DBT_OP_BSR: {
        uint64_t source;
        uint64_t index = 0;
        uint64_t zero_flag = 0;
        uint64_t mask = x64_mask_for_width(op->width);
        if (op->width != 16U && op->width != 32U && op->width != 64U) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        if (op->has_memory) {
            uint64_t address;
            if (effective_guest_address(instance, op, &address) != 0 ||
                guest_memory_read(instance, address, op->width, &source) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else {
            source = read_register(instance, op->src, op->width);
        }
        source &= mask;
        if (source == 0) {
            zero_flag = X64_RFLAGS_ZF;
        } else {
            if (op->opcode == DBT_OP_BSF) {
                while (((source >> index) & 1U) == 0U) ++index;
            } else {
                index = op->width - 1U;
                while (((source >> index) & 1U) == 0U) --index;
            }
            write_register(instance, op->dst, op->width, index);
        }
        /* BSF/BSR define ZF and leave the remaining arithmetic flags
         * undefined. Preserve those bits deterministically. */
        instance->rflags = (instance->rflags & ~X64_RFLAGS_ZF) | zero_flag;
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_BSWAP: {
        uint64_t value = read_register(instance, op->dst, op->width);
        uint64_t swapped;
        if (op->width == 32U) {
            uint32_t value32 = (uint32_t)value;
            swapped = ((uint32_t)(value32 & 0x000000FFU) << 24) |
                      ((uint32_t)(value32 & 0x0000FF00U) << 8) |
                      ((uint32_t)(value32 & 0x00FF0000U) >> 8) |
                      ((uint32_t)(value32 & 0xFF000000U) >> 24);
        } else if (op->width == 64U) {
            swapped = ((value & 0x00000000000000FFULL) << 56) |
                      ((value & 0x000000000000FF00ULL) << 40) |
                      ((value & 0x0000000000FF0000ULL) << 24) |
                      ((value & 0x00000000FF000000ULL) << 8) |
                      ((value & 0x000000FF00000000ULL) >> 8) |
                      ((value & 0x0000FF0000000000ULL) >> 24) |
                      ((value & 0x00FF000000000000ULL) >> 40) |
                      ((value & 0xFF00000000000000ULL) >> 56);
        } else {
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        write_register(instance, op->dst, op->width, swapped);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_POPCNT: {
        uint64_t source;
        uint32_t count = 0;
        if (op->has_memory) {
            uint64_t address;
            if (effective_guest_address(instance, op, &address) != 0 ||
                guest_memory_read(instance, address, op->width,
                                  &source) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else {
            source = read_register(instance, op->src, op->width);
        }
        source &= x64_mask_for_width(op->width);
        for (uint32_t bit = 0; bit < op->width; ++bit)
            count += (uint32_t)((source >> bit) & 1U);
        write_register(instance, op->dst, op->width, count);
        instance->rflags = (instance->rflags & ~X64_RFLAGS_ARITH_MASK) |
            (source == 0 ? X64_RFLAGS_ZF : 0U);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_NOT:
    case DBT_OP_NEG: {
        uint64_t value;
        uint64_t mask = x64_mask_for_width(op->width);
        if (op->has_memory) {
            uint64_t address;
            if (effective_guest_address(instance, op, &address) != 0 ||
                guest_memory_read(instance, address, op->width, &value) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else {
            value = read_operand_register(instance, op->dst, op->width,
                                          op->dst_high_byte);
        }
        if (!mask) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        result = op->opcode == DBT_OP_NOT ? (~value & mask) :
                 ((0ULL - value) & mask);
        if (op->has_memory) {
            if (write_alu_lhs(instance, op, result) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else {
            write_operand_register(instance, op->dst, op->width,
                                   op->dst_high_byte, result);
        }
        if (op->opcode == DBT_OP_NEG)
            write_arithmetic_flags(instance, 0, value, result, op->width, 1);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_LEA: {
        uint64_t address;
        if (effective_guest_address(instance, op, &address) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        write_register(instance, op->dst, op->width, address);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_LOAD: {
        uint64_t address;
        uint64_t value;
        if (effective_guest_address(instance, op, &address) != 0 ||
            guest_memory_read(instance, address, op->width, &value) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        write_operand_register(instance, op->dst, op->width,
                               op->dst_high_byte, value);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_STORE: {
        uint64_t address;
        uint64_t value = read_operand_register(instance, op->dst, op->width,
                                               op->dst_high_byte);
        if (effective_guest_address(instance, op, &address) != 0 ||
            guest_memory_write(instance, address, op->width, value) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_STORE_IMM: {
        uint64_t address;
        if (effective_guest_address(instance, op, &address) != 0 ||
            guest_memory_write(instance, address, op->width,
                               op->immediate) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_IMUL: {
        uint64_t lhs;
        uint64_t rhs;
        uint64_t mask = x64_mask_for_width(op->width);
        uint64_t overflow_flags = X64_RFLAGS_CF | X64_RFLAGS_OF;
        if (op->immediate_source) {
            if (op->has_memory) {
                uint64_t address;
                if (effective_guest_address(instance, op, &address) != 0 ||
                    guest_memory_read(instance, address, op->width, &lhs) != 0) {
                    instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                    instance->state = DRIVER_COMPAT_X64_FAULTED;
                    break;
                }
            } else {
                lhs = read_register(instance, op->src, op->width);
            }
            rhs = op->immediate;
        } else {
            lhs = read_register(instance, op->dst, op->width);
            if (op->has_memory) {
                uint64_t address;
                if (effective_guest_address(instance, op, &address) != 0 ||
                    guest_memory_read(instance, address, op->width, &rhs) != 0) {
                    instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                    instance->state = DRIVER_COMPAT_X64_FAULTED;
                    break;
                }
            } else {
                rhs = read_register(instance, op->src, op->width);
            }
        }
        if (!mask) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        uint8_t overflow = (uint8_t)imul_signed_overflow(
            lhs, rhs, op->width);
        result = (lhs * rhs) & mask;
        write_register(instance, op->dst, op->width, result);
        instance->rflags = (instance->rflags & ~overflow_flags) |
            (overflow ? overflow_flags : 0);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_ADD_IMM:
    case DBT_OP_SUB_IMM: {
        if (read_alu_operands(instance, op, 1, &lhs, &rhs) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        result = op->opcode == DBT_OP_ADD_IMM ? lhs + rhs : lhs - rhs;
        if (write_alu_lhs(instance, op, result) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        write_arithmetic_flags(instance, lhs, rhs, result, op->width,
                               op->opcode == DBT_OP_SUB_IMM);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_ADC_IMM:
    case DBT_OP_SBB_IMM: {
        uint8_t carry_in = (uint8_t)((instance->rflags & X64_RFLAGS_CF) != 0);
        uint8_t is_subtract = op->opcode == DBT_OP_SBB_IMM;
        if (read_alu_operands(instance, op, 1, &lhs, &rhs) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        result = is_subtract ? lhs - rhs - carry_in
                             : lhs + rhs + carry_in;
        if (write_alu_lhs(instance, op, result) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        write_carry_arithmetic_flags(instance, lhs, rhs, result, op->width,
                                     is_subtract, carry_in);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_OR_IMM:
    case DBT_OP_AND_IMM:
    case DBT_OP_XOR_IMM: {
        if (read_alu_operands(instance, op, 1, &lhs, &rhs) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        result = op->opcode == DBT_OP_OR_IMM ? lhs | rhs :
                 op->opcode == DBT_OP_AND_IMM ? lhs & rhs : lhs ^ rhs;
        if (write_alu_lhs(instance, op, result) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        write_logic_flags(instance, result, op->width);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_CMP_IMM: {
        if (read_alu_operands(instance, op, 1, &lhs, &rhs) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        result = lhs - rhs;
        write_arithmetic_flags(instance, lhs, rhs, result, op->width, 1);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_ROL:
    case DBT_OP_ROR: {
        uint32_t count_mask = op->width == 64 ? 0x3FU : 0x1FU;
        uint32_t count = (uint32_t)(op->count_from_cl
            ? instance->gpr[DRIVER_COMPAT_X64_RCX] : op->immediate) &
            count_mask;
        uint64_t width_mask = x64_mask_for_width(op->width);
        uint64_t flags_mask = X64_RFLAGS_CF;
        uint64_t flags;
        if (!width_mask) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        if (count == 0) {
            instance->rip = op->next_offset;
            break;
        }
        count %= op->width;
        if (count == 0) {
            instance->rip = op->next_offset;
            break;
        }
        lhs &= width_mask;
        if (op->opcode == DBT_OP_ROL) {
            result = ((lhs << count) | (lhs >> (op->width - count))) &
                     width_mask;
            flags = (result & 1U) ? X64_RFLAGS_CF : 0;
        } else {
            result = ((lhs >> count) | (lhs << (op->width - count))) &
                     width_mask;
            flags = (result & (1ULL << (op->width - 1U)))
                ? X64_RFLAGS_CF : 0;
        }
        if (count == 1U) {
            uint64_t msb = result >> (op->width - 1U);
            flags_mask |= X64_RFLAGS_OF;
            uint64_t next_bit = op->opcode == DBT_OP_ROL
                ? result & 1U
                : (result >> (op->width - 2U)) & 1U;
            if ((msb ^ next_bit) != 0) flags |= X64_RFLAGS_OF;
        }
        instance->rflags = (instance->rflags & ~flags_mask) |
                           (flags & flags_mask);
        write_register(instance, op->dst, op->width, result);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_RCL:
    case DBT_OP_RCR: {
        uint32_t count_mask = op->width == 64U ? 0x3FU : 0x1FU;
        uint32_t masked_count = (uint32_t)(op->count_from_cl
            ? instance->gpr[DRIVER_COMPAT_X64_RCX] : op->immediate) &
            count_mask;
        uint32_t count = masked_count;
        uint64_t width_mask = x64_mask_for_width(op->width);
        uint64_t sign_bit;
        uint64_t carry;
        uint64_t flags = 0U;
        uint64_t flags_mask = X64_RFLAGS_CF;
        if (!width_mask || (op->width != 8U && op->width != 16U &&
                            op->width != 32U && op->width != 64U)) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        if (op->width == 8U) count %= 9U;
        else if (op->width == 16U) count %= 17U;
        if (count == 0U) {
            instance->rip = op->next_offset;
            break;
        }

        sign_bit = 1ULL << (op->width - 1U);
        carry = (instance->rflags & X64_RFLAGS_CF) != 0U;
        lhs = read_operand_register(
            instance, op->dst, op->width, op->dst_high_byte) & width_mask;
        for (uint32_t i = 0U; i < count; ++i) {
            uint64_t next_carry;
            if (op->opcode == DBT_OP_RCL) {
                next_carry = (lhs & sign_bit) != 0U;
                lhs = ((lhs << 1U) | carry) & width_mask;
            } else {
                next_carry = lhs & 1U;
                lhs = (lhs >> 1U) | (carry ? sign_bit : 0U);
            }
            carry = next_carry;
        }
        result = lhs;
        if (carry) flags |= X64_RFLAGS_CF;
        /* Intel leaves OF undefined except when the masked count is exactly
         * one. Preserve its previous value for all other nonzero counts. */
        if (masked_count == 1U) {
            uint64_t msb = (result & sign_bit) != 0U;
            uint64_t overflow = op->opcode == DBT_OP_RCL
                ? (msb ^ carry)
                : (msb ^ ((result >> (op->width - 2U)) & 1U));
            flags_mask |= X64_RFLAGS_OF;
            if (overflow) flags |= X64_RFLAGS_OF;
        }
        instance->rflags = (instance->rflags & ~flags_mask) |
                           (flags & flags_mask);
        write_operand_register(instance, op->dst, op->width,
                               op->dst_high_byte, result);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_SHL:
    case DBT_OP_SHR:
    case DBT_OP_SAR: {
        uint32_t count_mask = op->width == 64 ? 0x3FU : 0x1FU;
        uint32_t count = (uint32_t)(op->count_from_cl
            ? instance->gpr[DRIVER_COMPAT_X64_RCX] : op->immediate) &
            count_mask;
        uint64_t width_mask = op->width == 32 ? UINT32_MAX : UINT64_MAX;
        uint64_t sign_bit = 1ULL << (op->width - 1U);
        uint64_t flags_mask = X64_RFLAGS_CF | X64_RFLAGS_PF |
                              X64_RFLAGS_ZF | X64_RFLAGS_SF;
        uint64_t flags;
        uint64_t carry;

        /* x86 leaves flags and the destination unchanged for a zero count. */
        if (count == 0) {
            instance->rip = op->next_offset;
            break;
        }
        lhs &= width_mask;
        if (op->opcode == DBT_OP_SHL) {
            carry = (lhs >> (op->width - count)) & 1U;
            result = (lhs << count) & width_mask;
        } else {
            carry = (lhs >> (count - 1U)) & 1U;
            result = lhs >> count;
            if (op->opcode == DBT_OP_SAR && (lhs & sign_bit)) {
                uint64_t sign_fill = UINT64_MAX << (op->width - count);
                result |= sign_fill & width_mask;
            }
        }

        flags = logic_flags(result, op->width);
        if (carry) flags |= X64_RFLAGS_CF;
        if (count == 1) {
            flags_mask |= X64_RFLAGS_OF;
            if (op->opcode == DBT_OP_SHL) {
                if (((result & sign_bit) != 0) != (carry != 0))
                    flags |= X64_RFLAGS_OF;
            } else if (op->opcode == DBT_OP_SHR && (lhs & sign_bit)) {
                flags |= X64_RFLAGS_OF;
            }
            /* SAR defines OF as zero for a one-bit shift. */
        }
        instance->rflags = (instance->rflags & ~flags_mask) |
                           (flags & flags_mask);
        write_register(instance, op->dst, op->width, result);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_PUSH_REG: {
        uint64_t value = read_register(instance, op->dst, 64);
        if (guest_stack_push(instance, value) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_POP_REG: {
        uint64_t value;
        if (guest_stack_pop(instance, &value) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        write_register(instance, op->dst, 64, value);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_LEAVE: {
        uint64_t value;
        instance->gpr[4] = instance->gpr[5];
        if (guest_stack_pop(instance, &value) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        instance->gpr[5] = value;
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_XCHG:
        if (read_alu_operands(instance, op, 0, &lhs, &rhs) != 0 ||
            write_alu_lhs(instance, op, rhs) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        write_operand_register(instance, op->src, op->width,
                               op->src_high_byte, lhs);
        instance->rip = op->next_offset;
        break;
    case DBT_OP_CMPXCHG: {
        uint64_t accumulator = read_operand_register(
            instance, DRIVER_COMPAT_X64_RAX, op->width, 0);
        if (read_alu_operands(instance, op, 0, &lhs, &rhs) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        result = accumulator - lhs;
        if (accumulator == lhs) {
            if (write_alu_lhs(instance, op, rhs) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else {
            write_operand_register(instance, DRIVER_COMPAT_X64_RAX,
                                   op->width, 0, lhs);
            /* Memory CMPXCHG is a read-modify-write even on mismatch. Keep
             * the guest write permission check on both outcomes. */
            if (write_alu_lhs(instance, op, lhs) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        }
        write_arithmetic_flags(instance, accumulator, lhs, result,
                               op->width, 1);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_CMPXCHG8B: {
        uint64_t address;
        uint64_t memory_value;
        uint64_t expected;
        uint64_t replacement;
        uint8_t equal;
        if (!op->has_memory ||
            effective_guest_address(instance, op, &address) != 0 ||
            guest_memory_read(instance, address, 64U, &memory_value) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        expected = (read_register(instance, DRIVER_COMPAT_X64_RDX, 32U)
                    << 32) |
                   read_register(instance, DRIVER_COMPAT_X64_RAX, 32U);
        replacement = (read_register(instance, DRIVER_COMPAT_X64_RCX, 32U)
                       << 32) |
                      read_register(instance, DRIVER_COMPAT_X64_RBX, 32U);
        equal = (uint8_t)(memory_value == expected);
        if (guest_memory_write(instance, address, 64U,
                               equal ? replacement : memory_value) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        if (equal) {
            instance->rflags |= X64_RFLAGS_ZF;
        } else {
            write_register(instance, DRIVER_COMPAT_X64_RAX, 32U,
                           (uint32_t)memory_value);
            write_register(instance, DRIVER_COMPAT_X64_RDX, 32U,
                           (uint32_t)(memory_value >> 32));
            instance->rflags &= ~X64_RFLAGS_ZF;
        }
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_CMPXCHG16B: {
        uint64_t address;
        uint64_t memory_low;
        uint64_t memory_high;
        uint64_t expected_low = instance->gpr[DRIVER_COMPAT_X64_RAX];
        uint64_t expected_high = instance->gpr[DRIVER_COMPAT_X64_RDX];
        uint64_t replacement_low = instance->gpr[DRIVER_COMPAT_X64_RBX];
        uint64_t replacement_high = instance->gpr[DRIVER_COMPAT_X64_RCX];
        int equal;
        if (!guest_cx16_private_storage(instance)) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        if (!op->has_memory ||
            effective_guest_address(instance, op, &address) != 0 ||
            guest_private_rmw128_read(instance, address,
                                      &memory_low, &memory_high) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        equal = memory_low == expected_low && memory_high == expected_high;
        if (guest_private_rmw128_write(
                instance, address,
                equal ? replacement_low : memory_low,
                equal ? replacement_high : memory_high) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        if (equal) {
            instance->rflags |= X64_RFLAGS_ZF;
        } else {
            instance->gpr[DRIVER_COMPAT_X64_RAX] = memory_low;
            instance->gpr[DRIVER_COMPAT_X64_RDX] = memory_high;
            instance->rflags &= ~X64_RFLAGS_ZF;
        }
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_XADD:
        if (read_alu_operands(instance, op, 0, &lhs, &rhs) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        result = lhs + rhs;
        if (write_alu_lhs(instance, op, result) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        write_operand_register(instance, op->src, op->width,
                               op->src_high_byte, lhs);
        write_arithmetic_flags(instance, lhs, rhs, result, op->width, 0);
        instance->rip = op->next_offset;
        break;
    case DBT_OP_ADD:
        if (read_alu_operands(instance, op, 0, &lhs, &rhs) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        result = lhs + rhs;
        if (write_alu_lhs(instance, op, result) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        write_arithmetic_flags(instance, lhs, rhs, result, op->width, 0);
        instance->rip = op->next_offset;
        break;
    case DBT_OP_ADC:
    case DBT_OP_SBB: {
        uint8_t carry_in = (uint8_t)((instance->rflags & X64_RFLAGS_CF) != 0);
        uint8_t is_subtract = op->opcode == DBT_OP_SBB;
        if (read_alu_operands(instance, op, 0, &lhs, &rhs) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        result = is_subtract ? lhs - rhs - carry_in
                             : lhs + rhs + carry_in;
        if (write_alu_lhs(instance, op, result) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        write_carry_arithmetic_flags(instance, lhs, rhs, result, op->width,
                                     is_subtract, carry_in);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_SUB:
        if (read_alu_operands(instance, op, 0, &lhs, &rhs) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        result = lhs - rhs;
        if (write_alu_lhs(instance, op, result) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        write_arithmetic_flags(instance, lhs, rhs, result, op->width, 1);
        instance->rip = op->next_offset;
        break;
    case DBT_OP_INC:
    case DBT_OP_DEC: {
        uint8_t is_decrement = op->opcode == DBT_OP_DEC;
        uint64_t old_carry = instance->rflags & X64_RFLAGS_CF;
        uint64_t value;
        if (op->has_memory) {
            uint64_t address;
            if (effective_guest_address(instance, op, &address) != 0 ||
                guest_memory_read(instance, address, op->width, &value) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else {
            value = read_operand_register(instance, op->dst, op->width,
                                          op->dst_high_byte);
        }
        result = is_decrement ? value - 1U : value + 1U;
        if (op->has_memory) {
            uint64_t address;
            if (effective_guest_address(instance, op, &address) != 0 ||
                guest_memory_write(instance, address, op->width, result) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else {
            write_operand_register(instance, op->dst, op->width,
                                   op->dst_high_byte, result);
        }
        write_arithmetic_flags(instance, value, 1U, result, op->width,
                               is_decrement);
        /* INC and DEC preserve CF even though the shared arithmetic helper
         * also computes it for ADD/SUB. */
        instance->rflags = (instance->rflags & ~X64_RFLAGS_CF) | old_carry;
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_OR:
        if (read_alu_operands(instance, op, 0, &lhs, &rhs) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        result = lhs | rhs;
        if (write_alu_lhs(instance, op, result) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        write_logic_flags(instance, result, op->width);
        instance->rip = op->next_offset;
        break;
    case DBT_OP_AND:
        if (read_alu_operands(instance, op, 0, &lhs, &rhs) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        result = lhs & rhs;
        if (write_alu_lhs(instance, op, result) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        write_logic_flags(instance, result, op->width);
        instance->rip = op->next_offset;
        break;
    case DBT_OP_XOR:
        if (read_alu_operands(instance, op, 0, &lhs, &rhs) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        result = lhs ^ rhs;
        if (write_alu_lhs(instance, op, result) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        write_logic_flags(instance, result, op->width);
        instance->rip = op->next_offset;
        break;
    case DBT_OP_CMP:
        if (read_alu_operands(instance, op, 0, &lhs, &rhs) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        result = lhs - rhs;
        write_arithmetic_flags(instance, lhs, rhs, result, op->width, 1);
        instance->rip = op->next_offset;
        break;
    case DBT_OP_TEST:
        if (read_alu_operands(instance, op, op->immediate_source,
                              &lhs, &rhs) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        result = lhs & rhs;
        write_logic_flags(instance, result, op->width);
        instance->rip = op->next_offset;
        break;
    case DBT_OP_SETCC: {
        uint8_t value = (uint8_t)evaluate_condition(
            instance, (uint8_t)op->immediate);
        if (op->has_memory) {
            uint64_t address;
            if (effective_guest_address(instance, op, &address) != 0 ||
                guest_memory_write(instance, address, 8, value) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else {
            write_operand_register(instance, op->dst, 8,
                                   op->dst_high_byte, value);
        }
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_CMOVCC: {
        uint64_t value;
        if (op->has_memory) {
            uint64_t address;
            if (effective_guest_address(instance, op, &address) != 0 ||
                guest_memory_read(instance, address, op->width,
                                  &value) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
        } else {
            value = read_register(instance, op->src, op->width);
        }
        /* x86 CMOV reads a memory source even when its condition is false. */
        if (evaluate_condition(instance, (uint8_t)op->immediate))
            write_register(instance, op->dst, op->width, value);
        instance->rip = op->next_offset;
        break;
    }
    case DBT_OP_JMP:
        instance->rip = op->target_offset;
        break;
    case DBT_OP_JZ:
        instance->rip = (instance->rflags & X64_RFLAGS_ZF)
            ? op->target_offset : op->next_offset;
        break;
    case DBT_OP_JNZ:
        instance->rip = (instance->rflags & X64_RFLAGS_ZF)
            ? op->next_offset : op->target_offset;
        break;
    case DBT_OP_JCC:
        instance->rip = evaluate_condition(instance, op->dst)
            ? op->target_offset : op->next_offset;
        break;
    case DBT_OP_CALL: {
        if (guest_stack_push(instance, op->next_offset) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        instance->rip = op->target_offset;
        break;
    }
    case DBT_OP_CALL_REG:
    case DBT_OP_CALL_MEM: {
        uint32_t target;
        if (guest_indirect_target(instance, op, &target) != 0) break;
        if (guest_stack_push(instance, op->next_offset) != 0) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        instance->rip = target;
        break;
    }
    case DBT_OP_JMP_REG:
    case DBT_OP_JMP_MEM: {
        uint32_t target;
        if (guest_indirect_target(instance, op, &target) != 0) break;
        instance->rip = target;
        break;
    }
    case DBT_OP_HOSTCALL:
        if (op->immediate > UINT32_MAX ||
            !hostcall_id_allowed(instance, (uint32_t)op->immediate)) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_HOSTCALL_REJECTED;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        instance->pending_hostcall_id = (uint32_t)op->immediate;
        instance->pending_hostcall_next_rip = op->next_offset;
        instance->state = DRIVER_COMPAT_X64_WAITING_HOSTCALL;
        break;
    case DBT_OP_RET:
        if (instance->gpr[4] == instance->guest_memory_size) {
            instance->rip = op->next_offset;
            instance->state = DRIVER_COMPAT_X64_HALTED;
        } else {
            uint64_t return_address;
            if (guest_stack_pop(instance, &return_address) != 0) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
            if (return_address > instance->code_size ||
                (return_address < instance->code_size &&
                 !boundary_get(instance, (uint32_t)return_address))) {
                instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_BRANCH;
                instance->state = DRIVER_COMPAT_X64_FAULTED;
                break;
            }
            instance->rip = (uint32_t)return_address;
            if (return_address == instance->code_size)
                instance->state = DRIVER_COMPAT_X64_HALTED;
        }
        break;
    default:
        instance->fault = DRIVER_COMPAT_X64_FAULT_UNSUPPORTED_INSTRUCTION;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        break;
    }
}

driver_compat_x64_step_t driver_compat_x64_step(
    driver_compat_x64_instance_t *instance) {
    dbt_block_t block;
    if (!instance || instance->state != DRIVER_COMPAT_X64_RUNNING)
        return DRIVER_COMPAT_X64_STEP_BAD_STATE;
    if (instance->rip == instance->code_size) {
        instance->state = DRIVER_COMPAT_X64_HALTED;
        return DRIVER_COMPAT_X64_STEP_HALTED;
    }
    if (instance->rip > instance->code_size ||
        translate_block(instance, &block) != 0) {
        instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_STATE;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        return DRIVER_COMPAT_X64_STEP_FAULTED;
    }
    if (instance->fuel_remaining < block.count) {
        instance->fault = DRIVER_COMPAT_X64_FAULT_FUEL_EXHAUSTED;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        return DRIVER_COMPAT_X64_STEP_FAULTED;
    }
    for (uint32_t i = 0; i < block.count; ++i) {
        instance->fuel_remaining--;
        instance->instructions_executed++;
        instance->virtual_tsc++;
        if (block.ops[i].atomic_memory &&
            !guest_atomic_memory_operand_ok(instance, &block.ops[i])) {
            instance->fault = DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS;
            instance->state = DRIVER_COMPAT_X64_FAULTED;
            break;
        }
        execute_op(instance, &block.ops[i]);
        if (instance->state != DRIVER_COMPAT_X64_RUNNING) break;
        if (is_branch(block.ops[i].opcode) ||
            block.ops[i].opcode == DBT_OP_REP_MOVS ||
            block.ops[i].opcode == DBT_OP_REP_STOS)
            break;
    }
    if (instance->state == DRIVER_COMPAT_X64_FAULTED)
        return DRIVER_COMPAT_X64_STEP_FAULTED;
    if (instance->state == DRIVER_COMPAT_X64_HALTED)
        return DRIVER_COMPAT_X64_STEP_HALTED;
    if (instance->state == DRIVER_COMPAT_X64_WAITING_HOSTCALL)
        return DRIVER_COMPAT_X64_STEP_HOSTCALL;
    if (instance->rip > instance->code_size ||
        (instance->rip < instance->code_size &&
         !boundary_get(instance, instance->rip))) {
        instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_BRANCH;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        return DRIVER_COMPAT_X64_STEP_FAULTED;
    }
    return DRIVER_COMPAT_X64_STEP_BLOCK;
}

int driver_compat_x64_dispatch_hostcall(
    driver_compat_x64_instance_t *instance,
    driver_compat_x64_hostcall_handler_t handler, void *context) {
    uint32_t shim_id;
    uint32_t next_rip;
    uint32_t call_rip;
    uint64_t generation;
    uint64_t return_value = 0;
    int handler_result;
    if (!instance || !handler ||
        instance->state != DRIVER_COMPAT_X64_WAITING_HOSTCALL ||
        !hostcall_id_allowed(instance, instance->pending_hostcall_id) ||
        instance->rip >= instance->code_size ||
        !boundary_get(instance, instance->rip))
        return -1;
    shim_id = instance->pending_hostcall_id;
    next_rip = instance->pending_hostcall_next_rip;
    call_rip = instance->rip;
    generation = instance->image_generation;
    if (next_rip > instance->code_size ||
        (next_rip < instance->code_size &&
         !boundary_get(instance, next_rip))) {
        instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_BRANCH;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        instance->pending_hostcall_id = DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID;
        return -1;
    }

    instance->state = DRIVER_COMPAT_X64_SERVICING_HOSTCALL;
    handler_result = handler(context, shim_id, instance, &return_value);
    if (instance->image_generation != generation) return -1;
    if (instance->state != DRIVER_COMPAT_X64_SERVICING_HOSTCALL ||
        instance->rip != call_rip ||
        instance->pending_hostcall_id != shim_id ||
        instance->pending_hostcall_next_rip != next_rip) {
        instance->fault = DRIVER_COMPAT_X64_FAULT_BAD_STATE;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        instance->pending_hostcall_id = DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID;
        return -1;
    }
    if (handler_result != 0) {
        instance->fault = DRIVER_COMPAT_X64_FAULT_HOSTCALL_REJECTED;
        instance->state = DRIVER_COMPAT_X64_FAULTED;
        instance->pending_hostcall_id = DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID;
        return -1;
    }

    instance->gpr[0] = return_value;
    instance->rflags &= ~X64_RFLAGS_ARITH_MASK;
    instance->rip = next_rip;
    instance->pending_hostcall_id = DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID;
    instance->pending_hostcall_next_rip = 0;
    instance->state = DRIVER_COMPAT_X64_RUNNING;
    return 0;
}

int driver_compat_x64_call_nested(
    driver_compat_x64_instance_t *instance, uint32_t entry_offset,
    const uint64_t arguments[6], uint32_t stack_guest_base,
    uint32_t stack_size, uint64_t fuel, uint64_t deadline_ticks,
    driver_compat_x64_hostcall_handler_t handler, void *context,
    uint64_t *return_value_out) {
    static const uint8_t argument_registers[6] = {
        DRIVER_COMPAT_X64_RDI, DRIVER_COMPAT_X64_RSI,
        DRIVER_COMPAT_X64_RDX, DRIVER_COMPAT_X64_RCX,
        DRIVER_COMPAT_X64_R8, DRIVER_COMPAT_X64_R9,
    };
    struct {
        uint64_t gpr[16];
        uint64_t xmm[16][2];
        uint64_t rip;
        uint64_t rflags;
        uint64_t fuel_remaining;
        uint64_t instructions_executed;
        uint64_t fs_base;
        uint64_t gs_base;
        uint64_t kernel_gs_base;
        uint64_t image_generation;
        uint32_t pending_hostcall_id;
        uint32_t pending_hostcall_next_rip;
        uint8_t state;
        uint8_t fault;
    } saved;
    uint64_t callback_result = 0;
    uint32_t heap_start, heap_end, return_slot;
    uint32_t blocks_since_yield = 0;
    int callback_succeeded = 0;
    if (!instance || !handler || !return_value_out || !fuel ||
        fuel > DRIVER_COMPAT_X64_FUEL_MAX ||
        instance->state != DRIVER_COMPAT_X64_SERVICING_HOSTCALL ||
        instance->pending_hostcall_id ==
            DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID ||
        !driver_compat_x64_is_verified_entry(instance, entry_offset) ||
        (instance->hostcall_count &&
         entry_offset >= instance->hostcall_thunk_start) ||
        stack_size < 4096U || (stack_guest_base & 15U) ||
        (stack_size & 15U) || stack_guest_base > UINT32_MAX - stack_size ||
        host_buffer_overlaps_instance(instance, return_value_out,
                                      sizeof(*return_value_out)))
        return -1;

    heap_start = guest_heap_base(instance);
    heap_end = guest_stack_base(instance);
    if (stack_guest_base < heap_start ||
        stack_guest_base + stack_size > heap_end ||
        !guest_memory_range_ok(instance, stack_guest_base, stack_size, 1) ||
        guest_range_overlaps_dma(instance, stack_guest_base, stack_size) ||
        guest_range_overlaps_mmio(instance, stack_guest_base, stack_size) ||
        guest_range_overlaps_alias(instance, stack_guest_base, stack_size))
        return -1;
    return_slot = stack_guest_base + stack_size - 8U;
    if ((return_slot & 15U) != 8U) return -1;

    for (uint32_t i = 0; i < 16U; ++i) {
        saved.gpr[i] = instance->gpr[i];
        saved.xmm[i][0] = instance->xmm[i][0];
        saved.xmm[i][1] = instance->xmm[i][1];
    }
    saved.rip = instance->rip;
    saved.rflags = instance->rflags;
    saved.fuel_remaining = instance->fuel_remaining;
    saved.instructions_executed = instance->instructions_executed;
    saved.fs_base = instance->fs_base;
    saved.gs_base = instance->gs_base;
    saved.kernel_gs_base = instance->kernel_gs_base;
    saved.image_generation = instance->image_generation;
    saved.pending_hostcall_id = instance->pending_hostcall_id;
    saved.pending_hostcall_next_rip = instance->pending_hostcall_next_rip;
    saved.state = instance->state;
    saved.fault = instance->fault;

    uint8_t *memory = guest_memory_bytes(instance);
    for (uint32_t i = 0; i < stack_size; ++i)
        memory[stack_guest_base + i] = 0;
    uint64_t return_sentinel = instance->code_size;
    for (uint32_t i = 0; i < sizeof(return_sentinel); ++i)
        memory[return_slot + i] =
            (uint8_t)(return_sentinel >> (i * 8U));
    for (uint32_t i = 0; i < 16U; ++i) {
        instance->gpr[i] = 0;
        instance->xmm[i][0] = 0;
        instance->xmm[i][1] = 0;
    }
    instance->gpr[DRIVER_COMPAT_X64_RSP] = return_slot;
    if (arguments)
        for (uint32_t i = 0; i < 6U; ++i)
            instance->gpr[argument_registers[i]] = arguments[i];
    instance->rip = entry_offset;
    instance->rflags = X64_RFLAGS_FIXED1 | X64_RFLAGS_IF;
    instance->fuel_remaining = fuel;
    instance->instructions_executed = 0;
    instance->pending_hostcall_id = DRIVER_COMPAT_X64_HOSTCALL_ID_INVALID;
    instance->pending_hostcall_next_rip = 0;
    instance->fault = DRIVER_COMPAT_X64_FAULT_NONE;
    instance->state = DRIVER_COMPAT_X64_RUNNING;

    if (deadline_ticks &&
        syscall1(SYS_CLOCK_TICKS, 0U) >= deadline_ticks)
        goto nested_callback_done;
    for (;;) {
        driver_compat_x64_step_t step = driver_compat_x64_step(instance);
        if (step == DRIVER_COMPAT_X64_STEP_BLOCK) {
            if (deadline_ticks && ++blocks_since_yield >= 32U) {
                blocks_since_yield = 0;
                if (syscall1(SYS_CLOCK_TICKS, 0U) >= deadline_ticks)
                    break;
                (void)syscall1(SYS_YIELD, 0U);
                if (syscall1(SYS_CLOCK_TICKS, 0U) >= deadline_ticks)
                    break;
            }
            continue;
        }
        if (step == DRIVER_COMPAT_X64_STEP_HOSTCALL) {
            if (deadline_ticks &&
                syscall1(SYS_CLOCK_TICKS, 0U) >= deadline_ticks)
                break;
            if (driver_compat_x64_dispatch_hostcall(
                    instance, handler, context) != 0)
                break;
            if (deadline_ticks &&
                syscall1(SYS_CLOCK_TICKS, 0U) >= deadline_ticks)
                break;
            continue;
        }
        if (step == DRIVER_COMPAT_X64_STEP_HALTED) {
            if (deadline_ticks &&
                syscall1(SYS_CLOCK_TICKS, 0U) >= deadline_ticks)
                break;
            callback_result = instance->gpr[DRIVER_COMPAT_X64_RAX];
            callback_succeeded = 1;
        }
        break;
    }

nested_callback_done:
    if (instance->image_generation != saved.image_generation)
        callback_succeeded = 0;
    for (uint32_t i = 0; i < 16U; ++i) {
        instance->gpr[i] = saved.gpr[i];
        instance->xmm[i][0] = saved.xmm[i][0];
        instance->xmm[i][1] = saved.xmm[i][1];
    }
    instance->rip = (uint32_t)saved.rip;
    instance->rflags = saved.rflags;
    instance->fuel_remaining = saved.fuel_remaining;
    instance->instructions_executed = saved.instructions_executed;
    instance->fs_base = saved.fs_base;
    instance->gs_base = saved.gs_base;
    instance->kernel_gs_base = saved.kernel_gs_base;
    instance->pending_hostcall_id = saved.pending_hostcall_id;
    instance->pending_hostcall_next_rip = saved.pending_hostcall_next_rip;
    instance->state = saved.state;
    instance->fault = saved.fault;
    if (!callback_succeeded) return -1;
    *return_value_out = callback_result;
    return 0;
}

#if defined(__x86_64__)
typedef struct {
    uint8_t *bytes;
    uint32_t capacity;
    uint32_t size;
    uint32_t fault_fixup_count;
    uint32_t fault_fixups[DRIVER_COMPAT_X64_BLOCK_OP_MAX * 8U];
} x64_code_writer_t;

#define X64_INSTANCE_OFFSET(field) \
    ((uint32_t)__builtin_offsetof(driver_compat_x64_instance_t, field))
#define X64_GPR_OFFSET(reg) \
    (X64_INSTANCE_OFFSET(gpr) + (uint32_t)(reg) * (uint32_t)sizeof(uint64_t))

_Static_assert(__builtin_offsetof(driver_compat_x64_instance_t,
                                  guest_memory) == 0,
               "native DBT uses the instance base as guest-memory base");

static int code_emit_u8(x64_code_writer_t *writer, uint8_t value) {
    if (!writer || writer->size >= writer->capacity) return -1;
    writer->bytes[writer->size++] = value;
    return 0;
}

static int code_emit_u32(x64_code_writer_t *writer, uint32_t value) {
    for (uint32_t i = 0; i < 4; ++i)
        if (code_emit_u8(writer, (uint8_t)(value >> (i * 8U))) != 0)
            return -1;
    return 0;
}

static int code_emit_u64(x64_code_writer_t *writer, uint64_t value) {
    for (uint32_t i = 0; i < 8; ++i)
        if (code_emit_u8(writer, (uint8_t)(value >> (i * 8U))) != 0)
            return -1;
    return 0;
}

static int code_emit_mem_reg(x64_code_writer_t *writer, uint8_t opcode,
                             uint8_t width, uint8_t reg, uint32_t offset) {
    uint8_t rex = (uint8_t)(0x40U | (width == 64 ? 0x08U : 0U) |
                            (reg >= 8 ? 0x04U : 0U) | 0x01U);
    if (code_emit_u8(writer, rex) != 0 ||
        code_emit_u8(writer, opcode) != 0 ||
        code_emit_u8(writer, (uint8_t)(0x84U | ((reg & 7U) << 3))) != 0 ||
        code_emit_u8(writer, 0x24U) != 0 ||
        code_emit_u32(writer, offset) != 0)
        return -1;
    return 0;
}

static int code_emit_mov_imm(x64_code_writer_t *writer, uint8_t reg,
                             uint8_t width, uint64_t value) {
    if (reg >= 8) return -1;
    if (width == 64) {
        if (code_emit_u8(writer, 0x48U) != 0 ||
            code_emit_u8(writer, (uint8_t)(0xB8U + reg)) != 0 ||
            code_emit_u64(writer, value) != 0)
            return -1;
    } else if (width == 32) {
        if (code_emit_u8(writer, (uint8_t)(0xB8U + reg)) != 0 ||
            code_emit_u32(writer, (uint32_t)value) != 0)
            return -1;
    } else {
        return -1;
    }
    return 0;
}

static int code_emit_store_imm8(x64_code_writer_t *writer, uint32_t offset,
                                uint8_t value) {
    return code_emit_u8(writer, 0x41U) ||
           code_emit_u8(writer, 0xC6U) ||
           code_emit_u8(writer, 0x84U) ||
           code_emit_u8(writer, 0x24U) ||
           code_emit_u32(writer, offset) ||
           code_emit_u8(writer, value) ? -1 : 0;
}

static int code_emit_store_imm32(x64_code_writer_t *writer, uint32_t offset,
                                 uint32_t value) {
    return code_emit_u8(writer, 0x41U) ||
           code_emit_u8(writer, 0xC7U) ||
           code_emit_u8(writer, 0x84U) ||
           code_emit_u8(writer, 0x24U) ||
           code_emit_u32(writer, offset) ||
           code_emit_u32(writer, value) ? -1 : 0;
}

static int code_emit_cmp_state(x64_code_writer_t *writer, uint8_t value) {
    return code_emit_u8(writer, 0x41U) ||
           code_emit_u8(writer, 0x80U) ||
           code_emit_u8(writer, 0xBCU) ||
           code_emit_u8(writer, 0x24U) ||
           code_emit_u32(writer, X64_INSTANCE_OFFSET(state)) ||
           code_emit_u8(writer, value) ? -1 : 0;
}

static int code_emit_cmp_rip(x64_code_writer_t *writer, uint32_t value) {
    return code_emit_u8(writer, 0x41U) ||
           code_emit_u8(writer, 0x81U) ||
           code_emit_u8(writer, 0xBCU) ||
           code_emit_u8(writer, 0x24U) ||
           code_emit_u32(writer, X64_INSTANCE_OFFSET(rip)) ||
           code_emit_u32(writer, value) ? -1 : 0;
}

static int code_emit_cmp_fuel(x64_code_writer_t *writer, uint8_t value) {
    return code_emit_u8(writer, 0x49U) ||
           code_emit_u8(writer, 0x83U) ||
           code_emit_u8(writer, 0xBCU) ||
           code_emit_u8(writer, 0x24U) ||
           code_emit_u32(writer, X64_INSTANCE_OFFSET(fuel_remaining)) ||
           code_emit_u8(writer, value) ? -1 : 0;
}

static int code_emit_sub_fuel(x64_code_writer_t *writer, uint8_t value) {
    return code_emit_u8(writer, 0x49U) ||
           code_emit_u8(writer, 0x83U) ||
           code_emit_u8(writer, 0xACU) ||
           code_emit_u8(writer, 0x24U) ||
           code_emit_u32(writer, X64_INSTANCE_OFFSET(fuel_remaining)) ||
           code_emit_u8(writer, value) ? -1 : 0;
}

static int code_emit_add_executed(x64_code_writer_t *writer, uint8_t value) {
    return code_emit_u8(writer, 0x49U) ||
           code_emit_u8(writer, 0x83U) ||
           code_emit_u8(writer, 0x84U) ||
           code_emit_u8(writer, 0x24U) ||
           code_emit_u32(writer, X64_INSTANCE_OFFSET(instructions_executed)) ||
           code_emit_u8(writer, value) ? -1 : 0;
}

static int code_emit_add_virtual_tsc(x64_code_writer_t *writer,
                                     uint8_t value) {
    return code_emit_u8(writer, 0x49U) ||
           code_emit_u8(writer, 0x83U) ||
           code_emit_u8(writer, 0x84U) ||
           code_emit_u8(writer, 0x24U) ||
           code_emit_u32(writer, X64_INSTANCE_OFFSET(virtual_tsc)) ||
           code_emit_u8(writer, value) ? -1 : 0;
}

static int code_emit_alu(x64_code_writer_t *writer, uint8_t opcode,
                         uint8_t width) {
    if (width == 64 && code_emit_u8(writer, 0x48U) != 0) return -1;
    return code_emit_u8(writer, opcode) ||
           code_emit_u8(writer, 0xC8U) ? -1 : 0; /* EAX/RAX, ECX/RCX */
}

static int code_emit_reg_reg(x64_code_writer_t *writer, uint8_t opcode,
                             uint8_t width, uint8_t dst, uint8_t src);

static int code_emit_update_flags(x64_code_writer_t *writer) {
    /* Save guest-arithmetic flags before masking/merging the stored RFLAGS. */
    if (code_emit_u8(writer, 0x9CU) != 0 || /* pushfq */
        code_emit_u8(writer, 0x5AU) != 0 || /* pop rdx */
        code_emit_mem_reg(writer, 0x8BU, 64, 8,
                          X64_INSTANCE_OFFSET(rflags)) != 0 ||
        code_emit_mov_imm(writer, 0, 64, X64_RFLAGS_ARITH_MASK) != 0 ||
        code_emit_u8(writer, 0x48U) != 0 ||
        code_emit_u8(writer, 0xF7U) != 0 ||
        code_emit_u8(writer, 0xD0U) != 0 || /* not rax */
        code_emit_reg_reg(writer, 0x21U, 64, 8, 0) != 0 ||
        code_emit_mov_imm(writer, 1, 64, X64_RFLAGS_ARITH_MASK) != 0 ||
        code_emit_reg_reg(writer, 0x21U, 64, 2, 1) != 0 ||
        code_emit_reg_reg(writer, 0x09U, 64, 8, 2) != 0 ||
        code_emit_mem_reg(writer, 0x89U, 64, 8,
                          X64_INSTANCE_OFFSET(rflags)) != 0)
        return -1;
    return 0;
}

static int code_emit_test_zf(x64_code_writer_t *writer) {
    return code_emit_u8(writer, 0x49U) ||
           code_emit_u8(writer, 0xF7U) ||
           code_emit_u8(writer, 0x84U) ||
           code_emit_u8(writer, 0x24U) ||
           code_emit_u32(writer, X64_INSTANCE_OFFSET(rflags)) ||
           code_emit_u32(writer, (uint32_t)X64_RFLAGS_ZF) ? -1 : 0;
}

static int code_emit_near_jcc(x64_code_writer_t *writer, uint8_t condition,
                              uint32_t *displacement_offset) {
    if (!displacement_offset || code_emit_u8(writer, 0x0FU) != 0 ||
        code_emit_u8(writer, condition) != 0)
        return -1;
    *displacement_offset = writer->size;
    return code_emit_u32(writer, 0);
}

static int code_emit_fault_jcc(x64_code_writer_t *writer, uint8_t condition) {
    if (!writer || writer->fault_fixup_count >=
                       DRIVER_COMPAT_X64_BLOCK_OP_MAX * 8U)
        return -1;
    uint32_t displacement_offset;
    if (code_emit_near_jcc(writer, condition, &displacement_offset) != 0)
        return -1;
    writer->fault_fixups[writer->fault_fixup_count++] = displacement_offset;
    return 0;
}

static int code_emit_reg_reg(x64_code_writer_t *writer, uint8_t opcode,
                             uint8_t width, uint8_t dst, uint8_t src) {
    uint8_t rex;
    if (dst >= 16 || src >= 16 || (width != 32 && width != 64)) return -1;
    rex = (uint8_t)(0x40U | (width == 64 ? 0x08U : 0U) |
                    (src >= 8 ? 0x04U : 0U) |
                    (dst >= 8 ? 0x01U : 0U));
    if (rex != 0x40U && code_emit_u8(writer, rex) != 0) return -1;
    if (code_emit_u8(writer, opcode) != 0 ||
        code_emit_u8(writer, (uint8_t)(0xC0U | ((src & 7U) << 3) |
                                       (dst & 7U))) != 0)
        return -1;
    return 0;
}

static int code_emit_shift_imm(x64_code_writer_t *writer, uint8_t reg,
                               uint8_t group, uint8_t amount) {
    if (reg >= 8 || (group != 4 && group != 5) || !amount || amount >= 64)
        return -1;
    if (code_emit_u8(writer, 0x48U) != 0 ||
        code_emit_u8(writer, 0xC1U) != 0 ||
        code_emit_u8(writer, (uint8_t)(0xC0U | (group << 3) | reg)) != 0 ||
        code_emit_u8(writer, amount) != 0)
        return -1;
    return 0;
}

static int code_emit_cmp_rax_imm32(x64_code_writer_t *writer,
                                   uint32_t value) {
    return code_emit_u8(writer, 0x48U) ||
           code_emit_u8(writer, 0x3DU) || /* cmp rax,imm32 */
           code_emit_u32(writer, value) ? -1 : 0;
}

static int code_emit_lea_guest_pointer(x64_code_writer_t *writer) {
    /* lea rdx,[r12+rax] where r12 is the instance/guest-image base. */
    return code_emit_u8(writer, 0x49U) ||
           code_emit_u8(writer, 0x8DU) ||
           code_emit_u8(writer, 0x14U) ||
           code_emit_u8(writer, 0x04U) ? -1 : 0;
}

static int code_emit_guest_effective_address(x64_code_writer_t *writer,
                                             const dbt_op_t *op) {
    if (op->address_flags & DBT_ADDRESS_RIP_RELATIVE) {
        if (code_emit_mov_imm(writer, 0, 64, op->next_offset) != 0)
            return -1;
    } else if (op->address_flags & DBT_ADDRESS_HAS_BASE) {
        if (code_emit_mem_reg(writer, 0x8BU, 64, 0,
                              X64_GPR_OFFSET(op->address_base)) != 0)
            return -1;
    } else if (code_emit_mov_imm(writer, 0, 64, 0) != 0) {
        return -1;
    }

    if (op->address_flags & DBT_ADDRESS_HAS_INDEX) {
        if (code_emit_mem_reg(writer, 0x8BU, 64, 1,
                              X64_GPR_OFFSET(op->address_index)) != 0)
            return -1;
        if (op->address_scale) {
            if (code_emit_reg_reg(writer, 0x89U, 64, 2, 1) != 0 ||
                code_emit_shift_imm(writer, 2, 5,
                                    (uint8_t)(64U - op->address_scale)) != 0 ||
                code_emit_reg_reg(writer, 0x85U, 64, 2, 2) != 0 ||
                code_emit_fault_jcc(writer, 0x85U) != 0 ||
                code_emit_shift_imm(writer, 1, 4, op->address_scale) != 0)
                return -1;
        }
        if (code_emit_reg_reg(writer, 0x01U, 64, 0, 1) != 0 ||
            code_emit_fault_jcc(writer, 0x82U) != 0)
            return -1;
    }

    if (op->displacement < 0) {
        uint64_t magnitude = (uint64_t)(-(op->displacement + 1)) + 1U;
        if (code_emit_mov_imm(writer, 1, 64, magnitude) != 0 ||
            code_emit_reg_reg(writer, 0x39U, 64, 0, 1) != 0 ||
            code_emit_fault_jcc(writer, 0x82U) != 0 ||
            code_emit_reg_reg(writer, 0x29U, 64, 0, 1) != 0)
            return -1;
    } else if (op->displacement > 0) {
        if (code_emit_mov_imm(writer, 1, 64,
                              (uint64_t)op->displacement) != 0 ||
            code_emit_reg_reg(writer, 0x01U, 64, 0, 1) != 0 ||
            code_emit_fault_jcc(writer, 0x82U) != 0)
            return -1;
    }
    return 0;
}

static int code_emit_guest_memory_op(
    x64_code_writer_t *writer,
    const driver_compat_x64_instance_t *instance, const dbt_op_t *op) {
    uint32_t access_bytes = op->width / 8U;
    if (instance->guest_memory_size < access_bytes) return -1;
    uint32_t last_valid_start = instance->guest_memory_size - access_bytes;
    if (code_emit_guest_effective_address(writer, op) != 0 ||
        code_emit_cmp_rax_imm32(writer, last_valid_start) != 0 ||
        code_emit_fault_jcc(writer, 0x87U) != 0)
        return -1;
    if (op->opcode == DBT_OP_STORE &&
        (code_emit_cmp_rax_imm32(
             writer, instance->code_size + instance->readonly_data_size) != 0 ||
         code_emit_fault_jcc(writer, 0x82U) != 0))
        return -1;

    if (code_emit_lea_guest_pointer(writer) != 0) return -1;
    if (op->opcode == DBT_OP_LOAD) {
        if ((op->width == 64 && code_emit_u8(writer, 0x48U) != 0) ||
            code_emit_u8(writer, 0x8BU) != 0 ||
            code_emit_u8(writer, 0x0AU) != 0 ||
            code_emit_mem_reg(writer, 0x89U, 64, 1,
                              X64_GPR_OFFSET(op->dst)) != 0)
            return -1;
    } else {
        if (code_emit_mem_reg(writer, 0x8BU, op->width, 1,
                              X64_GPR_OFFSET(op->dst)) != 0 ||
            (op->width == 64 && code_emit_u8(writer, 0x48U) != 0) ||
            code_emit_u8(writer, 0x89U) != 0 ||
            code_emit_u8(writer, 0x0AU) != 0)
            return -1;
    }
    return code_emit_store_imm32(writer, X64_INSTANCE_OFFSET(rip),
                                 op->next_offset);
}

static int code_patch_rel32(x64_code_writer_t *writer,
                            uint32_t displacement_offset,
                            uint32_t target_offset) {
    int64_t displacement = (int64_t)target_offset -
                           ((int64_t)displacement_offset + 4);
    uint32_t encoded;
    if (!writer || displacement_offset > writer->size ||
        writer->size - displacement_offset < 4U ||
        displacement < INT32_MIN || displacement > INT32_MAX)
        return -1;
    encoded = (uint32_t)(int32_t)displacement;
    for (uint32_t i = 0; i < 4; ++i)
        writer->bytes[displacement_offset + i] =
            (uint8_t)(encoded >> (i * 8U));
    return 0;
}

static int code_emit_return(x64_code_writer_t *writer, uint32_t result) {
    return code_emit_mov_imm(writer, 0, 32, result) ||
           code_emit_u8(writer, 0x41U) ||
           code_emit_u8(writer, 0x5CU) || /* pop r12 */
           code_emit_u8(writer, 0xC3U) ? -1 : 0;
}

static int codegen_op_supported(const dbt_op_t *op) {
    if (!op) return 0;
    switch ((dbt_opcode_t)op->opcode) {
    case DBT_OP_NOP:
    case DBT_OP_JMP:
    case DBT_OP_JZ:
    case DBT_OP_JNZ:
        return 1;
    case DBT_OP_MOV_IMM:
        return op->dst < 8 && (op->width == 32 || op->width == 64);
    case DBT_OP_MOV_REG:
    case DBT_OP_ADD:
    case DBT_OP_SUB:
    case DBT_OP_OR:
    case DBT_OP_AND:
    case DBT_OP_XOR:
    case DBT_OP_CMP:
    case DBT_OP_TEST:
        return !op->has_memory &&
               !(op->opcode == DBT_OP_TEST && op->immediate_source) &&
               op->dst < 8 && op->src < 8 &&
               (op->width == 32 || op->width == 64);
    case DBT_OP_LOAD:
    case DBT_OP_STORE:
        return op->has_memory && op->dst < 8 &&
               (op->width == 32 || op->width == 64) &&
               !(op->address_flags & (uint8_t)~(DBT_ADDRESS_HAS_BASE |
                                                DBT_ADDRESS_HAS_INDEX |
                                                DBT_ADDRESS_RIP_RELATIVE)) &&
               !((op->address_flags & DBT_ADDRESS_HAS_BASE) &&
                 (op->address_flags & DBT_ADDRESS_RIP_RELATIVE)) &&
               (!(op->address_flags & DBT_ADDRESS_HAS_BASE) ||
                op->address_base < 8) &&
               (!(op->address_flags & DBT_ADDRESS_HAS_INDEX) ||
                (op->address_index < 8 && op->address_scale <= 3));
    default:
        return 0;
    }
}

static int code_emit_op(x64_code_writer_t *writer,
                        const driver_compat_x64_instance_t *instance,
                        const dbt_op_t *op) {
    uint32_t destination = X64_GPR_OFFSET(op->dst);
    uint32_t source = X64_GPR_OFFSET(op->src);
    if (code_emit_sub_fuel(writer, 1) != 0 ||
        code_emit_add_executed(writer, 1) != 0 ||
        code_emit_add_virtual_tsc(writer, 1) != 0)
        return -1;
    switch ((dbt_opcode_t)op->opcode) {
    case DBT_OP_NOP:
        return code_emit_store_imm32(writer, X64_INSTANCE_OFFSET(rip),
                                     op->next_offset);
    case DBT_OP_MOV_IMM:
        if (code_emit_mov_imm(writer, 0, op->width, op->immediate) != 0 ||
            code_emit_mem_reg(writer, 0x89U, 64, 0, destination) != 0)
            return -1;
        break;
    case DBT_OP_MOV_REG:
        if (code_emit_mem_reg(writer, 0x8BU, op->width, 0, source) != 0 ||
            code_emit_mem_reg(writer, 0x89U, 64, 0, destination) != 0)
            return -1;
        break;
    case DBT_OP_ADD:
    case DBT_OP_SUB:
    case DBT_OP_OR:
    case DBT_OP_AND:
    case DBT_OP_XOR:
    case DBT_OP_CMP:
    case DBT_OP_TEST: {
        uint8_t opcode = op->opcode == DBT_OP_ADD ? 0x01U :
                         op->opcode == DBT_OP_SUB ? 0x29U :
                         op->opcode == DBT_OP_OR ? 0x09U :
                         op->opcode == DBT_OP_AND ? 0x21U :
                         op->opcode == DBT_OP_XOR ? 0x31U :
                         op->opcode == DBT_OP_CMP ? 0x39U : 0x85U;
        if (code_emit_mem_reg(writer, 0x8BU, op->width, 0, destination) != 0 ||
            code_emit_mem_reg(writer, 0x8BU, op->width, 1, source) != 0 ||
            code_emit_alu(writer, opcode, op->width) != 0)
            return -1;
        if (op->opcode != DBT_OP_CMP && op->opcode != DBT_OP_TEST &&
            code_emit_mem_reg(writer, 0x89U, 64, 0, destination) != 0)
            return -1;
        if (code_emit_update_flags(writer) != 0) return -1;
        break;
    }
    case DBT_OP_JMP:
        if (code_emit_store_imm32(writer, X64_INSTANCE_OFFSET(rip),
                                  op->target_offset) != 0)
            return -1;
        return code_emit_return(writer, DRIVER_COMPAT_X64_STEP_BLOCK);
    case DBT_OP_JZ:
    case DBT_OP_JNZ:
        if (code_emit_test_zf(writer) != 0 ||
            code_emit_mov_imm(writer, 0, 32, op->next_offset) != 0 ||
            code_emit_mov_imm(writer, 1, 32, op->target_offset) != 0 ||
            code_emit_u8(writer, 0x0FU) != 0 ||
            code_emit_u8(writer, op->opcode == DBT_OP_JZ ? 0x44U : 0x45U) != 0 ||
            code_emit_u8(writer, 0xC1U) != 0 ||
            code_emit_mem_reg(writer, 0x89U, 32, 0,
                              X64_INSTANCE_OFFSET(rip)) != 0)
            return -1;
        return code_emit_return(writer, DRIVER_COMPAT_X64_STEP_BLOCK);
    case DBT_OP_LOAD:
    case DBT_OP_STORE:
        return code_emit_guest_memory_op(writer, instance, op);
    default:
        return -1;
    }
    return code_emit_store_imm32(writer, X64_INSTANCE_OFFSET(rip),
                                 op->next_offset);
}

int driver_compat_x64_compile_block(
    const driver_compat_x64_instance_t *instance, uint8_t *output,
    uint32_t output_capacity, uint32_t *output_size) {
    dbt_block_t block;
    x64_code_writer_t writer;
    uint32_t bad_state_displacement;
    uint32_t bad_rip_displacement;
    uint32_t fuel_displacement;
    uint32_t bad_state_offset;
    uint32_t fuel_offset;
    uint32_t memory_fault_offset;
    uint32_t writer_capacity;
    uintptr_t output_begin;
    uintptr_t instance_begin;

    if (output_size) *output_size = 0;
    if (!instance || !output || !output_size ||
        output_capacity == 0 || instance->state != DRIVER_COMPAT_X64_RUNNING ||
        instance->mapped_memory_layout ||
        instance->external_guest_memory ||
        instance->external_instruction_boundaries ||
        instance->mmio_ever_mapped ||
        instance->alias_ever_mapped ||
        instance->external_memory_ever_mapped ||
        instance->code_size == 0 ||
        instance->code_size > DRIVER_COMPAT_X64_CODE_MAX ||
        instance->data_size > DRIVER_COMPAT_X64_DATA_MAX ||
        instance->guest_memory_size != guest_stack_base(instance) +
                                           DRIVER_COMPAT_X64_STACK_SIZE ||
        instance->rip >= instance->code_size ||
        translate_block(instance, &block) != 0 || block.count > UINT8_MAX)
        return -1;
    writer_capacity = output_capacity < DRIVER_COMPAT_X64_NATIVE_BLOCK_MAX
        ? output_capacity : DRIVER_COMPAT_X64_NATIVE_BLOCK_MAX;
    output_begin = (uintptr_t)output;
    instance_begin = (uintptr_t)instance;
    if (writer_capacity > UINTPTR_MAX - output_begin ||
        sizeof(*instance) > UINTPTR_MAX - instance_begin ||
        (output_begin < instance_begin + sizeof(*instance) &&
         instance_begin < output_begin + writer_capacity))
        return -1;
    for (uint32_t i = 0; i < block.count; ++i) {
        const dbt_op_t *op = &block.ops[i];
        if (op->atomic_memory || !codegen_op_supported(op) ||
            op->next_offset > instance->code_size ||
            ((op->opcode == DBT_OP_LOAD || op->opcode == DBT_OP_STORE) &&
             instance->guest_memory_size < op->width / 8U) ||
            (is_branch(op->opcode) &&
             (op->target_offset >= instance->code_size ||
              !boundary_get(instance, op->target_offset))))
            return -1;
    }

    writer = (x64_code_writer_t){
        .bytes = output,
        .capacity = writer_capacity,
        .size = 0,
        .fault_fixup_count = 0,
    };
    if (code_emit_u8(&writer, 0x41U) != 0 ||
        code_emit_u8(&writer, 0x54U) != 0 || /* push r12 */
        code_emit_u8(&writer, 0x49U) != 0 ||
        code_emit_u8(&writer, 0x89U) != 0 ||
        code_emit_u8(&writer, 0xFCU) != 0 || /* mov r12,rdi */
        code_emit_cmp_state(&writer, DRIVER_COMPAT_X64_RUNNING) != 0 ||
        code_emit_near_jcc(&writer, 0x85U, &bad_state_displacement) != 0 ||
        code_emit_cmp_rip(&writer, instance->rip) != 0 ||
        code_emit_near_jcc(&writer, 0x85U, &bad_rip_displacement) != 0 ||
        code_emit_cmp_fuel(&writer, (uint8_t)block.count) != 0 ||
        code_emit_near_jcc(&writer, 0x82U, &fuel_displacement) != 0)
        return -1;

    for (uint32_t i = 0; i < block.count; ++i)
        if (code_emit_op(&writer, instance, &block.ops[i]) != 0) return -1;
    if (code_emit_return(&writer, DRIVER_COMPAT_X64_STEP_BLOCK) != 0)
        return -1;

    bad_state_offset = writer.size;
    if (code_emit_return(&writer, DRIVER_COMPAT_X64_STEP_BAD_STATE) != 0)
        return -1;
    fuel_offset = writer.size;
    if (code_emit_store_imm8(&writer, X64_INSTANCE_OFFSET(fault),
                             DRIVER_COMPAT_X64_FAULT_FUEL_EXHAUSTED) != 0 ||
        code_emit_store_imm8(&writer, X64_INSTANCE_OFFSET(state),
                             DRIVER_COMPAT_X64_FAULTED) != 0 ||
        code_emit_return(&writer, DRIVER_COMPAT_X64_STEP_FAULTED) != 0)
        return -1;
    memory_fault_offset = writer.size;
    if (code_emit_store_imm8(&writer, X64_INSTANCE_OFFSET(fault),
                             DRIVER_COMPAT_X64_FAULT_MEMORY_ACCESS) != 0 ||
        code_emit_store_imm8(&writer, X64_INSTANCE_OFFSET(state),
                             DRIVER_COMPAT_X64_FAULTED) != 0 ||
        code_emit_return(&writer, DRIVER_COMPAT_X64_STEP_FAULTED) != 0 ||
        code_patch_rel32(&writer, bad_state_displacement,
                         bad_state_offset) != 0 ||
        code_patch_rel32(&writer, bad_rip_displacement,
                         bad_state_offset) != 0 ||
        code_patch_rel32(&writer, fuel_displacement, fuel_offset) != 0)
        return -1;
    for (uint32_t i = 0; i < writer.fault_fixup_count; ++i)
        if (code_patch_rel32(&writer, writer.fault_fixups[i],
                             memory_fault_offset) != 0)
            return -1;

    *output_size = writer.size;
    return 0;
}
#else
int driver_compat_x64_compile_block(
    const driver_compat_x64_instance_t *instance, uint8_t *output,
    uint32_t output_capacity, uint32_t *output_size) {
    (void)instance;
    (void)output;
    (void)output_capacity;
    if (output_size) *output_size = 0;
    return -1;
}
#endif
