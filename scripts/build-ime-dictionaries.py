#!/usr/bin/env python3
"""Build compact IME dictionaries from open lexical data.

Sources (all files are cached by scripts/build-ime-dictionaries.ps1):
  * CC-CEDICT (MDBG / CC-CEDICT community), CC BY-SA 4.0
  * jieba dict.txt (Sun Junyi), MIT
  * EDICT2 (EDRDG), CC BY-SA 4.0
  * FrequencyWords ko_50k.txt / vi_50k.txt (Hermit Dave), MIT
  * GNU Unifont .hex (Unifoundry), SIL OFL 1.1 (font), GPLv2+ with font
    embedding exception

The pinyin-to-Bopomofo normalization rules are derived from pypinyin's
bopomofo table (MIT).  They are embedded here so the data build has no
Python package dependency.

Output format (little-endian):
    "OSIMD1\\0\\0", version u32, entry_count u32, string_pool_size u32,
    checksum u32 (FNV-1a over entries + string pool),
    max_key_length u16, max_text_length u16, flags u32
    entry_count x { key_offset u32, text_offset u32, frequency u32,
                    key_length u16, text_length u16, flags u8, reserved[3] }
    string pool: keys and texts back to back.
Entries are sorted by (key, -frequency, text), so a binary search gives
an exact key range and a prefix lower bound.

The font output format is "OSFNT1\\0\\0" with fixed 40-byte glyph records
(codepoint, width, height, 16 rows of 16-bit big-endian bitmap).
"""

from __future__ import annotations

import argparse
import gzip
import json
import re
import struct
from collections import Counter, defaultdict
from pathlib import Path

DICT_MAGIC = b"OSIMD1\0\0"
FONT_MAGIC = b"OSFNT1\0\0"
DICT_VERSION = 1
FONT_VERSION = 1
MAX_KEY_BYTES = 64
MAX_TEXT_BYTES = 96
FONT_HEIGHT = 16
FONT_SLOT_BYTES = FONT_HEIGHT * 2

# ---------------------------------------------------------------------------
# pinyin -> Bopomofo
# ---------------------------------------------------------------------------
# The table and replacement order are the same normalization used by
# pypinyin.style.bopomofo (MIT, Copyright (c) 2014 mozillazg).
BOPOMOFO_TABLE = {
    "b": "ㄅ", "p": "ㄆ", "m": "ㄇ", "f": "ㄈ", "d": "ㄉ", "t": "ㄊ",
    "n": "ㄋ", "l": "ㄌ", "g": "ㄍ", "k": "ㄎ", "h": "ㄏ", "j": "ㄐ",
    "q": "ㄑ", "x": "ㄒ", "Z": "ㄓ", "C": "ㄔ", "S": "ㄕ", "r": "ㄖ",
    "z": "ㄗ", "c": "ㄘ", "s": "ㄙ", "i": "ㄧ", "u": "ㄨ", "v": "ㄩ",
    "a": "ㄚ", "o": "ㄛ", "e": "ㄜ", "E": "ㄝ", "A": "ㄞ", "I": "ㄟ",
    "O": "ㄠ", "U": "ㄡ", "M": "ㄢ", "N": "ㄣ", "K": "ㄤ", "G": "ㄥ",
    "R": "ㄦ", "2": "ˊ", "3": "ˇ", "4": "ˋ", "0": "˙", "ê": "ㄝ",
}
BOPOMOFO_REPLACE = [
    (re.compile(r"^m(\d)$"), r"mu\1"),
    (re.compile(r"^n(\d)$"), r"N\1"),
    (re.compile(r"^r5$"), r"er5"),
    (re.compile(r"iu"), r"iou"),
    (re.compile(r"ui"), r"uei"),
    (re.compile(r"ong"), r"ung"),
    (re.compile(r"^yi?"), r"i"),
    (re.compile(r"^wu?"), r"u"),
    (re.compile(r"iu"), r"v"),
    (re.compile(r"^([jqx])u"), r"\1v"),
    (re.compile(r"([iuv])n"), r"\1en"),
    (re.compile(r"^zhi?"), r"Z"),
    (re.compile(r"^chi?"), r"C"),
    (re.compile(r"^shi?"), r"S"),
    (re.compile(r"^([zcsr])i"), r"\1"),
    (re.compile(r"ai"), r"A"),
    (re.compile(r"ei"), r"I"),
    (re.compile(r"ao"), r"O"),
    (re.compile(r"ou"), r"U"),
    (re.compile(r"ang"), r"K"),
    (re.compile(r"eng"), r"G"),
    (re.compile(r"an"), r"M"),
    (re.compile(r"en"), r"N"),
    (re.compile(r"er"), r"R"),
    (re.compile(r"eh"), r"E"),
    (re.compile(r"([iv])e"), r"\1E"),
    (re.compile(r"([^0-4])$"), r"\g<1>0"),
    (re.compile(r"1$"), r""),
]
BOPOMOFO_ALLOWED = set("".join(BOPOMOFO_TABLE.values()))


