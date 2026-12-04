#include "fdt.h"

#include <libfdt.h>

#include "../../string.h"

#define FDT_HEADER_SIZE 40U
#define FDT_VERSION 17U
#define FDT_MAX_DEPTH 64U
#define FDT_MAX_TOKENS 262144U
#define FDT_MAX_RESERVATIONS 4096U
#define FDT_MAX_NAME_BYTES 255U

typedef struct {
    uint32_t magic;
    uint32_t total_size;
    uint32_t struct_offset;
    uint32_t strings_offset;
    uint32_t reserve_offset;
    uint32_t version;
    uint32_t last_compatible;
    uint32_t boot_cpu;
    uint32_t strings_size;
    uint32_t struct_size;
} fdt_header_t;

static uint32_t fdt_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t fdt_be64(const uint8_t *p) {
    return ((uint64_t)fdt_be32(p) << 32) | fdt_be32(p + 4);
}

static int fdt_range(uint32_t total, uint32_t offset, uint32_t size) {
    return offset <= total && size <= total - offset;
}

static int fdt_overlap(uint32_t a, uint32_t a_size,
                       uint32_t b, uint32_t b_size) {
    return a < b + b_size && b < a + a_size;
}

static int fdt_find_nul(const uint8_t *bytes, uint32_t size,
                        uint32_t start, uint32_t *end) {
    if (start >= size) return -1;
    uint32_t limit = size - start > FDT_MAX_NAME_BYTES + 1U
                         ? start + FDT_MAX_NAME_BYTES + 1U
                         : size;
    for (uint32_t i = start; i < limit; ++i) {
        if (bytes[i] == 0) {
            *end = i;
            return 0;
        }
    }
    return -1;
}

int fdt_next_token(const fdt_view_t *view, uint32_t *cursor,
                   fdt_token_t *token) {
    if (!view || !cursor || !token || *cursor > view->struct_size)
        return -1;
    if (*cursor == view->struct_size) return 0;
    if (view->struct_size - *cursor < 4U) return -1;

    const uint8_t *block = view->blob + view->struct_offset;
    uint32_t pos = *cursor;
    uint32_t raw = fdt_be32(block + pos);
    pos += 4;
    token->type = (fdt_token_type_t)raw;
    token->name = 0;
    token->value = 0;
    token->value_size = 0;

    if (raw == FDT_BEGIN_NODE) {
        uint32_t nul;
        if (fdt_find_nul(block, view->struct_size, pos, &nul) != 0)
            return -1;
        token->name = (const char *)(block + pos);
        uint32_t after_name = nul + 1U;
        if (after_name > UINT32_MAX - 3U) return -1;
        pos = (after_name + 3U) & ~3U;
        if (pos > view->struct_size) return -1;
    } else if (raw == FDT_PROP) {
        if (view->struct_size - pos < 8U) return -1;
        uint32_t value_size = fdt_be32(block + pos);
        uint32_t name_offset = fdt_be32(block + pos + 4U);
        pos += 8U;
        if (name_offset >= view->strings_size ||
            value_size > view->struct_size - pos) return -1;
        uint32_t name_end;
        const uint8_t *strings = view->blob + view->strings_offset;
        if (fdt_find_nul(strings, view->strings_size, name_offset,
                         &name_end) != 0) return -1;
        token->name = (const char *)(strings + name_offset);
        token->value = block + pos;
        token->value_size = value_size;
        uint32_t after_value = pos + value_size;
        if (after_value > UINT32_MAX - 3U) return -1;
        pos = (after_value + 3U) & ~3U;
        if (pos > view->struct_size) return -1;
    } else if (raw != FDT_END_NODE && raw != FDT_NOP && raw != FDT_END) {
        return -1;
    }

    *cursor = pos;
    return 1;
}

static int fdt_validate_structure(const fdt_view_t *view) {
    uint32_t cursor = 0;
    uint32_t depth = 0;
    uint32_t token_count = 0;
    uint8_t child_seen[FDT_MAX_DEPTH] = {0};
    int root_seen = 0;
    int ended = 0;
    fdt_token_t token;
    for (;;) {
        if (token_count++ >= FDT_MAX_TOKENS) return -1;
        int rc = fdt_next_token(view, &cursor, &token);
        if (rc <= 0) return -1;
        switch (token.type) {
        case FDT_TOKEN_BEGIN_NODE:
            if (ended || depth >= FDT_MAX_DEPTH) return -1;
            if (depth == 0) {
                if (root_seen || !token.name || token.name[0] != '\0')
                    return -1;
                root_seen = 1;
            } else {
                child_seen[depth - 1U] = 1;
            }
            child_seen[depth] = 0;
            depth++;
            break;
        case FDT_TOKEN_END_NODE:
            if (ended || depth == 0) return -1;
            depth--;
            break;
        case FDT_TOKEN_PROPERTY:
            if (ended || depth == 0 || !token.name ||
                child_seen[depth - 1U]) return -1;
            break;
        case FDT_TOKEN_NOP:
            if (ended) return -1;
            break;
        case FDT_TOKEN_END:
            if (!root_seen || depth != 0 || ended ||
                cursor != view->struct_size) return -1;
            ended = 1;
            return 0;
        default:
            return -1;
        }
    }
}

static int fdt_string_equal(const char *string, const char *expected) {
    if (!string || !expected) return 0;
    uint32_t i = 0;
    while (string[i] && expected[i] && string[i] == expected[i]) ++i;
    return string[i] == '\0' && expected[i] == '\0';
}

static int fdt_compatible_has(const void *raw, uint32_t size,
                              const char *expected) {
    const uint8_t *value = raw;
    uint32_t offset = 0;
    int found = 0;
    while (offset < size) {
        uint32_t end;
        if (fdt_find_nul(value, size, offset, &end) != 0 || end == offset)
            return 0;
        if (fdt_string_equal((const char *)(value + offset), expected))
            found = 1;
        offset = end + 1U;
    }
    return found;
}

int fdt_root_compatible_has(const fdt_view_t *view, const char *compatible) {
    if (!view || !compatible || !compatible[0]) return -1;
    uint32_t cursor = 0;
    uint32_t depth = 0;
    uint32_t token_count = 0;
    int found = 0;
    int compatible_seen = 0;
    fdt_token_t token;
    for (;;) {
        if (token_count++ >= FDT_MAX_TOKENS) return -1;
        int rc = fdt_next_token(view, &cursor, &token);
        if (rc <= 0) return -1;
        if (token.type == FDT_TOKEN_BEGIN_NODE) {
            ++depth;
        } else if (token.type == FDT_TOKEN_END_NODE) {
            if (!depth) return -1;
            --depth;
        } else if (token.type == FDT_TOKEN_PROPERTY && depth == 1U &&
                   fdt_string_equal(token.name, "compatible")) {
            if (compatible_seen) return -1;
            compatible_seen = 1;
            found = fdt_compatible_has(token.value, token.value_size,
                                       compatible);
        } else if (token.type == FDT_TOKEN_END) {
            return depth == 0U ? found : -1;
        }
    }
}

static int fdt_node_status_enabled(const uint8_t *value, uint32_t size,
                                   int present) {
    if (!present) return 1;
    if (!value || !size) return -1;
    uint32_t end;
    if (fdt_find_nul(value, size, 0, &end) != 0 || end + 1U != size)
        return -1;
    const char *status = (const char *)value;
    if (fdt_string_equal(status, "okay")) return 1;
    if (fdt_string_equal(status, "disabled") ||
        fdt_string_equal(status, "reserved") ||
        fdt_string_equal(status, "fail")) return 0;
    if (end > 5U && memcmp(status, "fail-", 5U) == 0) return 0;
    return -1;
}

static int fdt_read_cell_number(const uint8_t *value, uint32_t cells,
                                uint64_t *number) {
    if (!value || !number || (cells != 1U && cells != 2U)) return -1;
    uint64_t result = fdt_be32(value);
    if (cells == 2U) result = (result << 32) | fdt_be32(value + 4U);
    *number = result;
    return 0;
}

static int fdt_parse_gic_reg(const uint8_t *value, uint32_t size,
                            uint32_t address_cells, uint32_t size_cells,
                            fdt_gicv2_regs_t *regs) {
    if (!value || !regs || address_cells > 2U || !address_cells ||
        size_cells > 2U || !size_cells) return -1;
    uint32_t tuple_cells = address_cells + size_cells;
    /* Parse the GIC distributor and CPU-interface tuples. Each cell is four
     * bytes, so the first two tuples occupy tuple_cells * 8 bytes total. */
    if (tuple_cells > UINT32_MAX / 8U || size < tuple_cells * 8U)
        return -1;
    if (fdt_read_cell_number(value, address_cells,
                             &regs->distributor_base) != 0 ||
        fdt_read_cell_number(value + address_cells * 4U, size_cells,
                             &regs->distributor_size) != 0 ||
        fdt_read_cell_number(value + tuple_cells * 4U, address_cells,
                             &regs->cpu_interface_base) != 0 ||
        fdt_read_cell_number(value + (tuple_cells + address_cells) * 4U,
                             size_cells, &regs->cpu_interface_size) != 0)
        return -1;
    if (!regs->distributor_base || !regs->cpu_interface_base ||
        regs->distributor_size < 0x1000ULL ||
        regs->cpu_interface_size < 0x1000ULL ||
        regs->distributor_size > FDT_MMIO_REGION_MAX_SIZE ||
        regs->cpu_interface_size > FDT_MMIO_REGION_MAX_SIZE ||
        regs->distributor_base > UINT64_MAX - regs->distributor_size ||
        regs->cpu_interface_base > UINT64_MAX - regs->cpu_interface_size)
        return -1;
    uint64_t distributor_end = regs->distributor_base +
                               regs->distributor_size;
    uint64_t cpu_interface_end = regs->cpu_interface_base +
                                 regs->cpu_interface_size;
    if (regs->distributor_base < cpu_interface_end &&
        regs->cpu_interface_base < distributor_end) return -1;
    return 0;
}

