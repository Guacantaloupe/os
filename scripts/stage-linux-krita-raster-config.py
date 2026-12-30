#!/usr/bin/env python3
"""Reversible Krita A2 software-rendering config staging.

Operates on a directory (the guest /data/users/krita/config mounted on the
host).  It never touches the image itself; the shell wrapper performs the
mount.  Apply/stage creates a host-side backup with a JSON manifest before
editing, unless the effective configuration is already OpenGLRenderer=none.
Restore writes the exact original bytes/mode/owner back and removes files that
did not exist originally.

This is the repeatable host-side path for new/restarted data images.  The GUI
Krita launcher also enforces the same policy at every launch via
tests/linux_krita_raster_config.c, backing up to <file>.os-raster-backup, so a
data image cannot stay on the hardware-GL default by accident.

Effective Krita 6 setting (confirmed in KDE/krita source):
  KisConfig::useOpenGL() and krita/main.cc read
  QStandardPaths::GenericConfigLocation()/kritadisplayrc, key OpenGLRenderer.
  OpenGLRenderer=none disables Krita's OpenGL canvas path.
The legacy useOpenGL key is only normalized to false when already present.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import sys
import time
from pathlib import Path

BACKUP_FILES = ("kritarc", "kritadisplayrc", "kritarunnerrc")
EDIT_FILES = ("kritarc", "kritadisplayrc")
ACTIVE_KEY = "OpenGLRenderer"
ACTIVE_VALUE = "none"
LEGACY_KEY = "useOpenGL"
LEGACY_VALUE = "false"


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def file_info(path):
    if not path.exists():
        return {"exists": False}
    st = path.stat()
    return {
        "exists": True,
        "sha256": sha256(path),
        "size": st.st_size,
        "mode": st.st_mode & 0o7777,
        "uid": st.st_uid,
        "gid": st.st_gid,
    }


def read_text(path):
    if not path.exists():
        return ""
    return path.read_text(encoding="utf-8", errors="surrogateescape")


def write_text_preserve(path, text, original_info=None, fallback_owner=None):
    """Atomically write text, preserving original mode/owner if given."""
    tmp = path.with_name(path.name + ".stage-tmp")
    tmp.write_text(text, encoding="utf-8", errors="surrogateescape")
    if original_info and original_info.get("exists"):
        os.chown(tmp, original_info["uid"], original_info["gid"])
        os.chmod(tmp, original_info["mode"])
    elif fallback_owner is not None:
        os.chown(tmp, fallback_owner[0], fallback_owner[1])
        os.chmod(tmp, 0o600)
    os.replace(tmp, path)


def set_key_global(text, key, value, add_under_general=False):
    pattern = re.compile(
        r"^([ \t]*" + re.escape(key) + r"[ \t]*=[ \t]*)([^\r\n]*)",
        re.MULTILINE,
    )
    new_text, count = pattern.subn(lambda m: m.group(1) + value, text)
    if count:
        return new_text, count
    if not add_under_general:
        return new_text, 0
    return add_general_key(new_text, key, value), 0


def add_general_key(text, key, value):
    newline = "\r\n" if "\r\n" in text else "\n"
    lines = text.splitlines(keepends=True)
    general = None
    for index, line in enumerate(lines):
        if line.strip().lower() == "[general]":
            general = index
            break
    if general is None:
        if lines and not lines[-1].endswith(("\n", "\r")):
            lines[-1] += newline
        lines.append("[General]" + newline)
        lines.append("%s=%s%s" % (key, value, newline))
    else:
        index = general + 1
        while index < len(lines) and not lines[index].lstrip().startswith("["):
            index += 1
        lines.insert(index, "%s=%s%s" % (key, value, newline))
    return "".join(lines)


def has_key_in_general(text, key):
    in_general = False
    pattern = re.compile(r"^\s*" + re.escape(key) + r"\s*=")
    for line in text.splitlines():
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            in_general = stripped.lower() == "[general]"
        elif in_general and pattern.match(line):
            return True
    return False


def relevant_lines(text):
    result = []
    for number, line in enumerate(text.splitlines(), 1):
        if re.match(r"^\s*(OpenGLRenderer|useOpenGL|canvasState)\s*=", line):
            result.append("%d: %s" % (number, line.strip()))
    return result


def transform_text(text):
    text, _ = set_key_global(
        text, ACTIVE_KEY, ACTIVE_VALUE, add_under_general=True
    )
    if not has_key_in_general(text, ACTIVE_KEY):
        text = add_general_key(text, ACTIVE_KEY, ACTIVE_VALUE)
    text, _ = set_key_global(
        text, LEGACY_KEY, LEGACY_VALUE, add_under_general=False
    )
    return text


def already_effective(config_dir):
    for name in EDIT_FILES:
        path = config_dir / name
        if not path.exists():
            return False
        text = read_text(path)
        if transform_text(text) != text:
            return False
    return True


def stage(config_dir, backup_dir):
    config_dir = Path(config_dir)
    backup_dir = Path(backup_dir)
    if not config_dir.is_dir():
        raise SystemExit("config directory not found: %s" % config_dir)
    if already_effective(config_dir):
        print("raster config already staged: OpenGLRenderer=none in %s" %
              config_dir)
        return
    if backup_dir.exists() and any(backup_dir.iterdir()):
        raise SystemExit("backup directory is not empty: %s" % backup_dir)
    backup_dir.mkdir(parents=True, exist_ok=True)

    before = {}
    for name in BACKUP_FILES:
        path = config_dir / name
        info = file_info(path)
        before[name] = info
        if info["exists"]:
            shutil.copy2(path, backup_dir / name)

    manifest = {
        "created": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
        "config_dir": str(config_dir),
        "files": before,
        "active_key": ACTIVE_KEY,
        "active_value": ACTIVE_VALUE,
        "legacy_key": LEGACY_KEY,
    }
    (backup_dir / "backup.json").write_text(
        json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8"
    )

    owner = (config_dir.stat().st_uid, config_dir.stat().st_gid)
    after = {}
    for name in EDIT_FILES:
        path = config_dir / name
        original = before[name]
        text = read_text(path)
        old_relevant = relevant_lines(text)
        text, active_count = set_key_global(
            text, ACTIVE_KEY, ACTIVE_VALUE, add_under_general=True
        )
        if not has_key_in_general(text, ACTIVE_KEY):
            text = add_general_key(text, ACTIVE_KEY, ACTIVE_VALUE)
        text, legacy_count = set_key_global(
            text, LEGACY_KEY, LEGACY_VALUE, add_under_general=False
        )
        write_text_preserve(path, text, original_info=original, fallback_owner=owner)
        after[name] = {
            "before": old_relevant,
            "after": relevant_lines(read_text(path)),
            "sha256": sha256(path),
        }

    print("raster config staging complete")
    print("config dir: %s" % config_dir)
    print("backup dir: %s" % backup_dir)
    print("manifest: %s" % (backup_dir / "backup.json"))
    for name in BACKUP_FILES:
        info = before[name]
        if info["exists"]:
            print("backup %s sha256=%s mode=%o uid=%d gid=%d" % (
                name, info["sha256"], info["mode"], info["uid"], info["gid"]))
        else:
            print("backup %s absent originally" % name)
    for name in EDIT_FILES:
        print("--- %s ---" % name)
        print("before:")
        for line in after[name]["before"] or ["(no relevant keys)"]:
            print("  " + line)
        print("after:")
        for line in after[name]["after"]:
            print("  " + line)
    print("effective Krita key: kritadisplayrc [General] OpenGLRenderer=none")
    print("legacy useOpenGL: replaced only where already present")


def restore(config_dir, backup_dir):
    config_dir = Path(config_dir)
    backup_dir = Path(backup_dir)
    manifest_path = backup_dir / "backup.json"
    if not manifest_path.exists():
        raise SystemExit("backup manifest not found: %s" % manifest_path)
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    if not config_dir.is_dir():
        raise SystemExit("config directory not found: %s" % config_dir)
    if manifest.get("config_dir") != str(config_dir):
        print("warning: backup was created for %s; restoring into %s" % (
            manifest.get("config_dir"), config_dir))
    for name in BACKUP_FILES:
        info = manifest["files"].get(name, {"exists": False})
        target = config_dir / name
        if info.get("exists"):
            source = backup_dir / name
            if not source.exists():
                raise SystemExit("backup file missing: %s" % source)
            shutil.copyfile(source, target)
            os.chown(target, info["uid"], info["gid"])
            os.chmod(target, info["mode"])
            current = sha256(target)
            if current != info["sha256"]:
                raise SystemExit("restored hash mismatch for %s: %s != %s" % (
                    name, current, info["sha256"]))
            print("restored %s sha256=%s" % (name, current))
        else:
            if target.exists():
                target.unlink()
                print("removed originally-absent %s" % name)
            else:
                print("already absent %s" % name)
    print("raster config restore complete")


def inspect(config_dir):
    config_dir = Path(config_dir)
    if not config_dir.is_dir():
        raise SystemExit("config directory not found: %s" % config_dir)
    print("config dir: %s" % config_dir)
    for name in BACKUP_FILES:
        path = config_dir / name
        info = file_info(path)
        print("-%s- exists=%s" % (name, info.get("exists")))
        if info.get("exists"):
            print("  sha256=%s mode=%o uid=%d gid=%d" % (
                info["sha256"], info["mode"], info["uid"], info["gid"]))
            for line in relevant_lines(read_text(path)):
                print("  " + line)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("mode", choices=("stage", "apply", "restore", "inspect"))
    parser.add_argument("config_dir")
    parser.add_argument("backup_dir", nargs="?")
    args = parser.parse_args()
    if args.mode in ("stage", "apply"):
        if not args.backup_dir:
            parser.error("stage requires a backup directory")
        stage(args.config_dir, args.backup_dir)
    elif args.mode == "restore":
        if not args.backup_dir:
            parser.error("restore requires a backup directory")
        restore(args.config_dir, args.backup_dir)
    else:
        inspect(args.config_dir)


if __name__ == "__main__":
    main()
