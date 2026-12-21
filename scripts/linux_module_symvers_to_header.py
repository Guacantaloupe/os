#!/usr/bin/env python3
"""Generate a sorted C symbol-policy table for a Linux driver profile."""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import sys

import linux_netdev_layout_profile


MAX_PROFILE_SYMBOLS = 1 << 16
MAX_SYMBOL_NAME_BYTES = 255
MAX_NAMESPACE_NAME_BYTES = 127
MAX_GUEST_PERCPU_SIZE = 256 * 1024
EXPORT_SYMBOL = "EXPORT_SYMBOL"
EXPORT_SYMBOL_GPL = "EXPORT_SYMBOL_GPL"
IDENTIFIER_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
CRC_RE = re.compile(r"^0[xX][0-9A-Fa-f]{1,8}$")
SG_LAYOUT_IMPORTS = {
    "sg_init_table", "sg_alloc_table", "sg_free_table",
    "sg_init_one", "sg_next", "sg_nents", "sg_nents_for_len",
    "sg_last", "dma_map_page_attrs", "dma_unmap_page_attrs",
    "dma_map_sg_attrs", "dma_unmap_sg_attrs",
    "__dma_sync_sg_for_cpu", "__dma_sync_sg_for_device",
}
PAGE_LAYOUT_IMPORTS = {
    "sg_init_one", "dma_map_page_attrs", "dma_unmap_page_attrs",
    "dma_map_sg_attrs", "dma_unmap_sg_attrs",
    "__dma_sync_sg_for_cpu", "__dma_sync_sg_for_device",
    "alloc_pages", "alloc_pages_noprof", "__free_pages",
}
STRUCT_PAGE_FIELD_IMPORTS = {
    "alloc_pages", "alloc_pages_noprof", "__free_pages",
}
WORKQUEUE_LAYOUT_IMPORTS = {
    "__alloc_workqueue_key", "alloc_workqueue", "destroy_workqueue",
    "queue_work_on", "cancel_work_sync", "work_busy",
    "system_percpu_wq", "system_wq",
    "init_timer_key", "delayed_work_timer_fn", "queue_delayed_work_on",
    "cancel_delayed_work_sync", "mod_delayed_work_on", "jiffies",
    "mod_timer", "timer_delete_sync",
}
PCI_LAYOUT_SCHEMA = "os-linux-pci-layout-v1"
PCI_LAYOUT_FIELDS = {
    "pci_device_id": {
        "vendor": (4, 4), "device": (4, 4),
        "subvendor": (4, 4), "subdevice": (4, 4),
        "class": (4, 4), "class_mask": (4, 4),
        "driver_data": (8, 8),
        "override_only": (4, 4),
    },
    "pci_driver": {
        "name": (8, 8), "id_table": (8, 8),
        "probe": (8, 8), "remove": (8, 8),
    },
    "pci_dev": {
        "dev": (0, 8), "bus": (8, 8), "devfn": (4, 4),
        "vendor": (2, 2), "device": (2, 2),
        "subsystem_vendor": (2, 2), "subsystem_device": (2, 2),
        "class": (4, 4), "revision": (1, 1), "irq": (4, 4),
        "resource": (0, 8),
    },
    "device": {"parent": (8, 8), "bus": (8, 8), "driver": (8, 8),
               "driver_data": (8, 8), "class": (8, 8),
               "kobj": (8, 8), "init_name": (8, 8)},
    "device_driver": {"name": (8, 8), "bus": (8, 8)},
    "bus_type": {"name": (8, 8)},
    "class": {"name": (8, 8)},
    "pci_bus": {"number": (1, 1)},
    "resource": {"start": (8, 8), "end": (8, 8), "flags": (8, 8)},
    "kobject": {"name": (8, 8)},
}
PCI_LAYOUT_C_FIELDS = {
    "pci_device_id": {
        "class": "class_code",
    },
    "pci_driver": {},
    "pci_dev": {"class": "class_code"},
    "device": {},
    "device_driver": {},
    "bus_type": {},
    "class": {},
    "pci_bus": {},
    "resource": {},
    "kobject": {},
}

try:
    from linux_btf_pci_layout import (
        Btf, BtfError, elf_btf_section, extract_layout,
        extract_work_struct_layout, extract_timer_layout,
    )
except ModuleNotFoundError:
    # Also allow this script to be imported as scripts.linux_module_symvers_to_header.
    from scripts.linux_btf_pci_layout import (
        Btf, BtfError, elf_btf_section, extract_layout,
        extract_work_struct_layout, extract_timer_layout,
    )


class SymversError(Exception):
    """Raised when Module.symvers or generator arguments are invalid."""


def fail(message: str) -> None:
    raise SymversError(message)


def read_allowlist(path: Path | None) -> set[str] | None:
    if path is None:
        return None
    selected: set[str] = set()
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except OSError as error:
        fail(f"cannot read allowlist {path}: {error}")
    for line_number, raw_line in enumerate(lines, 1):
        name = raw_line.strip()
        if not name or name.startswith("#"):
            continue
        try:
            encoded = name.encode("ascii")
        except UnicodeEncodeError:
            fail(f"allowlist line {line_number}: symbol name is not ASCII")
        if (len(encoded) > MAX_SYMBOL_NAME_BYTES or
                any(not 0x21 <= ord(character) <= 0x7E for character in name)):
            fail(f"allowlist line {line_number}: invalid symbol name {name!r}")
        if name in selected:
            fail(f"allowlist line {line_number}: duplicate symbol {name!r}")
        selected.add(name)
    if not selected:
        fail("allowlist contains no symbol names")
    return selected


