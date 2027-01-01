# Desktop language, keyboard layout and input-method support

This document records the first complete pass for the 43 requested
language/keyboard/IME selections. It is a source, host-test, build, StageOnly
and QEMU/QMP acceptance record. The QMP acceptance was executed against a
fresh `/data` image and passed; see the acceptance section below.

**2026-12-31 upgrade:** the five IMEs now use real open-data dictionaries,
candidate paging, user learning, persisted IME preferences, a CJK popup font
and direct-layout dead keys/Compose. The old "(built-in basic)" catalog labels
were replaced by open-data labels. See
[ime-complete.md](ime-complete.md) and
[ime-data-licenses.md](ime-data-licenses.md) for the current implementation,
licenses, host tests and final QMP results. The final 43-language and
complete/resume QMP runs passed; their screenshots exposed a Settings option
value-lifetime bug that was fixed after the run and host-tested, with a visual
QMP re-check pending. The 43-language selection, layout, shortcut and
Start-menu indicator behavior documented here is retained.

## Audit findings

* `kernel/user/wayland_input_method.c` grabbed the compositor keyboard and
  committed `input_method_ascii_key()` output one ASCII byte at a time. The
  only layout-specific state was a Dvorak string search in the received XKB
  keymap. A Compose key path existed (key 127) and had to be retained.
* `kernel/include/abi/desktop_session.h` exposed only US and Dvorak
  (`OS_DESKTOP_KEYBOARD_LAYOUT_COUNT == 2`) and no input-language selection
  operation.
* `settings_ui_model.h` and `settings_modern_ui.h` marked both Input method
  and Language and region as `SETTINGS_PAGE_UNIMPLEMENTED`; no Settings
  command, view field, persistence or page builder existed.
* The compositor sent only the custom US/Dvorak XKB maps. Its modifier path
  did not report Mod5/AltGr for generated layouts, and no dock/Start-menu
  language indicator or language switch shortcut existed.
* The Settings keyboard page built a 2-option choice using the layout count
  as its option count. It was corrected while adding the 39-layout catalog.

## 43-entry catalog

`kernel/include/abi/desktop_language.h` is the single source of truth. It has
exactly 43 entries, in the requested order, with a unique BCP-47 locale, an
English name, a UTF-8 endonym, an ASCII keyboard/IME label, a script name,
input kind, physical layout ID and IME engine ID.

The 38 non-IME entries are direct keyboard layouts. The five IME entries are
zh-CN (Pinyin), zh-TW (Zhuyin), ja-JP (Japanese romaji), ko-KR (Korean
2-beolsik) and vi-VN (Vietnamese Telex). Their catalog IME labels explicitly
say "built-in basic"; they are not Microsoft's proprietary IMEs.

`OS_DESKTOP_KEYBOARD_LAYOUT_COUNT` is 39: the 38 non-IME locale layouts plus
the legacy Dvorak layout. Dvorak has no catalog locale and uses legacy locale
ID `UINT32_MAX` in the shared input-language record.

## Direct keyboard layouts

`scripts/generate-desktop-keyboards.c` runs on the host against libxkbcommon
and `/usr/share/X11/xkb`. For every layout it serializes four levels (base,
Shift, AltGr, Shift+AltGr) for evdev key codes 0..127 into
`kernel/user/desktop_keyboard_layouts.h`, and serializes complete XKB keymaps
for layout IDs 2..38 into `kernel/user/desktop_xkb_keymaps.h`. US and Dvorak
keep the existing Compose-aware hand-written maps; the generated table is used
for direct Unicode insertion, including US/Dvorak letter and punctuation
levels.

The XKB source variants are the closest available matches to the requested
Windows layouts:

| Locale | Layout ID | XKB layout/variant |
| --- | ---: | --- |
| en-US | 0 | `us` |
| Dvorak (legacy) | 1 | `us(dvorak)` |
| ar-SA | 2 | `ara` |
| eu-ES | 3 | `es` |
| bg-BG | 4 | `bg` |
| ca-ES | 5 | `es(cat)` |
| hr-HR | 6 | `hr` |
| cs-CZ | 7 | `cz(winkeys)` |
| da-DK | 8 | `dk` |
| nl-NL | 9 | `us(intl)` |
| en-GB | 10 | `gb` |
| et-EE | 11 | `ee` |
| fi-FI | 12 | `fi` |
| fr-CA | 13 | `ca(fr)` |
| fr-FR | 14 | `fr` |
| gl-ES | 15 | `es` |
| de-DE | 16 | `de` |
| el-GR | 17 | `gr` |
| he-IL | 18 | `il` |
| hu-HU | 19 | `hu` |
| id-ID | 20 | `us` |
| it-IT | 21 | `it` |
| lv-LV | 22 | `lv` |
| lt-LT | 23 | `lt` |
| nb-NO | 24 | `no` |
| pl-PL | 25 | `pl` |
| pt-BR | 26 | `br` |
| pt-PT | 27 | `pt` |
| ro-RO | 28 | `ro` |
| ru-RU | 29 | `ru` |
| sr-Latn-RS | 30 | `rs(latin)` |
| sk-SK | 31 | `sk` |
| sl-SI | 32 | `si` |
| es-MX | 33 | `latam` |
| es-ES | 34 | `es` |
| sv-SE | 35 | `se` |
| th-TH | 36 | `th` |
| tr-TR | 37 | `tr` |
| uk-UA | 38 | `ua` |

`kernel/user/desktop_keyboard_input.h` selects one of the four table levels
from Shift, Caps Lock and AltGr. Caps Lock only flips case pairs, so US Caps
Lock does not turn `2` into `@`. The generator also records whether RALT is
`ISO_Level3_Shift`/`Mode_switch`; the compositor reports Mod5 only for those
layouts and keeps Mod1 on layouts with an ordinary Alt key. This avoids
breaking Compose/Alt shortcuts in the legacy maps.

Dead keys are not composed by the direct table. The legacy US/Dvorak Compose
key remains available; dead-key plus vowel composition on other layouts is not
implemented in this first pass.

## Basic IME engines

All engines are in `kernel/user/desktop_input_engine.h` and are host-testable.
They return UTF-8 preedit/commit strings and an up-to-8 candidate list through
the existing input-method v2 preedit/commit and popup paths.

* **zh-CN Pinyin** - lowercase ASCII pinyin buffer, greedy syllable
  segmentation, a compact syllable table (about 380 common syllables, three
  common characters each), a small common-phrase table (`nihao`, `zhongguo`,
  `xiexie`, ...), digit selection 1..8, Space/Enter selection, Backspace and
  Escape cancellation.
* **zh-TW Zhuyin** - standard Zhuyin QWERTY key map (digits and letter rows),
  Bopomofo/tone buffer, compact Traditional Chinese candidate table, Space and
  digit selection, Backspace/Escape.
* **ja-JP** - greedy romaji-to-hiragana conversion with common digraphs,
  moraic n and small tsu, plus katakana conversion and a small phrase override
  table; Arabic-number candidate selection and Space/Enter commit.
* **ko-KR** - 2-beolsik QWERTY-to-jamo mapping and Hangul syllable composition
  including compound vowels, compound finals and the lexical moving of a final
  consonant to the next syllable. Space commits with a separating space.
* **vi-VN** - Telex letter combinations (`aa`, `aw`, `ee`, `oo`, `ow`, `uw`,
  `dd`, `w`), five tone keys (`s`, `f`, `r`, `x`, `j`), tone removal (`z`) and
  tone placement over the current word; Space commits with a separator.

## Settings UI and state transfer

* `SETTINGS_PAGE_LANGUAGE = 17` and `SETTINGS_PAGE_INPUT_METHOD = 18` replace
  the `SETTINGS_PAGE_UNIMPLEMENTED` status of their categories.
* Added `OS_SETTINGS_PANEL_LANGUAGE` and `OS_SETTINGS_PANEL_INPUT_METHOD` and
  kept the old category indices/navigation order intact.
* Both pages list all 43 catalog entries as selectable rows with the current
  selection, an explicit Apply action, scroll support, and a page search
  action. Search filters locale, English name, keyboard/IME label and script.
  `Ctrl+F` focuses the page search; `Ctrl+Up/Down` moves the pending selection
  through matching entries; `Ctrl+Enter` applies. Pointer selection and Apply
  are also supported. The native endonyms are in the catalog for data, but the
  UI uses the English name/label because the system bitmap font is Latin-only.
