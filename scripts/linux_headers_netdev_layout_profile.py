#!/usr/bin/env python3
"""Generate the evidence-only e1000 netdev layout profile for Ubuntu 6.8.0-31.

The pinned inputs intentionally make this a single-build verifier.  It refuses
different package bytes, configs, module builds, symbol CRCs, or compiler layout
results instead of silently emitting a profile for a nearby kernel.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import struct
import subprocess
import sys
from pathlib import Path


EXPECTED = {
    "generic_headers_sha256": "dae8b1c95ad3a07d6a280c505cde6fa214bbc08db9e8ff75f58bbfab7ac991ae",
    "common_headers_sha256": "b332a7edf4ea4b5124c52496b5a18d0c1858dd85b1d91fd4dba6f1e2978b3548",
    "config_sha256": "8992e8fa18ce928434108a9caef58812199c0a15a291341e041229bfb107f1a1",
    "module_symvers_sha256": "3b9b363198a8f0dd4e5aa430f3c321f1c134a3c8c1e1b048239b0c222eaf4d57",
    "compressed_module_sha256": "0813875de3c704c4c192980a2a67e7d4d9d7c24e67d38f4c378f382cc0b8ea66",
    "module_sha256": "15b2f6816e6de7fe9b6061235d24522807a202101ecb3c4dec191de06e648f1c",
    "kernel_hz": 1000,
    "vermagic": "6.8.0-31-generic SMP preempt mod_unload modversions ",
    "layout": {
        "net_device_size": 2512,
        "net_device_priv_flags": 0,
        "net_device_netdev_ops": 8,
        "net_device_mtu": 56,
        "net_device_flags": 168,
        "net_device_features": 176,
        "net_device_hw_features": 504,
        "net_device_vlan_features": 520,
        "net_device_ethtool_ops": 776,
        "net_device_name": 296,
        "net_device_tx_queue_len": 1176,
        "net_device_dev_addr": 1072,
        "net_device_broadcast": 1104,
        "net_device_addr_len": 853,
        "net_device_watchdog_timeo": 1360,
        "net_device_min_mtu": 544,
        "net_device_max_mtu": 548,
        "net_device_dev": 1464,
        "net_device_phydev": 2328,
        "net_device_ops_size": 736,
        "netdev_align": 32,
        "netdev_priv_offset": 2528,
        "ops_ndo_init": 0,
        "ops_ndo_uninit": 8,
        "ops_ndo_open": 16,
        "ops_ndo_stop": 24,
        "ops_ndo_start_xmit": 32,
        "ops_ndo_do_ioctl": 88,
        "ops_ndo_features_check": 40,
        "ops_ndo_select_queue": 48,
        "ops_ndo_set_rx_mode": 64,
        "ops_ndo_set_mac_address": 72,
        "ops_ndo_validate_addr": 80,
        "ops_ndo_change_mtu": 136,
        "ops_ndo_tx_timeout": 152,
        "ops_ndo_get_stats": 184,
        "ops_ndo_set_features": 448,
        "ops_ndo_fix_features": 440,
        "ops_ndo_poll_controller": 208,
        "ops_ndo_vlan_rx_add_vid": 192,
        "ops_ndo_vlan_rx_kill_vid": 200,
        "napi_struct_size": 400,
        "napi_poll_list": 0,
        "napi_state": 16,
        "napi_weight": 24,
        "napi_defer_hard_irqs_count": 28,
        "napi_gro_bitmask": 32,
        "napi_poll": 40,
        "napi_list_owner": 52,
        "napi_dev": 56,
        "napi_gro_hash": 64,
        "napi_skb": 256,
        "napi_rx_list": 264,
        "napi_rx_count": 280,
        "napi_napi_id": 284,
        "gro_max_head": 304,
        "napi_thread": 352,
        "napi_dev_list": 360,
        "napi_irq": 392,
        "sk_buff_size": 232,
        "sk_buff_next": 0,
        "sk_buff_dev": 16,
        "sk_buff_sk": 24,
        "sk_buff_protocol": 180,
        "sk_buff_mac_header": 186,
        "sk_buff_pkt_type": 128,
        "sk_buff_len": 112,
        "sk_buff_data_len": 116,
        "sk_buff_queue_mapping": 124,
        "sk_buff_truesize": 216,
        "sk_buff_tail": 188,
        "sk_buff_end": 192,
        "sk_buff_head": 200,
        "sk_buff_data": 208,
        "sk_buff_users": 220,
        "sk_buff_destructor": 96,
        "sk_buff_refdst": 88,
        "sk_buff_nfct": 104,
        "sk_buff_active_extensions": 127,
        "sk_buff_cloned_flags": 126,
        "sk_buff_napi_id": 160,
        "skb_shared_info_size": 320,
        "skb_shared_info_flags": 0,
        "skb_shared_info_nr_frags": 2,
        "skb_shared_info_gso_size": 4,
        "skb_shared_info_gso_segs": 6,
        "skb_shared_info_frag_list": 8,
        "skb_shared_info_dataref": 32,
        "skb_shared_info_destructor_arg": 40,
        "skb_shared_info_frags": 48,
        "skb_frag_size": 16,
        "skb_frag_page": 0,
        "skb_frag_len": 8,
        "skb_frag_offset": 12,
        "max_skb_frags": 17,
        "netdev_queue_size": 384,
        "netdev_queue_dev": 0,
        "netdev_queue_qdisc": 8,
        "netdev_queue_tx_maxrate": 96,
        "netdev_queue_napi": 128,
        "netdev_queue_xmit_lock": 192,
        "netdev_queue_trans_start": 200,
        "netdev_queue_state": 208,
        "netdev_rx_queue_size": 192,
        "netdev_rx_queue_dev": 144,
        "netdev_rx_queue_napi": 160,
        "ethtool_link_mode_mask_nbits": 102,
        "work_struct_size": 32,
        "work_struct_data": 0,
        "work_struct_entry": 8,
        "work_struct_func": 24,
        "delayed_work_size": 88,
        "delayed_work_work": 0,
        "delayed_work_timer": 32,
        "delayed_work_wq": 72,
        "delayed_work_cpu": 80,
        "timer_list_size": 40,
        "timer_list_entry": 0,
        "timer_list_expires": 16,
        "timer_list_function": 24,
        "timer_list_flags": 32,
        "hlist_node_size": 16,
        "hlist_node_next": 0,
        "hlist_node_pprev": 8,
        "dql_size": 128,
        "dql_num_queued": 0,
        "dql_adj_limit": 4,
        "dql_last_obj_cnt": 8,
        "dql_limit": 64,
        "dql_num_completed": 68,
        "dql_prev_ovlimit": 72,
        "dql_prev_num_queued": 76,
        "dql_prev_last_obj_cnt": 80,
        "dql_lowest_slack": 84,
        "dql_slack_start_time": 88,
        "dql_max_limit": 96,
        "dql_min_limit": 100,
        "dql_slack_hold_time": 104,
        "net_skb_pad": 64,
        "net_ip_align": 0,
        "l1_cache_bytes": 64,
        "qdisc_size": 384,
        "qdisc_state": 216,
        "qdisc_next_sched": 232,
        "qdisc_dequeue": 8,
    },
}

# This separate probe measures allocation-owned fields and embedded device
# state. Keep its expected values independent from the original netdev/SKB
# probe so a probe can be extended without rewriting unrelated measurements.
EXPECTED_ALLOC_LAYOUT = {
    "device_kobj": 0,
    "device_parent": 64,
    "device_bus": 96,
    "device_class": 712,
    "device_type": 88,
    "device_groups": 720,
    "device_release": 728,
    "device_devt": 684,
    "device_size": 768,
    "device_align": 8,
    "kobject_name": 0,
    "kobject_parent": 24,
    "kobject_sd": 48,
    "kobject_size": 64,
    "kobject_align": 8,
    "napi_poll_list": 0,
    "napi_state": 16,
    "napi_weight": 24,
    "napi_poll": 40,
    "napi_dev": 56,
    "napi_id": 284,
    "napi_dev_list": 360,
    "napi_size": 400,
    "napi_align": 8,
    "net_device_priv_flags": 0,
    "net_device_ops": 8,
    "net_device_tx_array": 24,
    "net_device_real_tx_queues": 40,
    "net_device_ifindex": 216,
    "net_device_real_rx_queues": 220,
    "net_device_rx_array": 224,
    "net_device_name": 296,
    "net_device_gro_flush_timeout": 232,
    "net_device_napi_defer_hard_irqs": 240,
    "net_device_state": 352,
    "net_device_carrier_up_count": 752,
    "net_device_carrier_down_count": 756,
    "net_device_device_list": 360,
    "net_device_napi_list": 376,
    "net_device_ethtool_ops": 776,
    "net_device_perm_addr": 820,
    "net_device_addr_assign_type": 852,
    "net_device_addr_len": 853,
    "net_device_dev_addr": 1072,
    "net_device_dev_addr_shadow": 2448,
    "net_device_dev_addrs": 936,
    "net_device_num_rx_queues": 1080,
    "net_device_ingress_queue": 1088,
    "net_device_num_tx_queues": 1160,
    "net_device_tx_queue_len": 1176,
    "net_device_pcpu_refcnt": 1384,
    "net_device_refcnt_tracker": 1392,
    "net_device_needs_free": 1412,
    "net_device_priv_destructor": 1416,
    "net_device_ml_priv": 1424,
    "net_device_embedded_device": 1464,
    "net_device_size": 2512,
    "net_device_align": 8,
    "netdev_queue_dev": 0,
    "netdev_queue_qdisc": 8,
    "netdev_queue_xmit_lock": 192,
    "netdev_queue_state": 208,
    "netdev_queue_size": 384,
    "netdev_queue_align": 64,
    "netdev_rx_queue_dev": 144,
    "netdev_rx_queue_napi": 160,
    "netdev_rx_queue_size": 192,
    "netdev_rx_queue_align": 64,
    "netdev_hw_addr_size": 104,
    "netdev_hw_addr_node": 16,
    "netdev_hw_addr_list": 0,
    "netdev_hw_addr_addr": 40,
    "netdev_hw_addr_addr_size": 32,
    "netdev_hw_addr_type": 72,
    "netdev_hw_addr_refcount": 80,
    "netdev_hw_addr_global_use": 73,
    "netdev_hw_addr_synced": 84,
    "netdev_hw_addr_sync_cnt": 76,
    "netdev_hw_addr_list_size": 32,
    "netdev_hw_addr_list_list": 0,
    "netdev_hw_addr_list_count": 16,
    "netdev_hw_addr_list_tree": 24,
    "rb_node_size": 24,
    "rb_node_parent_color": 0,
    "rb_node_right": 8,
    "rb_node_left": 16,
    "work_struct_size": 32,
    "work_struct_data": 0,
    "work_struct_func": 24,
    "struct_page_size": 64,
    "struct_page_flags": 0,
    "struct_page_mapcount": 48,
    "struct_page_refcount": 52,
}

PROFILE_PATH = Path("config/linux-e1000-netdev-layout-ubuntu-6.8.0-31-generic.json")
PROBE_PATH = Path("scripts/linux_netdev_layout_probe.c")
SYMBOL_RE = re.compile(r"^[0-9a-fA-F]+\s+([0-9a-fA-F]+)\s+[A-Za-z]\s+(os_linux_layout_[A-Za-z0-9_]+)$")


class ProfileError(Exception):
    pass


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def require_file(path: Path, label: str) -> Path:
    path = path.resolve()
    if not path.is_file():
        raise ProfileError(f"{label} does not exist or is not a file: {path}")
    return path


def require_dir(path: Path, label: str) -> Path:
    path = path.resolve()
    if not path.is_dir():
        raise ProfileError(f"{label} does not exist or is not a directory: {path}")
    return path


def hash_is(path: Path, expected: str, label: str) -> str:
    actual = sha256_file(path)
    if actual != expected:
        raise ProfileError(f"{label} SHA-256 mismatch: {actual} != {expected}")
    return actual


def elf_sections(data: bytes) -> dict[str, bytes]:
    if len(data) < 64 or data[:4] != b"\x7fELF" or data[4:6] != b"\x02\x01":
        raise ProfileError("e1000 module must be a little-endian ELF64 object")
    if struct.unpack_from("<H", data, 18)[0] != 62:
        raise ProfileError("e1000 module is not x86_64")
    shoff = struct.unpack_from("<Q", data, 40)[0]
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 58)
    if shentsize < 64 or shstrndx >= shnum or shoff + shentsize * shnum > len(data):
        raise ProfileError("invalid ELF section table")
    headers = [struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * shentsize)
               for i in range(shnum)]
    _, _, _, _, str_off, str_size, _, _, _, _ = headers[shstrndx]
    strings = data[str_off:str_off + str_size]
    if len(strings) != str_size:
        raise ProfileError("truncated ELF section-name table")
    result: dict[str, bytes] = {}
    for name_off, _, _, _, offset, size, _, _, _, _ in headers:
        if name_off >= len(strings):
            raise ProfileError("ELF section name offset is out of bounds")
        end = strings.find(b"\0", name_off)
        if end < 0:
            raise ProfileError("unterminated ELF section name")
        name = strings[name_off:end].decode("ascii", errors="strict")
        if name:
            if offset + size > len(data):
                raise ProfileError(f"ELF section {name} extends beyond the module")
            result[name] = data[offset:offset + size]
    return result


def verify_module(module_path: Path, expected_sha: str,
                  module_symvers: Path) -> tuple[dict[str, str], str, str]:
    module_bytes = module_path.read_bytes()
    module_sha = hashlib.sha256(module_bytes).hexdigest()
    if module_sha != expected_sha:
        raise ProfileError(f"decompressed e1000.ko SHA-256 mismatch: {module_sha}")
    sections = elf_sections(module_bytes)
    try:
        modinfo = sections[".modinfo"]
        versions = sections["__versions"]
        split_btf = sections[".BTF"]
    except KeyError as exc:
        raise ProfileError(f"e1000 module lacks required {exc.args[0]} section") from exc
    vermagic_entries = [entry[len(b"vermagic="):].decode()
                        for entry in modinfo.split(b"\0")
                        if entry.startswith(b"vermagic=")]
    if len(vermagic_entries) != 1 or vermagic_entries[0] != EXPECTED["vermagic"]:
        raise ProfileError(f"unexpected e1000 vermagic: {vermagic_entries!r}")

    module_crcs: dict[str, int] = {}
    cursor = 0
    while cursor < len(versions):
        if not any(versions[cursor:]):
            break
        if cursor + 8 > len(versions):
            raise ProfileError("truncated e1000 __versions record")
        record_size = struct.unpack_from("<I", versions, cursor)[0]
        if record_size < 9 or cursor + record_size > len(versions):
            raise ProfileError("invalid e1000 __versions record size")
        crc = struct.unpack_from("<I", versions, cursor + 4)[0]
        name_bytes = versions[cursor + 8:cursor + record_size].split(b"\0", 1)[0]
        try:
            name = name_bytes.decode("ascii")
        except UnicodeDecodeError as exc:
            raise ProfileError("non-ASCII __versions symbol") from exc
        if not name or name in module_crcs:
            raise ProfileError("empty or duplicate __versions symbol")
        module_crcs[name] = crc
        cursor += record_size
    if len(versions) - cursor > 16 or any(versions[cursor:]):
        raise ProfileError("unexpected data after e1000 __versions records")
    if len(module_crcs) != 155:
        raise ProfileError(f"expected 155 module CRCs, found {len(module_crcs)}")

    kernel_crcs: dict[str, int] = {}
    for line in module_symvers.read_text(encoding="utf-8").splitlines():
        fields = line.split("\t")
        if len(fields) < 2:
            continue
        try:
            kernel_crcs[fields[1]] = int(fields[0], 16)
        except ValueError as exc:
            raise ProfileError(f"invalid Module.symvers CRC line: {line!r}") from exc
    missing = sorted(set(module_crcs) - set(kernel_crcs))
    mismatched = sorted(name for name, crc in module_crcs.items()
                        if kernel_crcs.get(name) != crc)
    if missing or mismatched:
        raise ProfileError(f"Module.symvers mismatch; missing={missing}, crc={mismatched}")
    return module_crcs, vermagic_entries[0], hashlib.sha256(split_btf).hexdigest()


def parse_nm(nm: Path, obj: Path) -> dict[str, int]:
    result = subprocess.run([str(nm), "-S", "--size-sort", str(obj)],
                            check=False, capture_output=True, text=True)
    if result.returncode:
        raise ProfileError(f"llvm-nm failed: {result.stderr.strip()}")
    values: dict[str, int] = {}
    for line in result.stdout.splitlines():
        match = SYMBOL_RE.match(line.strip())
        if match:
            name = match.group(2).removeprefix("os_linux_layout_")
            size = int(match.group(1), 16)
            if size < 1 or name in values:
                raise ProfileError(f"invalid probe symbol {name}")
            values[name] = size - 1
    if values != EXPECTED["layout"]:
        missing = sorted(set(EXPECTED["layout"]) - set(values))
        extra = sorted(set(values) - set(EXPECTED["layout"]))
        changed = {key: (EXPECTED["layout"].get(key), values.get(key))
                   for key in set(values) & set(EXPECTED["layout"])
                   if values[key] != EXPECTED["layout"][key]}
        raise ProfileError(f"layout mismatch; missing={missing}, extra={extra}, changed={changed}")
    return values


def parse_alloc_nm(nm: Path, obj: Path) -> dict[str, int]:
    result = subprocess.run([str(nm), "-S", "--size-sort", str(obj)],
                            check=False, capture_output=True, text=True)
    if result.returncode:
        raise ProfileError(f"llvm-nm failed for allocation probe: {result.stderr.strip()}")
    values: dict[str, int] = {}
    alloc_symbol_re = re.compile(
        r"^[0-9a-fA-F]+\s+([0-9a-fA-F]+)\s+[A-Za-z]\s+"
        r"os_linux_alloc_layout_([A-Za-z0-9_]+)$")
    for line in result.stdout.splitlines():
        match = alloc_symbol_re.match(line.strip())
        if match:
            name = match.group(2)
            size = int(match.group(1), 16)
            if size < 1 or name in values:
                raise ProfileError(f"invalid allocation probe symbol {name}")
            values[name] = size - 1
    if values != EXPECTED_ALLOC_LAYOUT:
        missing = sorted(set(EXPECTED_ALLOC_LAYOUT) - set(values))
        extra = sorted(set(values) - set(EXPECTED_ALLOC_LAYOUT))
        changed = {key: (EXPECTED_ALLOC_LAYOUT.get(key), values.get(key))
                   for key in set(values) & set(EXPECTED_ALLOC_LAYOUT)
                   if values[key] != EXPECTED_ALLOC_LAYOUT[key]}
        raise ProfileError("allocation layout mismatch; "
                           f"missing={missing}, extra={extra}, changed={changed}")
    return values


def build_profile(args: argparse.Namespace) -> dict[str, object]:
    generic_package = require_file(args.generic_package, "generic headers package")
    common_package = require_file(args.common_package, "common headers package")
    generic_headers = require_dir(args.generic_headers, "generic headers tree")
    common_headers = require_dir(args.common_headers, "common headers tree")
    config = require_file(args.kernel_config, "kernel .config")
    boot_config = require_file(args.boot_config, "boot config")
    symvers = require_file(args.module_symvers, "Module.symvers")
    module = require_file(args.module, "decompressed e1000.ko")
    compressed_module = require_file(args.compressed_module, "packaged e1000.ko.zst")
    probe_source = require_file(args.probe_source, "layout probe source")
    allocation_probe_source = require_file(
        args.allocation_probe_source, "allocation layout probe source")
    clang = require_file(args.clang, "clang")
    llvm_nm = require_file(args.llvm_nm, "llvm-nm")

    generic_sha = hash_is(generic_package, EXPECTED["generic_headers_sha256"],
                          "generic headers package")
    common_sha = hash_is(common_package, EXPECTED["common_headers_sha256"],
                         "common headers package")
    config_sha = hash_is(config, EXPECTED["config_sha256"], "kernel .config")
    boot_sha = hash_is(boot_config, config_sha, "boot config")
    symvers_sha = hash_is(symvers, EXPECTED["module_symvers_sha256"],
                          "Module.symvers")
    compressed_sha = hash_is(compressed_module,
                             EXPECTED["compressed_module_sha256"],
                             "packaged e1000.ko.zst")
    probe_sha = sha256_file(probe_source)
    allocation_probe_sha = sha256_file(allocation_probe_source)

    required_headers = [
        generic_headers / "include/generated/autoconf.h",
        generic_headers / "include/generated/utsrelease.h",
        common_headers / "include/linux/kconfig.h",
        common_headers / "include/linux/netdevice.h",
        common_headers / "include/linux/device.h",
        common_headers / "include/linux/kobject.h",
        common_headers / "include/linux/skbuff.h",
        common_headers / "include/linux/ethtool.h",
        common_headers / "include/net/netdev_rx_queue.h",
        common_headers / "include/uapi/linux/ethtool.h",
        common_headers / "arch/x86/include/asm/posix_types.h",
        generic_headers / "arch/x86/include/generated/uapi/asm/types.h",
    ]
    for header in required_headers:
        require_file(header, f"required kernel header {header.name}")
    release = (generic_headers / "include/generated/utsrelease.h").read_text()
    if 'UTS_RELEASE "6.8.0-31-generic"' not in release:
        raise ProfileError("generated UTS_RELEASE does not match the pinned kernel")
    config_text = config.read_text(encoding="utf-8")
    for option in ("CONFIG_DEBUG_INFO_BTF=y", "CONFIG_DEBUG_INFO_BTF_MODULES=y",
                   "CONFIG_RANDSTRUCT_NONE=y"):
        if option not in config_text:
            raise ProfileError(f"required target config option is absent: {option}")
    hz_matches = re.findall(r"^CONFIG_HZ=(\d+)$", config_text, re.MULTILINE)
    if (len(hz_matches) != 1 or
            int(hz_matches[0]) != EXPECTED["kernel_hz"]):
        raise ProfileError("target CONFIG_HZ differs from the pinned timer profile")
    compile_text = (generic_headers / "include/generated/compile.h").read_text()
    if "x86_64-linux-gnu-gcc-13 (Ubuntu 13.2.0-23ubuntu4) 13.2.0" not in compile_text:
        raise ProfileError("target compile.h compiler identity does not match")

    module_crcs, vermagic, split_btf_sha = verify_module(module, EXPECTED["module_sha256"], symvers)
    with __import__("tempfile").TemporaryDirectory(prefix="os-netdev-layout-") as temp_dir:
        obj = Path(temp_dir) / "linux_netdev_layout_probe.o"
        include_dirs = [
            common_headers / "arch/x86/include",
            generic_headers / "arch/x86/include/generated",
            common_headers / "include",
            generic_headers / "include",
            common_headers / "arch/x86/include/uapi",
            generic_headers / "arch/x86/include/generated/uapi",
            common_headers / "include/uapi",
            generic_headers / "include/generated/uapi",
        ]
        command = [str(clang), "--target=x86_64-linux-gnu", "-m64", "-D__KERNEL__",
                   "-ffreestanding", "-fno-pic", "-fno-pie", "-nostdinc"]
        for include_dir in include_dirs:
            command.extend(["-I", str(include_dir)])
        command.extend(["-include", str(generic_headers / "include/generated/autoconf.h"),
                        "-include", str(common_headers / "include/linux/kconfig.h"),
                        "-c", str(probe_source), "-o", str(obj)])
        compiled = subprocess.run(command, check=False, capture_output=True, text=True)
        if compiled.returncode:
            raise ProfileError("layout probe compile failed:\n" + compiled.stderr[-12000:])
        layout = parse_nm(llvm_nm, obj)
        allocation_obj = Path(temp_dir) / "linux_netdev_alloc_layout_probe.o"
        allocation_command = [str(clang), "--target=x86_64-linux-gnu", "-m64",
                              "-D__KERNEL__", "-ffreestanding", "-fno-pic",
                              "-fno-pie", "-nostdinc"]
        for include_dir in include_dirs:
            allocation_command.extend(["-I", str(include_dir)])
        allocation_command.extend([
            "-include", str(generic_headers / "include/generated/autoconf.h"),
            "-include", str(common_headers / "include/linux/kconfig.h"),
            "-c", str(allocation_probe_source), "-o", str(allocation_obj),
        ])
        allocation_compiled = subprocess.run(
            allocation_command, check=False, capture_output=True, text=True)
        if allocation_compiled.returncode:
            raise ProfileError("allocation layout probe compile failed:\n" +
                               allocation_compiled.stderr[-12000:])
        allocation_layout = parse_alloc_nm(llvm_nm, allocation_obj)
    compiler_text = subprocess.run([str(clang), "--version"], check=True,
                                   capture_output=True, text=True).stdout.splitlines()[0]
    module_split_btf_sha = split_btf_sha
    layout["delayed_work"] = {
        "size": layout["delayed_work_size"],
        "work_offset": layout["delayed_work_work"],
        "timer_offset": layout["delayed_work_timer"],
        "wq_offset": layout["delayed_work_wq"],
        "cpu_offset": layout["delayed_work_cpu"],
    }
    layout["timer_list"] = {
        "size": layout["timer_list_size"],
        "entry_offset": layout["timer_list_entry"],
        "expires_offset": layout["timer_list_expires"],
        "function_offset": layout["timer_list_function"],
        "flags_offset": layout["timer_list_flags"],
    }
    layout["hlist_node"] = {
        "size": layout["hlist_node_size"],
        "next_offset": layout["hlist_node_next"],
        "pprev_offset": layout["hlist_node_pprev"],
    }
    layout["dql"] = {
        "size": layout["dql_size"],
        "fields": {
            "num_queued": layout["dql_num_queued"],
            "adj_limit": layout["dql_adj_limit"],
            "last_obj_cnt": layout["dql_last_obj_cnt"],
            "limit": layout["dql_limit"],
            "num_completed": layout["dql_num_completed"],
            "prev_ovlimit": layout["dql_prev_ovlimit"],
            "prev_num_queued": layout["dql_prev_num_queued"],
            "prev_last_obj_cnt": layout["dql_prev_last_obj_cnt"],
            "lowest_slack": layout["dql_lowest_slack"],
            "slack_start_time": layout["dql_slack_start_time"],
            "max_limit": layout["dql_max_limit"],
            "min_limit": layout["dql_min_limit"],
            "slack_hold_time": layout["dql_slack_hold_time"],
        },
    }
    layout["qdisc"] = {
        "size": layout["qdisc_size"],
        "state_offset": layout["qdisc_state"],
        "next_sched_offset": layout["qdisc_next_sched"],
        "dequeue_offset": layout["qdisc_dequeue"],
        # QDISC_STATE_SCHED is BIT(0), so the state mask is 1, not the bit index.
        "scheduled_bit": 1,
        "xmit_stopped_mask": 3,
    }
    layout["napi_complete_semantics"] = {
        "state_sched_mask": 1,
        "state_missed_mask": 2,
        "state_early_return_mask": 72,
        "state_clear_mask": 643,
        "scope": "Ubuntu 6.8.0-31 enum NAPIF_STATE_* values",
    }
    return {
        "schema": "os-linux-netdev-layout-profile-v1",
        "profile_id": "ubuntu-6.8.0-31-generic-x86_64-e1000-netdev-layout-v1",
        "scope": "layout_metadata_only",
        "e1000_binding_supported": False,
        "target": {
            "kernel_release": "6.8.0-31-generic",
            "package_version": "6.8.0-31.31",
            "architecture": "x86_64",
            "kernel_hz": EXPECTED["kernel_hz"],
            "vermagic": vermagic,
            "config_sha256": config_sha,
            "boot_config_sha256": boot_sha,
            "config_options": {
                "CONFIG_DEBUG_INFO_BTF": "y",
                "CONFIG_DEBUG_INFO_BTF_MODULES": "y",
                "CONFIG_RANDSTRUCT_NONE": "y",
                "CONFIG_HZ": "1000",
            },
            "kernel_build_compiler": "x86_64-linux-gnu-gcc-13 (Ubuntu 13.2.0-23ubuntu4) 13.2.0",
        },
        "inputs": {
            "generic_headers_package": {
                "filename": generic_package.name,
                "sha256": generic_sha,
                "sha256_source": "https://packages.ubuntu.com/noble/amd64/linux-headers-6.8.0-31-generic/download",
            },
            "common_headers_package": {
                "filename": common_package.name,
                "sha256": common_sha,
                "sha256_source": "https://packages.ubuntu.com/noble/all/linux-headers-6.8.0-31/download",
            },
            "module_symvers_sha256": symvers_sha,
            "e1000_module_package_sha256": compressed_sha,
            "e1000_module_sha256": sha256_file(module),
            "e1000_split_btf_sha256": module_split_btf_sha,
            "probe_source": probe_source.as_posix(),
            "probe_source_sha256": probe_sha,
            "allocation_probe_source": allocation_probe_source.as_posix(),
            "allocation_probe_source_sha256": allocation_probe_sha,
        },
        "probe": {
            "compiler": compiler_text,
            "target": "x86_64-linux-gnu",
            "flags": [
                "-m64", "-D__KERNEL__", "-ffreestanding", "-fno-pic", "-fno-pie",
                "-nostdinc", "-include include/generated/autoconf.h",
                "-include include/linux/kconfig.h",
            ],
            "result": "compiled; llvm-nm symbol sizes minus one encode each measured value",
            "allocation_probe": {
                "source": allocation_probe_source.as_posix(),
                "source_sha256": allocation_probe_sha,
                "compiler": compiler_text,
                "target": "x86_64-linux-gnu",
                "flags": [
                    "-m64", "-D__KERNEL__", "-ffreestanding", "-fno-pic",
                    "-fno-pie", "-nostdinc",
                    "-include include/generated/autoconf.h",
                    "-include include/linux/kconfig.h",
                ],
                "input_headers_package_sha256": {
                    "generic": generic_sha,
                    "common": common_sha,
                },
                "measurement_command_template": [
                    "clang --target=x86_64-linux-gnu -m64 -D__KERNEL__ "
                    "-ffreestanding -fno-pic -fno-pie -nostdinc "
                    "-I <common>/arch/x86/include "
                    "-I <generic>/arch/x86/include/generated "
                    "-I <common>/include -I <generic>/include "
                    "-I <common>/arch/x86/include/uapi "
                    "-I <generic>/arch/x86/include/generated/uapi "
                    "-I <common>/include/uapi -I <generic>/include/generated/uapi "
                    "-include <generic>/include/generated/autoconf.h "
                    "-include <common>/include/linux/kconfig.h -c "
                    "<allocation_probe_source> -o <object>",
                    "llvm-nm -S --size-sort <object>; measured value = symbol_size - 1",
                ],
                "result": "compiled independently; llvm-nm symbol sizes minus one encode each measured value",
            },
        },
        "validation": {
            "module_vermagic_matches_target": True,
            "module_modversion_records": len(module_crcs),
            "module_modversion_crc_mismatches": 0,
            "module_symbols_missing_from_module_symvers": 0,
            "compiled_layout_matches_pinned_expected_values": True,
            "compiled_allocation_layout_matches_pinned_expected_values": True,
            "candidate_base_btf_used_as_profile_authority": False,
        },
        "e1000_probe_field_accesses": {
            "direct_or_helper_initialized_fields": [
                "priv_flags", "netdev_ops", "features", "hw_features",
                "vlan_features", "min_mtu", "name", "watchdog_timeo",
                "dev_addr", "ethtool_ops", "addr_len", "dev",
            ],
            "private_data_offset": layout["netdev_priv_offset"],
        },
        "layout": {
            "allocation_registration": {
                "struct net_device": {
                    "size": allocation_layout["net_device_size"],
                    "alignment": allocation_layout["net_device_align"],
                    "fields": {
                        "priv_flags": allocation_layout["net_device_priv_flags"],
                        "netdev_ops": allocation_layout["net_device_ops"],
                        "_tx": allocation_layout["net_device_tx_array"],
                        "real_num_tx_queues": allocation_layout["net_device_real_tx_queues"],
                        "ifindex": allocation_layout["net_device_ifindex"],
                        "real_num_rx_queues": allocation_layout["net_device_real_rx_queues"],
                        "_rx": allocation_layout["net_device_rx_array"],
                        "name": allocation_layout["net_device_name"],
                        "gro_flush_timeout": allocation_layout[
                            "net_device_gro_flush_timeout"],
                        "napi_defer_hard_irqs": allocation_layout[
                            "net_device_napi_defer_hard_irqs"],
                        "state": allocation_layout["net_device_state"],
                        "carrier_up_count": allocation_layout[
                            "net_device_carrier_up_count"],
                        "carrier_down_count": allocation_layout[
                            "net_device_carrier_down_count"],
                        "dev_list": allocation_layout["net_device_device_list"],
                        "napi_list": allocation_layout["net_device_napi_list"],
                        "ethtool_ops": allocation_layout["net_device_ethtool_ops"],
                        "perm_addr": allocation_layout["net_device_perm_addr"],
                        "addr_assign_type": allocation_layout["net_device_addr_assign_type"],
                        "addr_len": allocation_layout["net_device_addr_len"],
                        "dev_addr": allocation_layout["net_device_dev_addr"],
                        "dev_addr_shadow": allocation_layout[
                            "net_device_dev_addr_shadow"],
                        "dev_addrs": allocation_layout["net_device_dev_addrs"],
                        "num_rx_queues": allocation_layout["net_device_num_rx_queues"],
                        "ingress_queue": allocation_layout["net_device_ingress_queue"],
                        "num_tx_queues": allocation_layout["net_device_num_tx_queues"],
                        "tx_queue_len": allocation_layout["net_device_tx_queue_len"],
                        "pcpu_refcnt": allocation_layout["net_device_pcpu_refcnt"],
                        "refcnt_tracker": allocation_layout["net_device_refcnt_tracker"],
                        "needs_free_netdev": allocation_layout["net_device_needs_free"],
                        "priv_destructor": allocation_layout["net_device_priv_destructor"],
                        "ml_priv": allocation_layout["net_device_ml_priv"],
                        "dev": allocation_layout["net_device_embedded_device"],
                    },
                    "bitfields_not_measured": ["reg_state"],
                },
                "struct device": {
                    "size": allocation_layout["device_size"],
                    "alignment": allocation_layout["device_align"],
                    "fields": {
                        "kobj": allocation_layout["device_kobj"],
                        "parent": allocation_layout["device_parent"],
                        "bus": allocation_layout["device_bus"],
                        "type": allocation_layout["device_type"],
                        "class": allocation_layout["device_class"],
                        "groups": allocation_layout["device_groups"],
                        "release": allocation_layout["device_release"],
                        "devt": allocation_layout["device_devt"],
                    },
                },
                "struct kobject": {
                    "size": allocation_layout["kobject_size"],
                    "alignment": allocation_layout["kobject_align"],
                    "fields": {
                        "name": allocation_layout["kobject_name"],
                        "parent": allocation_layout["kobject_parent"],
                        "sd": allocation_layout["kobject_sd"],
                    },
                    "bitfields_not_measured": ["state_initialized"],
                },
                "struct netdev_queue": {
                    "size": allocation_layout["netdev_queue_size"],
                    "alignment": allocation_layout["netdev_queue_align"],
                    "fields": {
                        "dev": allocation_layout["netdev_queue_dev"],
                        "qdisc": allocation_layout["netdev_queue_qdisc"],
                        "_xmit_lock": allocation_layout["netdev_queue_xmit_lock"],
                        "state": allocation_layout["netdev_queue_state"],
                    },
                },
                "struct netdev_rx_queue": {
                    "size": allocation_layout["netdev_rx_queue_size"],
                    "alignment": allocation_layout["netdev_rx_queue_align"],
                    "fields": {
                        "dev": allocation_layout["netdev_rx_queue_dev"],
                        "napi": allocation_layout["netdev_rx_queue_napi"],
                    },
                },
                "struct netdev_hw_addr": {
                    "size": allocation_layout["netdev_hw_addr_size"],
                    "fields": {
                        "node": allocation_layout["netdev_hw_addr_node"],
                        "list": allocation_layout["netdev_hw_addr_list"],
                        "addr": allocation_layout["netdev_hw_addr_addr"],
                        "addr_size": allocation_layout[
                            "netdev_hw_addr_addr_size"],
                        "type": allocation_layout["netdev_hw_addr_type"],
                        "refcount": allocation_layout[
                            "netdev_hw_addr_refcount"],
                        "sync_cnt": allocation_layout[
                            "netdev_hw_addr_sync_cnt"],
                        "global_use": allocation_layout[
                            "netdev_hw_addr_global_use"],
                        "synced": allocation_layout[
                            "netdev_hw_addr_synced"],
                    },
                },
                "struct netdev_hw_addr_list": {
                    "size": allocation_layout["netdev_hw_addr_list_size"],
                    "fields": {
                        "list": allocation_layout["netdev_hw_addr_list_list"],
                        "count": allocation_layout["netdev_hw_addr_list_count"],
                        "tree": allocation_layout["netdev_hw_addr_list_tree"],
                    },
                },
                "struct rb_node": {
                    "size": allocation_layout["rb_node_size"],
                    "fields": {
                        "parent_color": allocation_layout[
                            "rb_node_parent_color"],
                        "right": allocation_layout["rb_node_right"],
                        "left": allocation_layout["rb_node_left"],
                    },
                },
                "napi_registration": {
                    "struct_size": allocation_layout["napi_size"],
                    "alignment": allocation_layout["napi_align"],
                    "fields": {
                        "poll_list": allocation_layout["napi_poll_list"],
                        "state": allocation_layout["napi_state"],
                        "weight": allocation_layout["napi_weight"],
                        "poll": allocation_layout["napi_poll"],
                        "dev": allocation_layout["napi_dev"],
                        "napi_id": allocation_layout["napi_id"],
                        "dev_list": allocation_layout["napi_dev_list"],
                    },
                },
            },
            "work_struct": {
                "size": allocation_layout["work_struct_size"],
                "data_offset": allocation_layout["work_struct_data"],
                "func_offset": allocation_layout["work_struct_func"],
            },
            "delayed_work": layout["delayed_work"],
            "timer_list": layout["timer_list"],
            "hlist_node": layout["hlist_node"],
            "dql": layout["dql"],
            "qdisc": layout["qdisc"],
            "napi_complete_semantics": layout["napi_complete_semantics"],
            "skb_allocation_constants": {
                "net_skb_pad": layout["net_skb_pad"],
                "net_ip_align": layout["net_ip_align"],
                "l1_cache_bytes": layout["l1_cache_bytes"],
            },
            "timer_profile": {
                "kernel_hz": EXPECTED["kernel_hz"],
                "clock_mapping": "monotonic ticks converted with ceiling; never early",
                "cpu_policy": "single serialized guest executor; WORK_CPU_UNBOUND or CPU 0",
            },
            "struct_page": {
                "size": allocation_layout["struct_page_size"],
                "flags_offset": allocation_layout["struct_page_flags"],
                "mapcount_offset": allocation_layout["struct_page_mapcount"],
                "refcount_offset": allocation_layout["struct_page_refcount"],
            },
            "struct net_device": {
                "size": layout["net_device_size"],
                "fields": {
                    "priv_flags": layout["net_device_priv_flags"],
                    "netdev_ops": layout["net_device_netdev_ops"],
                    "mtu": layout["net_device_mtu"],
                    "flags": layout["net_device_flags"],
                    "features": layout["net_device_features"],
                    "hw_features": layout["net_device_hw_features"],
                    "vlan_features": layout["net_device_vlan_features"],
                    "ethtool_ops": layout["net_device_ethtool_ops"],
                    "name": layout["net_device_name"],
                    "tx_queue_len": layout["net_device_tx_queue_len"],
                    "dev_addr": layout["net_device_dev_addr"],
                    "broadcast": layout["net_device_broadcast"],
                    "addr_len": layout["net_device_addr_len"],
                    "addr_len": layout["net_device_addr_len"],
                    "watchdog_timeo": layout["net_device_watchdog_timeo"],
                    "min_mtu": layout["net_device_min_mtu"],
                    "max_mtu": layout["net_device_max_mtu"],
                    "dev": layout["net_device_dev"],
                    "phydev": layout["net_device_phydev"],
                },
                "private_data": {
                    "alignment": layout["netdev_align"],
                    "offset": layout["netdev_priv_offset"],
                },
            },
            "struct net_device_ops": {
                "size": layout["net_device_ops_size"],
                "callbacks": {
                    "ndo_init": layout["ops_ndo_init"],
                    "ndo_uninit": layout["ops_ndo_uninit"],
                    "ndo_open": layout["ops_ndo_open"],
                    "ndo_stop": layout["ops_ndo_stop"],
                    "ndo_start_xmit": layout["ops_ndo_start_xmit"],
                    "ndo_do_ioctl": layout["ops_ndo_do_ioctl"],
                    "ndo_set_rx_mode": layout["ops_ndo_set_rx_mode"],
                    "ndo_set_mac_address": layout["ops_ndo_set_mac_address"],
                    "ndo_validate_addr": layout["ops_ndo_validate_addr"],
                    "ndo_vlan_rx_add_vid": layout["ops_ndo_vlan_rx_add_vid"],
                    "ndo_vlan_rx_kill_vid": layout["ops_ndo_vlan_rx_kill_vid"],
                    "ndo_poll_controller": layout["ops_ndo_poll_controller"],
                    "ndo_change_mtu": layout["ops_ndo_change_mtu"],
                    "ndo_tx_timeout": layout["ops_ndo_tx_timeout"],
                    "ndo_get_stats": layout["ops_ndo_get_stats"],
                    "ndo_set_features": layout["ops_ndo_set_features"],
                    "ndo_fix_features": layout["ops_ndo_fix_features"],
                    "ndo_features_check": layout["ops_ndo_features_check"],
                    "ndo_select_queue": layout["ops_ndo_select_queue"],
                },
                "e1000_installed_callbacks": [
                    "ndo_open", "ndo_stop", "ndo_start_xmit", "ndo_set_rx_mode",
                    "ndo_set_mac_address", "ndo_validate_addr", "ndo_do_ioctl",
                    "ndo_change_mtu", "ndo_tx_timeout", "ndo_vlan_rx_add_vid",
                    "ndo_vlan_rx_kill_vid", "ndo_poll_controller",
                    "ndo_fix_features", "ndo_set_features",
                ],
            },
            "struct napi_struct": {
                "size": layout["napi_struct_size"],
                "fields": {
                    "poll_list": layout["napi_poll_list"],
                    "state": layout["napi_state"],
                    "weight": layout["napi_weight"],
                    "defer_hard_irqs_count": layout[
                        "napi_defer_hard_irqs_count"],
                    "gro_bitmask": layout["napi_gro_bitmask"],
                    "poll": layout["napi_poll"],
                    "list_owner": layout["napi_list_owner"],
                    "dev": layout["napi_dev"],
                    "gro_hash": layout["napi_gro_hash"],
                    "skb": layout["napi_skb"],
                    "rx_list": layout["napi_rx_list"],
                    "rx_count": layout["napi_rx_count"],
                    "napi_id": layout["napi_napi_id"],
                    "thread": layout["napi_thread"],
                    "dev_list": layout["napi_dev_list"],
                    "irq": layout["napi_irq"],
                },
            },
            "gro_max_head": layout["gro_max_head"],
            "struct sk_buff": {
                "size": layout["sk_buff_size"],
                "fields": {
                    "next": layout["sk_buff_next"],
                    "dev": layout["sk_buff_dev"],
                    "sk": layout["sk_buff_sk"],
                    "protocol": layout["sk_buff_protocol"],
                    "mac_header": layout["sk_buff_mac_header"],
                    "pkt_type": layout["sk_buff_pkt_type"],
                    "len": layout["sk_buff_len"],
                    "data_len": layout["sk_buff_data_len"],
                    "queue_mapping": layout["sk_buff_queue_mapping"],
                    "truesize": layout["sk_buff_truesize"],
                    "tail": layout["sk_buff_tail"],
                    "end": layout["sk_buff_end"],
                    "head": layout["sk_buff_head"],
                    "data": layout["sk_buff_data"],
                    "users": layout["sk_buff_users"],
                    "destructor": layout["sk_buff_destructor"],
                    "_skb_refdst": layout["sk_buff_refdst"],
                    "_nfct": layout["sk_buff_nfct"],
                    "active_extensions": layout[
                        "sk_buff_active_extensions"],
                    "__cloned_offset": layout["sk_buff_cloned_flags"],
                    "napi_id": layout["sk_buff_napi_id"],
                },
            },
            "struct skb_shared_info": {
                "size": layout["skb_shared_info_size"],
                "fields": {
                    "flags": layout["skb_shared_info_flags"],
                    "nr_frags": layout["skb_shared_info_nr_frags"],
                    "gso_size": layout["skb_shared_info_gso_size"],
                    "gso_segs": layout["skb_shared_info_gso_segs"],
                    "frag_list": layout["skb_shared_info_frag_list"],
                    "dataref": layout["skb_shared_info_dataref"],
                    "destructor_arg": layout[
                        "skb_shared_info_destructor_arg"],
                    "frags": layout["skb_shared_info_frags"],
                },
            },
            "typedef skb_frag_t": {
                "size": layout["skb_frag_size"],
                "fields": {
                    "bv_page": layout["skb_frag_page"],
                    "bv_len": layout["skb_frag_len"],
                    "bv_offset": layout["skb_frag_offset"],
                },
            },
            "max_skb_frags": layout["max_skb_frags"],
            "struct netdev_queue": {
                "size": layout["netdev_queue_size"],
                "fields": {
                    "dev": layout["netdev_queue_dev"],
                    "qdisc": layout["netdev_queue_qdisc"],
                    "tx_maxrate": layout["netdev_queue_tx_maxrate"],
                    "napi": layout["netdev_queue_napi"],
                    "_xmit_lock": layout["netdev_queue_xmit_lock"],
                    "trans_start": layout["netdev_queue_trans_start"],
                    "state": layout["netdev_queue_state"],
                },
            },
            "struct netdev_rx_queue": {
                "size": layout["netdev_rx_queue_size"],
                "fields": {
                    "dev": layout["netdev_rx_queue_dev"],
                    "napi": layout["netdev_rx_queue_napi"],
                },
            },
            "ethtool_link_mode_mask_nbits": layout["ethtool_link_mode_mask_nbits"],
            "ethtool_link_mode_mask_nbits_provenance": {
                "macro": "__ETHTOOL_LINK_MODE_MASK_NBITS",
                "header": "include/uapi/linux/ethtool.h",
                "measurement": "compiled from the pinned target headers and read from the probe object's llvm-nm symbol size minus one",
            },
        },
        "limitations": [
            "This profile describes compile-time ABI layout only.",
            "It does not implement alloc_etherdev_mqs, register_netdev, NAPI, SKB, DMA, IRQ, or an OS network-service endpoint.",
            "It does not establish that the e1000 module can probe, register, transmit, or receive packets.",
        ],
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--generic-package", type=Path, required=True)
    parser.add_argument("--common-package", type=Path, required=True)
    parser.add_argument("--generic-headers", type=Path, required=True)
    parser.add_argument("--common-headers", type=Path, required=True)
    parser.add_argument("--kernel-config", type=Path, required=True)
    parser.add_argument("--boot-config", type=Path, required=True)
    parser.add_argument("--module-symvers", type=Path, required=True)
    parser.add_argument("--module", type=Path, required=True)
    parser.add_argument("--compressed-module", type=Path, required=True)
    parser.add_argument("--probe-source", type=Path, default=PROBE_PATH)
    parser.add_argument("--allocation-probe-source", type=Path,
                        default=Path("scripts/linux_netdev_alloc_layout_probe.c"))
    parser.add_argument("--clang", type=Path, required=True)
    parser.add_argument("--llvm-nm", type=Path, required=True)
    parser.add_argument("--output", type=Path, default=PROFILE_PATH)
    args = parser.parse_args()
    try:
        profile = build_profile(args)
        output = args.output.resolve()
        output.parent.mkdir(parents=True, exist_ok=True)
        rendered = json.dumps(profile, indent=2, sort_keys=False) + "\n"
        output.write_text(rendered, encoding="utf-8", newline="\n")
        print(f"wrote {output}")
        print(f"profile sha256 {hashlib.sha256(rendered.encode()).hexdigest()}")
        return 0
    except (OSError, subprocess.SubprocessError, ProfileError) as error:
        print(f"linux_headers_netdev_layout_profile.py: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