def parse_symvers(path: Path, selected: set[str] | None
                  ) -> tuple[list[tuple[str, int, int, str, int]], str]:
    try:
        raw_data = path.read_bytes()
        lines = raw_data.decode("utf-8").splitlines()
    except OSError as error:
        fail(f"cannot read Module.symvers {path}: {error}")
    except UnicodeDecodeError as error:
        fail(f"Module.symvers is not valid UTF-8: {error}")

    symbols: dict[str, tuple[int, int, str]] = {}
    for line_number, line in enumerate(lines, 1):
        if not line or line.startswith("#"):
            continue
        fields = line.split("\t")
        if len(fields) == 4:
            fields.append("")  # Older exporters omit an empty namespace column.
        if len(fields) != 5:
            fail(f"{path}:{line_number}: expected five tab-separated fields")
        crc_text, name, _module, export_type, namespace = fields
        if not CRC_RE.fullmatch(crc_text):
            fail(f"{path}:{line_number}: invalid CRC {crc_text!r}")
        if export_type == EXPORT_SYMBOL:
            flags = 0
        elif export_type == EXPORT_SYMBOL_GPL:
            flags = 1
        else:
            fail(f"{path}:{line_number}: unsupported export type "
                 f"{export_type!r}")
        try:
            name_bytes = name.encode("ascii")
        except UnicodeEncodeError:
            fail(f"{path}:{line_number}: symbol name is not ASCII")
        if (not name or len(name_bytes) > MAX_SYMBOL_NAME_BYTES or
                any(not 0x21 <= ord(character) <= 0x7E for character in name)):
            fail(f"{path}:{line_number}: invalid symbol name {name!r}")
        try:
            namespace_bytes = namespace.encode("ascii")
        except UnicodeEncodeError:
            fail(f"{path}:{line_number}: namespace is not ASCII")
        if (len(namespace_bytes) > MAX_NAMESPACE_NAME_BYTES or
                any(not 0x21 <= ord(character) <= 0x7E
                    for character in namespace)):
            fail(f"{path}:{line_number}: invalid namespace {namespace!r}")
        crc = int(crc_text, 16)
        if name in symbols:
            fail(f"{path}:{line_number}: duplicate exported symbol {name!r}")
        symbols[name] = (crc, flags, namespace)

    if not symbols:
        fail(f"{path}: no symbols found")
    if selected is not None:
        missing = sorted(selected - set(symbols))
        if missing:
            fail("allowlisted symbols absent from Module.symvers: " +
                 ", ".join(missing[:16]))
        symbols = {name: symbols[name] for name in selected}
    private_namespace_symbols = sorted(
        name for name, (_crc, _flags, namespace) in symbols.items()
        if namespace.startswith("module:")
    )
    if private_namespace_symbols:
        fail("module-private exports cannot be included in a driver profile: "
             + ", ".join(private_namespace_symbols[:16]))
    if len(symbols) > MAX_PROFILE_SYMBOLS:
        fail(f"selected {len(symbols)} symbols, profile limit is "
             f"{MAX_PROFILE_SYMBOLS}; provide an allowlist")
    rows = [
        (name, *symbols[name], 0xFFFFFFFF)
        for name in sorted(symbols, key=lambda item: item.encode("ascii"))
    ]
    return rows, hashlib.sha256(raw_data).hexdigest()


def parse_system_map(path: Path, rows: list[tuple[str, int, int, str, int]],
                     percpu_names: set[str] | None
                     ) -> tuple[list[tuple[str, int, int, str, int]], int, str]:
    try:
        raw_data = path.read_bytes()
        lines = raw_data.decode("ascii").splitlines()
    except OSError as error:
        fail(f"cannot read target System.map {path}: {error}")
    except UnicodeDecodeError as error:
        fail(f"System.map is not ASCII: {error}")

    symbols: dict[str, int] = {}
    conflicting_symbols: set[str] = set()
    for line_number, line in enumerate(lines, 1):
        fields = line.split()
        if not fields:
            continue
        if len(fields) != 3 or not re.fullmatch(r"[0-9A-Fa-f]+", fields[0]) or \
                len(fields[1]) != 1:
            fail(f"{path}:{line_number}: expected address, type, and symbol")
        address = int(fields[0], 16)
        name = fields[2]
        if name in symbols and symbols[name] != address:
            conflicting_symbols.add(name)
            continue
        symbols[name] = address
    percpu_names = percpu_names or set()
    ambiguous_required = conflicting_symbols & (percpu_names | {
        "__per_cpu_start", "__per_cpu_end"})
    if ambiguous_required:
        fail("System.map has conflicting addresses for required per-CPU "
             "symbols: " + ", ".join(sorted(ambiguous_required)))
    if "__per_cpu_start" not in symbols or "__per_cpu_end" not in symbols:
        fail("System.map must contain __per_cpu_start and __per_cpu_end")
    start = symbols["__per_cpu_start"]
    end = symbols["__per_cpu_end"]
    if end <= start or end - start > 0xFFFFFFFF:
        fail("System.map has an invalid or oversized per-CPU range")

    selected_rows = {name for name, *_rest in rows}
    if percpu_names and end - start > MAX_GUEST_PERCPU_SIZE:
        fail("target per-CPU range exceeds the guest's bounded data limit")
    missing_exports = sorted(percpu_names - selected_rows)
    if missing_exports:
        fail("per-CPU allowlist symbols must also be in the export allowlist: "
             + ", ".join(missing_exports[:16]))
    offsets: dict[str, int] = {}
    for name in percpu_names:
        address = symbols.get(name)
        if address is None or not start <= address < end:
            fail(f"per-CPU allowlist symbol {name!r} is outside the target range")
        offsets[name] = address - start
    mapped_rows = [
        (name, crc, flags, namespace, offsets.get(name, 0xFFFFFFFF))
        for name, crc, flags, namespace, _old_offset in rows
    ]
    guest_percpu_size = end - start if percpu_names else 0
    return mapped_rows, guest_percpu_size, hashlib.sha256(raw_data).hexdigest()