* New Settings commands are appended to the existing enum:
  `OS_SETTINGS_CMD_INPUT_LANGUAGE_SELECT`,
  `OS_SETTINGS_CMD_INPUT_LANGUAGE_APPLY`,
  `OS_SETTINGS_CMD_LANGUAGE_SEARCH_FOCUS`. Existing command values are
  unchanged.
* New desktop-session operations are appended:
  `OS_DESKTOP_OP_GET_INPUT_LANGUAGE = 70` and
  `OS_DESKTOP_OP_SET_INPUT_LANGUAGE = 71`. They are restricted to the trusted
  Settings identity, validate bounds/capabilities, and reply with the active
  catalog index and legacy keyboard layout.
* The compositor writes the selection to
  `/data/system/.input-language-v1` (fallback `/ext/system/.input-language-v1`)
  as a 32-byte checksummed `os_desktop_input_language_config_t` record
  (magic `ILG1`, version 1, monotonic generation, locale ID, layout ID, IME
  engine ID, FNV-1a checksum). The legacy desktop-settings record is also
  updated so keyboard-repeat and other consumers remain coherent.
* The live, immediate signal is a generation-tagged marker in the input-method
  grab keymap. The compositor prefixes that keymap with a valid XKB comment
  such as `// OS_INPUT_LANGUAGE generation=3 locale=4 layout=0 engine=1` and
  re-sends it after every language/layout change and whenever a retained grab
  is reactivated. The input-method service reads a bounded prefix, validates
  the marker, ignores stale generations, resets the old composition and swaps
  the engine without restarting either process. This channel also covers the
  case where the IME was deactivated while Settings had keyboard focus.
* The service also watches the checksummed record with a 100 ms `poll()` timeout
  as a fallback. In the QMP environment the compositor could always read and
  write the record, while the input-method process's record poll was not the
  channel that delivered the live switch; the keymap marker is therefore the
  authoritative live path. The record remains the cross-reboot persistence
  source and the compositor reads it at startup.
* `GET_INPUT_LANGUAGE` returns the current catalog index. The selected locale
  also updates `OS_DESKTOP_OP_GET_KEYBOARD_LAYOUT`; the legacy US/Dvorak
  Settings choice still works and rewrites the input-language record.
* A reserved `Ctrl+Alt+Space` fallback cycles all 43 catalog entries and
  applies the selection immediately. It is rejected from user-configured
  shortcut bindings, and does not collide with Meta+Space (launcher),
  Alt+Shift (window cycle) or Ctrl+Alt+Arrow (workspaces).
* The Windows Start-menu footer now renders `INPUT <locale>` (or
  `INPUT DVORAK` for the legacy layout). The Settings pages show the current
  selection as well.

## File list

New:

* `kernel/include/abi/desktop_keyboard_layouts.h`
* `kernel/include/abi/desktop_language.h`
* `kernel/include/abi/desktop_input_language_config.h`
* `kernel/user/desktop_input_engine.h`
* `kernel/user/desktop_keyboard_input.h`
* `kernel/user/desktop_keyboard_layouts.h` (generated Unicode table)
* `kernel/user/desktop_xkb_keymaps.h` (generated XKB maps and AltGr flags)
* `tests/desktop_language_host_test.c`
* `scripts/test-desktop-language-host.ps1`
* `scripts/generate-desktop-keyboards.c`
* `scripts/check-desktop-keymaps.c`
* `scripts/test-desktop-language-qemu.ps1`
* `docs/desktop-language-input.md`

Modified:

* `kernel/include/abi/desktop_session.h` (39 layouts, ops 70/71, docs)
* `kernel/include/abi/desktop_shortcut.h` (reserved language action and
  chord validation)
* `kernel/user/wayland_input_method.c` (config polling, direct table,
  IME engines, popup)
* `kernel/user/wayland_framebuffer_demo.c` (layout keymaps, Mod5, language
  persistence/session ops, Ctrl+Alt+Space, Start-menu indicator)
* `kernel/user/wayland_welcome.c` (language request, Settings pages, search,
  commit-byte marker, compact fallback)
