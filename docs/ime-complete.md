# Complete open-data input methods

This document records the upgrade of the five built-in IMEs from small inline
tables to a dictionary-backed input system. It is a local, offline
implementation. It does not include Microsoft's proprietary IMEs, dictionaries,
cloud candidates or UI.

## Data and runtime format

`scripts/build-ime-dictionaries.py` builds compact binary dictionaries from
the open sources listed in [ime-data-licenses.md](ime-data-licenses.md).
`scripts/build-ime-dictionaries.ps1` downloads the sources when absent and
runs the builder. The resulting files are staged into `/data/system/ime` by
the QMP wrappers.

| Runtime file | Entries | Size | Notes |
| --- | ---: | ---: | --- |
| `pinyin.dict` | 232,631 | 7,327,387 B | CC-CEDICT words/syllables plus apostrophe-separated syllable keys, ranked by jieba frequencies |
| `zhuyin.dict` | 123,359 | 5,736,924 B | Traditional headwords keyed by Bopomofo readings with tone marks |
| `japanese.dict` | 368,402 | 14,875,513 B | EDICT2 kana readings to kanji/kana forms |
| `korean.dict` | 49,313 | 1,469,946 B | FrequencyWords Hangul words used for prefix completion |
| `vietnamese.dict` | 45,567 | 1,189,062 B | FrequencyWords Vietnamese words used for prefix completion |
| `font.bin` | 16,428 glyphs | 657,152 B | GNU Unifont subset for the popup (CJK, kana, Hangul, Bopomofo, Vietnamese) |

The dictionary file format is `OSIMD1`: a 32-byte header, 20-byte fixed
entries (key/text offsets, frequency, lengths, flags), a pooled UTF-8 string
area, and an FNV-1a checksum over entries and pool. Entries are sorted by
UTF-8 key, then descending frequency, so exact lookup is a binary search and a
prefix lower bound is available. The font format is `OSFNT1` with fixed
40-byte glyph records. `summary.json` is staged beside the runtime files.
The stage disk is 64 MiB because the dictionaries total about 30 MiB.

The input-method service previously could read only `/lib` because of the
App Manager's immutable Linux VFS policy. `kernel/include/abi/os_app_catalog.h`
now grants the service read access to `/lib`, `/data/system` and `/ext/system`
and write access to `/data/system/ime` and `/ext/system/ime`. No other
application receives those roots. The compositor creates
`/data/system/ime` at startup, and the service loads the dictionaries, the
user dictionary and the popup font from that directory.

## Engines

### Pinyin

* Uses CC-CEDICT for Chinese text and jieba frequencies for ranking.
* Exact full-buffer matches are ranked first. A beam DP then produces
  multi-word sentence candidates; each word costs a fixed penalty, so common
  multi-character words beat single characters when they are frequent enough.
* `xi'an` is a real forced segmentation: the raw body, including the
  apostrophe, is matched against apostrophe-separated CEDICT keys. `xi'an`
  therefore yields `西安` instead of the one-syllable `xian` readings.
* Candidates are paged and each carries a consumed-byte count. Selecting a
  prefix candidate commits that word and leaves the remaining Pinyin in the
  preedit, so the next word can be composed immediately (for example
  `nihaoma` → `你好` then `吗`).
* Polyphonic characters/words are represented by separate readings in the
  dictionary. Current ranking is unigram/beam: a long sentence's top candidate
  can be less natural than a lower-ranked candidate (`woxiangyaochifan` offers
  `我想要吃饭` in the candidate list, not always first). This is a known limit
  versus a full statistical language model.

### Zhuyin

Bopomofo readings are generated from CC-CEDICT pinyin with the pypinyin
normalization rules, including tone marks. The dictionary supplies
single-syllable and multi-syllable candidates. Plain digit keys remain
Bopomofo (ㄅ/ㄉ/ˇ/ˋ/ㄓ/ˊ/˙/ㄚ/ㄞ/ㄢ); when the dictionary is active,
`Shift+1..9` selects the displayed candidate. The small inline fallback keeps
plain-digit selection for compatibility, but normal boot uses the dictionary.