static int fdt_count_phandle(const fdt_view_t *view, uint32_t expected,
                            uint32_t *count_out) {
    uint32_t phandle[FDT_MAX_DEPTH] = {0};
    uint32_t linux_phandle[FDT_MAX_DEPTH] = {0};
    uint8_t phandle_seen[FDT_MAX_DEPTH] = {0};
    uint8_t linux_phandle_seen[FDT_MAX_DEPTH] = {0};
    uint32_t count = 0, depth = 0, cursor = 0, token_count = 0;
    fdt_token_t token;
    for (;;) {
        if (token_count++ >= FDT_MAX_TOKENS) return -1;
        int rc = fdt_next_token(view, &cursor, &token);
        if (rc < 0) return -1;
        if (rc == 0) break;
        if (token.type == FDT_TOKEN_BEGIN_NODE) {
            if (depth >= FDT_MAX_DEPTH) return -1;
            phandle[depth] = linux_phandle[depth] = 0;
            phandle_seen[depth] = linux_phandle_seen[depth] = 0;
            depth++;
        } else if (token.type == FDT_TOKEN_PROPERTY && depth) {
            uint32_t slot = depth - 1U;
            if (fdt_string_equal(token.name, "phandle")) {
                if (phandle_seen[slot] || token.value_size != 4U)
                    return -1;
                phandle_seen[slot] = 1;
                phandle[slot] = fdt_be32(token.value);
                if (!phandle[slot]) return -1;
            } else if (fdt_string_equal(token.name, "linux,phandle")) {
                if (linux_phandle_seen[slot] || token.value_size != 4U)
                    return -1;
                linux_phandle_seen[slot] = 1;
                linux_phandle[slot] = fdt_be32(token.value);
                if (!linux_phandle[slot]) return -1;
            }
        } else if (token.type == FDT_TOKEN_END_NODE) {
            if (!depth) return -1;
            uint32_t slot = --depth;
            if (phandle_seen[slot] && linux_phandle_seen[slot] &&
                phandle[slot] != linux_phandle[slot]) return -1;
            uint32_t value = phandle_seen[slot] ? phandle[slot]
                                                : linux_phandle[slot];
            if (value == expected && ++count > 1U) return -1;
        }
    }
    *count_out = count;
    return 0;
}

int fdt_find_unique_smmuv3_phandle(const fdt_view_t *view,
                                   uint32_t *phandle_out) {
    if (!view || !phandle_out) return -1;
    uint32_t phandle = 0, linux_phandle = 0;
    uint32_t status_size = 0;
    const uint8_t *status = 0;
    uint8_t phandle_seen = 0, linux_phandle_seen = 0;
    uint8_t status_seen = 0, compatible_seen = 0;
    int compatible = 0, found = 0;
    uint32_t depth = 0, cursor = 0, token_count = 0, candidate = 0;
    fdt_token_t token;

    for (;;) {
        if (token_count++ >= FDT_MAX_TOKENS) return -1;
        int rc = fdt_next_token(view, &cursor, &token);
        if (rc < 0) return -1;
        if (rc == 0) break;
        if (token.type == FDT_TOKEN_BEGIN_NODE) {
            if (depth == 1U) {
                phandle = linux_phandle = 0;
                status = 0;
                status_size = 0;
                phandle_seen = linux_phandle_seen = status_seen = 0;
                compatible_seen = 0;
                compatible = 0;
            }
            depth++;
        } else if (token.type == FDT_TOKEN_PROPERTY && depth == 2U) {
            if (fdt_string_equal(token.name, "compatible")) {
                if (compatible_seen) return -1;
                compatible_seen = 1;
                compatible = fdt_compatible_has(
                    token.value, token.value_size, "arm,smmu-v3");
            } else if (fdt_string_equal(token.name, "status")) {
                if (status_seen) return -1;
                status_seen = 1;
                status = token.value;
                status_size = token.value_size;
            } else if (fdt_string_equal(token.name, "phandle")) {
                if (phandle_seen || token.value_size != 4U) return -1;
                phandle_seen = 1;
                phandle = fdt_be32(token.value);
                if (!phandle) return -1;
            } else if (fdt_string_equal(token.name, "linux,phandle")) {
                if (linux_phandle_seen || token.value_size != 4U)
                    return -1;
                linux_phandle_seen = 1;
                linux_phandle = fdt_be32(token.value);
                if (!linux_phandle) return -1;
            }
        } else if (token.type == FDT_TOKEN_END_NODE) {
            if (!depth) return -1;
            if (depth == 2U && compatible) {
                int enabled = fdt_node_status_enabled(
                    status, status_size, status_seen);
                if (enabled < 0 ||
                    (phandle_seen && linux_phandle_seen &&
                     phandle != linux_phandle))
                    return -1;
                if (enabled) {
                    uint32_t node_phandle = phandle_seen
                        ? phandle : linux_phandle;
                    if (!node_phandle || found) return -1;
                    candidate = node_phandle;
                    found = 1;
                }
            }
            depth--;
        }
    }
    if (depth || !found) return -1;
    uint32_t matches = 0;
    if (fdt_count_phandle(view, candidate, &matches) != 0 || matches != 1U)
        return -1;
    *phandle_out = candidate;
    return 0;
}

int fdt_find_gicv2_regs(const fdt_view_t *view, fdt_gicv2_regs_t *regs) {
    if (!view || !regs) return -1;
    regs->interrupt_phandle = 0;
    regs->interrupt_cells = 0;
    regs->interrupt_address_cells = 0;
    regs->root_interrupt_parent = 0;
    uint32_t address_cells = 2U;
    uint32_t size_cells = 1U;
    uint32_t reg_size = 0;
    const uint8_t *reg = 0;
    int compatible = 0;
    int compatible_seen = 0;
    int status_seen = 0;
    const uint8_t *status = 0;
    uint32_t status_size = 0;
    int address_cells_seen = 0;
    int size_cells_seen = 0;
    int root_interrupt_parent_seen = 0;
    int gic_phandle_seen = 0;
    int gic_linux_phandle_seen = 0;
    int gic_interrupt_cells_seen = 0;
    int gic_address_cells_seen = 0;
    uint32_t gic_phandle = 0;
    uint32_t gic_linux_phandle = 0;
    uint32_t gic_interrupt_cells = 0;
    uint32_t gic_address_cells = 0;
    int have_reg = 0;
    int found = 0;
    uint32_t depth = 0;
    uint32_t cursor = 0;
    uint32_t token_count = 0;
    fdt_token_t token;

    for (;;) {
        if (token_count++ >= FDT_MAX_TOKENS) return -1;
        int rc = fdt_next_token(view, &cursor, &token);
        if (rc < 0) return -1;
        if (rc == 0) break;
        if (token.type == FDT_TOKEN_BEGIN_NODE) {
            if (depth == 1U) {
                gic_phandle_seen = 0;
                gic_linux_phandle_seen = 0;
                gic_interrupt_cells_seen = 0;
                gic_address_cells_seen = 0;
                gic_phandle = 0;
                gic_linux_phandle = 0;
                gic_interrupt_cells = 0;
                gic_address_cells = 0;
                compatible = 0;
                compatible_seen = 0;
                status_seen = 0;
                status = 0;
                status_size = 0;
                have_reg = 0;
                reg = 0;
                reg_size = 0;
            }
            depth++;
            continue;
        }
        if (token.type == FDT_TOKEN_PROPERTY) {
            if (depth == 1U) {
                if (fdt_string_equal(token.name, "#address-cells")) {
                    if (address_cells_seen || token.value_size != 4U)
                        return -1;
                    address_cells_seen = 1;
                    address_cells = fdt_be32(token.value);
                } else if (fdt_string_equal(token.name, "#size-cells")) {
                    if (size_cells_seen || token.value_size != 4U) return -1;
                    size_cells_seen = 1;
                    size_cells = fdt_be32(token.value);
                } else if (fdt_string_equal(token.name, "interrupt-parent")) {
                    if (root_interrupt_parent_seen || token.value_size != 4U)
                        return -1;
                    root_interrupt_parent_seen = 1;
                    regs->root_interrupt_parent = fdt_be32(token.value);
                }
            } else if (depth == 2U) {
                if (fdt_string_equal(token.name, "compatible")) {
                    if (compatible_seen) return -1;
                    compatible_seen = 1;
                    compatible =
                        fdt_compatible_has(token.value, token.value_size,
                                           "arm,gic-400") ||
                        fdt_compatible_has(token.value, token.value_size,
                                           "arm,cortex-a15-gic") ||
                        fdt_compatible_has(token.value, token.value_size,
                                           "arm,gic-v2");
                } else if (fdt_string_equal(token.name, "status")) {
                    if (status_seen) return -1;
                    status_seen = 1;
                    status = token.value;
                    status_size = token.value_size;
                } else if (fdt_string_equal(token.name, "reg")) {
                    if (have_reg) return -1;
                    have_reg = 1;
                    reg = token.value;
                    reg_size = token.value_size;
                } else if (fdt_string_equal(token.name, "phandle")) {
                    if (gic_phandle_seen || token.value_size != 4U)
                        return -1;
                    gic_phandle_seen = 1;
                    gic_phandle = fdt_be32(token.value);
                } else if (fdt_string_equal(token.name, "linux,phandle")) {
                    if (gic_linux_phandle_seen || token.value_size != 4U)
                        return -1;
                    gic_linux_phandle_seen = 1;
                    gic_linux_phandle = fdt_be32(token.value);
                } else if (fdt_string_equal(token.name, "#interrupt-cells")) {
                    if (gic_interrupt_cells_seen || token.value_size != 4U)
                        return -1;
                    gic_interrupt_cells_seen = 1;
                    gic_interrupt_cells = fdt_be32(token.value);
                } else if (fdt_string_equal(token.name, "#address-cells")) {
                    if (gic_address_cells_seen || token.value_size != 4U)
                        return -1;
                    gic_address_cells_seen = 1;
                    gic_address_cells = fdt_be32(token.value);
                }
            }
            continue;
        }
        if (token.type == FDT_TOKEN_END_NODE) {
            if (depth == 2U && compatible) {
                int enabled = fdt_node_status_enabled(status, status_size,
                                                     status_seen);
                if (enabled < 0) return -1;
                if (enabled && (found || !have_reg ||
                    fdt_parse_gic_reg(reg, reg_size, address_cells,
                                      size_cells, regs) != 0)) return -1;
                if (enabled) {
                    if ((gic_phandle_seen && !gic_phandle) ||
                        (gic_linux_phandle_seen && !gic_linux_phandle) ||
                        (gic_phandle_seen && gic_linux_phandle_seen &&
                         gic_phandle != gic_linux_phandle)) return -1;
                    regs->interrupt_phandle = gic_phandle_seen
                        ? gic_phandle : gic_linux_phandle;
                    regs->interrupt_cells = gic_interrupt_cells_seen
                        ? gic_interrupt_cells : 0;
                    regs->interrupt_address_cells =
                        gic_address_cells_seen ? gic_address_cells : 0;
                    found = 1;
                }
            }
            if (!depth) return -1;
            depth--;
        }
    }
    if (!found) return -1;
    if (regs->interrupt_phandle) {
        uint32_t count = 0;
        if (fdt_count_phandle(view, regs->interrupt_phandle, &count) != 0 ||
            count != 1U) return -1;
    }
    return 0;
}