* `kernel/user/settings_ui_model.h`
* `kernel/user/settings_modern_ui.h`
* `tests/settings_modern_ui_test.c`
* `scripts/run-wayland-qemu.ps1` (InputLanguageTest switch, QMP helpers and
  phase)

## Host tests and builds already run

Commands:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/test-desktop-language-host.ps1
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/test-settings-modern-ui-host.ps1
```

Results:

```text
desktop language host tests PASS: 43 locales, 39 layouts, 5 basic IME engines, config serialization
Modern Settings host tests PASS
```

The language host test verifies the exact 43-locale ordered list, uniqueness,
38 non-IME entries, five IME entries, all layout IDs covered (Dvorak excepted
from the catalog), layout examples for all 39 direct layouts, Pinyin, Zhuyin,
Japanese, Hangul (including compound finals), Telex, and config
build/validate/checksum failure cases.

Generated XKB verification on WSL (`os-w6-driver-stage`) with libxkbcommon:

```text
desktop keymap check PASS: 39 XKB maps compile; 37 generated key tables match their keymaps; AltGr flags match
```

Builds completed successfully for both architectures:

* `build/input-language-x86_64/` - x86-64 compositor, Welcome/Settings and
  input-method ELFs.
* `build/input-language-aarch64/` - AArch64 compositor, Welcome/Settings and
  input-method ELFs.

## StageOnly / QMP acceptance

Fresh `/data` wrapper:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/test-desktop-language-qemu.ps1 -StageOnly
```

The wrapper builds/stages the kernel, x86-64 userspace and a fresh 16 MiB data
GPT image with `/data/system` and `/data/home`, then invokes
`run-wayland-qemu.ps1 -InputLanguageTest -StageOnly`. It prints the exact QEMU
command, serial-log path and artifacts without starting QEMU. Supply
`-DesktopBuild build/input-language-x86_64` to skip a userspace rebuild and
`-KernelImage <path>` to skip the kernel rebuild.

The StageOnly path was executed with the final x86-64 build and an existing
x86-64 kernel image:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts/test-desktop-language-qemu.ps1 `
  -StageOnly -DesktopBuild build/input-language-x86_64 `
  -KernelImage build/wayland-file-manager-windows-start-menu-20261230-181702-904-esp/kernel.elf