### Japanese

EDICT2 is parsed into reading→kanji records. Common `(P)` entries outrank
ordinary entries; kana-only entries are included; the existing romaji table
produces hiragana, and the candidate list includes dictionary kanji followed by
hiragana and katakana. Common phrase spellings such as `konnichiwa` →
`こんにちは` are preserved. This is dictionary conversion of readings, not a
full Japanese morphological/grammar engine.

### Korean

The existing complete 2-beolsik composition (including compound finals) is
retained. The Hanja-free word list supplies prefix completion candidates; the
literal composed syllable text is always the first candidate. Space commits
the selected candidate with a trailing space; Enter commits without one.

### Vietnamese

Telex composition is retained; case, tone insertion/removal and common tone
moves are handled. Word-list prefix candidates are offered after the literal
composed text. Space commits with a trailing space. Multi-word input is
composed one space-separated word at a time.

## Interaction

The service consumes keys while the IME has a composition:

* `PageUp`/`PageDown` change the candidate page.
* Up/Down/Left/Right move the selected candidate and wrap.
* `1..9` select a candidate on the current page. In Zhuyin, plain digits are
  Bopomofo input and `Shift+1..9` selects candidates.
* Space commits the selected candidate (Hangul/Vietnamese append a space).
* Enter commits the selected candidate without a space.
* Escape cancels the composition.
* Backspace/Delete remove the last raw key; when the composition is empty they
  delete surrounding text as before.
* Tab commits the preedit plus a tab.
* When the popup is enabled, the popup shows `CAND n/m` with a page of numbered
  candidates and the current preedit. `C` in the first line is the same
  foreground pixel the existing popup probe checks.
* A prefix candidate leaves the remaining composition and popup active; the
  service sends `commit_string` and the remaining preedit in one commit.

The input body is 256 bytes. Pinyin/Zhuyin DP input is bounded to 192 bytes
per segment, and the candidate list is capped at 64 entries; long inputs beyond
the DP bound still have exact and prefix candidates.

## User dictionary and preferences

* A user word is learned when the user commits a non-first, full-buffer
  candidate (not a literal/prefix candidate). Existing user entries are boosted
  when selected again.
* The user dictionary is a checksummed binary file
  `/data/system/ime/user-dictionary-v1`, with at most 512 entries. It is loaded
  at service startup, saved after learning with `fsync`, and survives reboot.
* Settings provides a `Clear user dictionary` action; the compositor unlinks
  the file and increments a clear generation sent to the service. The service
  clears its in-memory copy and saves an empty file. Host API also supports
  per-entry removal.
* Persisted IME preferences live in `/data/system/.ime-preferences-v1`:
  page size (5/7/9), full-width punctuation, Chinese punctuation, show
  candidate window and user learning. The default is page size 7, show and
  user learning on. The compositor writes the record and sends a
  generation-tagged `OS_IME_PREFERENCES` comment in the input-method grab
  keymap; the service also reads the file at startup.
* Settings currently shows an equivalent record via the desktop-session
  contract. The record is 32 bytes with a checksum and a clear generation.

## Settings UI

The modern Settings `Input method` page (category index 26, page 18) now has
an `Input method options` section before the 43-language list:

* Candidates per page (stepper 5/7/9)
* Full-width punctuation
* Chinese punctuation
* Show candidate window
* Learn user words
* User dictionary count and `Clear user dictionary`

The page keeps the current language selection and all 43 language rows.
Settings shortcuts on that page are `Ctrl+1` full-width, `Ctrl+2` Chinese
punctuation, `Ctrl+3` candidate window, `Ctrl+4` user learning, `Ctrl+5` page
size, `Ctrl+6` clear user dictionary. The Start-menu footer remains
`INPUT <locale>`; the active language selection is unchanged.

## Direct layouts, dead keys and Compose

The 37 non-US/Dvorak catalog layouts continue to use full XKB keymaps generated
by `scripts/generate-desktop-keyboards.c`, plus the existing US and Dvorak
maps. The generated Unicode tables already handle Shift, AltGr and Caps Lock.

