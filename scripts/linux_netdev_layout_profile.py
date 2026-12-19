#!/usr/bin/env python3
"""Trust validation for the pinned Ubuntu 6.8 e1000 layout profile."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
from typing import Any


TRUST_ANCHORS = {
    "profile_id": "ubuntu-6.8.0-31-generic-x86_64-e1000-netdev-layout-v1",
    "kernel_release": "6.8.0-31-generic",
    "package_version": "6.8.0-31.31",
    "config_sha256":
        "8992e8fa18ce928434108a9caef58812199c0a15a291341e041229bfb107f1a1",
    "module_symvers_sha256":
        "3b9b363198a8f0dd4e5aa430f3c321f1c134a3c8c1e1b048239b0c222eaf4d57",
    "e1000_module_sha256":
        "15b2f6816e6de7fe9b6061235d24522807a202101ecb3c4dec191de06e648f1c",
    "generic_headers_package_sha256":
        "dae8b1c95ad3a07d6a280c505cde6fa214bbc08db9e8ff75f58bbfab7ac991ae",
    "common_headers_package_sha256":
        "b332a7edf4ea4b5124c52496b5a18d0c1858dd85b1d91fd4dba6f1e2978b3548",
    "e1000_module_package_sha256":
        "0813875de3c704c4c192980a2a67e7d4d9d7c24e67d38f4c378f382cc0b8ea66",
    "probe_source_sha256":
        "6bc1c41f08e7095b930a17d7bc1d13c3adf796391a2e33b65be4788375d660e5",
    "allocation_probe_source_sha256":
        "93f3b5c520e8a42c1dbab262711ad66b543fd1939b905449ce5e4a98ed84f831",
    "layout_sha256":
        "ef1f7cd7168d83eb713dd5f3d0fb5d460f007cdb5ecc24967ffb24bbfe0269c1",
    "ethtool_link_mode_mask_nbits": 102,
    "work_struct": {"size": 32, "data_offset": 0, "func_offset": 24},
    "kernel_hz": 1000,
    "delayed_work": {
        "size": 88, "work_offset": 0, "timer_offset": 32,
        "wq_offset": 72, "cpu_offset": 80,
    },
    "timer_list": {
        "size": 40, "entry_offset": 0, "expires_offset": 16,
        "function_offset": 24, "flags_offset": 32,
    },
    "hlist_node": {"size": 16, "next_offset": 0, "pprev_offset": 8},
    "struct_page": {
        "size": 64,
        "flags_offset": 0,
        "mapcount_offset": 48,
        "refcount_offset": 52,
    },
    "netdev_address_layout": {
        "net_device_size": 2512,
        "dev_addr": 1072,
        "dev_addr_shadow": 2448,
        "dev_addrs": 936,
        "hw_addr_size": 104,
        "hw_addr_node": 16,
        "hw_addr_list": 0,
        "hw_addr_data": 40,
        "hw_addr_data_size": 32,
        "hw_addr_type": 72,
        "hw_addr_refcount": 80,
        "list_size": 32,
        "list_head": 0,
        "list_count": 16,
        "list_tree": 24,
        "rb_node_size": 24,
        "rb_parent_color": 0,
        "rb_right": 8,
        "rb_left": 16,
    },
    "netdev_carrier_layout": {
        "carrier_up_count": 752,
        "carrier_down_count": 756,
    },
    "sk_buff_owner_layout": {
        "size": 232,
        "users": 220,
        "destructor": 96,
        "_skb_refdst": 88,
        "_nfct": 104,
        "active_extensions": 127,
        "__cloned_offset": 126,
    },
    "skb_shared_info_owner_layout": {
        "size": 320,
        "flags": 0,
        "nr_frags": 2,
        "frag_list": 8,
        "dataref": 32,
        "destructor_arg": 40,
    },
    "skb_frag_layout": {
        "size": 16, "bv_page": 0, "bv_len": 8, "bv_offset": 12,
        "max_skb_frags": 17,
    },
    "skb_napi_id_offset": 160,
    "napi_id_offset": 284,
    "gro_max_head": 304,
}


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def validate_profile(path: Path, module_path: Path, symvers_path: Path,
                     kernel_config_path: Path | None,
                     vermagic: str,
                     generic_headers_package_path: Path | None,
                     common_headers_package_path: Path | None
                     ) -> dict[str, Any]:
    """Validate pinned profile values against trusted local artifacts.

    Profile JSON is data, not evidence: its validation booleans and claimed
    package digests are never treated as verification. The package archives,
    probe sources, target module/config/symvers, and canonical layout digest
    are checked against trust anchors in this validator.
    """
    if kernel_config_path is None:
        raise ValueError("profile validation requires the exact --kernel-config")
    if generic_headers_package_path is None or common_headers_package_path is None:
        raise ValueError(
            "profile validation requires the exact generic/common headers packages")
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        raise ValueError(f"cannot read netdev layout profile: {error}") from error
    if (not isinstance(document, dict) or
            document.get("schema") != "os-linux-netdev-layout-profile-v1" or
            document.get("profile_id") != TRUST_ANCHORS["profile_id"]):
        raise ValueError("unsupported or untrusted Linux netdev layout profile")
    target = document.get("target")
    inputs = document.get("inputs")
    layout = document.get("layout")
    if (not isinstance(target, dict) or not isinstance(inputs, dict) or
            not isinstance(layout, dict)):
        raise ValueError("netdev layout profile is missing target/input/layout data")
    net_device_layout = layout.get("struct net_device")
    skb_layout = layout.get("struct sk_buff")
    skb_frag_layout = layout.get("typedef skb_frag_t")
    if (not isinstance(net_device_layout, dict) or
            not isinstance(net_device_layout.get("fields"), dict) or
            net_device_layout["fields"].get("phydev") != 2328 or
            not isinstance(skb_layout, dict) or
            not isinstance(skb_layout.get("fields"), dict) or
            skb_layout["fields"].get("sk") != 24 or
            skb_layout["fields"].get("napi_id") !=
                TRUST_ANCHORS["skb_napi_id_offset"] or
            not isinstance(skb_frag_layout, dict) or
            skb_frag_layout.get("size") !=
                TRUST_ANCHORS["skb_frag_layout"]["size"] or
            skb_frag_layout.get("fields") != {
                "bv_page": TRUST_ANCHORS["skb_frag_layout"]["bv_page"],
                "bv_len": TRUST_ANCHORS["skb_frag_layout"]["bv_len"],
                "bv_offset": TRUST_ANCHORS["skb_frag_layout"]["bv_offset"],
            } or
            layout.get("max_skb_frags") !=
                TRUST_ANCHORS["skb_frag_layout"]["max_skb_frags"] or
            layout.get("gro_max_head") != TRUST_ANCHORS["gro_max_head"] or
            not isinstance(layout.get("struct napi_struct"), dict) or
            layout["struct napi_struct"].get("fields", {}).get("napi_id") !=
                TRUST_ANCHORS["napi_id_offset"]):
        raise ValueError("timestamping/NAPI skb fragment offsets differ from pinned headers")
    release = vermagic.split(" ", 1)[0]
    if (target.get("kernel_release") != TRUST_ANCHORS["kernel_release"] or
            target.get("package_version") != TRUST_ANCHORS["package_version"] or
            target.get("architecture") != "x86_64" or
            target.get("kernel_release") != release or
            target.get("vermagic") != vermagic or
            target.get("kernel_hz") != TRUST_ANCHORS["kernel_hz"]):
        raise ValueError(
            "netdev layout profile release, architecture, or vermagic mismatch")
    if (target.get("config_sha256") != TRUST_ANCHORS["config_sha256"] or
            target.get("boot_config_sha256") != TRUST_ANCHORS["config_sha256"] or
            sha256_file(kernel_config_path) != target.get("config_sha256")):
        raise ValueError("netdev layout profile kernel config SHA-256 mismatch")
    if (inputs.get("module_symvers_sha256") !=
            TRUST_ANCHORS["module_symvers_sha256"] or
            sha256_file(symvers_path) != inputs.get("module_symvers_sha256")):
        raise ValueError("netdev layout profile Module.symvers SHA-256 mismatch")
    if (inputs.get("e1000_module_sha256") !=
            TRUST_ANCHORS["e1000_module_sha256"] or
            sha256_file(module_path) != inputs.get("e1000_module_sha256")):
        raise ValueError("netdev layout profile module SHA-256 mismatch")
    package_paths = {
        "generic_headers_package": generic_headers_package_path,
        "common_headers_package": common_headers_package_path,
    }
    for package_key, package_path in package_paths.items():
        package = inputs.get(package_key)
        anchor_key = f"{package_key}_sha256"
        if not isinstance(package, dict):
            raise ValueError(f"netdev layout profile {package_key} identity missing")
        if (package.get("sha256") != TRUST_ANCHORS[anchor_key] or
                sha256_file(package_path) != TRUST_ANCHORS[anchor_key]):
            raise ValueError(f"netdev layout profile {package_key} identity mismatch")
    probe_paths = {
        "probe_source_sha256": Path(__file__).with_name(
            "linux_netdev_layout_probe.c"),
        "allocation_probe_source_sha256": Path(__file__).with_name(
            "linux_netdev_alloc_layout_probe.c"),
    }
    for input_key, probe_path in probe_paths.items():
        expected_sha = TRUST_ANCHORS[input_key]
        if (inputs.get(input_key) != expected_sha or
                sha256_file(probe_path) != expected_sha):
            raise ValueError(f"netdev layout profile {input_key} mismatch")
    canonical_layout = json.dumps(
        layout, sort_keys=True, separators=(",", ":"),
        ensure_ascii=True).encode("ascii")
    if hashlib.sha256(canonical_layout).hexdigest() != \
            TRUST_ANCHORS["layout_sha256"]:
        raise ValueError("netdev layout profile layout digest mismatch")
    if (inputs.get("e1000_module_package_sha256") !=
            TRUST_ANCHORS["e1000_module_package_sha256"]):
        raise ValueError("netdev layout profile e1000 package identity mismatch")
    if layout.get("ethtool_link_mode_mask_nbits") != \
            TRUST_ANCHORS["ethtool_link_mode_mask_nbits"]:
        raise ValueError("compiled ethtool link-mode mask width mismatch")
    provenance = layout.get("ethtool_link_mode_mask_nbits_provenance")
    if (not isinstance(provenance, dict) or
            provenance.get("macro") != "__ETHTOOL_LINK_MODE_MASK_NBITS" or
            provenance.get("header") != "include/uapi/linux/ethtool.h" or
            "compiled" not in str(provenance.get("measurement", ""))):
        raise ValueError("ethtool link-mode width lacks compiled-UAPI provenance")
    if layout.get("work_struct") != TRUST_ANCHORS["work_struct"]:
        raise ValueError("compiled work_struct layout differs from the pinned measurements")
    for name in ("delayed_work", "timer_list", "hlist_node"):
        if layout.get(name) != TRUST_ANCHORS[name]:
            raise ValueError(f"compiled {name} layout differs from pinned measurements")
    timer_profile = layout.get("timer_profile")
    if (not isinstance(timer_profile, dict) or
            timer_profile.get("kernel_hz") != TRUST_ANCHORS["kernel_hz"] or
            timer_profile.get("clock_mapping") !=
                "monotonic ticks converted with ceiling; never early" or
            timer_profile.get("cpu_policy") !=
                "single serialized guest executor; WORK_CPU_UNBOUND or CPU 0"):
        raise ValueError("delayed-work timer semantics lack a pinned profile")
    if layout.get("struct_page") != TRUST_ANCHORS["struct_page"]:
        raise ValueError("compiled struct page layout differs from the pinned measurements")
    allocation = layout.get("allocation_registration")
    if not isinstance(allocation, dict):
        raise ValueError("profile has no allocation/registration layout")
    netdev = allocation.get("struct net_device", {}).get("fields", {})
    hw = allocation.get("struct netdev_hw_addr", {})
    hw_fields = hw.get("fields", {}) if isinstance(hw, dict) else {}
    hw_list = allocation.get("struct netdev_hw_addr_list", {})
    list_fields = hw_list.get("fields", {}) if isinstance(hw_list, dict) else {}
    rb = allocation.get("struct rb_node", {})
    rb_fields = rb.get("fields", {}) if isinstance(rb, dict) else {}
    measured_addr = {
        "net_device_size": allocation.get("struct net_device", {}).get("size"),
        "dev_addr": netdev.get("dev_addr"),
        "dev_addr_shadow": netdev.get("dev_addr_shadow"),
        "dev_addrs": netdev.get("dev_addrs"),
        "hw_addr_size": hw.get("size") if isinstance(hw, dict) else None,
        "hw_addr_node": hw_fields.get("node"),
        "hw_addr_list": hw_fields.get("list"),
        "hw_addr_data": hw_fields.get("addr"),
        "hw_addr_data_size": hw_fields.get("addr_size"),
        "hw_addr_type": hw_fields.get("type"),
        "hw_addr_refcount": hw_fields.get("refcount"),
        "list_size": hw_list.get("size") if isinstance(hw_list, dict) else None,
        "list_head": list_fields.get("list"),
        "list_count": list_fields.get("count"),
        "list_tree": list_fields.get("tree"),
        "rb_node_size": rb.get("size") if isinstance(rb, dict) else None,
        "rb_parent_color": rb_fields.get("parent_color"),
        "rb_right": rb_fields.get("right"),
        "rb_left": rb_fields.get("left"),
    }
    if measured_addr != TRUST_ANCHORS["netdev_address_layout"]:
        raise ValueError("netdev address-list layout differs from exact-header probe")
    measured_carrier = {
        "carrier_up_count": netdev.get("carrier_up_count"),
        "carrier_down_count": netdev.get("carrier_down_count"),
    }
    if measured_carrier != TRUST_ANCHORS["netdev_carrier_layout"]:
        raise ValueError("netdev carrier counter offsets differ from exact-header probe")
    for struct_name, anchor_name in (
            ("struct sk_buff", "sk_buff_owner_layout"),
            ("struct skb_shared_info", "skb_shared_info_owner_layout")):
        measured = layout.get(struct_name)
        if not isinstance(measured, dict):
            raise ValueError(f"profile has no {struct_name} layout")
        expected = TRUST_ANCHORS[anchor_name]
        if measured.get("size") != expected["size"]:
            raise ValueError(f"{struct_name} size differs from pinned probe")
        fields = measured.get("fields")
        if not isinstance(fields, dict) or any(
                fields.get(field_name) != offset
                for field_name, offset in expected.items()
                if field_name != "size"):
            raise ValueError(f"{struct_name} ownership layout differs from pinned probe")
    return document