def pinyin_syllable(token: str) -> tuple[str, str] | None:
    """Split a CEDICT syllable such as ni3/lu:4 into (toneless, bopomofo)."""
    match = re.fullmatch(r"([A-Za-züÜ:]+)([0-5])", token)
    if not match:
        return None
    base = match.group(1).lower().replace("u:", "v").replace("ü", "v")
    tone = match.group(2)
    if not re.fullmatch(r"[a-z]+", base):
        return None
    if base == "r" and tone in ("0", "5"):
        base, tone = "er", "0"
    if tone == "5":
        tone = "0"
    key = base
    text = base + tone
    for pattern, replacement in BOPOMOFO_REPLACE:
        text = pattern.sub(replacement, text)
    text = "".join(BOPOMOFO_TABLE.get(ch, ch) for ch in text)
    if not text or any(ch not in BOPOMOFO_ALLOWED for ch in text):
        return None
    return key, text


# ---------------------------------------------------------------------------
# dictionary file writer
# ---------------------------------------------------------------------------
def fnv1a(data: bytes) -> int:
    value = 0x811C9DC5
    for byte in data:
        value ^= byte
        value = (value * 0x01000193) & 0xFFFFFFFF
    return value


def write_dictionary(path: Path, raw_entries, label: str) -> dict:
    # Keep one record per (key, text), retaining the strongest frequency.
    best: dict[tuple[bytes, bytes], int] = {}
    for key, text, frequency in raw_entries:
        try:
            key_b = key.encode("utf-8")
            text_b = text.encode("utf-8")
        except UnicodeEncodeError:
            continue
        if not key_b or not text_b:
            continue
        if b"\x00" in key_b or b"\x00" in text_b:
            continue
        if len(key_b) > MAX_KEY_BYTES or len(text_b) > MAX_TEXT_BYTES:
            continue
        token = (key_b, text_b)
        if frequency > best.get(token, -1):
            best[token] = max(0, int(frequency))
    entries = sorted(
        ((k, t, f) for (k, t), f in best.items()),
        key=lambda item: (item[0], -item[2], item[1]),
    )
    if len(entries) > 0xFFFFFFFF:
        raise ValueError("dictionary too large")
    offsets: dict[bytes, int] = {}
    pool = bytearray()
    for key, text, _ in entries:
        for value in (key, text):
            if value not in offsets:
                offsets[value] = len(pool)
                pool.extend(value)
    blob = bytearray()
    max_key = 0
    max_text = 0
    for key, text, frequency in entries:
        blob.extend(struct.pack(
            "<IIIHHBBBB",
            offsets[key], offsets[text], frequency,
            len(key), len(text), 0, 0, 0, 0,
        ))
        max_key = max(max_key, len(key))
        max_text = max(max_text, len(text))
    payload = bytes(blob) + bytes(pool)
    header = struct.pack(
        "<8sIIIIHHI",
        DICT_MAGIC, DICT_VERSION, len(entries), len(pool),
        fnv1a(payload), max_key, max_text, 0,
    )
    path.write_bytes(header + payload)
    return {
        "label": label, "entries": len(entries),
        "file_bytes": len(header) + len(payload),
        "max_key_bytes": max_key, "max_text_bytes": max_text,
        "string_pool_bytes": len(pool),
    }


