#include <stdint.h>

#include "../../mm/pmm.h"
#include "../../mm/vmm.h"
#include "../../mm/kmalloc.h"
#include "../../storage/vfs.h"
#include "../../rng.h"
#include "../../string.h"
#include "../../../include/abi/linux_stack.h"

#define ELF64_USER_TOP 0x0000800000000000ULL
#define ELF64_USER_MIN 0x0000000000010000ULL
/* Wine's x86-64 preloader owns the low Windows-compatible ranges, including
 * 0x7f000000-0x7fff0000 (shared user data at 0x7ffe0000). Keep the Linux
 * stack high like a real Linux process, below Wine's top-down reservation at
 * 0x7ffffe000000. ELF64_LOW_STACK_TOP preserves the previous low brk ceiling
 * so heap growth cannot enter the Linux mmap area at 0x100000000. */
#define ELF64_STACK_TOP 0x00007ff000000000ULL
#define ELF64_LOW_STACK_TOP 0x0000000080000000ULL
#define ELF64_STACK_PAGES LINUX_USER_STACK_PAGES
#define ELF64_MAX_ARG_COUNT 64U
#define ELF64_MAX_ARG_BYTES (128U * 1024U)
#define ELF64_MAX_PHDRS 64U
#define ELF64_MAX_IMAGE_BYTES (256ULL * 1024 * 1024)
/* Dynamic PIEs and their interpreter keep the low, gate-visible layout. A
 * static PIE has no interpreter and is the Linux form used by Wine's
 * wine-preloader; Linux places it well outside the Windows low-address
 * ranges. Keep it high so the preloader can reserve 0x110000-0x68000000
 * for WoW64/Windows instead of overlapping its own image. */
#define ELF64_PIE_BASE 0x40000000ULL
#define ELF64_INTERPRETER_BASE 0x60000000ULL
#define ELF64_STATIC_PIE_BASE 0x0000555555554000ULL
#define ELF64_INTERPRETER_PATH_MAX 128U
#define ELF64_PT_LOAD 1U
#define ELF64_PT_DYNAMIC 2U
#define ELF64_PT_INTERP 3U
#define ELF64_ET_EXEC 2U
#define ELF64_ET_DYN 3U
#define ELF64_DT_NULL 0
#define ELF64_DT_NEEDED 1
#define ELF64_DT_PLTRELSZ 2
#define ELF64_DT_RELA 7
#define ELF64_DT_RELASZ 8
#define ELF64_DT_RELAENT 9
#define ELF64_DT_REL 17
#define ELF64_DT_RELSZ 18
#define ELF64_DT_RELENT 19
#define ELF64_DT_TEXTREL 22
#define ELF64_DT_FLAGS 30
#define ELF64_DT_JMPREL 23
#define ELF64_DT_RELRSZ 35
#define ELF64_DT_RELR 36
#define ELF64_DT_RELRENT 37
#define ELF64_DT_RELACOUNT 0x6FFFFFF9
#define ELF64_R_X86_64_RELATIVE 8U
#define ELF64_AT_PHDR 3U
#define ELF64_AT_PHENT 4U
#define ELF64_AT_PHNUM 5U
#define ELF64_PT_TLS 7U
#define ELF64_AT_RANDOM 25U
#define ELF64_PF_X 1U
#define ELF64_PF_W 2U
#define ELF64_PF_R 4U
#define ELF64_AT_NULL 0U
#define ELF64_AT_PAGESZ 6U
#define ELF64_AT_ENTRY 9U
#define ELF64_AT_EXECFN 31U
#define ELF64_AT_BASE 7U