static int fdt_find_root_mmio_compatible_match(
    const fdt_view_t *view, const char *expected_compatible,
    uint32_t match_index, uint64_t min_size, int require_unique,
    fdt_mmio_region_t *region) {
    if (!view || !expected_compatible || !expected_compatible[0] || !region)
        return -1;
    uint32_t address_cells = 2U;
    uint32_t size_cells = 1U;
    int address_cells_seen = 0;
    int size_cells_seen = 0;
    int compatible = 0;
    int compatible_seen = 0;
    int status_seen = 0;
    const uint8_t *status = 0;
    uint32_t status_size = 0;
    int have_reg = 0;
    uint32_t matches = 0;
    int found = 0;
    const uint8_t *reg = 0;
    uint32_t reg_size = 0;
    uint32_t depth = 0;
    uint32_t cursor = 0;
    uint32_t token_count = 0;
    fdt_token_t token;

    for (;;) {
        if (token_count++ >= FDT_MAX_TOKENS) return -1;
        int rc = fdt_next_token(view, &cursor, &token);
        if (rc < 0) return -1;
        if (rc == 0) break;
        if (token.type == FDT_TOKEN_BEGIN_NODE) {
            if (depth == 1U) {
                compatible = 0;
                compatible_seen = 0;
                status_seen = 0;
                status = 0;
                status_size = 0;
                have_reg = 0;
                reg = 0;
                reg_size = 0;
            }
            depth++;
            continue;
        }
        if (token.type == FDT_TOKEN_PROPERTY) {
            if (depth == 1U) {
                if (fdt_string_equal(token.name, "#address-cells")) {
                    if (address_cells_seen || token.value_size != 4U)
                        return -1;
                    address_cells_seen = 1;
                    address_cells = fdt_be32(token.value);
                } else if (fdt_string_equal(token.name, "#size-cells")) {
                    if (size_cells_seen || token.value_size != 4U) return -1;
                    size_cells_seen = 1;
                    size_cells = fdt_be32(token.value);
                }
            } else if (depth == 2U) {
                if (fdt_string_equal(token.name, "compatible")) {
                    if (compatible_seen) return -1;
                    compatible_seen = 1;
                    compatible = fdt_compatible_has(
                        token.value, token.value_size, expected_compatible);
                } else if (fdt_string_equal(token.name, "status")) {
                    if (status_seen) return -1;
                    status_seen = 1;
                    status = token.value;
                    status_size = token.value_size;
                } else if (fdt_string_equal(token.name, "reg")) {
                    if (have_reg) return -1;
                    have_reg = 1;
                    reg = token.value;
                    reg_size = token.value_size;
                }
            }
            continue;
        }
        if (token.type == FDT_TOKEN_END_NODE) {
            if (depth == 2U && compatible) {
                int enabled = fdt_node_status_enabled(status, status_size,
                                                     status_seen);
                if (enabled < 0) return -1;
                if (enabled) {
                    uint32_t cells = address_cells + size_cells;
                    if (!have_reg || address_cells == 0U ||
                        address_cells > 2U || size_cells == 0U ||
                        size_cells > 2U || reg_size != cells * 4U)
                        return -1;
                    fdt_mmio_region_t candidate;
                    if (fdt_read_cell_number(reg, address_cells,
                                             &candidate.base) != 0 ||
                        fdt_read_cell_number(reg + address_cells * 4U,
                                             size_cells, &candidate.size) != 0 ||
                        !candidate.base || candidate.size < min_size ||
                        !candidate.size ||
                        candidate.size > FDT_MMIO_REGION_MAX_SIZE ||
                        candidate.base > UINT64_MAX - candidate.size)
                        return -1;
                    if (matches == match_index) {
                        *region = candidate;
                        found = 1;
                    }
                    matches++;
                    if (require_unique && matches > 1U) return -1;
                }
            }
            if (!depth) return -1;
            depth--;
        }
    }
    return found && (!require_unique || matches == 1U) ? 0 : -1;
}

int fdt_find_root_mmio_compatible(const fdt_view_t *view,
                                  const char *expected_compatible,
                                  fdt_mmio_region_t *region) {
    return fdt_find_root_mmio_compatible_match(
        view, expected_compatible, 0U, 0x1000ULL, 1, region);
}

int fdt_find_root_mmio_compatible_at(const fdt_view_t *view,
                                     const char *expected_compatible,
                                     uint32_t match_index,
                                     uint64_t min_size,
                                     fdt_mmio_region_t *region) {
    return fdt_find_root_mmio_compatible_match(
        view, expected_compatible, match_index, min_size, 0, region);
}