# ---------------------------------------------------------------------------
# Chinese
# ---------------------------------------------------------------------------
CEDICT_RE = re.compile(r"^(\S+)\s+(\S+)\s+\[(.*?)\]\s+/(.*)/\s*$")


def build_chinese(sources: Path, jieba: dict[str, int]) -> tuple[list, list]:
    pinyin_entries = []
    zhuyin_entries = []
    for line in gzip.open(sources / "cedict.gz", "rt", encoding="utf-8"):
        if line.startswith("#"):
            continue
        match = CEDICT_RE.match(line)
        if not match:
            continue
        traditional, simplified, pinyin, _definition = match.groups()
        keys = []
        bopomofo = []
        valid = True
        for token in pinyin.split():
            converted = pinyin_syllable(token)
            if converted is None:
                valid = False
                break
            keys.append(converted[0])
            bopomofo.append(converted[1])
        if not valid or not keys:
            continue
        pinyin_key = "".join(keys)
        zhuyin_key = "".join(bopomofo)
        pinyin_text = simplified or traditional
        zhuyin_text = traditional or simplified
        frequency = jieba.get(pinyin_text, 0)
        # The plain key supports normal continuous input. Multi-syllable
        # entries also get an apostrophe-separated key so that an explicit
        # forced segmentation (xi'an) can still find the phrase (西安)
        # without ranking a one-syllable reading (见/现) ahead of it.
        pinyin_keys = [pinyin_key]
        if len(keys) > 1:
            pinyin_keys.append("'".join(keys))
        for key in list(pinyin_keys):
            # Common southern/northern input accepts lue/nue for lüe/nüe.
            if "lve" in key or "nve" in key:
                pinyin_keys.append(
                    key.replace("lve", "lue").replace("nve", "nue"))
        for key in pinyin_keys:
            pinyin_entries.append((key, pinyin_text, frequency))
        zhuyin_entries.append((zhuyin_key, zhuyin_text, frequency))
    return pinyin_entries, zhuyin_entries


# ---------------------------------------------------------------------------
# Japanese
# ---------------------------------------------------------------------------
KATAKANA_TO_HIRAGANA = str.maketrans({
    **{chr(0x30A1 + i): chr(0x3041 + i) for i in range(0x56)},
    "ヴ": "ゔ", "ヵ": "ゕ", "ヶ": "ゖ",
})
EDICT_RE = re.compile(r"^(.*?)\s*\[(.*?)\]\s*/(.*)/\s*$")
EDICT_NO_READING_RE = re.compile(r"^(.*?)\s*/(.*)/\s*$")
MARKER_RE = re.compile(r"\([^)]*\)")


def strip_markers(value: str) -> str:
    return MARKER_RE.sub("", value).strip()


def is_kana(text: str) -> bool:
    if not text:
        return False
    for ch in text:
        cp = ord(ch)
        if not (
            0x3041 <= cp <= 0x3096 or 0x30A1 <= cp <= 0x30F6 or
            ch == "ー"
        ):
            return False
    return True