def parse_kernel_config(
        path: Path) -> tuple[bool, bool, bool, bool, int, str]:
    try:
        raw_data = path.read_bytes()
        lines = raw_data.decode("ascii").splitlines()
    except OSError as error:
        fail(f"cannot read target kernel config {path}: {error}")
    except UnicodeDecodeError as error:
        fail(f"target kernel config is not ASCII: {error}")
    vmemmap = "CONFIG_SPARSEMEM_VMEMMAP=y" in lines
    need_sg_dma_length = "CONFIG_NEED_SG_DMA_LENGTH=y" in lines
    need_sg_dma_flags = "CONFIG_NEED_SG_DMA_FLAGS=y" in lines
    arch_no_sg_chain = "CONFIG_ARCH_NO_SG_CHAIN=y" in lines
    nr_cpus_values = [line.partition("=")[2] for line in lines
                      if line.startswith("CONFIG_NR_CPUS=")]
    if len(nr_cpus_values) > 1:
        fail("target kernel config repeats CONFIG_NR_CPUS")
    # include/linux/threads.h falls back to CONFIG_NR_CPUS=1 when the
    # architecture config does not define it. Preserve that target ABI
    # default instead of leaving WORK_CPU_UNBOUND unpinned.
    nr_cpus = 1
    if nr_cpus_values:
        try:
            nr_cpus = int(nr_cpus_values[0], 10)
        except ValueError:
            fail("target kernel CONFIG_NR_CPUS is not an integer")
        if nr_cpus <= 0 or nr_cpus > 0x7FFFFFFF:
            fail("target kernel CONFIG_NR_CPUS is out of range")
    return (vmemmap, need_sg_dma_length, need_sg_dma_flags,
            arch_no_sg_chain, nr_cpus,
            hashlib.sha256(raw_data).hexdigest())


def c_string(value: str) -> str:
    escaped = value.replace("\\", "\\\\").replace('"', '\\"')
    return f'"{escaped}"'


def canonical_x64(value: int) -> bool:
    if value < 0 or value > 0xFFFFFFFFFFFFFFFF:
        return False
    canonical48 = ((value >> 47) == 0 or
                   (value >> 47) == 0x1FFFF)
    canonical57 = ((value >> 56) == 0 or
                   (value >> 56) == 0x7F)
    return canonical48 or canonical57


def parse_pci_layout(path: Path | None, btf_path: Path | None,
                     vermagic: str, profile_id: int
                     ) -> tuple[dict[str, object] | None,
                                dict[str, int] | None, str]:
    if btf_path is None:
        if path is not None:
            fail("--pci-layout-json requires --kernel-btf")
        return None, None, ""
    try:
        btf_bytes = btf_path.read_bytes()
        actual_digest = hashlib.sha256(btf_bytes).hexdigest()
        parsed_btf = Btf(elf_btf_section(btf_bytes), 8)
        actual_structs = extract_layout(parsed_btf)
        work_struct_layout = extract_work_struct_layout(parsed_btf)
    except OSError as error:
        fail(f"cannot read target kernel BTF {btf_path}: {error}")
    except BtfError as error:
        fail(f"cannot extract required layouts from target kernel BTF: {error}")
    if path is None:
        return {"btf_sha256": actual_digest, "structs": actual_structs}, \
            work_struct_layout, actual_digest
    try:
        raw = path.read_text(encoding="utf-8")
        document = json.loads(raw)
    except OSError as error:
        fail(f"cannot read PCI layout {path}: {error}")
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        fail(f"PCI layout is not valid UTF-8 JSON: {error}")
    if not isinstance(document, dict) or set(document) != {
            "schema", "profile_id", "vermagic", "source_btf_sha256",
            "structs"}:
        fail("PCI layout must contain exactly schema, profile_id, vermagic, "
             "source_btf_sha256, and structs")
    if document["schema"] != PCI_LAYOUT_SCHEMA:
        fail(f"PCI layout schema must be {PCI_LAYOUT_SCHEMA!r}")
    try:
        layout_profile_id = int(document["profile_id"], 0) \
            if isinstance(document["profile_id"], str) else \
            document["profile_id"]
    except (TypeError, ValueError):
        fail("PCI layout profile_id must be an integer")
    if (isinstance(layout_profile_id, bool) or
            not isinstance(layout_profile_id, int) or
            layout_profile_id != profile_id or
            document["vermagic"] != vermagic):
        fail("PCI layout profile_id and vermagic must match this profile")
    source_digest = document["source_btf_sha256"]
    if not isinstance(source_digest, str) or not re.fullmatch(
            r"[0-9a-f]{64}", source_digest):
        fail("PCI layout source_btf_sha256 must be 64 lowercase hex digits")
    if actual_digest != source_digest:
        fail("PCI layout BTF digest does not match --kernel-btf")

    structs = document["structs"]
    if not isinstance(structs, dict) or set(structs) != set(PCI_LAYOUT_FIELDS):
        fail("PCI layout structs must define pci_device_id, pci_driver, "
             "pci_dev, device, pci_bus, and resource")
    normalized: dict[str, object] = {}
    for struct_name, required_fields in PCI_LAYOUT_FIELDS.items():
        item = structs[struct_name]
        if not isinstance(item, dict) or set(item) != {"size", "fields"}:
            fail(f"PCI layout {struct_name} must contain size and fields")
        size, fields = item["size"], item["fields"]
        if isinstance(size, bool) or not isinstance(size, int) or \
                not 1 <= size <= 4096:
            fail(f"PCI layout {struct_name}.size must be in 1..4096")
        if not isinstance(fields, dict) or set(fields) != set(required_fields):
            fail(f"PCI layout {struct_name}.fields must define exactly: "
                 + ", ".join(required_fields))
        spans: list[tuple[int, int, str]] = []
        clean_fields: dict[str, int] = {}
        for field_name, (width, alignment) in required_fields.items():
            offset = fields[field_name]
            if (struct_name == "pci_device_id" and
                    field_name == "override_only" and
                    offset == 0xFFFFFFFF):
                clean_fields[field_name] = offset
                continue
            if isinstance(offset, bool) or not isinstance(offset, int) or \
                    offset < 0 or offset > size - width or \
                    (alignment > 1 and offset % alignment):
                fail(f"PCI layout {struct_name}.{field_name} is unaligned "
                     "or outside its struct")
            spans.append((offset, offset + width, field_name))
            clean_fields[field_name] = offset
        spans.sort()
        for left, right in zip(spans, spans[1:]):
            if left[1] > right[0]:
                fail(f"PCI layout {struct_name}.{left[2]} overlaps "
                     f"{right[2]}")
        normalized[struct_name] = {"size": size, "fields": clean_fields}

    pci_dev = normalized["pci_dev"]
    resource = normalized["resource"]
    device = normalized["device"]
    assert isinstance(pci_dev, dict) and isinstance(resource, dict)
    assert isinstance(device, dict)
    dev_offset = pci_dev["fields"]["dev"]
    resource_offset = pci_dev["fields"]["resource"]
    if dev_offset + device["size"] > pci_dev["size"]:
        fail("embedded struct device does not fit inside struct pci_dev")
    if resource_offset + 6 * resource["size"] > pci_dev["size"]:
        fail("six struct resource entries do not fit inside struct pci_dev")
    if (dev_offset < resource_offset + 6 * resource["size"] and
            resource_offset < dev_offset + device["size"]):
        fail("embedded struct device overlaps the PCI BAR resource array")
    for name, start, end in (
            ("dev", dev_offset, dev_offset + device["size"]),
            ("resource", resource_offset,
             resource_offset + 6 * resource["size"])):
        for field_name, (width, _alignment) in PCI_LAYOUT_FIELDS["pci_dev"].items():
            if field_name in ("dev", "resource"):
                continue
            offset = pci_dev["fields"][field_name]
            if start < offset + width and offset < end:
                fail(f"struct pci_dev {name} overlaps field {field_name}")

    kobject = normalized["kobject"]
    assert isinstance(kobject, dict)
    if device["fields"]["kobj"] + kobject["size"] > device["size"]:
        fail("embedded struct kobject does not fit inside struct device")
    if normalized != actual_structs:
        fail("PCI layout JSON fields do not match offsets extracted from "
             "--kernel-btf")

    return ({"btf_sha256": source_digest, "structs": normalized},
            work_struct_layout, actual_digest)