`scripts/generate-dead-key-tables.py` parses the generated XKB keymaps and
records dead-key levels. 29 layouts have 457 dead-key levels in total (the
table includes all 39 layouts; US/Dvorak are explicitly left without dead
levels). `desktop_dead_key_compositions.h` contains 592 single-mark
base+combining compositions generated from Unicode NFD data. The service:

* shows the dead accent as preedit and arms the dead state,
* composes a following base character when a Unicode composition exists,
* otherwise emits the standalone accent plus the base character,
* cancels on Escape/Backspace/Delete,
* emits the first standalone accent if two dead keys are pressed in a row.

The Compose key is the existing key 127 (evdev KEY_COMPOSE / Pause) and now
works for every direct layout, not only US/Dvorak. US/Dvorak retain their
layout-aware Compose sequences and behavior. For non-US layouts, the Compose
characters are mapped through the selected layout. Compose supports the
two-character sequences in `kernel/user/wayland_compose.h` (common accents and
symbols); it is not a full XCompose engine.

Dead-key composition is single-mark. Stacked marks (for example Vietnamese
double marks) are left to the Telex IME and are not produced by the direct
dead-key path. Some rare XKB dead keys have no Unicode precomposed form.

## Build and tests

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/build-ime-dictionaries.ps1
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/test-desktop-language-host.ps1
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/test-settings-modern-ui-host.ps1
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/test-desktop-shortcuts-host.ps1
```

Current host results (all passing):

```text
desktop language host tests PASS: 43 locales, 39 layouts, 5 open-data IME engines, config serialization
IME dictionary host tests PASS: dictionaries, paging, userdict, Pinyin/Zhuyin/Japanese/Korean/Vietnamese, preferences
Modern Settings host tests PASS
Desktop shortcut tests PASS
```

Build and QMP status:

* The final 43-language, complete and resume QMP runs used the x86-64 build
  from before the post-QMP Settings value-lifetime fix, with kernel
  `build/desktop-language-qemu/20261231-235454-544/kernel/kernel.elf`.
* The final complete/resume run staged a fresh 64 MiB `/data` image at
  `build/desktop-language-qemu/20270101-001333-759/data-gpt.img`, ESPs
  `build/wayland-file-manager-input-method-complete-20270101-001333-759-esp`
  and `build/wayland-file-manager-input-method-resume-20270101-001333-759-esp`.
  The final 43-language run used
  `build/wayland-file-manager-input-language-20261231-235912-964-esp`.
* After QMP, the Settings value-in-pool fix was applied and x86-64 and AArch64
  compositor/Welcome/input-method were rebuilt into `build/input-language-x86_64`
  and `build/input-language-aarch64`; all host suites still pass. The QMP and
  StageOnly images were not regenerated after that fix because QEMU was
  released to the desktop agent. The Settings visual value fix is therefore
  host-tested only.
* AArch64 runtime execution is not verified. The isolated AArch64 kernel
  helper failed to link on pre-existing missing `system_boot_*`,
  `user_account_*` and `arch_system_*` symbols because that helper's source
  list omits those unrelated files; the standard `scripts/build-aarch64.ps1`
  includes them. The full standard AArch64 build was not run while QEMU was
  reserved for other acceptance work.

The dictionary host test covers dictionary loading and sizes, font glyphs,
Pinyin multi-page candidates, long sentences, forced apostrophe segmentation,
prefix continuation, user dictionary learning/save/reload/remove/clear,
Zhuyin tones and multi-syllable candidates, Japanese kanji conversion, Korean
composition/word candidates, Vietnamese Telex and multi-syllable input,
punctuation/full-width mapping, and preference serialization. The language
host test now checks the dead-key table and Unicode compositions. The Settings
host test now asserts that the candidate page-size and user-dictionary values
are stored in the page string pool (not in short-lived stack buffers) and that
the rows point at the expected strings.

## QMP acceptance

### Final runs

All three acceptance phases passed on x86-64. The runs below used the final
x86-64 build from before the post-QMP Settings value-lifetime fix described at
the end of this section.

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/test-desktop-language-qemu.ps1 `
  -KernelImage build/desktop-language-qemu/20261231-235454-544/kernel/kernel.elf `
  -DesktopBuild build/input-language-x86_64
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/test-desktop-language-qemu.ps1 `
  -Complete `
  -KernelImage build/desktop-language-qemu/20261231-235454-544/kernel/kernel.elf `
  -DesktopBuild build/input-language-x86_64