def build_japanese(sources: Path) -> list:
    entries = []
    priority_counter: Counter = Counter()
    line_count = 0
    for line in gzip.open(sources / "edict2.gz", "rt", encoding="euc_jp",
                          errors="replace"):
        line = line.rstrip("\r\n")
        if not line or " /" not in line:
            continue
        match = EDICT_RE.match(line)
        has_reading = True
        if match:
            head, reading_text, definition = match.groups()
        else:
            match = EDICT_NO_READING_RE.match(line)
            if not match:
                continue
            head, definition = match.groups()
            reading_text = ""
            has_reading = False
        line_count += 1
        common = "(P)" in definition
        # Headword variants. Marked search-only/rare variants are not
        # displayed as primary candidates.
        forms = []
        for part in head.split(";"):
            if not part:
                continue
            # A marker can occur in the middle/end of a headword.
            markers = re.findall(r"\([^)]*\)", part)
            form = strip_markers(part)
            if not form:
                continue
            if any(marker in markers for marker in ("(sK)", "(rK)", "(iK)", "(oK)")):
                continue
            if form not in forms:
                forms.append(form)
        if not forms:
            continue
        readings = []
        if has_reading:
            for part in reading_text.split(";"):
                if not part:
                    continue
                markers = re.findall(r"\([^)]*\)", part)
                reading = strip_markers(part)
                if not reading:
                    continue
                if any(marker in markers for marker in ("(sk)", "(ok)")):
                    continue
                reading = reading.translate(KATAKANA_TO_HIRAGANA)
                if not is_kana(reading):
                    continue
                if reading not in readings:
                    readings.append(reading)
        else:
            # Kana-only headword: the headword itself is the reading.
            kana_forms = [form for form in forms if is_kana(form)]
            if not kana_forms:
                continue
            for form in kana_forms:
                reading = form.translate(KATAKANA_TO_HIRAGANA)
                if reading and reading not in readings:
                    readings.append(reading)
        if not readings:
            continue
        # Priority: (P) entries outrank ordinary entries. The first form is
        # preferred; later forms are real variants but rank lower. Entries
        # without a priority marker still exist at a low weight.
        base_priority = 4000000 if common else 1
        for form_index, form in enumerate(forms):
            if is_kana(form):
                text = form
            else:
                text = form
            for reading in readings:
                # Katakana headwords are shown with their original kana;
                # the hiragana reading is already separately generated by
                # the engine. Add the reading as a fallback for kana-only
                # entries so conversion always has a candidate.
                entries.append((reading, text,
                                max(1, base_priority - form_index * 1000)))
                if is_kana(form):
                    entries.append((reading, reading, max(1, base_priority - 2000)))
        priority_counter[common] += 1
    return entries, {
        "edict_lines": line_count,
        "priority_entries": priority_counter[True],
        "ordinary_entries": priority_counter[False],
    }


# ---------------------------------------------------------------------------
# Korean / Vietnamese frequency lists
# ---------------------------------------------------------------------------
WORD_RE = re.compile(r"^(.*)\s+(\d+)\s*$")


def read_frequency_words(path: Path, allowed_re: re.Pattern) -> list:
    entries = []
    for line in path.open("r", encoding="utf-8", errors="replace"):
        match = WORD_RE.match(line.rstrip("\r\n"))
        if not match:
            continue
        word, count = match.groups()
        if not word or not allowed_re.fullmatch(word):
            continue
        entries.append((word, word, int(count)))
    return entries


# ---------------------------------------------------------------------------
# font
# ---------------------------------------------------------------------------
def collect_codepoints(dictionaries: dict[str, list]) -> set[int]:
    points = {
        ord(ch) for ch in
        "，。！？：；、（）【】《》“”‘’…—·「」『』‥・ー"
    }
    for entries in dictionaries.values():
        for key, text, _ in entries:
            points.update(ord(ch) for ch in key)
            points.update(ord(ch) for ch in text)
    # The service renders ASCII with its compact 5x7 font; only non-ASCII
    # points need the 16-pixel fallback font.
    return {point for point in points if point >= 0x80 and point <= 0xFFFF}


def build_font(sources: Path, output: Path, needed: set[int]) -> dict:
    glyphs: dict[int, tuple[int, bytes]] = {}
    with gzip.open(sources / "unifont.hex.gz", "rt", encoding="ascii") as file:
        for line in file:
            line = line.strip()
            if ":" not in line:
                continue
            codepoint_text, hex_data = line.split(":", 1)
            try:
                codepoint = int(codepoint_text, 16)
            except ValueError:
                continue
            if codepoint not in needed:
                continue
            try:
                data = bytes.fromhex(hex_data)
            except ValueError:
                continue
            if len(data) == 32:
                width = 16
            elif len(data) == 16:
                width = 8
            else:
                # Unifont also contains wider bitmap glyphs; the popup is
                # deliberately a 16-pixel cell, so skip them.
                continue
            slot = bytearray(32)
            if width == 16:
                slot[:] = data
            else:
                for row in range(FONT_HEIGHT):
                    slot[row * 2] = 0
                    slot[row * 2 + 1] = data[row]
            glyphs[codepoint] = (width, bytes(slot))
    if not glyphs:
        raise SystemExit("no font glyphs selected")
    header = struct.pack(
        "<8sIIIIII", FONT_MAGIC, FONT_VERSION, len(glyphs), 40, 0, 0, 0)
    blob = bytearray(header)
    for codepoint in sorted(glyphs):
        width, bitmap = glyphs[codepoint]
        blob.extend(struct.pack("<IHH", codepoint, width, FONT_HEIGHT))
        blob.extend(bitmap)
    output.write_bytes(blob)
    return {"glyphs": len(glyphs), "file_bytes": len(blob),
            "needed": len(needed), "missing": sorted(needed - set(glyphs))}