int fdt_find_pci_host_ecam(const fdt_view_t *view, fdt_pci_ecam_t *ecam) {
    const uint64_t bus_window_size = 1ULL << 20;
    const uint64_t maximum_window_size = 256ULL * bus_window_size;
    if (!view || !ecam) return -1;

    uint32_t root_address_cells = 2U, root_size_cells = 1U;
    int root_address_cells_seen = 0, root_size_cells_seen = 0;
    int root_dma_coherent_seen = 0, root_dma_noncoherent_seen = 0;
    int compatible_seen = 0, compatible = 0;
    int reg_seen = 0, bus_range_seen = 0, status_seen = 0;
    int domain_seen = 0, dma_coherent_seen = 0;
    int dma_noncoherent_seen = 0;
    const uint8_t *reg = 0, *bus_range = 0, *status = 0;
    uint32_t reg_size = 0, bus_range_size = 0, status_size = 0;
    uint32_t domain = 0, matches = 0;
    fdt_pci_ecam_t candidate = {0};
    int found = 0;
    uint32_t depth = 0, cursor = 0, token_count = 0;
    fdt_token_t token;

    for (;;) {
        if (token_count++ >= FDT_MAX_TOKENS) return -1;
        int rc = fdt_next_token(view, &cursor, &token);
        if (rc < 0) return -1;
        if (rc == 0) break;
        if (token.type == FDT_TOKEN_BEGIN_NODE) {
            if (depth == 1U) {
                compatible_seen = compatible = 0;
                reg_seen = bus_range_seen = status_seen = domain_seen = 0;
                dma_coherent_seen = dma_noncoherent_seen = 0;
                reg = bus_range = status = 0;
                reg_size = bus_range_size = status_size = 0;
                domain = 0;
            }
            depth++;
        } else if (token.type == FDT_TOKEN_PROPERTY) {
            if (depth == 1U) {
                if (fdt_string_equal(token.name, "#address-cells")) {
                    if (root_address_cells_seen || token.value_size != 4U)
                        return -1;
                    root_address_cells_seen = 1;
                    root_address_cells = fdt_be32(token.value);
                } else if (fdt_string_equal(token.name, "#size-cells")) {
                    if (root_size_cells_seen || token.value_size != 4U)
                        return -1;
                    root_size_cells_seen = 1;
                    root_size_cells = fdt_be32(token.value);
                } else if (fdt_string_equal(token.name, "dma-coherent")) {
                    if (root_dma_coherent_seen || token.value_size != 0U ||
                        root_dma_noncoherent_seen) return -1;
                    root_dma_coherent_seen = 1;
                } else if (fdt_string_equal(token.name,
                                            "dma-noncoherent")) {
                    if (root_dma_noncoherent_seen || token.value_size != 0U ||
                        root_dma_coherent_seen) return -1;
                    root_dma_noncoherent_seen = 1;
                }
            } else if (depth == 2U) {
                if (fdt_string_equal(token.name, "compatible")) {
                    if (compatible_seen || !token.value_size) return -1;
                    compatible_seen = 1;
                    compatible = fdt_compatible_has(
                        token.value, token.value_size,
                        "pci-host-ecam-generic");
                } else if (fdt_string_equal(token.name, "reg")) {
                    if (reg_seen || !token.value_size) return -1;
                    reg_seen = 1;
                    reg = token.value;
                    reg_size = token.value_size;
                } else if (fdt_string_equal(token.name, "bus-range")) {
                    if (bus_range_seen || token.value_size != 8U) return -1;
                    bus_range_seen = 1;
                    bus_range = token.value;
                    bus_range_size = token.value_size;
                } else if (fdt_string_equal(token.name, "status")) {
                    if (status_seen) return -1;
                    status_seen = 1;
                    status = token.value;
                    status_size = token.value_size;
                } else if (fdt_string_equal(token.name, "linux,pci-domain")) {
                    if (domain_seen || token.value_size != 4U) return -1;
                    domain_seen = 1;
                    domain = fdt_be32(token.value);
                } else if (fdt_string_equal(token.name, "dma-coherent")) {
                    if (dma_coherent_seen || token.value_size != 0U ||
                        dma_noncoherent_seen) return -1;
                    dma_coherent_seen = 1;
                } else if (fdt_string_equal(token.name,
                                            "dma-noncoherent")) {
                    if (dma_noncoherent_seen || token.value_size != 0U ||
                        dma_coherent_seen) return -1;
                    dma_noncoherent_seen = 1;
                }
            }
        } else if (token.type == FDT_TOKEN_END_NODE) {
            if (depth == 2U && compatible) {
                int enabled = fdt_node_status_enabled(status, status_size,
                                                     status_seen);
                if (enabled < 0) return -1;
                if (enabled) {
                    if (!reg_seen || !bus_range_seen ||
                        (root_address_cells != 1U &&
                         root_address_cells != 2U) ||
                        (root_size_cells != 1U && root_size_cells != 2U) ||
                        reg_size != (root_address_cells + root_size_cells) * 4U)
                        return -1;
                    uint64_t base = 0, size = 0;
                    if (fdt_read_cell_number(reg, root_address_cells,
                                             &base) != 0 ||
                        fdt_read_cell_number(
                            reg + root_address_cells * 4U, root_size_cells,
                            &size) != 0)
                        return -1;
                    uint32_t start_bus = fdt_be32(bus_range);
                    uint32_t end_bus = fdt_be32(bus_range + 4U);
                    if (bus_range_size != 8U || start_bus > end_bus ||
                        end_bus > UINT8_MAX || domain > UINT16_MAX ||
                        (base & (bus_window_size - 1ULL)) ||
                        !size || (size & (bus_window_size - 1ULL)) ||
                        size > maximum_window_size ||
                        base > UINT64_MAX - size)
                        return -1;
                    uint64_t required =
                        ((uint64_t)end_bus - start_bus + 1ULL) *
                        bus_window_size;
                    if (size < required || ++matches != 1U) return -1;
                    candidate.base = base;
                    candidate.size = size;
                    candidate.segment = (uint16_t)domain;
                    candidate.start_bus = (uint8_t)start_bus;
                    candidate.end_bus = (uint8_t)end_bus;
                    candidate.dma_coherent = dma_coherent_seen ||
                        (!dma_noncoherent_seen && root_dma_coherent_seen);
                    found = 1;
                }
            }
            if (!depth) return -1;
            depth--;
        }
    }
    if (!found || matches != 1U || depth != 0U) return -1;
    *ecam = candidate;
    return 0;
}

static int fdt_iommu_phandle_is_supported_smmuv3(
    const fdt_view_t *view, uint32_t expected_phandle) {
    uint32_t phandle_matches = 0;
    if (!view || !expected_phandle ||
        fdt_count_phandle(view, expected_phandle, &phandle_matches) != 0 ||
        phandle_matches != 1U)
        return -1;

    uint32_t phandle[FDT_MAX_DEPTH] = {0};
    uint32_t linux_phandle[FDT_MAX_DEPTH] = {0};
    uint32_t iommu_cells[FDT_MAX_DEPTH] = {0};
    uint8_t phandle_seen[FDT_MAX_DEPTH] = {0};
    uint8_t linux_phandle_seen[FDT_MAX_DEPTH] = {0};
    uint8_t iommu_cells_seen[FDT_MAX_DEPTH] = {0};
    uint8_t compatible_seen[FDT_MAX_DEPTH] = {0};
    uint8_t status_seen[FDT_MAX_DEPTH] = {0};
    const void *compatible[FDT_MAX_DEPTH] = {0};
    uint32_t compatible_size[FDT_MAX_DEPTH] = {0};
    const uint8_t *status[FDT_MAX_DEPTH] = {0};
    uint32_t status_size[FDT_MAX_DEPTH] = {0};
    uint32_t matches = 0, depth = 0, cursor = 0, token_count = 0;
    int supported = 0;
    fdt_token_t token;

    for (;;) {
        if (token_count++ >= FDT_MAX_TOKENS) return -1;
        int rc = fdt_next_token(view, &cursor, &token);
        if (rc < 0) return -1;
        if (rc == 0) break;
        if (token.type == FDT_TOKEN_BEGIN_NODE) {
            if (depth >= FDT_MAX_DEPTH) return -1;
            phandle[depth] = linux_phandle[depth] = iommu_cells[depth] = 0;
            phandle_seen[depth] = linux_phandle_seen[depth] = 0;
            iommu_cells_seen[depth] = compatible_seen[depth] = 0;
            status_seen[depth] = 0;
            compatible[depth] = 0;
            compatible_size[depth] = 0;
            status[depth] = 0;
            status_size[depth] = 0;
            depth++;
        } else if (token.type == FDT_TOKEN_PROPERTY && depth) {
            uint32_t slot = depth - 1U;
            if (fdt_string_equal(token.name, "phandle")) {
                if (phandle_seen[slot] || token.value_size != 4U)
                    return -1;
                phandle_seen[slot] = 1;
                phandle[slot] = fdt_be32(token.value);
            } else if (fdt_string_equal(token.name, "linux,phandle")) {
                if (linux_phandle_seen[slot] || token.value_size != 4U)
                    return -1;
                linux_phandle_seen[slot] = 1;
                linux_phandle[slot] = fdt_be32(token.value);
            } else if (fdt_string_equal(token.name, "#iommu-cells")) {
                if (iommu_cells_seen[slot] || token.value_size != 4U)
                    return -1;
                iommu_cells_seen[slot] = 1;
                iommu_cells[slot] = fdt_be32(token.value);
            } else if (fdt_string_equal(token.name, "compatible")) {
                if (compatible_seen[slot] || !token.value_size) return -1;
                compatible_seen[slot] = 1;
                compatible[slot] = token.value;
                compatible_size[slot] = token.value_size;
            } else if (fdt_string_equal(token.name, "status")) {
                if (status_seen[slot]) return -1;
                status_seen[slot] = 1;
                status[slot] = token.value;
                status_size[slot] = token.value_size;
            }
        } else if (token.type == FDT_TOKEN_END_NODE) {
            if (!depth) return -1;
            uint32_t slot = --depth;
            if (phandle_seen[slot] && !phandle[slot]) return -1;
            if (linux_phandle_seen[slot] && !linux_phandle[slot]) return -1;
            if (phandle_seen[slot] && linux_phandle_seen[slot] &&
                phandle[slot] != linux_phandle[slot])
                return -1;
            uint32_t node_phandle = phandle_seen[slot]
                                        ? phandle[slot]
                                        : linux_phandle[slot];
            if (node_phandle == expected_phandle) {
                int enabled = fdt_node_status_enabled(
                    status[slot], status_size[slot], status_seen[slot]);
                if (++matches != 1U || depth != 1U || enabled != 1)
                    return -1;
                supported = compatible_seen[slot] &&
                    fdt_compatible_has(compatible[slot],
                                       compatible_size[slot],
                                       "arm,smmu-v3") &&
                    iommu_cells_seen[slot] && iommu_cells[slot] == 1U;
            }
        }
    }
    return depth == 0U && matches == 1U && supported ? 0 : -1;
}