```

- **43-language regression**: run `20261231-235912-964`; serial log
  `build/qemu-x86-wayland-file-manager-input-language-20261231-235912-964.log`.
  Markers: `Wayland Ctrl+Alt+Space input language switch`, en-GB `Shift+3`
  commit `c2a3`; `Settings category opened index=27 page=17`;
  `Settings language selected: zh-CN`; `Input method dictionary loaded:
  engine=1 entries=232631 bytes=7327387
  path=/data/system/ime/pinyin.dict`; `Input method popup cursor-anchored
  render PASS`; `Wayland input-method popup hide after commit PASS`;
  `Welcome text-input commit bytes=e4bda0e5a5bd`; Start-menu indicator.
- **Complete**: run `20270101-001333-759`; serial log
  `build/qemu-x86-wayland-file-manager-input-method-complete-20270101-001333-759.log`.
  Markers: `Settings category opened index=26 page=18`; Settings read
  `page=7 flags=12 userdict=0`; set `page=9 flags=15`; service
  `Input method preferences applied: generation=4 page=9 flags=15`;
  `Input method candidate page: selected=9 count=16` then
  `selected=0 count=16`; `Input method candidate move: selected=1` then
  `selected=0`; `Input method user dictionary saved: entries=1` then
  `entries=2`. Commits:
  - `你号` `e4bda0e58fb7` (Pinyin digit 2)
  - `我想要吃饭` `e68891e683b3e8a681e59083e9a5ad` (long Pinyin digit 3)
  - `西安` `e8a5bfe5ae89` (`xi'an`)
  - `你，` `e4bda0efbc8c` (punctuation)
  - `日本語` `e697a5e69cace8aa9e` (Japanese)
  - `한글 ` `ed959ceab88020` (Korean)
  - `tiếng ` `7469e1babf6e6720` (Vietnamese)
  - `你好` `e4bda0e5a5bd` (Zhuyin)
  - `ê` `c3aa` (`Dead key armed: CIRCUMFLEX`; French direct dead key + e)
  - English `a b c 1 2 3 ,`: commits `61 62 63 31 32 33 2c`; mode
    `English` then `Native`; width `half` then `full`.
  Final Settings read `page=9 flags=15 userdict=2`; Start-menu screenshot.
  Data disk:
  `build/desktop-language-qemu/20270101-001333-759/data-gpt.img`.
  Complete ESP:
  `build/wayland-file-manager-input-method-complete-20270101-001333-759-esp`.
- **Resume** (same data disk): run `20270101-001333-759`; serial log
  `build/qemu-x86-wayland-file-manager-input-method-resume-20270101-001333-759.log`.
  Markers: `Input language restored: zh-CN`; `IME preferences restored:
  page=9 flags=15`; `Input method user dictionary loaded: entries=2`;
  service `Input method preferences restored: generation=4 page=9 flags=15`;
  learned `你号` `e4bda0e58fb7`, `我想要吃饭`
  `e68891e683b3e8a681e59083e9a5ad`, `你，` `e4bda0efbc8c`; Settings read
  `page=9 flags=15 userdict=2`; `Settings IME user dictionary cleared:
  userdict=0`; `Input method user dictionary cleared: generation=1`;
  `Input method user dictionary saved: entries=0`. Resume ESP:
  `build/wayland-file-manager-input-method-resume-20270101-001333-759-esp`.

Screenshots (PPM; review PNG copies are under `build/ime-qmp-png/`):

* Complete log + `.input-method-settings-options.ppm`,
  `.input-method-candidates.ppm`, `.input-method-long-pinyin.ppm`,
  `.input-method-dead-key.ppm`, `.input-method-settings-final.ppm`,
  `.input-method-start-menu.ppm`.