typedef struct __attribute__((packed)) {
    uint8_t ident[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t phoff;
    uint64_t shoff;
    uint32_t flags;
    uint16_t ehsize;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
} elf64_header_t;

typedef struct __attribute__((packed)) {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t vaddr;
    uint64_t paddr;
    uint64_t filesz;
    uint64_t memsz;
    uint64_t align;
} elf64_phdr_t;

typedef struct __attribute__((packed)) {
    int64_t tag;
    uint64_t value;
} elf64_dyn_t;

typedef struct __attribute__((packed)) {
    uint64_t offset;
    uint64_t info;
    int64_t addend;
} elf64_rela_t;

static int range_inside(uint64_t offset, uint64_t length, uint64_t size) {
    return offset <= size && length <= size - offset;
}

static int elf_vm_copy(uint64_t root, uint64_t address, void *buffer,
                       uint64_t length, int write_to_user) {
    uint8_t *bytes = buffer;
    while (length) {
        uint64_t phys;
        if (vmm_user_owned_phys(root, address, write_to_user, &phys) != 0)
            return -1;
        uint64_t amount = PAGE_SIZE - (address & (PAGE_SIZE - 1));
        if (amount > length) amount = length;
        uint8_t *alias = (uint8_t *)pmm_phys_to_virt(
            phys & ~(PAGE_SIZE - 1));
        uint64_t page_offset = phys & (PAGE_SIZE - 1);
        if (write_to_user)
            memcpy(alias + page_offset, bytes, (size_t)amount);
        else
            memcpy(bytes, alias + page_offset, (size_t)amount);
        bytes += amount;
        address += amount;
        length -= amount;
    }
    return 0;
}

static int elf_writable_image_range(const void *image,
                                    const elf64_header_t *header,
                                    uint64_t load_bias, uint64_t address,
                                    uint64_t length) {
    for (uint16_t i = 0; i < header->phnum; ++i) {
        elf64_phdr_t ph;
        memcpy(&ph, (const uint8_t *)image + header->phoff +
                        (uint64_t)i * sizeof(ph), sizeof(ph));
        if (ph.type != ELF64_PT_LOAD || !(ph.flags & ELF64_PF_W) ||
            (ph.flags & ELF64_PF_X) || ph.vaddr > UINT64_MAX - load_bias)
            continue;
        uint64_t start = ph.vaddr + load_bias;
        if (address >= start && address - start <= ph.memsz &&
            length <= ph.memsz - (address - start)) return 1;
    }
    return 0;
}

static int elf_file_image_range(const void *image,
                               const elf64_header_t *header,
                               uint64_t load_bias, uint64_t address,
                               uint64_t length) {
    for (uint16_t i = 0; i < header->phnum; ++i) {
        elf64_phdr_t ph;
        memcpy(&ph, (const uint8_t *)image + header->phoff +
                        (uint64_t)i * sizeof(ph), sizeof(ph));
        if (ph.type != ELF64_PT_LOAD || ph.vaddr > UINT64_MAX - load_bias)
            continue;
        uint64_t start = ph.vaddr + load_bias;
        if (address >= start && address - start <= ph.filesz &&
            length <= ph.filesz - (address - start)) return 1;
    }
    return 0;
}

static int elf_dynamic_segment_valid(const void *image,
                                     const elf64_header_t *header,
                                     const elf64_phdr_t *dynamic,
                                     uint64_t image_size) {
    if (!dynamic || dynamic->filesz > dynamic->memsz ||
        !range_inside(dynamic->offset, dynamic->filesz, image_size))
        return 0;
    for (uint16_t i = 0; i < header->phnum; ++i) {
        elf64_phdr_t load;
        memcpy(&load, (const uint8_t *)image + header->phoff +
                          (uint64_t)i * sizeof(load), sizeof(load));
        if (load.type != ELF64_PT_LOAD ||
            dynamic->offset < load.offset || dynamic->vaddr < load.vaddr)
            continue;
        uint64_t file_delta = dynamic->offset - load.offset;
        uint64_t virtual_delta = dynamic->vaddr - load.vaddr;
        if (file_delta != virtual_delta || file_delta > load.filesz ||
            dynamic->filesz > load.filesz - file_delta ||
            file_delta > load.memsz ||
            dynamic->memsz > load.memsz - file_delta) continue;
        return 1;
    }
    return 0;
}

static int elf_apply_relative_relocations(uint64_t root, const void *image,
                                          const elf64_header_t *header,
                                          uint64_t image_size,
                                          uint64_t load_bias,
                                          const elf64_phdr_t *dynamic) {
    if (!dynamic) return 0;
    if (!elf_dynamic_segment_valid(image, header, dynamic, image_size) ||
        dynamic->memsz > ELF64_MAX_IMAGE_BYTES ||
        dynamic->memsz % sizeof(elf64_dyn_t) ||
        dynamic->vaddr > UINT64_MAX - load_bias) return -1;
    uint64_t dynamic_address = dynamic->vaddr + load_bias;
    if (!elf_file_image_range(image, header, load_bias, dynamic_address,
                              dynamic->memsz) ||
        !vmm_user_range_ok(root, dynamic_address, dynamic->memsz, 0))
        return -1;

    uint64_t rela_address = 0, rela_size = 0, rela_entry_size = 0;
    uint64_t rela_count_hint = 0;
    int have_rela = 0, have_rela_size = 0, have_rela_entry_size = 0;
    int have_rela_count_hint = 0;
    int terminated = 0;
    for (uint64_t offset = 0; offset < dynamic->memsz;
         offset += sizeof(elf64_dyn_t)) {
        elf64_dyn_t entry;
        if (elf_vm_copy(root, dynamic_address + offset, &entry,
                        sizeof(entry), 0) != 0) return -1;
        if (entry.tag == ELF64_DT_NULL) {
            terminated = 1;
            break;
        }
        switch (entry.tag) {
        case ELF64_DT_RELA:
            if (have_rela) return -1;
            rela_address = entry.value;
            have_rela = 1;
            break;
        case ELF64_DT_RELASZ:
            if (have_rela_size) return -1;
            rela_size = entry.value;
            have_rela_size = 1;
            break;
        case ELF64_DT_RELAENT:
            if (have_rela_entry_size) return -1;
            rela_entry_size = entry.value;
            have_rela_entry_size = 1;
            break;
        case ELF64_DT_RELACOUNT:
            if (have_rela_count_hint) return -1;
            rela_count_hint = entry.value;
            have_rela_count_hint = 1;
            break;
        case ELF64_DT_FLAGS:
            /* DF_TEXTREL asks the loader to modify executable mappings. */
            if (entry.value & 4ULL) return -1;
            break;
        case ELF64_DT_NEEDED:
        case ELF64_DT_PLTRELSZ:
        case ELF64_DT_REL:
        case ELF64_DT_RELSZ:
        case ELF64_DT_RELENT:
        case ELF64_DT_TEXTREL:
        case ELF64_DT_JMPREL:
        case ELF64_DT_RELRSZ:
        case ELF64_DT_RELR:
        case ELF64_DT_RELRENT:
            if (entry.value) return -1;
            break;
        default:
            break;
        }
    }
    if (!terminated || have_rela != have_rela_size ||
        (rela_size && (!have_rela_entry_size ||
                       rela_entry_size != sizeof(elf64_rela_t))) ||
        (!rela_size && have_rela_entry_size &&
         rela_entry_size != sizeof(elf64_rela_t)) ||
        rela_size % sizeof(elf64_rela_t) ||
        rela_size / sizeof(elf64_rela_t) > 65536U ||
        (have_rela_count_hint &&
         rela_count_hint > rela_size / sizeof(elf64_rela_t)) ||
        (rela_size && rela_address > UINT64_MAX - load_bias)) return -1;
    if (!rela_size) return 0;

    uint64_t rela_table = rela_address + load_bias;
    if (!elf_file_image_range(image, header, load_bias, rela_table,
                              rela_size) ||
        !vmm_user_range_ok(root, rela_table, rela_size, 0)) return -1;
    for (uint64_t offset = 0; offset < rela_size;
         offset += sizeof(elf64_rela_t)) {
        elf64_rela_t rela;
        if (elf_vm_copy(root, rela_table + offset, &rela,
                        sizeof(rela), 0) != 0 ||
            (uint32_t)rela.info != ELF64_R_X86_64_RELATIVE ||
            (rela.info >> 32) != 0 ||
            rela.offset > UINT64_MAX - load_bias) return -1;
        uint64_t target = rela.offset + load_bias;
        if (!elf_writable_image_range(image, header, load_bias,
                                      target, sizeof(uint64_t))) return -1;
        uint64_t relocated;
        if (rela.addend < 0) {
            uint64_t magnitude = (uint64_t)(-(rela.addend + 1)) + 1;
            if (load_bias < magnitude) return -1;
            relocated = load_bias - magnitude;
        } else {
            if ((uint64_t)rela.addend > UINT64_MAX - load_bias) return -1;
            relocated = load_bias + (uint64_t)rela.addend;
        }
        if (elf_vm_copy(root, target, &relocated, sizeof(relocated), 1) != 0)
            return -1;
    }
    return 0;
}

static size_t bounded_string_length(const char *s, size_t limit) {
    size_t length = 0;
    if (!s) return limit;
    while (length < limit && s[length]) ++length;
    return length;
}

static int elf_validate_string_vector(const char *const *strings,
                                     uint64_t count, uint64_t *total) {
    if (count > ELF64_MAX_ARG_COUNT || (count && !strings) || !total)
        return -1;
    for (uint64_t i = 0; i < count; ++i) {
        if (!strings[i] || *total >= ELF64_MAX_ARG_BYTES) return -1;
        size_t remaining = ELF64_MAX_ARG_BYTES - (size_t)*total;
        size_t length = bounded_string_length(strings[i], remaining);
        if (length >= remaining) return -1;
        *total += length + 1U;
    }
    return 0;
}

static int elf_copy_stack_string(uint8_t *stack_alias, uint64_t stack_base,
                                 uint64_t *cursor, const char *string,
                                 uint64_t *user_address) {
    if (!stack_alias || !cursor || !string || !user_address) return -1;
    size_t length = bounded_string_length(string, ELF64_MAX_ARG_BYTES);
    if (length >= ELF64_MAX_ARG_BYTES || *cursor < length + 1U) return -1;
    *cursor -= length + 1U;
    memcpy(stack_alias + *cursor, string, length + 1U);
    *user_address = stack_base + *cursor;
    return 0;
}

static int elf_read_vfs_image(const char *path, void **image_out,
                              uint64_t *size_out) {
    if (!path || !image_out || !size_out) return -1;
    *image_out = 0;
    *size_out = 0;
    vfs_file_t *file = 0;
    if (vfs_open(path, VFS_OPEN_READ, &file) != 0) return -1;
    vfs_node_info_t info;
    int failed = vfs_fstat(file, &info) != 0 || !info.size ||
                 info.size > ELF64_MAX_IMAGE_BYTES;
    void *image = failed ? 0 : kmalloc((size_t)info.size);
    if (!image) failed = 1;
    uint64_t offset = 0;
    while (!failed && offset < info.size) {
        size_t amount = (size_t)(info.size - offset);
        if (amount > 512) amount = 512;
        size_t received = 0;
        if (vfs_read(file, (uint8_t *)image + offset, amount, &received) != 0 ||
            received != amount) {
            failed = 1;
            break;
        }
        offset += received;
    }
    if (vfs_close(file) != 0) failed = 1;
    if (failed) {
        if (image) kfree(image);
        return -1;
    }
    *image_out = image;
    *size_out = info.size;
    return 0;
}

/* PT_TLS is metadata consumed by the dynamic linker, not a separate mapped
 * segment. The kernel validates its bounds but leaves TLS image creation and
 * FS-base setup to the interpreter. */
static int elf_tls_segment_valid(const void *image,
                                 const elf64_header_t *header,
                                 const elf64_phdr_t *ph,
                                 uint64_t image_size, uint64_t load_bias) {
    if (!ph || ph->filesz > ph->memsz ||
        ph->filesz > ELF64_MAX_IMAGE_BYTES ||
        ph->memsz > ELF64_MAX_IMAGE_BYTES ||
        !range_inside(ph->offset, ph->filesz, image_size) ||
        ph->vaddr > UINT64_MAX - load_bias ||
        (ph->align > 1 &&
         ((ph->align & (ph->align - 1)) != 0 ||
          ph->align > ELF64_MAX_IMAGE_BYTES ||
          (ph->offset & (ph->align - 1)) !=
              (ph->vaddr & (ph->align - 1))))) return 0;
    uint64_t start = ph->vaddr + load_bias;
    if (start < ELF64_USER_MIN || start >= ELF64_STACK_TOP ||
        ph->memsz > ELF64_STACK_TOP - start) return 0;
    if (!ph->filesz) return 1;

    /* A nonempty TLS template must be backed by bytes in a readable load
     * segment at the same file-to-virtual offset. Zero-fill-only PT_TLS does
     * not need a separately mapped source range. */
    for (uint16_t i = 0; i < header->phnum; ++i) {
        elf64_phdr_t load;
        memcpy(&load, (const uint8_t *)image + header->phoff +
                       (uint64_t)i * sizeof(load), sizeof(load));
        if (load.type != ELF64_PT_LOAD || !(load.flags & ELF64_PF_R) ||
            ph->offset < load.offset || ph->vaddr < load.vaddr) continue;
        uint64_t file_delta = ph->offset - load.offset;
        uint64_t virtual_delta = ph->vaddr - load.vaddr;
        if (file_delta == virtual_delta &&
            file_delta <= load.filesz &&
            ph->filesz <= load.filesz - file_delta &&
            virtual_delta <= load.memsz &&
            ph->filesz <= load.memsz - virtual_delta) return 1;
    }
    return 0;
}

/* Map an ELF64 ET_DYN interpreter into an existing address space. Relocation
 * is left to the interpreter's own _start/relocateSelf path. */
static int elf_map_interpreter(uint64_t root, const void *image,
                               uint64_t image_size, uint64_t *entry_out) {
    if (!image || !entry_out || image_size < sizeof(elf64_header_t) ||
        image_size > ELF64_MAX_IMAGE_BYTES) return -1;
    elf64_header_t header;
    memcpy(&header, image, sizeof(header));
    if (header.ident[0] != 0x7f || header.ident[1] != 'E' ||
        header.ident[2] != 'L' || header.ident[3] != 'F' ||
        header.ident[4] != 2 || header.ident[5] != 1 ||
        header.ident[6] != 1 || header.type != ELF64_ET_DYN ||
        header.machine != 62 || header.version != 1 ||
        header.ehsize != sizeof(header) ||
        header.phentsize != sizeof(elf64_phdr_t) || !header.phnum ||
        header.phnum > ELF64_MAX_PHDRS ||
        !range_inside(header.phoff,
                      (uint64_t)header.phnum * sizeof(elf64_phdr_t),
                      image_size)) return -1;

    uint64_t entry = header.entry + ELF64_INTERPRETER_BASE;
    if (entry < ELF64_INTERPRETER_BASE) return -1;
    uint64_t total_bytes = 0;
    uint64_t total_pages = 0;
    int load_count = 0;
    int entry_executable = 0;
    int have_tls_segment = 0;
    for (uint16_t i = 0; i < header.phnum; ++i) {
        elf64_phdr_t ph;
        memcpy(&ph, (const uint8_t *)image + header.phoff +
                        (uint64_t)i * sizeof(ph), sizeof(ph));
        if (ph.type == ELF64_PT_INTERP) return -1;
        if (ph.type == ELF64_PT_TLS) {
            if (have_tls_segment ||
                !elf_tls_segment_valid(image, &header, &ph, image_size,
                                       ELF64_INTERPRETER_BASE)) return -1;
            have_tls_segment = 1;
            continue;
        }
        if (ph.type != ELF64_PT_LOAD) continue;
        if (!ph.memsz || ph.filesz > ph.memsz || !(ph.flags & ELF64_PF_R) ||
            (ph.flags & ~(ELF64_PF_R | ELF64_PF_W | ELF64_PF_X)) ||
            ((ph.flags & (ELF64_PF_W | ELF64_PF_X)) ==
             (ELF64_PF_W | ELF64_PF_X)) ||
            !range_inside(ph.offset, ph.filesz, image_size) ||
            ph.vaddr > UINT64_MAX - ELF64_INTERPRETER_BASE ||
            (ph.offset & (PAGE_SIZE - 1)) != (ph.vaddr & (PAGE_SIZE - 1)) ||
            (ph.align > 1 &&
             ((ph.align & (ph.align - 1)) != 0 ||
              (ph.offset & (ph.align - 1)) !=
                  (ph.vaddr & (ph.align - 1)))) ||
            ph.memsz > ELF64_MAX_IMAGE_BYTES ||
            total_bytes > ELF64_MAX_IMAGE_BYTES - ph.memsz)
            return -1;
        uint64_t start = ph.vaddr + ELF64_INTERPRETER_BASE;
        if (start < ELF64_USER_MIN || start >= ELF64_STACK_TOP ||
            ph.memsz > ELF64_STACK_TOP - start ||
            start + ph.memsz > UINT64_MAX - (PAGE_SIZE - 1)) return -1;
        uint64_t page = start & ~(PAGE_SIZE - 1);
        uint64_t page_end = (start + ph.memsz + PAGE_SIZE - 1) &
                            ~(PAGE_SIZE - 1);
        uint64_t pages = (page_end - page) / PAGE_SIZE;
        if (pages > VMM_USER_OWNED_PAGE_LIMIT ||
            total_pages > VMM_USER_OWNED_PAGE_LIMIT - pages) return -1;
        total_pages += pages;
        total_bytes += ph.memsz;
        load_count++;
        if ((ph.flags & ELF64_PF_X) && entry >= start &&
            entry - start < ph.filesz) entry_executable = 1;

        for (; page < page_end; page += PAGE_SIZE) {
            uint64_t frame = pmm_alloc_user_frames(1);
            if (!frame) return -1;
            memset((void *)pmm_phys_to_virt(frame), 0, PAGE_SIZE);
            int mapped = (ph.flags & ELF64_PF_X)
                ? vmm_map_user_owned_code(root, page, frame)
                : vmm_map_user_owned(root, page, frame,
                                     (ph.flags & ELF64_PF_W) != 0);
            if (mapped != 0) {
                pmm_free_frames(frame, 1);
                return -1;
            }
            uint64_t copy_start = page > start ? page : start;
            uint64_t file_end = start + ph.filesz;
            uint64_t copy_end = page + PAGE_SIZE < file_end
                ? page + PAGE_SIZE : file_end;
            if (copy_start < copy_end) {
                uint64_t src = ph.offset + copy_start - start;
                uint64_t dst = copy_start - page;
                memcpy((uint8_t *)pmm_phys_to_virt(frame) + dst,
                       (const uint8_t *)image + src,
                       (size_t)(copy_end - copy_start));
            }
        }
    }
    if (!load_count || !entry_executable) return -1;
    *entry_out = entry;
    return 0;
}

/* Load ET_EXEC, relocation-only static PIE images, and dynamic ELF programs
 * whose PT_INTERP can be read through the boot VFS. The interpreter handles
 * shared-object discovery and symbol relocations in user mode. */
uint64_t load_elf64_user_image_args(
                              const void *image, uint64_t image_size,
                              const char *execfn,
                              const char *const *argv, uint64_t argc,
                              const char *const *envp, uint64_t envc,
                              uint64_t *entry_out, uint64_t *stack_out,
                              uint64_t *brk_base_out,
                              uint64_t *brk_limit_out) {
    if (!image || !execfn || !entry_out || !stack_out || !brk_base_out ||
        !brk_limit_out ||
        image_size < sizeof(elf64_header_t) ||
        image_size > ELF64_MAX_IMAGE_BYTES) return 0;
    size_t execfn_length = bounded_string_length(execfn, 4096);
    uint64_t argument_bytes = 0;
    if (!execfn_length || execfn_length >= 4096 ||
        elf_validate_string_vector(argv, argc, &argument_bytes) != 0 ||
        elf_validate_string_vector(envp, envc, &argument_bytes) != 0)
        return 0;

    elf64_header_t header;
    memcpy(&header, image, sizeof(header));
    if (header.ident[0] != 0x7f || header.ident[1] != 'E' ||
        header.ident[2] != 'L' || header.ident[3] != 'F' ||
        header.ident[4] != 2 || header.ident[5] != 1 ||
        header.ident[6] != 1 ||
        (header.type != ELF64_ET_EXEC && header.type != ELF64_ET_DYN) ||
        header.machine != 62 ||
        header.version != 1 || header.ehsize != sizeof(header) ||
        header.phentsize != sizeof(elf64_phdr_t) || !header.phnum ||
        header.phnum > ELF64_MAX_PHDRS ||
        !range_inside(header.phoff,
                      (uint64_t)header.phnum * sizeof(elf64_phdr_t),
                      image_size)) return 0;

    char interpreter_path[ELF64_INTERPRETER_PATH_MAX];
    memset(interpreter_path, 0, sizeof(interpreter_path));
    int have_interpreter = 0;
    for (uint16_t i = 0; i < header.phnum; ++i) {
        elf64_phdr_t ph;
        memcpy(&ph, (const uint8_t *)image + header.phoff +
                        (uint64_t)i * sizeof(ph), sizeof(ph));
        if (ph.type != ELF64_PT_INTERP) continue;
        if (have_interpreter || ph.filesz < 2 ||
            ph.filesz > sizeof(interpreter_path) ||
            !range_inside(ph.offset, ph.filesz, image_size)) return 0;
        const char *path = (const char *)image + ph.offset;
        if (path[0] != '/' || path[ph.filesz - 1] != '\0') return 0;
        for (uint64_t j = 0; j + 1 < ph.filesz; ++j) {
            if (!path[j]) return 0;
        }
        /* VFS paths are canonical and do not follow symbolic links. Reject
         * dot components here so the interpreter cannot escape its root. */
        for (uint64_t j = 0; j < ph.filesz - 1; ++j) {
            if (path[j] == '\\') return 0;
            if (path[j] == '.' && (j == 0 || path[j - 1] == '/') &&
                (path[j + 1] == '/' || path[j + 1] == '\0' ||
                 (path[j + 1] == '.' &&
                  (path[j + 2] == '/' || path[j + 2] == '\0')))) return 0;
        }
        memcpy(interpreter_path, path, (size_t)ph.filesz);
        have_interpreter = 1;
    }
    if (have_interpreter && header.type != ELF64_ET_DYN &&
        header.type != ELF64_ET_EXEC) return 0;

    uint64_t load_bias = header.type == ELF64_ET_DYN
        ? (have_interpreter ? ELF64_PIE_BASE : ELF64_STATIC_PIE_BASE) : 0;
    if (header.entry > UINT64_MAX - load_bias) return 0;
    uint64_t entry_address = header.entry + load_bias;

    uint64_t root = vmm_create_addrspace();
    if (!root) return 0;
    uint64_t total_image_bytes = 0;
    uint64_t total_image_pages = 0;
    uint64_t max_segment_end = 0;
    uint64_t phdr_vaddr = 0;
    uint64_t phdr_table_size = (uint64_t)header.phnum *
                               sizeof(elf64_phdr_t);
    elf64_phdr_t dynamic_segment = {0};
    int have_dynamic_segment = 0;
    int have_tls_segment = 0;
    int load_segments = 0;
    int entry_executable = 0;

    for (uint16_t i = 0; i < header.phnum; ++i) {
        elf64_phdr_t ph;
        uint64_t ph_offset = header.phoff +
                             (uint64_t)i * sizeof(elf64_phdr_t);
        memcpy(&ph, (const uint8_t *)image + ph_offset, sizeof(ph));
        if (ph.type == ELF64_PT_TLS) {
            /* The kernel only maps the loadable template; user space
             * (a dynamic linker or a static libc) consumes PT_TLS. Keep the
             * structural checks, including for static executables, but do not
             * require a PT_INTERP just to carry a TLS segment. */
            if (have_tls_segment ||
                !elf_tls_segment_valid(image, &header, &ph, image_size,
                                       load_bias)) {
                vmm_destroy_addrspace(root);
                return 0;
            }
            have_tls_segment = 1;
            continue;
        }
        if (ph.type == ELF64_PT_DYNAMIC &&
             ((header.type != ELF64_ET_DYN && !have_interpreter) ||
              have_dynamic_segment)) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        if (ph.type == ELF64_PT_DYNAMIC) {
            dynamic_segment = ph;
            have_dynamic_segment = 1;
            continue;
        }
        if (ph.type != ELF64_PT_LOAD) continue;

        if (ph.vaddr > UINT64_MAX - load_bias) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        uint64_t mapped_vaddr = ph.vaddr + load_bias;
        if (!ph.memsz || ph.filesz > ph.memsz || !(ph.flags & ELF64_PF_R) ||
            (ph.flags & ~(ELF64_PF_R | ELF64_PF_W | ELF64_PF_X)) ||
            ((ph.flags & (ELF64_PF_W | ELF64_PF_X)) ==
             (ELF64_PF_W | ELF64_PF_X)) ||
            !range_inside(ph.offset, ph.filesz, image_size) ||
            mapped_vaddr < ELF64_USER_MIN ||
            mapped_vaddr >= ELF64_STACK_TOP ||
            ph.memsz > ELF64_STACK_TOP - mapped_vaddr ||
            (ph.offset & (PAGE_SIZE - 1)) != (ph.vaddr & (PAGE_SIZE - 1)) ||
            (ph.align > 1 &&
             ((ph.align & (ph.align - 1)) != 0 ||
              (ph.offset & (ph.align - 1)) !=
                  (ph.vaddr & (ph.align - 1)))) ||
            ph.memsz > ELF64_MAX_IMAGE_BYTES ||
            total_image_bytes > ELF64_MAX_IMAGE_BYTES - ph.memsz) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        if (header.phoff >= ph.offset &&
            header.phoff - ph.offset <= ph.filesz &&
            phdr_table_size <= ph.filesz - (header.phoff - ph.offset)) {
            uint64_t delta = header.phoff - ph.offset;
            if (mapped_vaddr > UINT64_MAX - delta) {
                vmm_destroy_addrspace(root);
                return 0;
            }
            phdr_vaddr = mapped_vaddr + delta;
        }
        total_image_bytes += ph.memsz;
        load_segments++;
        if ((ph.flags & ELF64_PF_X) && entry_address >= mapped_vaddr &&
            entry_address - mapped_vaddr < ph.filesz) entry_executable = 1;

        uint64_t segment_end = mapped_vaddr + ph.memsz;
        if (segment_end > max_segment_end) max_segment_end = segment_end;
        if (segment_end > UINT64_MAX - (PAGE_SIZE - 1)) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        uint64_t page = mapped_vaddr & ~(PAGE_SIZE - 1);
        uint64_t page_end = (segment_end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
        uint64_t segment_pages = (page_end - page) / PAGE_SIZE;
        if (page_end > ELF64_STACK_TOP ||
            segment_pages > VMM_USER_OWNED_PAGE_LIMIT ||
            total_image_pages > VMM_USER_OWNED_PAGE_LIMIT - segment_pages) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        total_image_pages += segment_pages;

        for (; page < page_end; page += PAGE_SIZE) {
            uint64_t frame = pmm_alloc_user_frames(1);
            if (!frame) {
                vmm_destroy_addrspace(root);
                return 0;
            }
            int map_result = (ph.flags & ELF64_PF_X)
                ? vmm_map_user_owned_code(root, page, frame)
                : vmm_map_user_owned(root, page,
                                     frame, (ph.flags & ELF64_PF_W) != 0);
            if (map_result != 0) {
                pmm_free_frames(frame, 1);
                vmm_destroy_addrspace(root);
                return 0;
            }

            uint64_t copy_start = page > mapped_vaddr ? page : mapped_vaddr;
            uint64_t file_end = mapped_vaddr + ph.filesz;
            uint64_t copy_end = page + PAGE_SIZE < file_end
                ? page + PAGE_SIZE : file_end;
            if (copy_start < copy_end) {
                uint64_t src_offset = ph.offset + copy_start - mapped_vaddr;
                uint64_t dst_offset = copy_start - page;
                uint64_t bytes = copy_end - copy_start;
                memcpy((uint8_t *)pmm_phys_to_virt(frame) + dst_offset,
                       (const uint8_t *)image + src_offset, (size_t)bytes);
            }
        }
    }

    if (!load_segments || !entry_executable ||
        entry_address >= ELF64_USER_TOP) {
        vmm_destroy_addrspace(root);
        return 0;
    }

    if (!have_interpreter && elf_apply_relative_relocations(
            root, image, &header, image_size, load_bias,
            have_dynamic_segment ? &dynamic_segment : 0) != 0) {
        vmm_destroy_addrspace(root);
        return 0;
    }

    uint64_t initial_entry = entry_address;
    if (have_interpreter) {
        void *interpreter_image = 0;
        uint64_t interpreter_size = 0;
        uint64_t interpreter_entry = 0;
        if (elf_read_vfs_image(interpreter_path, &interpreter_image,
                               &interpreter_size) != 0) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        int map_result = elf_map_interpreter(root, interpreter_image,
                                             interpreter_size,
                                             &interpreter_entry);
        kfree(interpreter_image);
        if (map_result != 0) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        initial_entry = interpreter_entry;
    }

    uint64_t brk_base = (max_segment_end + PAGE_SIZE - 1) &
                        ~(PAGE_SIZE - 1);
    uint64_t stack_pages = ELF64_STACK_PAGES;
    uint64_t stack_base = ELF64_STACK_TOP - stack_pages * PAGE_SIZE;
    /* Keep the low-PIE heap ceiling at its previous low-address boundary so
     * heap growth cannot enter the Linux mmap area at 0x100000000. A high
     * static PIE cannot use that ceiling; give it the same heap budget above
     * its own image, bounded by the high stack. */
    uint64_t low_brk_limit = ELF64_LOW_STACK_TOP -
                             (stack_pages + 1U) * PAGE_SIZE;
    uint64_t brk_limit = low_brk_limit;
    if (header.type == ELF64_ET_DYN && !have_interpreter) {
        uint64_t guard = (stack_pages + 1U) * PAGE_SIZE;
        uint64_t stack_ceiling = stack_base > guard ? stack_base - guard : 0;
        if (brk_base <= UINT64_MAX - low_brk_limit)
            brk_limit = brk_base + low_brk_limit;
        else
            brk_limit = 0;
        if (brk_limit > stack_ceiling) brk_limit = stack_ceiling;
    }
    if (!phdr_vaddr) {
        /* ELF permits the program-header table to sit outside PT_LOAD file
         * ranges. Map a read-only copy just above the image and reserve that
         * page from brk so auxv metadata stays mapped for the process life. */
        if (phdr_table_size > PAGE_SIZE || total_image_pages >=
                VMM_USER_OWNED_PAGE_LIMIT || brk_base >= brk_limit ||
            brk_base > UINT64_MAX - PAGE_SIZE) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        uint64_t frame = pmm_alloc_user_frames(1);
        if (!frame) {
            vmm_destroy_addrspace(root);
            return 0;
        }
        if (vmm_map_user_owned(root, brk_base, frame, 0) != 0) {
            pmm_free_frames(frame, 1);
            vmm_destroy_addrspace(root);
            return 0;
        }
        memcpy((void *)pmm_phys_to_virt(frame),
               (const uint8_t *)image + header.phoff,
               (size_t)phdr_table_size);
        phdr_vaddr = brk_base;
        brk_base += PAGE_SIZE;
    }
    if (!vmm_user_range_ok(root, phdr_vaddr, phdr_table_size, 0)) {
        vmm_destroy_addrspace(root);
        return 0;
    }
    if (brk_base >= brk_limit) {
        vmm_destroy_addrspace(root);
        return 0;
    }

    uint64_t stack_frame = pmm_alloc_user_frames(stack_pages);
    if (!stack_frame || vmm_map_user_owned_range(
            root, stack_base, stack_frame, stack_pages, 1, 0) != 0) {
        if (stack_frame) pmm_free_frames(stack_frame, stack_pages);
        vmm_destroy_addrspace(root);
        return 0;
    }

    uint8_t *stack_alias = (uint8_t *)pmm_phys_to_virt(stack_frame);
    uint64_t argv_user[ELF64_MAX_ARG_COUNT];
    uint64_t envp_user[ELF64_MAX_ARG_COUNT];
    uint64_t stack_cursor = stack_pages * PAGE_SIZE;
    uint64_t execfn_user = 0;
    uint64_t random_user = 0;
    uint8_t random_bytes[16];
    int have_random = kernel_rng_bytes(random_bytes,
                                        sizeof(random_bytes)) == 0;
    if (!have_random) {
        vmm_destroy_addrspace(root);
        return 0;
    }

    if (elf_copy_stack_string(stack_alias, stack_base, &stack_cursor,
                              execfn, &execfn_user) != 0) {
        vmm_destroy_addrspace(root);
        return 0;
    }
    for (uint64_t i = envc; i > 0; --i) {
        if (elf_copy_stack_string(stack_alias, stack_base, &stack_cursor,
                                  envp[i - 1U], &envp_user[i - 1U]) != 0) {
            vmm_destroy_addrspace(root);
            return 0;
        }
    }
    for (uint64_t i = argc; i > 0; --i) {
        if (elf_copy_stack_string(stack_alias, stack_base, &stack_cursor,
                                  argv[i - 1U], &argv_user[i - 1U]) != 0) {
            vmm_destroy_addrspace(root);
            return 0;
        }
    }
    if (stack_cursor < sizeof(random_bytes)) {
        vmm_destroy_addrspace(root);
        return 0;
    }
    stack_cursor -= sizeof(random_bytes);
    random_user = stack_base + stack_cursor;
    memcpy(stack_alias + stack_cursor, random_bytes, sizeof(random_bytes));

    uint64_t initial_stack[3U + 2U * ELF64_MAX_ARG_COUNT + 18U];
    uint64_t word_count = 0;
    initial_stack[word_count++] = argc;
    for (uint64_t i = 0; i < argc; ++i)
        initial_stack[word_count++] = argv_user[i];
    initial_stack[word_count++] = 0;
    for (uint64_t i = 0; i < envc; ++i)
        initial_stack[word_count++] = envp_user[i];
    initial_stack[word_count++] = 0;
    initial_stack[word_count++] = ELF64_AT_PHDR;
    initial_stack[word_count++] = phdr_vaddr;
    initial_stack[word_count++] = ELF64_AT_PHENT;
    initial_stack[word_count++] = sizeof(elf64_phdr_t);
    initial_stack[word_count++] = ELF64_AT_PHNUM;
    initial_stack[word_count++] = header.phnum;
    initial_stack[word_count++] = ELF64_AT_PAGESZ;
    initial_stack[word_count++] = PAGE_SIZE;
    initial_stack[word_count++] = ELF64_AT_ENTRY;
    initial_stack[word_count++] = entry_address;
    initial_stack[word_count++] = ELF64_AT_BASE;
    initial_stack[word_count++] = have_interpreter
        ? ELF64_INTERPRETER_BASE : 0;
    initial_stack[word_count++] = ELF64_AT_RANDOM;
    initial_stack[word_count++] = random_user;
    initial_stack[word_count++] = ELF64_AT_EXECFN;
    initial_stack[word_count++] = execfn_user;
    initial_stack[word_count++] = ELF64_AT_NULL;
    initial_stack[word_count++] = 0;

    uint64_t stack_bytes = word_count * sizeof(uint64_t);
    if (stack_cursor < stack_bytes) {
        vmm_destroy_addrspace(root);
        return 0;
    }
    uint64_t stack_offset = (stack_cursor - stack_bytes) & ~15ULL;
    uint64_t stack_rsp = stack_base + stack_offset;
    if (stack_rsp >= stack_base + stack_cursor) {
        vmm_destroy_addrspace(root);
        return 0;
    }
    memcpy(stack_alias + stack_offset, initial_stack,
           (size_t)stack_bytes);

    *entry_out = initial_entry;
    *stack_out = stack_rsp;
    *brk_base_out = brk_base;
    *brk_limit_out = brk_limit;
    return root;
}

uint64_t load_elf64_user_image(const void *image, uint64_t image_size,
                              const char *argv0, uint64_t *entry_out,
                              uint64_t *stack_out, uint64_t *brk_base_out,
                              uint64_t *brk_limit_out) {
    if (!argv0) return 0;
    const char *argv[] = { argv0 };
    return load_elf64_user_image_args(
        image, image_size, argv0, argv, 1, 0, 0, entry_out, stack_out,
        brk_base_out, brk_limit_out);
}