int fdt_pci_requester_smmu_stream_id(const fdt_view_t *view,
                                     uint16_t segment,
                                     uint16_t requester_id,
                                     uint32_t *smmu_phandle_out,
                                     uint32_t *stream_id_out) {
    enum { PCI_IOMMU_MAP_MAX_ENTRIES = 256U };
    typedef struct {
        uint32_t rid_base;
        uint32_t smmu_phandle;
        uint32_t stream_base;
        uint32_t length;
    } map_entry_t;

    fdt_pci_ecam_t ecam;
    if (!view || !smmu_phandle_out || !stream_id_out ||
        fdt_find_pci_host_ecam(view, &ecam) != 0 ||
        ecam.segment != segment ||
        (uint8_t)(requester_id >> 8) < ecam.start_bus ||
        (uint8_t)(requester_id >> 8) > ecam.end_bus)
        return -1;

    const uint8_t *map = 0, *selected_map = 0;
    uint32_t map_size = 0, selected_map_size = 0;
    uint32_t map_mask = UINT32_MAX, selected_map_mask = UINT32_MAX;
    int map_seen = 0, mask_seen = 0, status_seen = 0, compatible_seen = 0;
    const uint8_t *status = 0;
    uint32_t status_size = 0;
    int compatible_match = 0, host_enabled = 0;
    uint32_t depth = 0, cursor = 0, token_count = 0;
    fdt_token_t token;
    for (;;) {
        if (token_count++ >= FDT_MAX_TOKENS) return -1;
        int rc = fdt_next_token(view, &cursor, &token);
        if (rc < 0) return -1;
        if (rc == 0) break;
        if (token.type == FDT_TOKEN_BEGIN_NODE) {
            if (depth == 1U) {
                map = status = 0;
                map_size = status_size = 0;
                map_seen = mask_seen = status_seen = compatible_seen = 0;
                compatible_match = 0;
                map_mask = UINT32_MAX;
            }
            depth++;
        } else if (token.type == FDT_TOKEN_PROPERTY && depth == 2U) {
            if (fdt_string_equal(token.name, "compatible")) {
                if (compatible_seen || !token.value_size) return -1;
                compatible_seen = 1;
                compatible_match = fdt_compatible_has(
                    token.value, token.value_size, "pci-host-ecam-generic");
            } else if (fdt_string_equal(token.name, "status")) {
                if (status_seen) return -1;
                status_seen = 1;
                status = token.value;
                status_size = token.value_size;
            } else if (fdt_string_equal(token.name, "iommu-map")) {
                if (map_seen || !token.value_size) return -1;
                map_seen = 1;
                map = token.value;
                map_size = token.value_size;
            } else if (fdt_string_equal(token.name, "iommu-map-mask")) {
                if (mask_seen || token.value_size != 4U) return -1;
                mask_seen = 1;
                map_mask = fdt_be32(token.value);
            }
        } else if (token.type == FDT_TOKEN_END_NODE) {
            if (depth == 2U && compatible_match) {
                int enabled = fdt_node_status_enabled(status, status_size,
                                                     status_seen);
                if (enabled < 0) return -1;
                if (enabled) {
                    if (host_enabled || !map_seen)
                        return -1;
                    host_enabled = 1;
                    selected_map = map;
                    selected_map_size = map_size;
                    selected_map_mask = map_mask;
                }
            }
            if (!depth) return -1;
            depth--;
        }
    }
    if (!host_enabled || depth != 0U || !selected_map ||
        !selected_map_size || (selected_map_size & 15U) ||
        !selected_map_mask ||
        (selected_map_mask != UINT32_MAX &&
         ((selected_map_mask + 1U) & selected_map_mask) != 0U))
        return -1;

    uint32_t entry_count = selected_map_size / 16U;
    if (!entry_count || entry_count > PCI_IOMMU_MAP_MAX_ENTRIES) return -1;
    map_entry_t entries[PCI_IOMMU_MAP_MAX_ENTRIES];
    uint32_t provider = 0;
    uint64_t mask_limit = (uint64_t)selected_map_mask + 1ULL;
    for (uint32_t i = 0; i < entry_count; ++i) {
        const uint8_t *tuple = selected_map + i * 16U;
        map_entry_t *entry = &entries[i];
        entry->rid_base = fdt_be32(tuple);
        entry->smmu_phandle = fdt_be32(tuple + 4U);
        entry->stream_base = fdt_be32(tuple + 8U);
        entry->length = fdt_be32(tuple + 12U);
        if (!entry->smmu_phandle ||
            entry->smmu_phandle == UINT32_MAX || !entry->length ||
            (entry->rid_base & ~selected_map_mask) ||
            (uint64_t)entry->rid_base + entry->length > mask_limit ||
            (uint64_t)entry->stream_base + entry->length >
                (uint64_t)UINT32_MAX + 1ULL)
            return -1;
        if (!provider) provider = entry->smmu_phandle;
        else if (provider != entry->smmu_phandle) return -1;
        for (uint32_t j = 0; j < i; ++j) {
            uint64_t rid_end = (uint64_t)entry->rid_base + entry->length;
            uint64_t prior_rid_end = (uint64_t)entries[j].rid_base +
                                     entries[j].length;
            uint64_t stream_end = (uint64_t)entry->stream_base +
                                  entry->length;
            uint64_t prior_stream_end =
                (uint64_t)entries[j].stream_base + entries[j].length;
            if ((entry->rid_base < prior_rid_end &&
                 entries[j].rid_base < rid_end) ||
                (entry->stream_base < prior_stream_end &&
                 entries[j].stream_base < stream_end))
                return -1;
        }
    }
    if (fdt_iommu_phandle_is_supported_smmuv3(view, provider) != 0)
        return -1;

    uint32_t masked_requester = (uint32_t)requester_id &
                                selected_map_mask;
    uint32_t matches = 0, stream_id = 0;
    for (uint32_t i = 0; i < entry_count; ++i) {
        const map_entry_t *entry = &entries[i];
        if (masked_requester < entry->rid_base ||
            (uint64_t)masked_requester >=
                (uint64_t)entry->rid_base + entry->length)
            continue;
        uint64_t translated = (uint64_t)entry->stream_base +
                             masked_requester - entry->rid_base;
        if (translated > UINT32_MAX || ++matches != 1U) return -1;
        stream_id = (uint32_t)translated;
    }
    if (matches != 1U) return -1;

    /* A masked requester ID is shared by every BDF that collapses to the
     * same value. Even an empty slot can later be hot-plugged, so reject the
     * mapping if any other BDF in the host's bus range would alias this
     * requester's StreamID. */
    for (uint16_t bus = ecam.start_bus; bus <= ecam.end_bus; ++bus) {
        for (uint8_t device = 0U; device < 32U; ++device) {
            for (uint8_t function = 0U; function < 8U; ++function) {
                uint16_t other_requester = (uint16_t)(
                    (bus << 8) | ((uint16_t)device << 3) | function);
                if (other_requester != requester_id &&
                    ((uint32_t)other_requester & selected_map_mask) ==
                        masked_requester)
                    return -1;
            }
        }
    }
    *smmu_phandle_out = provider;
    *stream_id_out = stream_id;
    return 0;
}

static int fdt_find_root_mmio_irq_compatible_match(
    const fdt_view_t *view, const char *expected_compatible,
    uint32_t match_index, int require_unique,
    const fdt_gicv2_regs_t *gic, fdt_mmio_region_t *region,
    uint32_t *irq_line) {
    if (!view || !expected_compatible || !expected_compatible[0] || !gic ||
        !region || !irq_line || !gic->interrupt_phandle ||
        gic->interrupt_cells != 3U) return -1;
    int region_rc = require_unique
        ? fdt_find_root_mmio_compatible(view, expected_compatible, region)
        : fdt_find_root_mmio_compatible_at(
              view, expected_compatible, match_index, 0x1000U, region);
    if (region_rc != 0) return -1;

    uint32_t node_parent = 0;
    int node_parent_seen = 0, interrupts_seen = 0, extended_seen = 0;
    const uint8_t *interrupts = 0;
    uint32_t interrupts_size = 0;
    int compatible = 0, compatible_seen = 0, status_seen = 0;
    const uint8_t *status = 0;
    uint32_t status_size = 0;
    int found = 0;
    uint32_t matches = 0;
    uint32_t depth = 0, cursor = 0, token_count = 0;
    fdt_token_t token;

    for (;;) {
        if (token_count++ >= FDT_MAX_TOKENS) return -1;
        int rc = fdt_next_token(view, &cursor, &token);
        if (rc < 0) return -1;
        if (rc == 0) break;
        if (token.type == FDT_TOKEN_BEGIN_NODE) {
            if (depth == 1U) {
                compatible = 0;
                compatible_seen = 0;
                status_seen = 0;
                status = 0;
                status_size = 0;
                node_parent = 0;
                node_parent_seen = 0;
                interrupts = 0;
                interrupts_size = 0;
                interrupts_seen = 0;
                extended_seen = 0;
            }
            depth++;
            continue;
        }
        if (token.type == FDT_TOKEN_PROPERTY && depth == 2U) {
            if (fdt_string_equal(token.name, "compatible")) {
                if (compatible_seen) return -1;
                compatible_seen = 1;
                compatible = fdt_compatible_has(
                    token.value, token.value_size, expected_compatible);
            } else if (fdt_string_equal(token.name, "status")) {
                if (status_seen) return -1;
                status_seen = 1;
                status = token.value;
                status_size = token.value_size;
            } else if (fdt_string_equal(token.name, "interrupt-parent")) {
                if (node_parent_seen || token.value_size != 4U) return -1;
                node_parent_seen = 1;
                node_parent = fdt_be32(token.value);
            } else if (fdt_string_equal(token.name, "interrupts")) {
                if (interrupts_seen) return -1;
                interrupts_seen = 1;
                interrupts = token.value;
                interrupts_size = token.value_size;
            } else if (fdt_string_equal(token.name, "interrupts-extended")) {
                if (extended_seen) return -1;
                extended_seen = 1;
            }
            continue;
        }
        if (token.type == FDT_TOKEN_END_NODE) {
            if (depth == 2U && compatible) {
                int enabled = fdt_node_status_enabled(status, status_size,
                                                     status_seen);
                if (enabled < 0) return -1;
                if (enabled) {
                    if (require_unique && matches) return -1;
                    if (matches == match_index) {
                        uint32_t parent = node_parent_seen
                            ? node_parent : gic->root_interrupt_parent;
                        if (extended_seen || !interrupts_seen ||
                            parent != gic->interrupt_phandle ||
                            interrupts_size != 12U) return -1;
                        uint32_t type = fdt_be32(interrupts);
                        uint32_t number = fdt_be32(interrupts + 4U);
                        uint32_t flags = fdt_be32(interrupts + 8U);
                        /* GICv2 binding: SPI type 0, IDs 32..1019; flags 4
                         * means active-high level-triggered. */
                        if (type != 0U || number > 987U || flags != 4U)
                            return -1;
                        *irq_line = number + 32U;
                        found = 1;
                    }
                    matches++;
                }
            }
            if (!depth) return -1;
            depth--;
        }
    }
    return found && (!require_unique || matches == 1U) ? 0 : -1;
}