```

Result (this early StageOnly run verified the staging path before the final
keymap-marker fix; the final executed QMP run below staged a newer ESP):

```text
Staged current x86-64 Wayland compositor and Welcome build outputs.
ESP staged: build/wayland-file-manager-input-language-20261230-185733-759-esp
Data disk:   build/desktop-language-qemu/20261230-185733-759/data-gpt.img
Input language ESP staged: build/wayland-file-manager-input-language-20261230-185733-759-esp
Fresh data disk: build/desktop-language-qemu/20261230-185733-759/data-gpt.img
Artifacts: build/desktop-language-qemu/20261230-185733-759
Compact Settings marker: absent
Legacy Start menu marker: absent
```

The intermediate `build/desktop-language-qemu/20261230-185733-759` data image
was removed during the 2026-12-30 disk cleanup; the final QMP data image and
evidence under `build/desktop-language-qemu/20261230-192655-550` are retained.
The real Welcome window is launched through the Windows Start menu
(Windows key, search `welcome`, Enter). The earlier isolated
`test:wayland-welcome-autostart` client has no Desktop Session/text-input
authority and is deliberately **not** used. QEMU was not started for the
StageOnly path above.

The QMP phase executes:

1. Launch the real Welcome window through the Windows Start menu; launch
   Settings with Meta+I and verify the modern UI.
2. Focus the real Welcome text-input line and wait for the input-method
   service to activate.
3. Send `Ctrl+Alt+Space`; expect the input-method service to apply en-GB, send
   Shift+3 and obtain `£` (commit bytes `c2a3`).
4. Open Settings, search the category list for `region`, open Language and
   region (`Settings category opened index=27 page=17`), use `Ctrl+F`, type
   `chinese`, `Ctrl+Down` to select zh-CN, and `Ctrl+Enter` to apply.
5. Clear the page filter, capture the Settings language page/list evidence,
   close Settings and refocus Welcome.
6. Type `nihao` and Space, expect a UTF-8 commit of `你好` (bytes
   `e4bda0e5a5bd`), and capture the Start-menu `INPUT zh-CN` indicator.

Expected runtime markers include:

* `Input language initialized:` / `Input language restored:`
* `Input method language applied: en-GB layout=10 engine=0`
* `Settings language selected: zh-CN`
* `Input method language applied: zh-CN layout=0 engine=1`
* `Welcome text-input commit bytes=c2a3`
* `Welcome text-input commit bytes=e4bda0e5a5bd`
* `Wayland Ctrl+Alt+Space input language switch`
* `Input language config saved: generation=...`
* `Input method language applied: zh-CN layout=0 engine=1`

### Executed QMP result

The x86-64 QMP run passed with the final userspace build, the Start-menu
kernel and a fresh `/data` image:

```text
Input language QMP acceptance PASS
log: build/qemu-x86-wayland-file-manager-input-language-20261230-192655-550.log
ESP: build/wayland-file-manager-input-language-20261230-192655-550-esp
data: build/desktop-language-qemu/20261230-192655-550/data-gpt.img
```

Observed log evidence in order:

```text
Input language config saved: generation=2 locale=11 layout=10 engine=0
Wayland input language switched to en-GB
Input method language applied: en-GB layout=10 engine=0
Welcome text-input commit bytes=c2a3
...
Settings category opened index=27 page=17
Input language config saved: generation=3 locale=4 layout=0 engine=1
Settings language selected: zh-CN
...
Welcome text-input v3 focus entered
Input method language applied: zh-CN layout=0 engine=1
Wayland input-method popup cursor-anchored render PASS ...
Wayland input-method popup hide after commit PASS
Welcome text-input commit bytes=e4bda0e5a5bd
```

The real Welcome window was launched through the Windows Start menu; no
isolated Welcome autostart client was present. The Settings page was opened
in QMP at `index=27 page=17`; the host test asserts that both language pages
build exactly 43 selectable rows and the screenshots show the page header
"Choose one of 43 languages", current selection `zh-CN | Pinyin (built-in
basic) | Chinese`, and the Start-menu `INPUT zh-CN` footer.

Runtime QMP captures (same run; PNG): [Settings selected](evidence/language/20261230-input-language-settings-selected.png),
[Pinyin Welcome](evidence/language/20261230-input-language-welcome-pinyin.png),
[Start menu indicator](evidence/language/20261230-input-language-start-menu.png).

![Language and region settings](evidence/language/20261230-input-language-settings-selected.png)
![Start menu shows INPUT zh-CN](evidence/language/20261230-input-language-start-menu.png)
![Welcome Pinyin commit](evidence/language/20261230-input-language-welcome-pinyin.png)

The original PPM screenshots remain under
`build/qemu-x86-wayland-file-manager-input-language-20261230-192655-550.log.input-language-*.ppm`.

## Limitations / not covered

* QMP acceptance was executed and passed on x86-64. AArch64 was rebuilt but
  not QEMU-verified; no cross-architecture runtime claim is made.
* Actual reboot persistence of the checksummed input-language file was not
  tested in QEMU; it is covered by the host serialization/validation test and
  by the boot-load code path.
* Microsoft's proprietary IMEs, dictionaries, cloud candidates and exact UI
  are not included. The five engines are basic, local, bounded tables.
* Full Settings/OS interface localization is not implemented. Interface text
  remains English; the locale choice controls input only.
* The system bitmap font covers ASCII and Latin-1 supplement. CJK/kana/Hangul
  text is committed as real UTF-8 to text-input clients, but OS shell surfaces
  may display it as `?`. The candidate popup therefore uses ASCII labels
  (`ni 2C`, `ZHUYIN 3C`, `KANA 2C`) rather than rendering CJK glyphs.
* Dead keys are not composed by direct layouts; only US/Dvorak Compose is
  retained.
* Pinyin segmentation is greedy (ambiguous spellings such as `xian`/`xi'an`
  may need a separator), Japanese conversion is not a dictionary conversion,
  and Vietnamese tone placement is simplified for uncommon vowel nuclei.