def render_pci_layout_initializer(layout: dict[str, object] | None) -> str:
    if layout is None:
        return "{0}"
    structs = layout["structs"]
    assert isinstance(structs, dict)
    entries = [".version = 1U", ".reserved = 0U"]
    digest = str(layout["btf_sha256"])
    bytes_text = ", ".join(
        f"0x{digest[index:index + 2]}U" for index in range(0, 64, 2))
    entries.append(f".source_btf_sha256 = {{{bytes_text}}}")
    for struct_name, values in structs.items():
        assert isinstance(values, dict)
        assert isinstance(values["fields"], dict)
        fields = values["fields"]
        initializer = [f".size = {values['size']}U"]
        for field_name, offset in fields.items():
            c_field_name = PCI_LAYOUT_C_FIELDS[struct_name].get(
                field_name, field_name)
            initializer.append(f".{c_field_name} = {offset}U")
        entries.append(f".{struct_name} = {{" + ", ".join(initializer) + "}")
    return "{ " + ", ".join(entries) + " }"


def render_header(rows: list[tuple[str, int, int, str, int]], prefix: str,
                  profile_id: int, vermagic: str,
                  source_sha256: str, kernel_percpu_size: int,
                  kernel_page_offset_base: int,
                  kernel_vmemmap_base: int,
                  kernel_struct_page_size: int,
                  kernel_struct_page_flags_offset: int,
                  kernel_struct_page_mapcount_offset: int,
                  kernel_struct_page_refcount_offset: int,
                  kernel_scatterlist_size: int,
                  kernel_sg_dma_length_offset: int,
                  kernel_sg_chain_enabled: bool,
                  kernel_workqueue_nr_cpus: int,
                  pci_layout: dict[str, object] | None,
                  work_struct_layout: dict[str, int] | None,
                  delayed_work_layout: dict[str, int] | None,
                  timer_list_layout: dict[str, int] | None,
                  hlist_node_layout: dict[str, int] | None,
                  kernel_hz: int,
                  ethtool_link_mode_mask_nbits: int) -> str:
    guard = f"GENERATED_{prefix.upper()}_H"
    canonical = bytearray(vermagic.encode("utf-8"))
    canonical.append(0)
    canonical.extend(kernel_percpu_size.to_bytes(4, "little"))
    canonical.extend(kernel_page_offset_base.to_bytes(8, "little"))
    canonical.extend(kernel_vmemmap_base.to_bytes(8, "little"))
    canonical.extend(kernel_struct_page_size.to_bytes(4, "little"))
    canonical.extend(kernel_struct_page_flags_offset.to_bytes(4, "little"))
    canonical.extend(kernel_struct_page_mapcount_offset.to_bytes(4, "little"))
    canonical.extend(kernel_struct_page_refcount_offset.to_bytes(4, "little"))
    canonical.extend(kernel_scatterlist_size.to_bytes(4, "little"))
    canonical.extend(kernel_sg_dma_length_offset.to_bytes(4, "little"))
    canonical.append(int(kernel_sg_chain_enabled))
    work_struct_size = (work_struct_layout["size"]
                        if work_struct_layout else 0)
    work_struct_data_offset = (work_struct_layout["data_offset"]
                               if work_struct_layout else 0xFFFFFFFF)
    work_struct_func_offset = (work_struct_layout["func_offset"]
                               if work_struct_layout else 0xFFFFFFFF)
    canonical.extend(work_struct_size.to_bytes(4, "little"))
    canonical.extend(work_struct_data_offset.to_bytes(4, "little"))
    canonical.extend(work_struct_func_offset.to_bytes(4, "little"))
    canonical.extend(kernel_workqueue_nr_cpus.to_bytes(4, "little"))
    timer_values = []
    for values, keys in (
        (delayed_work_layout, ("size", "work_offset", "timer_offset",
                               "wq_offset", "cpu_offset")),
        (timer_list_layout, ("size", "entry_offset", "expires_offset",
                             "function_offset", "flags_offset")),
        (hlist_node_layout, ("size", "next_offset", "pprev_offset")),
    ):
        timer_values.extend(
            int(values[key]) if values else 0xFFFFFFFF for key in keys)
    for value in timer_values:
        canonical.extend(value.to_bytes(4, "little"))
    canonical.extend(kernel_hz.to_bytes(4, "little"))
    canonical.extend(ethtool_link_mode_mask_nbits.to_bytes(4, "little"))
    if pci_layout is None:
        canonical.append(0)
    else:
        canonical.append(1)
        canonical.extend(bytes.fromhex(str(pci_layout["btf_sha256"])))
        canonical.extend(json.dumps(
            pci_layout["structs"], sort_keys=True,
            separators=(",", ":")).encode("ascii"))
    for name, crc, flags, namespace, percpu_offset in rows:
        canonical.extend(name.encode("ascii"))
        canonical.append(0)
        canonical.extend(crc.to_bytes(4, "little"))
        canonical.extend(flags.to_bytes(4, "little"))
        canonical.extend(namespace.encode("ascii"))
        canonical.append(0)
        canonical.extend(percpu_offset.to_bytes(4, "little"))
    fingerprint = hashlib.sha256(canonical).hexdigest()

    output = [
        "/* Generated from a target kernel Module.symvers file.",
        f" * Source SHA-256: {source_sha256}",
        f" * Profile fingerprint (vermagic, policy, and kernel layouts): "
        f"{fingerprint}",
        " * Keep this table sorted by symbol name. */",
        f"#ifndef {guard}",
        f"#define {guard}",
        "",
        '#include "driver_compat_linux_shims.h"',
        "",
        f"#define {prefix.upper()}_PROFILE_ID UINT64_C(0x{profile_id:016X})",
        f"#define {prefix.upper()}_VERMAGIC {c_string(vermagic)}",
        f"#define {prefix.upper()}_VERMAGIC_LENGTH "
        f"(sizeof({prefix.upper()}_VERMAGIC) - 1U)",
        f"#define {prefix.upper()}_KERNEL_SYMBOL_CRC_COUNT {len(rows)}U",
        f"#define {prefix.upper()}_KERNEL_PERCPU_SIZE "
        f"{kernel_percpu_size}U",
        f"#define {prefix.upper()}_PAGE_OFFSET_BASE "
        f"UINT64_C(0x{kernel_page_offset_base:016X})",
        f"#define {prefix.upper()}_VMEMMAP_BASE "
        f"UINT64_C(0x{kernel_vmemmap_base:016X})",
        f"#define {prefix.upper()}_STRUCT_PAGE_SIZE "
        f"{kernel_struct_page_size}U",
        f"#define {prefix.upper()}_STRUCT_PAGE_FLAGS_OFFSET "
        f"{kernel_struct_page_flags_offset}U",
        f"#define {prefix.upper()}_STRUCT_PAGE_MAPCOUNT_OFFSET "
        f"{kernel_struct_page_mapcount_offset}U",
        f"#define {prefix.upper()}_STRUCT_PAGE_REFCOUNT_OFFSET "
        f"{kernel_struct_page_refcount_offset}U",
        f"#define {prefix.upper()}_SCATTERLIST_SIZE "
        f"{kernel_scatterlist_size}U",
        f"#define {prefix.upper()}_SG_DMA_LENGTH_OFFSET "
        f"{kernel_sg_dma_length_offset}U",
        f"#define {prefix.upper()}_SG_CHAINING_ENABLED "
        f"{int(kernel_sg_chain_enabled)}U",
        f"#define {prefix.upper()}_WORK_STRUCT_SIZE "
        f"{work_struct_size}U",
        f"#define {prefix.upper()}_WORK_STRUCT_DATA_OFFSET "
        f"{work_struct_data_offset}U",
        f"#define {prefix.upper()}_WORK_STRUCT_FUNC_OFFSET "
        f"{work_struct_func_offset}U",
        f"#define {prefix.upper()}_WORKQUEUE_NR_CPUS "
        f"{kernel_workqueue_nr_cpus}U",
        f"#define {prefix.upper()}_WORK_CPU_UNBOUND "
        f"{kernel_workqueue_nr_cpus}U",
        f"#define {prefix.upper()}_KERNEL_HZ {kernel_hz}U",
        f"#define {prefix.upper()}_DELAYED_WORK_SIZE "
        f"{delayed_work_layout['size'] if delayed_work_layout else 0}U",
        f"#define {prefix.upper()}_DELAYED_WORK_WORK_OFFSET "
        f"{delayed_work_layout['work_offset'] if delayed_work_layout else 0xFFFFFFFF}U",
        f"#define {prefix.upper()}_DELAYED_WORK_TIMER_OFFSET "
        f"{delayed_work_layout['timer_offset'] if delayed_work_layout else 0xFFFFFFFF}U",
        f"#define {prefix.upper()}_DELAYED_WORK_WQ_OFFSET "
        f"{delayed_work_layout['wq_offset'] if delayed_work_layout else 0xFFFFFFFF}U",
        f"#define {prefix.upper()}_DELAYED_WORK_CPU_OFFSET "
        f"{delayed_work_layout['cpu_offset'] if delayed_work_layout else 0xFFFFFFFF}U",
        f"#define {prefix.upper()}_TIMER_LIST_SIZE "
        f"{timer_list_layout['size'] if timer_list_layout else 0}U",
        f"#define {prefix.upper()}_TIMER_LIST_ENTRY_OFFSET "
        f"{timer_list_layout['entry_offset'] if timer_list_layout else 0xFFFFFFFF}U",
        f"#define {prefix.upper()}_TIMER_LIST_EXPIRES_OFFSET "
        f"{timer_list_layout['expires_offset'] if timer_list_layout else 0xFFFFFFFF}U",
        f"#define {prefix.upper()}_TIMER_LIST_FUNCTION_OFFSET "
        f"{timer_list_layout['function_offset'] if timer_list_layout else 0xFFFFFFFF}U",
        f"#define {prefix.upper()}_TIMER_LIST_FLAGS_OFFSET "
        f"{timer_list_layout['flags_offset'] if timer_list_layout else 0xFFFFFFFF}U",
        f"#define {prefix.upper()}_HLIST_NODE_SIZE "
        f"{hlist_node_layout['size'] if hlist_node_layout else 0}U",
        f"#define {prefix.upper()}_HLIST_NODE_NEXT_OFFSET "
        f"{hlist_node_layout['next_offset'] if hlist_node_layout else 0xFFFFFFFF}U",
        f"#define {prefix.upper()}_HLIST_NODE_PPREV_OFFSET "
        f"{hlist_node_layout['pprev_offset'] if hlist_node_layout else 0xFFFFFFFF}U",
        f"#define OS_LINUX_ETHTOOL_LINK_MODE_MASK_NBITS "
        f"{ethtool_link_mode_mask_nbits}U",
        f"#define {prefix.upper()}_PCI_LAYOUT_INITIALIZER "
        f"{render_pci_layout_initializer(pci_layout)}",
        f"static const driver_compat_linux_kernel_symbol_crc_t {prefix}[] = {{",
    ]
    for name, crc, flags, namespace, percpu_offset in rows:
        output.append(
            f"    {{{c_string(name)}, {len(name.encode('ascii'))}U, "
            f"0x{crc:08X}U, {flags}U, {c_string(namespace)}, "
            f"{len(namespace.encode('ascii'))}U, "
            f"{percpu_offset}U}},"
        )
    output.extend([
        "};",
        "",
        f"#endif /* {guard} */",
        "",
    ])
    return "\n".join(output)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=("Convert a target Linux Module.symvers file into a "
                     "sorted C symbol-policy table for a driver profile."))
    parser.add_argument("module_symvers", type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--vermagic", required=True,
                        help="exact module vermagic for this kernel profile")
    parser.add_argument("--profile-id", required=True,
                        help="stable nonzero profile ID (decimal or 0x-prefixed)")
    parser.add_argument("--allowlist", type=Path,
                        help="optional UTF-8 file with one required symbol per line")
    parser.add_argument("--system-map", type=Path,
                        help="exact target kernel System.map for per-CPU layout")
    parser.add_argument("--percpu-allowlist", type=Path,
                        help="audited exported per-CPU data imports")
    parser.add_argument("--page-offset-base", type=lambda value: int(value, 0),
                        default=0xFFFF888000000000,
                        help="exact target x86-64 guest page_offset_base")
    parser.add_argument("--vmemmap-base", type=lambda value: int(value, 0),
                        default=0xFFFFEA0000000000,
                        help="exact target x86-64 guest vmemmap_base")
    parser.add_argument("--struct-page-size", type=lambda value: int(value, 0),
                        default=0,
                        help=("exact target sizeof(struct page); zero "
                              "leaves dma_map_page_attrs disabled"))
    parser.add_argument("--struct-page-flags-offset",
                        type=lambda value: int(value, 0),
                        help="exact target struct page.flags offset")
    parser.add_argument("--struct-page-mapcount-offset",
                        type=lambda value: int(value, 0),
                        help="exact target struct page._mapcount offset")
    parser.add_argument("--struct-page-refcount-offset",
                        type=lambda value: int(value, 0),
                        help="exact target struct page._refcount offset")
    parser.add_argument("--kernel-config", type=Path,
                        help=("exact target kernel .config; required to "
                              "enable vmemmap page handles/DMA and pin "
                              "CONFIG_NR_CPUS for workqueues"))
    parser.add_argument("--pci-layout-json", type=Path,
                        help=("exact struct pci_dev/pci_driver layout JSON "
                              "derived from the target kernel BTF"))
    parser.add_argument("--kernel-btf", type=Path,
                        help=("complete BTF from the exact target x86-64 "
                              "kernel; derives PCI and work_struct.data/func "
                              "layouts and checks an optional "
                              "--pci-layout-json"))
    parser.add_argument("--netdev-layout-json", type=Path,
                        help=("pinned compiled headers profile for target "
                              "work_struct, struct page, and ethtool layouts"))
    parser.add_argument("--target-module", type=Path,
                        help=("exact .ko whose hash is bound by "
                              "--netdev-layout-json"))
    parser.add_argument("--generic-headers-package", type=Path,
                        help="exact generic Linux headers .deb bound by the netdev profile")
    parser.add_argument("--common-headers-package", type=Path,
                        help="exact common Linux headers .deb bound by the netdev profile")
    parser.add_argument("--prefix", default="os_linux_kernel_symbols",
                        help="C identifier prefix for generated names")
    arguments = parser.parse_args(argv)

    try:
        if not IDENTIFIER_RE.fullmatch(arguments.prefix):
            fail("--prefix must be a C identifier")
        try:
            profile_id = int(arguments.profile_id, 0)
        except ValueError:
            fail("--profile-id must be an integer")
        if profile_id <= 0 or profile_id > 0xFFFFFFFFFFFFFFFF:
            fail("--profile-id must be a nonzero 64-bit integer")
        if not arguments.vermagic or "\0" in arguments.vermagic:
            fail("--vermagic must be a nonempty string without NUL")
        if (not canonical_x64(arguments.page_offset_base) or
                not canonical_x64(arguments.vmemmap_base) or
                arguments.page_offset_base & 0xFFF or
                arguments.vmemmap_base & 0xFFF or
                arguments.page_offset_base == arguments.vmemmap_base):
            fail("memory layout bases must be distinct, page-aligned, "
                 "canonical x86-64 addresses")
        if (arguments.struct_page_size != 0 and
                (arguments.struct_page_size < 8 or
                 arguments.struct_page_size > 4096 or
                 arguments.struct_page_size % 8)):
            fail("--struct-page-size must be zero or an 8-byte-aligned "
                 "value from 8 through 4096")
        if arguments.struct_page_size and not arguments.kernel_config:
            fail("--struct-page-size requires --kernel-config")
        page_offsets = (
            arguments.struct_page_flags_offset,
            arguments.struct_page_mapcount_offset,
            arguments.struct_page_refcount_offset,
        )
        if any(value is not None for value in page_offsets) and any(
                value is None for value in page_offsets):
            fail("all three --struct-page-*-offset options must be supplied "
                 "together")
        if any(value is not None for value in page_offsets):
            flags_offset, mapcount_offset, refcount_offset = page_offsets
            if not arguments.struct_page_size:
                fail("struct page field offsets require --struct-page-size")
            if (flags_offset < 0 or flags_offset & 7 or
                    flags_offset > arguments.struct_page_size - 8 or
                    mapcount_offset < 0 or mapcount_offset & 3 or
                    mapcount_offset > arguments.struct_page_size - 4 or
                    refcount_offset < 0 or refcount_offset & 3 or
                    refcount_offset > arguments.struct_page_size - 4):
                fail("struct page field offsets are unaligned or outside "
                     "the target struct page")
            if ((flags_offset < mapcount_offset + 4 and
                 mapcount_offset < flags_offset + 8) or
                (flags_offset < refcount_offset + 4 and
                 refcount_offset < flags_offset + 8) or
                (mapcount_offset < refcount_offset + 4 and
                 refcount_offset < mapcount_offset + 4)):
                fail("struct page field offsets overlap")
        try:
            vermagic_bytes = arguments.vermagic.encode("ascii")
        except UnicodeEncodeError:
            fail("--vermagic must contain ASCII characters")
        if len(vermagic_bytes) >= 256:
            fail("--vermagic must be shorter than 256 bytes")
        if any(not 0x20 <= byte <= 0x7E for byte in vermagic_bytes):
            fail("--vermagic must contain printable ASCII characters")

        netdev_layout_document = None
        if ((arguments.netdev_layout_json is None) !=
                (arguments.target_module is None)):
            fail("--netdev-layout-json and --target-module must be supplied together")
        if ((arguments.generic_headers_package is None) !=
                (arguments.common_headers_package is None)):
            fail("both --generic-headers-package and --common-headers-package are required together")
        if (arguments.netdev_layout_json is None and
                (arguments.generic_headers_package is not None or
                 arguments.common_headers_package is not None)):
            fail("headers packages require --netdev-layout-json")
        if arguments.netdev_layout_json is not None:
            if not arguments.kernel_config:
                fail("--netdev-layout-json requires --kernel-config")
            if (arguments.generic_headers_package is None or
                    arguments.common_headers_package is None):
                fail("--netdev-layout-json requires --generic-headers-package "
                     "and --common-headers-package")
            if (arguments.struct_page_size != 0 or
                    any(value is not None for value in page_offsets)):
                fail("pinned layout values cannot be mixed with caller-supplied "
                     "struct page numbers")
            try:
                netdev_layout_document = \
                    linux_netdev_layout_profile.validate_profile(
                        arguments.netdev_layout_json.resolve(strict=True),
                        arguments.target_module.resolve(strict=True),
                        arguments.module_symvers.resolve(strict=True),
                        arguments.kernel_config.resolve(strict=True),
                        arguments.vermagic,
                        arguments.generic_headers_package.resolve(strict=True),
                        arguments.common_headers_package.resolve(strict=True))
            except (OSError, ValueError) as error:
                fail(f"invalid pinned netdev layout profile: {error}")
            page_layout = netdev_layout_document["layout"].get("struct_page")
            if not isinstance(page_layout, dict):
                fail("pinned layout profile has no compiled struct page measurements")
            try:
                arguments.struct_page_size = int(page_layout["size"])
                arguments.struct_page_flags_offset = int(page_layout["flags_offset"])
                arguments.struct_page_mapcount_offset = int(page_layout["mapcount_offset"])
                arguments.struct_page_refcount_offset = int(page_layout["refcount_offset"])
            except (KeyError, TypeError, ValueError):
                fail("pinned struct page measurements are malformed")
            page_offsets = (
                arguments.struct_page_flags_offset,
                arguments.struct_page_mapcount_offset,
                arguments.struct_page_refcount_offset,
            )

        pci_layout, work_struct_layout, pci_layout_source_sha256 = parse_pci_layout(
            arguments.pci_layout_json, arguments.kernel_btf,
            arguments.vermagic, profile_id)
        delayed_work_layout = None
        timer_list_layout = None
        hlist_node_layout = None
        kernel_hz = 0
        if netdev_layout_document is not None:
            pinned_work_struct = netdev_layout_document["layout"].get(
                "work_struct")
            if not isinstance(pinned_work_struct, dict):
                fail("pinned layout profile has no compiled work_struct measurements")
            try:
                measured_work_struct = {
                    "size": int(pinned_work_struct["size"]),
                    "data_offset": int(pinned_work_struct["data_offset"]),
                    "func_offset": int(pinned_work_struct["func_offset"]),
                }
            except (KeyError, TypeError, ValueError):
                fail("pinned work_struct measurements are malformed")
            if (work_struct_layout is not None and
                    work_struct_layout != measured_work_struct):
                fail("compiled headers work_struct disagrees with kernel BTF")
            work_struct_layout = measured_work_struct
            pinned_delayed_work = netdev_layout_document["layout"].get(
                "delayed_work")
            pinned_timer_list = netdev_layout_document["layout"].get(
                "timer_list")
            pinned_hlist_node = netdev_layout_document["layout"].get(
                "hlist_node")
            try:
                delayed_work_layout = {
                    key: int(pinned_delayed_work[key])
                    for key in ("size", "work_offset", "timer_offset",
                                "wq_offset", "cpu_offset")
                }
                timer_list_layout = {
                    key: int(pinned_timer_list[key])
                    for key in ("size", "entry_offset", "expires_offset",
                                "function_offset", "flags_offset")
                }
                hlist_node_layout = {
                    key: int(pinned_hlist_node[key])
                    for key in ("size", "next_offset", "pprev_offset")
                }
                kernel_hz = int(netdev_layout_document["target"]["kernel_hz"])
            except (KeyError, TypeError, ValueError):
                fail("pinned delayed-work timer measurements are malformed")

        selected = read_allowlist(arguments.allowlist)
        percpu_names = read_allowlist(arguments.percpu_allowlist)
        if percpu_names is not None and arguments.system_map is None:
            fail("--percpu-allowlist requires --system-map")
        rows, source_sha256 = parse_symvers(arguments.module_symvers, selected)
        if netdev_layout_document is not None:
            module_sha256 = linux_netdev_layout_profile.sha256_file(
                arguments.target_module)
            source_sha256 = hashlib.sha256(
                bytes.fromhex(source_sha256) + bytes.fromhex(module_sha256)
            ).hexdigest()
        if pci_layout is not None:
            source_sha256 = hashlib.sha256(
                bytes.fromhex(source_sha256) +
                bytes.fromhex(pci_layout_source_sha256)
            ).hexdigest()
        selected_symbols = {row[0] for row in rows}
        timer_symbols = {
            "init_timer_key", "delayed_work_timer_fn", "queue_delayed_work_on",
            "cancel_delayed_work_sync", "mod_delayed_work_on", "jiffies",
            "mod_timer", "timer_delete_sync",
        }
        if selected_symbols & timer_symbols and arguments.kernel_btf:
            try:
                btf = Btf(elf_btf_section(arguments.kernel_btf.read_bytes()), 8)
                measured = extract_timer_layout(btf)
                if not arguments.kernel_config:
                    fail("timer imports require the exact --kernel-config")
                hz_lines = [line.partition("=")[2] for line in
                            arguments.kernel_config.read_text(encoding="ascii").splitlines()
                            if line.startswith("CONFIG_HZ=")]
                if len(hz_lines) != 1 or not 1 <= int(hz_lines[0]) <= 10000:
                    fail("timer imports require a valid CONFIG_HZ")
                measured_hz = int(hz_lines[0])
            except (OSError, UnicodeError, ValueError, BtfError) as error:
                fail(f"cannot extract target timer ABI: {error}")
            if delayed_work_layout and (
                measured != (delayed_work_layout, timer_list_layout, hlist_node_layout)
                or measured_hz != kernel_hz
            ):
                fail("target timer BTF/config disagrees with pinned layout")
            delayed_work_layout, timer_list_layout, hlist_node_layout = measured
            kernel_hz = measured_hz
        # `selected` is None when the caller requests every Module.symvers
        # export. Decide from the rows actually emitted, or a broad profile
        # could contain workqueue imports without the metadata needed to
        # validate WORK_CPU_UNBOUND and struct work_struct.
        workqueue_profile_requested = bool(
            selected_symbols & WORKQUEUE_LAYOUT_IMPORTS)
        if workqueue_profile_requested and not arguments.kernel_config:
            fail("workqueue imports require the exact --kernel-config")
        if workqueue_profile_requested and not work_struct_layout:
            fail("workqueue imports require --kernel-btf with work_struct")
        if selected_symbols & timer_symbols and not delayed_work_layout:
            fail("timer imports require --kernel-btf or a pinned timer layout")
        layout_imports = selected_symbols & SG_LAYOUT_IMPORTS
        if layout_imports and arguments.kernel_config is None:
            fail("scatterlist imports require the exact --kernel-config")
        page_imports = selected_symbols & PAGE_LAYOUT_IMPORTS
        if page_imports and not arguments.struct_page_size:
            fail("page or SG DMA imports require --struct-page-size; "+
                 "missing for: " + ", ".join(sorted(page_imports)[:8]))
        descriptor_imports = selected_symbols & STRUCT_PAGE_FIELD_IMPORTS
        if descriptor_imports and any(value is None for value in page_offsets):
            fail("alloc_pages imports require exact --struct-page-flags-offset, "
                 "--struct-page-mapcount-offset, and "
                 "--struct-page-refcount-offset")
        kernel_scatterlist_size = 0
        kernel_sg_dma_length_offset = 0
        kernel_sg_chain_enabled = False
        kernel_workqueue_nr_cpus = 0
        if arguments.kernel_config is not None:
            (vmemmap_enabled, need_sg_dma_length, need_sg_dma_flags,
             arch_no_sg_chain, target_nr_cpus, config_sha256) = parse_kernel_config(
                 arguments.kernel_config)
            if work_struct_layout:
                kernel_workqueue_nr_cpus = target_nr_cpus
            kernel_sg_chain_enabled = not arch_no_sg_chain
            if arguments.struct_page_size and not vmemmap_enabled:
                fail("page handles and DMA require "
                     "CONFIG_SPARSEMEM_VMEMMAP=y in "
                     "the target kernel config")
            scatterlist_payload_size = (
                24 + 4 * int(need_sg_dma_length) +
                4 * int(need_sg_dma_flags))
            kernel_scatterlist_size = (scatterlist_payload_size + 7) & ~7
            kernel_sg_dma_length_offset = (
                24 if need_sg_dma_length else 0)
            source_sha256 = hashlib.sha256(
                bytes.fromhex(source_sha256) + bytes.fromhex(config_sha256)
            ).hexdigest()
        kernel_percpu_size = 0
        if arguments.system_map is not None:
            rows, kernel_percpu_size, map_sha256 = parse_system_map(
                arguments.system_map, rows, percpu_names)
            source_sha256 = hashlib.sha256(
                bytes.fromhex(source_sha256) + bytes.fromhex(map_sha256)
            ).hexdigest()
        header = render_header(rows, arguments.prefix, profile_id,
                               arguments.vermagic, source_sha256,
                               kernel_percpu_size,
                               arguments.page_offset_base,
                               arguments.vmemmap_base,
                               arguments.struct_page_size,
                               (arguments.struct_page_flags_offset
                                if arguments.struct_page_flags_offset is not None
                                else 0xFFFFFFFF),
                               (arguments.struct_page_mapcount_offset
                                if arguments.struct_page_mapcount_offset is not None
                                else 0xFFFFFFFF),
                               (arguments.struct_page_refcount_offset
                                if arguments.struct_page_refcount_offset is not None
                                else 0xFFFFFFFF),
                               kernel_scatterlist_size,
                               kernel_sg_dma_length_offset,
                               kernel_sg_chain_enabled,
                               kernel_workqueue_nr_cpus,
                               pci_layout, work_struct_layout,
                               delayed_work_layout, timer_list_layout,
                               hlist_node_layout, kernel_hz,
                               (netdev_layout_document["layout"][
                                   "ethtool_link_mode_mask_nbits"]
                                if netdev_layout_document else 0))
        try:
            arguments.output.parent.mkdir(parents=True, exist_ok=True)
            arguments.output.write_text(header, encoding="utf-8", newline="\n")
        except OSError as error:
            fail(f"cannot write generated header {arguments.output}: {error}")
    except SymversError as error:
        print(f"error: {error}", file=sys.stderr)
        return 2

    print(f"wrote {len(rows)} sorted symbol CRC entries to {arguments.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