int fdt_find_root_mmio_irq_compatible(const fdt_view_t *view,
                                      const char *expected_compatible,
                                      const fdt_gicv2_regs_t *gic,
                                      fdt_mmio_region_t *region,
                                      uint32_t *irq_line) {
    return fdt_find_root_mmio_irq_compatible_match(
        view, expected_compatible, 0U, 1, gic, region, irq_line);
}

int fdt_find_root_mmio_irq_compatible_at(const fdt_view_t *view,
                                         const char *expected_compatible,
                                         uint32_t match_index,
                                         const fdt_gicv2_regs_t *gic,
                                         fdt_mmio_region_t *region,
                                         uint32_t *irq_line) {
    return fdt_find_root_mmio_irq_compatible_match(
        view, expected_compatible, match_index, 0, gic, region, irq_line);
}

static int fdt_smmuv3_irq_name(const uint8_t *name, uint32_t size,
                               uint32_t *bit) {
    if (!name || !size || !bit || name[size - 1U] != 0) return -1;
    uint32_t length = size - 1U;
    if (length == sizeof("eventq") - 1U &&
        memcmp(name, "eventq", length) == 0)
        *bit = FDT_SMMUV3_IRQ_EVENTQ;
    else if (length == sizeof("gerror") - 1U &&
             memcmp(name, "gerror", length) == 0)
        *bit = FDT_SMMUV3_IRQ_GERROR;
    else if (length == sizeof("priq") - 1U &&
             memcmp(name, "priq", length) == 0)
        *bit = FDT_SMMUV3_IRQ_PRIQ;
    else if (length == sizeof("cmdq-sync") - 1U &&
             memcmp(name, "cmdq-sync", length) == 0)
        *bit = FDT_SMMUV3_IRQ_CMDQ_SYNC;
    else if (length == sizeof("combined") - 1U &&
             memcmp(name, "combined", length) == 0)
        *bit = FDT_SMMUV3_IRQ_COMBINED;
    else
        return -1;
    return 0;
}

int fdt_find_smmuv3_irqs(const fdt_view_t *view,
                         const fdt_gicv2_regs_t *gic,
                         fdt_mmio_region_t *region,
                         fdt_smmuv3_irqs_t *irqs) {
    if (!view || !gic || !region || !irqs || !gic->interrupt_phandle ||
        gic->interrupt_cells != 3U)
        return -1;
    if (fdt_find_root_mmio_compatible(view, "arm,smmu-v3", region) != 0 ||
        region->size < 0x20000ULL)
        return -1;

    uint32_t node_parent = 0;
    int node_parent_seen = 0, interrupts_seen = 0, names_seen = 0;
    int extended_seen = 0, compatible_seen = 0, status_seen = 0;
    const uint8_t *interrupts = 0, *names = 0, *status = 0;
    uint32_t interrupts_size = 0, names_size = 0, status_size = 0;
    int compatible = 0, found = 0;
    uint32_t depth = 0, cursor = 0, token_count = 0;
    fdt_smmuv3_irqs_t result = {0};
    fdt_token_t token;

    for (;;) {
        if (token_count++ >= FDT_MAX_TOKENS) return -1;
        int rc = fdt_next_token(view, &cursor, &token);
        if (rc < 0) return -1;
        if (rc == 0) break;
        if (token.type == FDT_TOKEN_BEGIN_NODE) {
            if (depth == 1U) {
                node_parent = 0;
                node_parent_seen = interrupts_seen = names_seen = 0;
                extended_seen = compatible_seen = status_seen = 0;
                interrupts = names = status = 0;
                interrupts_size = names_size = status_size = 0;
                compatible = 0;
            }
            depth++;
            continue;
        }
        if (token.type == FDT_TOKEN_PROPERTY && depth == 2U) {
            if (fdt_string_equal(token.name, "compatible")) {
                if (compatible_seen) return -1;
                compatible_seen = 1;
                compatible = fdt_compatible_has(
                    token.value, token.value_size, "arm,smmu-v3");
            } else if (fdt_string_equal(token.name, "status")) {
                if (status_seen) return -1;
                status_seen = 1;
                status = token.value;
                status_size = token.value_size;
            } else if (fdt_string_equal(token.name, "interrupt-parent")) {
                if (node_parent_seen || token.value_size != 4U) return -1;
                node_parent_seen = 1;
                node_parent = fdt_be32(token.value);
            } else if (fdt_string_equal(token.name, "interrupts")) {
                if (interrupts_seen) return -1;
                interrupts_seen = 1;
                interrupts = token.value;
                interrupts_size = token.value_size;
            } else if (fdt_string_equal(token.name, "interrupt-names")) {
                if (names_seen) return -1;
                names_seen = 1;
                names = token.value;
                names_size = token.value_size;
            } else if (fdt_string_equal(token.name, "interrupts-extended")) {
                if (extended_seen) return -1;
                extended_seen = 1;
            }
            continue;
        }
        if (token.type == FDT_TOKEN_END_NODE) {
            if (depth == 2U && compatible) {
                int enabled = fdt_node_status_enabled(status, status_size,
                                                     status_seen);
                if (enabled < 0) return -1;
                if (enabled) {
                    uint32_t parent = node_parent_seen
                        ? node_parent : gic->root_interrupt_parent;
                    if (found || extended_seen || !interrupts_seen ||
                        !names_seen || parent != gic->interrupt_phandle ||
                        !interrupts_size || (interrupts_size % 12U) ||
                        interrupts_size > 48U)
                        return -1;
                    uint32_t count = interrupts_size / 12U;
                    uint32_t name_offset = 0;
                    for (uint32_t i = 0; i < count; ++i) {
                        uint32_t name_end;
                        if (fdt_find_nul(names, names_size, name_offset,
                                         &name_end) != 0)
                            return -1;
                        uint32_t bit;
                        if (fdt_smmuv3_irq_name(names + name_offset,
                                name_end - name_offset + 1U, &bit) != 0 ||
                            (result.present_mask & bit))
                            return -1;
                        name_offset = name_end + 1U;

                        const uint8_t *irq = interrupts + i * 12U;
                        uint32_t type = fdt_be32(irq);
                        uint32_t number = fdt_be32(irq + 4U);
                        uint32_t flags = fdt_be32(irq + 8U);
                        /* The supported GIC binding is SPI plus either
                         * rising-edge or active-high level signalling. */
                        if (type != 0U || number > 987U ||
                            (flags != 1U && flags != 4U))
                            return -1;
                        uint32_t line = number + 32U;
                        if (bit == FDT_SMMUV3_IRQ_EVENTQ)
                            result.eventq_line = line;
                        else if (bit == FDT_SMMUV3_IRQ_GERROR)
                            result.gerror_line = line;
                        else if (bit == FDT_SMMUV3_IRQ_PRIQ)
                            result.priq_line = line;
                        else if (bit == FDT_SMMUV3_IRQ_CMDQ_SYNC)
                            result.cmdq_sync_line = line;
                        else
                            result.combined_line = line;
                        if (flags == 1U) result.edge_mask |= bit;
                        result.present_mask |= bit;
                    }
                    if (name_offset != names_size ||
                        ((result.present_mask & FDT_SMMUV3_IRQ_COMBINED) &&
                         count != 1U) ||
                        ((result.present_mask & FDT_SMMUV3_IRQ_COMBINED) &&
                         result.present_mask != FDT_SMMUV3_IRQ_COMBINED))
                        return -1;
                    found = 1;
                }
            }
            if (!depth) return -1;
            depth--;
        }
    }
    if (!found) return -1;
    *irqs = result;
    return 0;
}