* Resume log + `.input-method-resume-settings.ppm`.
* 43-language log + `.input-language-start-menu-launch.ppm`,
  `.input-language-desktop.ppm`, `.input-language-settings-launch.ppm`,
  `.input-language-settings-page.ppm`, `.input-language-settings-selected.ppm`,
  `.input-language-welcome-pinyin.ppm`, `.input-language-start-menu.ppm`.

### Harness failures fixed before the final pass

Two QMP harness failures were diagnosed and fixed; both were test-marker races,
not input-method service failures. The final complete/resume run passed.

- Run `20270101-000027-089` timed out at the initial
  `Welcome text-input v3 focus entered`. The Welcome client auto-focuses its
  text field on launch, so clicking the already-focused field does not emit a
  second focus event. `Focus-QmpWelcomeInput` now supports `-Initial` (wait for
  the cumulative marker) and post-Settings callers pass the pre-Settings focus
  count + 1 as `-MinimumCount`, covering focus that returns during
  `Close-QmpSettings`.
- Run `20270101-000500-990` timed out at English-mode
  `Welcome text-input commit bytes=2c`. The Welcome client logs only
  `pending_commit` once per frame; sending `abc123,` in one burst caused
  intermediate markers (`b`, `c`, `2`, comma) to be overwritten (only `61`,
  `31`, `33` were observed). The test now sends each character separately and
  waits for its own commit marker. The final run shows all seven.

### Post-QMP Settings display bug (fixed; visual QMP re-check pending)

The final complete screenshots exposed that the Settings `Candidates per page`
stepper rendered `?` instead of `9`. The page builder stored `page_value` and
`count_value` in stack buffers and the rows retained those pointers; by render
time the stack had been reused. This was a real Settings display defect not
covered by the marker assertions. `kernel/user/settings_modern_ui.h` now uses
`os_settings_pool_format(page, ...)` for both values, keeping them in the
page's string pool. `tests/settings_modern_ui_test.c` now asserts:

* the `Candidates per page` stepper value is `9` and the string pointer is
  inside `g_page.pool`;
* the `User dictionary` row reads `2 learned entries` and its string pointer
  is inside `g_page.pool`.

x86-64 and AArch64 userland were rebuilt after this fix and all host tests
pass. The complete/resume QMP evidence above was captured before this display
fix; a QMP visual re-check of the fixed Settings value was not run because
QEMU was released to the desktop agent after the PASS report. The functional
read/set/persistence markers, dead-key and English behavior are unaffected.

## Known limitations

* The five IMEs use open data, not Microsoft's proprietary models.
* Pinyin long-sentence ranking is unigram/beam, not a contextual language
  model; correct alternatives may appear after lower-ranked candidates.
* Japanese is reading-to-kanji dictionary conversion, not a morphological
  engine.
* Korean/Vietnamese candidates are word-list prefix completions; they do not
  implement full predictive language models.
* Zhuyin uses `Shift+1..9` for candidate selection because plain digits are
  Bopomofo input.
* The UI remains mostly English; full OS localization was a separate feature.
  The OS shell bitmap font still lacks CJK, so CLI/shell text surfaces may show
  `?`; the IME popup uses the embedded Unifont subset, and some legacy
  surfaces may not show all glyphs.
* Dead keys are single-mark and Compose is the existing two-character table;
  neither is a full XCompose implementation.
* User dictionary deletion is exposed as a Settings clear-all action plus a
  host per-entry API; there is no per-entry Settings list yet.
* The complete/resume functional QMP PASS predates the Settings
  value-in-pool fix; a QMP visual re-check of the fixed Settings page-size and
  user-dictionary values is pending. AArch64 runtime is not verified.
* The complete screenshots show only the top of the Settings options section;
  the toggles and user-dictionary count sit below the fold and are covered by
  the set/get markers and shortcuts rather than by a single full-page capture.
  The Settings window itself cascades partly off-screen at 1280x800 (existing
  Settings auto-placement), so the right edge of the page is cropped in the
  screenshots.