# ---------------------------------------------------------------------------
# entry point
# ---------------------------------------------------------------------------
def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sources", default="build/ime-sources")
    parser.add_argument("--output", default="build/ime-dicts")
    args = parser.parse_args()
    sources = Path(args.sources)
    output = Path(args.output)
    output.mkdir(parents=True, exist_ok=True)

    jieba: dict[str, int] = {}
    for line in (sources / "jieba-dict.txt").open("r", encoding="utf-8",
                                                  errors="replace"):
        parts = line.rstrip("\n").split(" ")
        if len(parts) < 2:
            continue
        try:
            jieba[parts[0]] = int(parts[1])
        except ValueError:
            pass
    print(f"jieba entries: {len(jieba)}")

    pinyin_entries, zhuyin_entries = build_chinese(sources, jieba)
    print(f"chinese candidates: pinyin={len(pinyin_entries)} "
          f"zhuyin={len(zhuyin_entries)}")
    japanese_entries, japanese_stats = build_japanese(sources)
    print(f"japanese candidates: {len(japanese_entries)} "
          f"lines={japanese_stats['edict_lines']} "
          f"priority={japanese_stats['priority_entries']} "
          f"ordinary={japanese_stats['ordinary_entries']}")
    korean_entries = read_frequency_words(
        sources / "ko_50k.txt", re.compile(r"[가-힣]+"))
    vietnamese_entries = read_frequency_words(
        sources / "vi_50k.txt", re.compile(r"[A-Za-zÀ-ỹĐđ]+"))
    print(f"korean words: {len(korean_entries)}; "
          f"vietnamese words: {len(vietnamese_entries)}")

    dictionaries = {
        "pinyin": pinyin_entries,
        "zhuyin": zhuyin_entries,
        "japanese": japanese_entries,
        "korean": korean_entries,
        "vietnamese": vietnamese_entries,
    }
    summary = {}
    for name, entries in dictionaries.items():
        summary[name] = write_dictionary(output / f"{name}.dict", entries, name)
        print(f"{name}: {summary[name]}")

    needed = collect_codepoints(dictionaries)
    font_summary = build_font(sources, output / "font.bin", needed)
    print(f"font: {font_summary}")
    summary["font"] = font_summary
    summary["sources"] = {
        "cc-cedict": "https://www.mdbg.net/chinese/export/cedict/cedict_1_0_ts_utf-8_mdbg.txt.gz (CC BY-SA 4.0)",
        "jieba": "https://github.com/fxsjy/jieba (MIT)",
        "edict2": "https://www.edrdg.org/pub/Nihongo/edict2.gz (CC BY-SA 4.0)",
        "frequencywords-ko": "https://github.com/hermitdave/FrequencyWords (MIT)",
        "frequencywords-vi": "https://github.com/hermitdave/FrequencyWords (MIT)",
        "unifont": "https://unifoundry.com/pub/unifont/ (SIL OFL 1.1 / GPLv2+ font exception)",
        "zhuyin-rules": "pypinyin bopomofo table (MIT, Copyright (c) 2014 mozillazg)",
        "unicode-data": "Unicode Character Database (Unicode License v3) for dead-key compositions",
        "xkb-data": "libxkbcommon/xkeyboard-config keymaps (MIT/X11); dead-key levels parsed from generated keymaps",
    }
    (output / "summary.json").write_text(
        json.dumps(summary, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