int fdt_find_root_mmio_irq_phandle(const fdt_view_t *view,
                                   uint32_t expected_phandle,
                                   const fdt_gicv2_regs_t *gic,
                                   fdt_mmio_region_t *region,
                                   uint32_t *irq_line) {
    if (!view || !expected_phandle || !gic || !region || !irq_line ||
        !gic->interrupt_phandle || gic->interrupt_cells != 3U) return -1;
    uint32_t global_matches = 0;
    if (fdt_count_phandle(view, expected_phandle, &global_matches) != 0 ||
        global_matches != 1U) return -1;
    uint32_t address_cells = 2U, size_cells = 1U;
    int address_cells_seen = 0, size_cells_seen = 0;
    uint32_t phandle = 0, linux_phandle = 0;
    int phandle_seen = 0, linux_phandle_seen = 0;
    int status_seen = 0, parent_seen = 0, interrupts_seen = 0;
    int extended_seen = 0, reg_seen = 0;
    const uint8_t *status = 0, *interrupts = 0, *reg = 0;
    uint32_t status_size = 0, interrupts_size = 0, reg_size = 0;
    uint32_t match_count = 0;
    int found = 0;
    uint32_t parent = 0, depth = 0, cursor = 0, token_count = 0;
    fdt_token_t token;

    for (;;) {
        if (token_count++ >= FDT_MAX_TOKENS) return -1;
        int rc = fdt_next_token(view, &cursor, &token);
        if (rc < 0) return -1;
        if (rc == 0) break;
        if (token.type == FDT_TOKEN_BEGIN_NODE) {
            if (depth == 1U) {
                phandle = linux_phandle = 0;
                phandle_seen = linux_phandle_seen = 0;
                status_seen = parent_seen = interrupts_seen = 0;
                extended_seen = reg_seen = 0;
                status = interrupts = reg = 0;
                status_size = interrupts_size = reg_size = 0;
                parent = 0;
            }
            depth++;
            continue;
        }
        if (token.type == FDT_TOKEN_PROPERTY) {
            if (depth == 1U) {
                if (fdt_string_equal(token.name, "#address-cells")) {
                    if (address_cells_seen || token.value_size != 4U)
                        return -1;
                    address_cells_seen = 1;
                    address_cells = fdt_be32(token.value);
                } else if (fdt_string_equal(token.name, "#size-cells")) {
                    if (size_cells_seen || token.value_size != 4U)
                        return -1;
                    size_cells_seen = 1;
                    size_cells = fdt_be32(token.value);
                }
            } else if (depth == 2U) {
                if (fdt_string_equal(token.name, "phandle")) {
                    if (phandle_seen || token.value_size != 4U) return -1;
                    phandle_seen = 1;
                    phandle = fdt_be32(token.value);
                } else if (fdt_string_equal(token.name, "linux,phandle")) {
                    if (linux_phandle_seen || token.value_size != 4U)
                        return -1;
                    linux_phandle_seen = 1;
                    linux_phandle = fdt_be32(token.value);
                } else if (fdt_string_equal(token.name, "status")) {
                    if (status_seen) return -1;
                    status_seen = 1;
                    status = token.value;
                    status_size = token.value_size;
                } else if (fdt_string_equal(token.name, "interrupt-parent")) {
                    if (parent_seen || token.value_size != 4U) return -1;
                    parent_seen = 1;
                    parent = fdt_be32(token.value);
                } else if (fdt_string_equal(token.name, "interrupts")) {
                    if (interrupts_seen) return -1;
                    interrupts_seen = 1;
                    interrupts = token.value;
                    interrupts_size = token.value_size;
                } else if (fdt_string_equal(token.name,
                                            "interrupts-extended")) {
                    if (extended_seen) return -1;
                    extended_seen = 1;
                } else if (fdt_string_equal(token.name, "reg")) {
                    if (reg_seen) return -1;
                    reg_seen = 1;
                    reg = token.value;
                    reg_size = token.value_size;
                }
            }
            continue;
        }
        if (token.type == FDT_TOKEN_END_NODE) {
            if (depth == 2U) {
                if ((phandle_seen && !phandle) ||
                    (linux_phandle_seen && !linux_phandle) ||
                    (phandle_seen && linux_phandle_seen &&
                     phandle != linux_phandle)) return -1;
                uint32_t node_phandle = phandle_seen ? phandle : linux_phandle;
                if (node_phandle == expected_phandle) {
                    if (++match_count != 1U) return -1;
                    int enabled = fdt_node_status_enabled(status, status_size,
                                                         status_seen);
                    if (enabled < 0) return -1;
                    if (enabled) {
                        uint32_t irq_parent = parent_seen
                            ? parent : gic->root_interrupt_parent;
                        uint32_t tuple_cells = address_cells + size_cells;
                        if (extended_seen || !reg_seen || !interrupts_seen ||
                            irq_parent != gic->interrupt_phandle ||
                            address_cells == 0U || address_cells > 2U ||
                            size_cells == 0U || size_cells > 2U ||
                            reg_size != tuple_cells * 4U ||
                            interrupts_size != 12U) return -1;
                        if (fdt_read_cell_number(reg, address_cells,
                                                 &region->base) != 0 ||
                            fdt_read_cell_number(reg + address_cells * 4U,
                                                 size_cells, &region->size) != 0 ||
                            !region->base || region->size < 0x1000ULL ||
                            region->size > FDT_MMIO_REGION_MAX_SIZE ||
                            region->base > UINT64_MAX - region->size)
                            return -1;
                        uint32_t type = fdt_be32(interrupts);
                        uint32_t number = fdt_be32(interrupts + 4U);
                        uint32_t flags = fdt_be32(interrupts + 8U);
                        if (type != 0U || number > 987U || flags != 4U)
                            return -1;
                        *irq_line = number + 32U;
                        found = 1;
                    }
                }
            }
            if (!depth) return -1;
            depth--;
        }
    }
    return found ? 0 : -1;
}

int fdt_pci_intx_irq(const fdt_view_t *view,
                     const fdt_gicv2_regs_t *gic,
                     uint8_t bus, uint8_t device, uint8_t function,
                     uint8_t pin, uint32_t *irq_line) {
    if (!view || !gic || !irq_line || device >= 32U || function >= 8U ||
        pin < 1U || pin > 4U || !gic->interrupt_phandle ||
        gic->interrupt_cells != 3U || gic->interrupt_address_cells > 2U)
        return -1;
    fdt_pci_ecam_t ecam;
    if (fdt_find_pci_host_ecam(view, &ecam) != 0 || bus != ecam.start_bus)
        return -1;

    uint8_t compatible = 0, compatible_seen = 0, status_seen = 0;
    const uint8_t *status = 0;
    uint32_t status_size = 0;
    uint8_t child_address_cells_seen = 0, child_interrupt_cells_seen = 0;
    uint32_t child_address_cells = 0, child_interrupt_cells = 0;
    const uint8_t *map = 0, *mask = 0;
    uint32_t map_size = 0, mask_size = 0;
    uint8_t map_seen = 0, mask_seen = 0;
    uint32_t matches = 0;
    int found = 0;
    uint32_t depth = 0, cursor = 0, token_count = 0;
    fdt_token_t token;
    for (;;) {
        if (token_count++ >= FDT_MAX_TOKENS) return -1;
        int rc = fdt_next_token(view, &cursor, &token);
        if (rc < 0) return -1;
        if (rc == 0) break;
        if (token.type == FDT_TOKEN_BEGIN_NODE) {
            if (depth == 1U) {
                compatible = compatible_seen = status_seen = 0;
                status = 0;
                status_size = 0;
                child_address_cells_seen = child_interrupt_cells_seen = 0;
                child_address_cells = child_interrupt_cells = 0;
                map = mask = 0;
                map_size = mask_size = 0;
                map_seen = mask_seen = 0;
            }
            depth++;
            continue;
        }
        if (token.type == FDT_TOKEN_PROPERTY && depth == 2U) {
            if (fdt_string_equal(token.name, "compatible")) {
                if (compatible_seen) return -1;
                compatible_seen = 1;
                compatible = (uint8_t)fdt_compatible_has(
                    token.value, token.value_size, "pci-host-ecam-generic");
            } else if (fdt_string_equal(token.name, "status")) {
                if (status_seen) return -1;
                status_seen = 1;
                status = token.value;
                status_size = token.value_size;
            } else if (fdt_string_equal(token.name, "#address-cells")) {
                if (child_address_cells_seen || token.value_size != 4U)
                    return -1;
                child_address_cells_seen = 1;
                child_address_cells = fdt_be32(token.value);
            } else if (fdt_string_equal(token.name, "#interrupt-cells")) {
                if (child_interrupt_cells_seen || token.value_size != 4U)
                    return -1;
                child_interrupt_cells_seen = 1;
                child_interrupt_cells = fdt_be32(token.value);
            } else if (fdt_string_equal(token.name, "interrupt-map")) {
                if (map_seen) return -1;
                map_seen = 1;
                map = token.value;
                map_size = token.value_size;
            } else if (fdt_string_equal(token.name,
                                        "interrupt-map-mask")) {
                if (mask_seen) return -1;
                mask_seen = 1;
                mask = token.value;
                mask_size = token.value_size;
            }
            continue;
        }
        if (token.type == FDT_TOKEN_END_NODE) {
            if (depth == 2U && compatible) {
                int enabled = fdt_node_status_enabled(status, status_size,
                                                     status_seen);
                if (enabled < 0) return -1;
                if (enabled) {
                    if (found || !map_seen || !mask_seen || !map || !mask ||
                        child_address_cells != 3U ||
                        child_interrupt_cells != 1U || mask_size != 16U ||
                        !map_size || (map_size & 3U)) return -1;
                    uint32_t parent_address_cells =
                        gic->interrupt_address_cells;
                    uint32_t entry_cells = 3U + 1U + 1U +
                        parent_address_cells + gic->interrupt_cells;
                    uint32_t total_cells = map_size / 4U;
                    if (entry_cells > UINT32_MAX / 4U ||
                        total_cells % entry_cells ||
                        total_cells / entry_cells > 4096U) return -1;

                    uint32_t key[4] = {
                        ((uint32_t)bus << 16) |
                            ((uint32_t)device << 11) |
                            ((uint32_t)function << 8),
                        0U, 0U, pin,
                    };
                    uint32_t row_cells = entry_cells;
                    for (uint32_t cell = 0; cell < total_cells;
                         cell += row_cells) {
                        uint32_t candidate_key[4];
                        for (uint32_t i = 0; i < 4U; ++i)
                            candidate_key[i] = fdt_be32(map + (cell + i) * 4U);
                        int key_matches = 1;
                        for (uint32_t i = 0; i < 4U; ++i) {
                            uint32_t mask_cell = fdt_be32(mask + i * 4U);
                            if ((key[i] & mask_cell) !=
                                (candidate_key[i] & mask_cell)) {
                                key_matches = 0;
                                break;
                            }
                        }
                        uint32_t parent = fdt_be32(map + (cell + 4U) * 4U);
                        if (parent != gic->interrupt_phandle) return -1;
                        for (uint32_t i = 0; i < parent_address_cells; ++i)
                            if (fdt_be32(map + (cell + 5U + i) * 4U))
                                return -1;
                        if (!key_matches) continue;
                        if (++matches != 1U) return -1;
                        uint32_t irq_cell = cell + 5U + parent_address_cells;
                        uint32_t type = fdt_be32(map + irq_cell * 4U);
                        uint32_t number = fdt_be32(map + (irq_cell + 1U) * 4U);
                        uint32_t flags = fdt_be32(map + (irq_cell + 2U) * 4U);
                        /* PCI INTx is level-triggered; accept either polarity
                         * only when the DTB explicitly describes that route. */
                        if (type != 0U || number > 987U ||
                            (flags != 4U && flags != 8U)) return -1;
                        *irq_line = number + 32U;
                    }
                    found = 1;
                }
            }
            if (!depth) return -1;
            depth--;
        }
    }
    return found && matches == 1U ? 0 : -1;
}

static int fdt_root_device_dma_safe(const fdt_view_t *view,
                                    uint32_t expected_phandle,
                                    const char *expected_compatible) {
    if (!view || (!expected_phandle && !expected_compatible) ||
        (expected_phandle && expected_compatible)) return 0;
    if (expected_phandle) {
        uint32_t global_matches = 0;
        if (fdt_count_phandle(view, expected_phandle, &global_matches) != 0 ||
            global_matches != 1U) return 0;
    } else if (!fdt_string_equal(expected_compatible, "arm,pl011") &&
               !fdt_string_equal(expected_compatible, "arm,pl031")) {
        return 0;
    }

    uint32_t phandle = 0, linux_phandle = 0;
    int phandle_seen = 0, linux_phandle_seen = 0, compatible_seen = 0;
    int dma_property_seen = 0;
    const void *compatible = 0;
    uint32_t compatible_size = 0, matches = 0;
    int safe = 0;
    uint32_t depth = 0, cursor = 0, token_count = 0;
    fdt_token_t token;
    for (;;) {
        if (token_count++ >= FDT_MAX_TOKENS) return 0;
        int rc = fdt_next_token(view, &cursor, &token);
        if (rc < 0) return 0;
        if (rc == 0) break;
        if (token.type == FDT_TOKEN_BEGIN_NODE) {
            if (depth == 1U) {
                phandle = linux_phandle = 0;
                phandle_seen = linux_phandle_seen = compatible_seen = 0;
                dma_property_seen = 0;
                compatible = 0;
                compatible_size = 0;
            }
            depth++;
        } else if (token.type == FDT_TOKEN_PROPERTY && depth == 2U) {
            if (fdt_string_equal(token.name, "phandle")) {
                if (phandle_seen || token.value_size != 4U) return 0;
                phandle_seen = 1;
                phandle = fdt_be32(token.value);
            } else if (fdt_string_equal(token.name, "linux,phandle")) {
                if (linux_phandle_seen || token.value_size != 4U) return 0;
                linux_phandle_seen = 1;
                linux_phandle = fdt_be32(token.value);
            } else if (fdt_string_equal(token.name, "compatible")) {
                if (compatible_seen || !token.value_size) return 0;
                compatible_seen = 1;
                compatible = token.value;
                compatible_size = token.value_size;
            } else if (fdt_string_equal(token.name, "dmas") ||
                       fdt_string_equal(token.name, "dma-names") ||
                       fdt_string_equal(token.name, "dma-ranges") ||
                       fdt_string_equal(token.name, "dma-coherent") ||
                       fdt_string_equal(token.name, "iommus") ||
                       fdt_string_equal(token.name, "iommu-map") ||
                       fdt_string_equal(token.name, "memory-region") ||
                       fdt_string_equal(token.name, "memory-region-names")) {
                dma_property_seen = 1;
            }
        } else if (token.type == FDT_TOKEN_END_NODE) {
            if (depth == 2U) {
                if ((phandle_seen && !phandle) ||
                    (linux_phandle_seen && !linux_phandle) ||
                    (phandle_seen && linux_phandle_seen &&
                     phandle != linux_phandle)) return 0;
                uint32_t node_phandle = phandle_seen ? phandle : linux_phandle;
                int target = expected_phandle
                    ? node_phandle == expected_phandle
                    : compatible_seen &&
                      fdt_compatible_has(compatible, compatible_size,
                                         expected_compatible);
                if (target) {
                    if (++matches != 1U || !compatible_seen) return 0;
                    /* PL011 is a UART; PL031 is an APB-slave RTC. Neither
                     * has a bus-master engine. Reject DTB DMA/IOMMU links
                     * above, and deny all other devices until an IOMMU domain
                     * can constrain device-originated memory accesses. */
                    safe = !dma_property_seen &&
                           (fdt_compatible_has(compatible, compatible_size,
                                               "arm,pl011") ||
                            fdt_compatible_has(compatible, compatible_size,
                                               "arm,pl031"));
                }
            }
            if (!depth) return 0;
            depth--;
        }
    }
    return matches == 1U && safe;
}

int fdt_root_device_is_dma_safe(const fdt_view_t *view, uint32_t phandle) {
    return fdt_root_device_dma_safe(view, phandle, 0);
}

int fdt_root_compatible_device_is_dma_safe(const fdt_view_t *view,
                                           const char *compatible) {
    return fdt_root_device_dma_safe(view, 0, compatible);
}

int fdt_open(const void *raw_blob, fdt_view_t *view) {
    if (!raw_blob || !view || ((uintptr_t)raw_blob & 3U)) return -1;
    const uint8_t *blob = raw_blob;
    fdt_header_t h;
    const uint8_t *header_bytes = blob;
    if (fdt_be32(header_bytes) != FDT_MAGIC) return -1;
    h.magic = FDT_MAGIC;
    h.total_size = fdt_be32(header_bytes + 4U);
    h.struct_offset = fdt_be32(header_bytes + 8U);
    h.strings_offset = fdt_be32(header_bytes + 12U);
    h.reserve_offset = fdt_be32(header_bytes + 16U);
    h.version = fdt_be32(header_bytes + 20U);
    h.last_compatible = fdt_be32(header_bytes + 24U);
    h.boot_cpu = fdt_be32(header_bytes + 28U);
    h.strings_size = fdt_be32(header_bytes + 32U);
    h.struct_size = fdt_be32(header_bytes + 36U);

    if (h.total_size < FDT_HEADER_SIZE || h.total_size > FDT_MAX_BLOB_SIZE ||
        fdt_check_full(blob, h.total_size) != 0 ||
        h.version != FDT_VERSION || h.last_compatible > FDT_VERSION ||
        h.last_compatible < 16U || (h.struct_offset & 3U) ||
        (h.reserve_offset & 7U) ||
        !fdt_range(h.total_size, h.struct_offset, h.struct_size) ||
        !fdt_range(h.total_size, h.strings_offset, h.strings_size) ||
        h.struct_offset < FDT_HEADER_SIZE ||
        h.strings_offset < FDT_HEADER_SIZE ||
        h.reserve_offset < FDT_HEADER_SIZE || !h.struct_size)
        return -1;

    uint32_t reserve_end = h.reserve_offset;
    int reserve_terminated = 0;
    for (uint32_t count = 0; count < FDT_MAX_RESERVATIONS &&
                              fdt_range(h.total_size, reserve_end, 16U);
         ++count) {
        uint64_t address = fdt_be64(blob + reserve_end);
        uint64_t size = fdt_be64(blob + reserve_end + 8U);
        reserve_end += 16U;
        if (!address && !size) {
            reserve_terminated = 1;
            break;
        }
    }
    if (!reserve_terminated) return -1;
    uint32_t reserve_size = reserve_end - h.reserve_offset;
    if (fdt_overlap(h.reserve_offset, reserve_size,
                    h.struct_offset, h.struct_size) ||
        fdt_overlap(h.reserve_offset, reserve_size,
                    h.strings_offset, h.strings_size) ||
        fdt_overlap(h.struct_offset, h.struct_size,
                    h.strings_offset, h.strings_size)) return -1;

    view->blob = blob;
    view->total_size = h.total_size;
    view->struct_offset = h.struct_offset;
    view->struct_size = h.struct_size;
    view->strings_offset = h.strings_offset;
    view->strings_size = h.strings_size;
    view->reserve_offset = h.reserve_offset;
    view->reserve_size = reserve_size;
    return fdt_validate_structure(view);
}
