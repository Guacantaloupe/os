# Fluent 2 app theme propagation: audit and staged plan

Audit date: 2026-12-27. Baseline: `main` at `fdff91c7` plus the uncommitted
Fluent 2 materials/controls work in the working tree.

> Follow-up: the token palette now includes selected/disabled/danger_surface/
> warning/success surfaces and matching `on_*` roles. Apps with a Desktop
> Session endpoint can read `GET_DWM_DARK`; Settings, File Manager, Task
> Manager, Terminal, Notification Center, Clock, Text/Image Viewer and
> Clipboard Example use a runtime Light mode (background remapping plus
> per-label contrast sampling). Clock reaches the same endpoint through its
> time-format handle; the other three use the new
> `OS_APP_CAPABILITY_APPEARANCE_READ` handle and catalog generation 15.
> Text/Image Viewer keep the data capability at handle 0 and install the
> appearance endpoint at handle 1. SET remains Settings-only.
>
> Accent follow-up: `os_fluent2_accent_ramp()` and
> `os_fluent2_palette_accent()` now live in `desktop_accent.h` (the compositor
> chrome table is unchanged).  The shared app palette derives brand/selected
> roles from the desktop accent, the central background remap maps hardcoded
> brand/selected tokens to the same ramp, and the Settings colour swatches use
> the ramp.  Host tests check all four accents in both light and dark modes
> against WCAG contrast thresholds; the x86-64 compositor/app build passes.
> The original Slice 1 remains incomplete for non-brand roles and not every
> hard-coded paint colour has moved to a semantic role yet.

This is a read-only
audit; it proposes changes rather than implementing them. No QEMU or host
test was run for this audit.

`kernel/user/wayland_welcome.c`, `kernel/user/fluent2_tokens.h`,
`kernel/include/abi/desktop_session.h`, `kernel/include/abi/os_app_catalog.h`
and `kernel/src/app_manager.c` were stable while this was written.
`kernel/user/wayland_framebuffer_demo.c` and `kernel/user/desktop_dwm.h`
were being edited by the concurrent Fluent 2 work. Line numbers for those
two files are therefore approximate; function names and operation IDs are
the authoritative references.

## Summary

The built-in app image is one executable, `os-wayland-welcome`, with ten
modes selected by `argv[0]`: Welcome, Settings, Clock, Clipboard Example,
Text Viewer, Image Viewer, File Manager, Task Manager, Terminal and
Notification Center. `welcome_paint()` is shared by every mode and currently
uses the Fluent 2 **dark** token macros unconditionally.

The compositor already owns the runtime appearance state:

- `desktop_accent` (`OS_DESKTOP_ACCENT_BLUE`..`OS_DESKTOP_ACCENT_AMBER`),
- `dwm_dark` (0 light, 1 dark),

and already persists both. What is missing is a read path for non-Settings
apps and a palette in the app that is derived at runtime.

Recommended approach:

1. **Keep the compositor as the only source of truth.** Apps receive the raw
   `(dark, accent)` pair and derive an `os_fluent2_palette_t` locally. Never
   persist resolved colors.
2. **Relax only read authorization for the existing
   `GET_ACCENT`/`GET_DWM_DARK` operations.** The wire format does not need to
   change for the first working slice. `SET_*` remains Settings-only.
   Add a combined `GET_APPEARANCE` operation with a generation counter only
   when atomic reads and live refresh are implemented.
3. **Give the four built-ins that have no Desktop Session endpoint a narrow
   read-only `APPEARANCE_READ` capability.** Clock, Text Viewer, Image Viewer
   and Clipboard Example currently receive no Desktop Session handle. Do not
   give them full `DESKTOP_CONTROL`.
4. **Extend the palette model with the roles the app actually uses** and add
   an accent ramp that supplies brand, hover, pressed, selected and
   `on_brand`/`on_selected`. Replace macro uses by role, not by a blind name
   substitution: white-on-brand labels in dark mode would become dark text in
   light mode if they were changed to `text_primary`.
5. **Refresh on startup, on Settings changes and on focus first.** Add a
   low-frequency generation poll later for side-by-side live updates.

## Current state

### One binary, ten modes

`main()` at `kernel/user/wayland_welcome.c:11622` chooses the mode at lines
11634-11652 by comparing `argv[0]`. All modes share `welcome_app_t` and the
single `welcome_paint()` at line 7272. The app title and `app_id` are also
selected there (around lines 11504-11522).

Only these built-ins receive a Desktop Session endpoint today (they have
`OS_APP_CAPABILITY_DESKTOP_CONTROL` in the immutable catalog at
`kernel/include/abi/os_app_catalog.h:140-195`):

- Welcome, Settings, File Manager, Task Manager, Terminal, Notification
  Center.

Clock gets only a time-format handle; Text Viewer and Image Viewer get only
their data capability; Clipboard Example gets its notification endpoints only
when its notification permission is granted. See `app_manager_launch_entry()` in
`kernel/src/app_manager.c` and the capability handle numbering at lines
1699-1713 and 1923-1944. The initial kernel-launched Welcome is a special
case: it has the Desktop Session endpoint but no App Manager instance
identity (`desktop_requester_entry_id()` returns 0 for it).

### The app is hard-coded to the dark palette

`kernel/user/wayland_welcome.c` includes `desktop_accent.h` and
`desktop_dwm.h` (lines 30, 46-47); the latter includes
`fluent2_tokens.h`. It does not call `os_fluent2_palette()` anywhere.
Instead it uses the static `OS_FLUENT2_DARK_*` macros directly:

- 321 macro uses, almost all in the body of `welcome_paint()` beginning at
  line 7272;
- 150 of those are `OS_FLUENT2_DARK_TEXT`, 68 tertiary text, 32 control,
  23 secondary text, 22 brand, 7 selected, 7 danger-surface, 6 disabled,
  4 layer and 2 canvas;
- the app also contains 81 literal `0xAARRGGBB` occurrences. Some are not
  theme colors at all (two ZIP signatures, wallpaper-preview gradients at
  lines 6377-6398, image content, icon data). The remaining UI literals are
  repeated semantic colors such as `0xffffd28a` (warning, 30 uses),
  `0xffa9c5b0` (success, 10 uses) and `0xfff4e5e8` (light text on a danger
  surface, 5 uses).

`os_fluent2_palette_t` (`kernel/user/fluent2_tokens.h:80-99`) has 18 fields.
Three of the dark roles used by the app have no palette field at all:
`selected`, `danger_surface` and `disabled`. It also lacks semantic warning,
success, danger-text and on-fill roles needed to replace the literals.
`os_fluent2_palette()` at lines 101-143 returns only the blue brand family;
there is no desktop-accent variant.

The current renderer therefore has two independent problems:

1. it picks dark values at compile time; and
2. it encodes "white text on the brand fill" by using
   `OS_FLUENT2_DARK_TEXT` rather than an explicit on-brand role.

The second problem is why a mechanical macro replacement would produce
unreadable light-mode controls.

### Existing DWM dark/accent ABI and authorization

The ABI lives in `kernel/include/abi/desktop_session.h`:

- `OS_DESKTOP_OP_GET_ACCENT = 53`, `SET_ACCENT = 54` (lines 83-85);
- `OS_DESKTOP_OP_GET_DWM_THEME = 56`, `SET_DWM_THEME = 57` (lines 88-90);
- `OS_DESKTOP_OP_GET_DWM_DARK = 58`, `SET_DWM_DARK = 59` (lines 91-93);
- accent IDs at lines 105-111 (`BLUE=0`, `TEAL=1`, `VIOLET=2`, `AMBER=3`);
- the next unused operation number is 67 (`SET_POINTER_STYLE`), so the next
  additive operation would be 68.

The enum comments describe both the read and write operations as
"Settings-only". That is backed by the service code:
`desktop_session_poll()` in `kernel/user/wayland_framebuffer_demo.c` uses one
`desktop_requester_is_settings()` check for each GET/SET pair (GET_ACCENT
branch around lines 25544-25574, GET_DWM_DARK branch around 25607-25636).
`desktop_requester_is_settings()` is at lines 6278-6282.

There are additional gates in front of the operation dispatch
(`desktop_session_poll()`, around lines 24969-24978):

- a caller without an App Manager identity is allowed only through
  `desktop_bootstrap_operation()` (lines 6270-6276). The initial Welcome
  would fail here even after the GET branch itself is relaxed;
- notification-only callers are restricted to `POST_NOTIFICATION`;
- Clock is restricted to `GET_TIME_FORMAT`.

The time-format read is the useful precedent: it has its own read helper
(`desktop_requester_can_read_time_format()`, lines 6284-6291) separate from
the Settings-only `SET_TIME_FORMAT` branch around lines 25785-25804. Appearance
should follow the same split.

The compositor state fields `desktop_accent` and `dwm_dark` are at lines
964-967. Persistence is separate from the ABI:

- dark mode is stored as text in `.dwm-mode` by
  `desktop_dwm_mode_load()`/`desktop_dwm_mode_store()` around lines
  18118-18161;
- accent is packed into the versioned desktop settings record
  (`shell_preferences`, version 10+) and loaded in
  `desktop_settings_config_load()`; it is committed through
  `desktop_settings_store()`.

Both write branches already call `render_scene()` after a successful change.
There is no change generation and no event sent to client windows. The
compositor redraws its own decorations, Dock and materials; it cannot redraw
a client's content for it.

### Refresh and update paths today

- Settings reads accent only when the Color page is entered
  (`welcome_settings_page_refresh()` at
  `kernel/user/wayland_welcome.c:6735-6799`, specifically lines 6770-6771)
  and reads dark mode only on the Theme page (lines 6772-6774). The
  Settings-specific request helpers
  (`welcome_accent_request()` at lines 5902-5931,
  `welcome_dwm_dark_request()` at lines 5990-6024) are guarded by
  `app->settings_mode` and emit the log strings used by the existing QEMU
  tests.
- Settings writes go through those helpers from pointer clicks
  (lines 9877-9899) and keyboard actions (lines 10270-10276).
- Other apps never query appearance. `keyboard_enter()` at line 10061 is the
  existing focus notification hook that could trigger a refresh.
- After startup (`main()` lines 11820-11882) each mode does its initial
  queries and then calls `welcome_present()` at line 9142. The default event
  loop blocks in `wl_display_dispatch()` at line 11975; Clock and a few
  special paths use finite `poll()` timeouts. There is no periodic app tick.

## Design

### Source of truth and app-side palette storage

The canonical state remains `state->desktop_accent` and `state->dwm_dark`.
The service sends only those semantic inputs, not twenty resolved colors, so
the palette stays a single header-owned definition and future token changes
apply automatically.

Add to `welcome_app_t` (near the raw fields at lines 442-447 and endpoint
handles at lines 475-482):

```c
os_fluent2_palette_t palette;   /* derived, never persisted */
int palette_known;
int palette_dark;
uint32_t palette_accent;
uint64_t palette_generation;    /* valid only with GET_APPEARANCE */
int appearance_endpoint_handle; /* -1 when the app has no handle */
```

Keep the existing raw fields (`desktop_accent`, `desktop_accent_known`,
`dwm_dark`, `dwm_dark_known`) because Settings labels and current request
helpers use them. The palette is a fixed-size value in the app process; no
heap allocation, shared memory or lock is needed. Refresh runs on the
Wayland main thread only.

A single resolver is enough:

```c
static void welcome_theme_apply(welcome_app_t *app, int dark,
                                uint32_t accent)
{
    app->palette = os_fluent2_palette_accent(dark, accent);
    app->palette_dark = dark;
    app->palette_accent = accent;
    app->palette_known = 1;
}
```

Startup fallback is the old appearance: dark blue
(`os_fluent2_palette_accent(1, OS_DESKTOP_ACCENT_BLUE)`). An app without a
usable endpoint keeps that fallback rather than crashing or rendering an
all-zero palette. Once a complete `(dark, accent)` read succeeds, the next
`welcome_present()` uses the resolved palette.

### How apps learn appearance: ABI

#### First slice: relax reads of the existing operations

No new wire operation is required for basic propagation. Amend
`desktop_session.h` to say that `GET_ACCENT` and `GET_DWM_DARK` are read-only
operations available to an appearance reader, while `SET_ACCENT` and
`SET_DWM_DARK` remain Settings-only. Operation IDs, request/reply data
shapes and capability rules are unchanged. Update the request/reply
documentation block (lines 422-548) for these four operations.

In `wayland_framebuffer_demo.c`, split each combined branch:

- GET_ACCENT and GET_DWM_DARK: validate the zero arguments and absent
  capability exactly as now; authorize with a new
  `desktop_requester_can_read_appearance()`; return the current value;
- SET_ACCENT and SET_DWM_DARK: keep the existing
  `desktop_requester_is_settings()`, persistence and rollback logic exactly.

`desktop_requester_can_read_appearance()` should return true when:

- the caller has no App Manager identity (the kernel-launched Welcome
  bootstrap client holding the endpoint); or
- the caller's immutable catalog entry has `DESKTOP_CONTROL` or the new
  `APPEARANCE_READ` bit.

The no-identity case must be limited to appearance-read operations. Do not
add any write or unrelated operation to `desktop_bootstrap_operation()`.
After the branch split, the generic no-identity gate at lines 24969-24971
must permit these reads, for example by adding the read operations to
`desktop_bootstrap_operation()` or by bypassing that gate for the new
`desktop_appearance_read_operation()` predicate. The notification-only gate
and the Clock-only gate must also exempt appearance reads; otherwise the
newly capable Clock/Clipboard apps would still be rejected before reaching
the branch.

Only `GET_ACCENT` and `GET_DWM_DARK` are in scope. `GET_DWM_THEME` is the
window-chrome style, not the app light/dark setting, and stays unchanged.

This is a read-authorization relaxation of an existing ABI contract, not a
layout change. It is safe because appearance is public UI preference, the
caller already holds the Desktop Session endpoint, and writes remain
Settings-only. A notification-send app that already has the same endpoint
must be explicitly exempted from the notification gate only for the
appearance read operations, not for anything else.

#### Later optional slice: atomic snapshot and generation

Sequential GETs can tear if a write lands between them. Add an additive
operation:

```c
OS_DESKTOP_OP_GET_APPEARANCE = 68
#define OS_DESKTOP_APPEARANCE_PACK(accent, dark) \
    (((uint64_t)(uint32_t)(dark) << 32) | (uint32_t)(accent))
#define OS_DESKTOP_APPEARANCE_ACCENT(value) ((uint32_t)(value))
#define OS_DESKTOP_APPEARANCE_DARK(value) \
    ((uint32_t)((value) >> 32) & 1U)
```

Request: `data[1]=data[2]=0`, no capability payload, `reserved=0`.
Reply on success: `data[1]` is the packed pair, `data[2]` is a nonzero
monotonic 64-bit generation. It is authorized by the same appearance-read
helper as the two existing GETs. `desktop_session.h` gains the operation and
the helper macros; protocol version `OS_DESKTOP_SESSION_PROTOCOL_V2` stays 2.

Add `uint64_t appearance_generation` beside `desktop_accent`/`dwm_dark` at
lines 964-967. Initialize it to 1 at service startup. Increment it only after
a successful, persisted change of accent or DWM dark mode (not on GETs, not
on no-op SETs, not on `SET_DWM_THEME`). If persistence is unavailable the
existing code rolls the value back and the generation must not advance.

#### Delivering reads to the remaining built-ins

The four modes without `DESKTOP_CONTROL` need a handle. Add an immutable
capability `OS_APP_CAPABILITY_APPEARANCE_READ = 1U << 11` in
`os_app_catalog.h`; do not add it to `OS_APP_CAPABILITY_USER_MANAGED_MASK`.
Grant it only to Clock, Text Viewer, Image Viewer and Clipboard Example
(append to Clock's existing `TIME_FORMAT_READ`; add the bit to the other
three). Bump `OS_APP_CATALOG_GENERATION_V1` from 14 to 15 at line 107 because
the snapshot-visible flags change.

Update every place that enumerates catalog capabilities:

- `kernel/src/app_manager.c`: launch validation (lines 1605-1626), the
  condition requiring `desktop_session_endpoint` (lines 1640-1643), the
  `base_capability_count` calculation and argv construction (lines
  1699-1713), and the capability installation order (lines 1923-1944).
  Add one `--appearance-endpoint=N` argument and install the same
  `desktop_session_endpoint` object under that handle; keep argv order and
  `cap_install` order identical so later Settings/notification/data handles
  keep their indexes;
- `kernel/user/wayland_framebuffer_demo.c`: the capability allowlist used
  while building the app snapshot (currently around lines 24650-24660).
  Omitting this makes the whole snapshot fail for any entry carrying the new
  bit;
- `kernel/user/wayland_welcome.c`: initialize
  `appearance_endpoint_handle = -1` and parse `--appearance-endpoint=`
  alongside the existing named handles (lines 11659-11726). Use the
  appearance handle when present, otherwise the existing Desktop Session
  handle; a missing handle is a supported fallback, not a startup error.

This mirrors the existing separate time-format handle in
`app_manager_launch_entry()`. It gives Clock/Text Viewer/Image Viewer/
Clipboard only the read operations the dispatcher permits; it does not grant
Desktop Control.

### Palette model and accent ramp

Extend `os_fluent2_palette_t` in `kernel/user/fluent2_tokens.h` **at the end**
and populate both static palette tables. Preserve every existing field name
and value so concurrent Fluent 2 control/material code using
`os_fluent2_palette()` is unaffected. Existing light/dark `*_BRAND` values
stay as they are; the blue accent ramp below intentionally matches them.

Add the roles that the app audit requires:

| Role | Initial light value | Initial dark value | Used for |
| --- | --- | --- | --- |
| `selected`, `on_selected` | `#115ea3`, `#ffffff` | `#115ea3`, `#ffffff` | selected rows, selected primary controls |
| `disabled`, `text_disabled` | `#e0e0e0`, `#707070` | `#2b2b2b`, `#adadad` | disabled controls and labels |
| `danger_surface`, `danger_text`, `on_danger` | `#fde7e9`, `#c50f1f`, `#ffffff` | `#442726`, `#ff99a4`, `#ffffff` | soft danger regions, their text, solid danger fills |
| `warning`, `warning_surface` | `#9d5d00`, `#fff4ce` | `#ffd28a`, `#433519` | warning labels/status text, warning confirmation surfaces |
| `success`, `success_fill`, `on_success` | `#107c10`, `#107c10`, `#ffffff` | `#a9c5b0`, `#34a878`, `#000000` | success status text, green highlight fills and their label |

Use `text_primary` on `warning_surface`; its light and dark values both clear
WCAG AA. `on_success` is intentionally mode-dependent because the dark
success fill is lighter. `success_fill` is not used for status text, and
`success` is not used as a fill, which is why the palette needs both. The
selected background is overridden per accent below; the values in the table
describe the default blue palette. The exact light/dark values are a starting
point and must be locked by the contrast test, not by visual inspection.

Add the desktop-accent resolver to `kernel/user/desktop_accent.h`, which
already owns accent IDs and the `os_desktop_accent_colors()` chrome table:

```c
typedef struct {
    uint32_t brand, brand_hover, brand_pressed;
    uint32_t selected, on_brand, on_selected;
} os_fluent2_accent_ramp_t;

static inline os_fluent2_accent_ramp_t
os_fluent2_accent_ramp(uint32_t accent);
static inline os_fluent2_palette_t
os_fluent2_palette_accent(int dark, uint32_t accent);
```

The palette resolver starts from `os_fluent2_palette(dark)` and replaces only
the brand family and selected roles. The accent ramp is the same in light and
dark for now so that the blue row keeps the current `OS_FLUENT2_LIGHT_BRAND`/
`OS_FLUENT2_DARK_BRAND` values:

| Accent ID | brand | hover | pressed | selected | on_brand/on_selected |
| --- | --- | --- | --- | --- | --- |
| Blue | `#0f6cbd` | `#115ea3` | `#0f548c` | `#115ea3` | `#ffffff` |
| Teal | `#0e7c7b` | `#0b6867` | `#0a5857` | `#0b6867` | `#ffffff` |
| Violet | `#7a5cc4` | `#6b4fb3` | `#5c429e` | `#6b4fb3` | `#ffffff` |
| Amber | `#9a6700` | `#845800` | `#6e4900` | `#845800` | `#ffffff` |

Out-of-range IDs fall back to blue, matching
`os_desktop_accent_colors()`. These rows keep every on-brand contrast
above 4.5:1 and every brand fill at least 3:1 against both the light
`#f5f5f5` and dark `#1f1f1f` canvas. Amber deliberately uses a darker gold
with white text instead of a bright gold with dark text; a future visual
refinement may add mode-specific ramps, but it must recompute and retest
`on_brand`. Do not change the existing compositor chrome table
`os_desktop_accent_colors()` as part of this work.

### Text on brand and role mapping

Fluent 2 labels on brand, selected, solid danger and solid success fills need
the fill's paired text role:

- background `brand`/`brand_hover`/`brand_pressed` -> `on_brand`;
- background `selected` -> `on_selected`;
- background solid `danger`/`danger_hover` -> `on_danger`;
- background `danger_surface` -> `danger_text`;
- background `success_fill` -> `on_success`.

Only text on neutral surfaces uses `text_primary`/`text_secondary`/
`text_tertiary`. The current code paints most labels with the dark-mode white
`OS_FLUENT2_DARK_TEXT`, which hides the distinction. Replacing those with
`palette.text_primary` would make the label dark on the blue fill in light
mode. Concrete examples in `welcome_paint()`:

- Settings "OPEN AVAILABLE CONTROLS" is drawn at lines 7714-7716 over the
  brand region defined at lines 7330-7332; it must become `on_brand`.
- The color page labels at lines 8224-8226 sit over the swatches at
  lines 7469-7475. Each label must use that swatch's own `on_brand`, and the
  swatches should be drawn from the accent ramp (not the dark chrome table)
  so the preview matches app controls.
- The Light/Dark buttons at lines 7483-7488 have labels at lines 8242-8245.
  Selected labels use `on_brand`; unselected labels use `text_primary`.
- "CHANGE PASSWORD" at lines 8256-8257 sits on the brand region at lines
  7495-7501 and must become `on_brand`.
- Sideload/install action labels at lines 8362-8367 and 8384-8393 sit on
  brand, selected and danger surfaces and need per-state roles.
- Welcome's main controls at lines 7630-7644 are labelled at lines 8971-8978.
  LAUNCH/OPEN/FOCUS use selected/control fills; CLOSE uses a danger surface.
  The current `0xfff4e5e8` label would disappear on a light danger surface.

These are representative; all 321 macro uses and the UI literals need a
role decision. The full mapping can start as:

| Current token/literal | Palette role |
| --- | --- |
| `OS_FLUENT2_DARK_CANVAS`, `_LAYER`, `_CONTROL` | `canvas`, `layer`, `control` |
| `OS_FLUENT2_DARK_BRAND` | `brand` |
| `OS_FLUENT2_DARK_SELECTED` | `selected` |
| `OS_FLUENT2_DARK_DANGER_SURFACE` | `danger_surface` |
| `OS_FLUENT2_DARK_DISABLED` | `disabled` |
| `OS_FLUENT2_DARK_TEXT{,_SECONDARY,_TERTIARY}` | `text_primary`, `text_secondary`, `text_tertiary`, except on filled controls |
| `0xffffd28a`, `0xffffd166` warning text | `warning` |
| `0xffa9c5b0` success/status text | `success` |
| `0xff34a878` green highlight fill | `success_fill` + `on_success` |
| `0xfff4e5e8` danger-surface label | `danger_text` |
| `0xff805a22`, `0xff7b3038` warning/danger action fills | `warning_surface` / solid `danger` with appropriate label role |
| File Manager tints (`0xff202c39`, `0xff26313d`, `0xff304153`, `0xff30485f`, `0xff192b3d`, `0xff365b80`) | neutral `layer`/`control`/`control_hover`/`control_pressed`/`selected`, not new bespoke colors |

Leave non-theme literals alone: the wallpaper preview arrays at lines
6377-6398, ZIP signatures and image pixels. Do not delete the static
`OS_FLUENT2_*` macros from `fluent2_tokens.h`; shell materials, the DWM style
table and concurrent control work still use them. Only the app stops using
the dark macros.

The text edit caret and input text at lines 7062-7071 currently use
`0xfff1f6ff`/`OS_FLUENT2_DARK_TEXT`; use `text_primary` for both.

### Refresh and live update paths

**Startup (all modes).** After `welcome_initialize()` (line 11821) and before
the first `welcome_present()` (line 11882), call a silent generic
appearance refresh for every mode that has the Desktop Session or appearance
endpoint. Do not call the existing Settings-only request helpers here:
`welcome_accent_request()` and `welcome_dwm_dark_request()` print
`Settings desktop accent: loaded=...` and `Settings DWM mode: loaded=...`,
and the QEMU tests wait for those strings after opening the relevant page.
Printing them earlier from a background startup query would make those tests
match an old marker. The generic helper should update the raw fields and the
palette quietly; keep the page-specific log lines in the existing helpers.

**Settings changes (same app).** On a successful SET_ACCENT or SET_DWM_DARK
in the existing request helpers, call `welcome_theme_apply()` with the known
pair before returning. The current event handler already repaints afterward,
so this is the immediate Settings update path. If the other half of the pair
is not known yet, run the silent refresh instead of applying a partial
palette. Do not change the existing reply validation or log strings.

**Other apps (pull on focus).** In `keyboard_enter()` (line 10061), call the
silent refresh and, if the pair or generation changed, call
`welcome_present()`. This covers a user switching to an app after changing
Settings. It does not cover two visible apps side by side or an app that
receives no keyboard focus. Log a new, non-Settings marker only when the
pair actually changes (or once on initial load); do not log on every focus.

**Same-app refresh from a Settings page.** Keep the existing page-entry
queries. The existing helpers can continue to produce their current log
messages, which are test contracts. The new generic helper must not gate on
`settings_mode`.

**Side-by-side live update (later slice).** The default loop blocks at
`wl_display_dispatch()` (line 11975), so there is no way for an app to
notice a compositor state change while it is not receiving input. Once
`GET_APPEARANCE` exists, add a low-frequency (for example 1 Hz) refresh to
the event loops by polling the display fd with a timeout, using the
generation as the change detector. The Clock path already uses a finite poll
timeout (lines 11951-11973); factor the timeout logic rather than blocking
forever. Only poll when the app has an appearance-capable endpoint. If
`GET_APPEARANCE` is not available, either stay on focus-refresh (the first
stage) or fall back to the two legacy GETs at a lower rate. A compositor-push
Wayland protocol would be a larger change: no application appearance event
exists today, and it would help only clients that adopt it. Prefer polling
the existing Desktop Session ABI for the built-ins.

Do not attempt to solve delivery by having the compositor redraw client
windows. Client content is authored in `welcome_paint()`; the compositor only
controls its own decoration and shell pixels.

## Minimal slices

### Slice 0 - palette contract and contrast tests

Files: `kernel/user/fluent2_tokens.h` (palette struct/static tables),
`kernel/user/desktop_accent.h` (accent ramp/resolver), new host test and
runner.

- Append the roles in the table above to `os_fluent2_palette_t`; populate
  light/dark tables; keep existing fields and values.
- Add accent ramp/resolver; keep `os_desktop_accent_colors()` unchanged.
- Host-test all accent/mode combinations for on-brand contrast and missing
  role values. No app behavior changes.

### Slice 1 - move rendering to palette reads, still dark by default

Files: `kernel/user/wayland_welcome.c` (`welcome_app_t` fields near 442-447,
`welcome_paint()` from 7272, `welcome_file_manager_edit_draw()` at 7043,
Clock centering calls at 8934-8948, and main initialization at 11622-11633).

- Add the palette/raw-pair fields and initialize the dark-blue fallback.
- Replace the 321 dark macro uses and classify the UI color literals
  per the role map. Add the on-brand/on-danger/on-success assignments at the
  text call sites. Replace the Color/Theme swatch fills with the accent ramp
  for the preview.
- Do not query any new ABI yet. In dark mode the app must look unchanged; if
  a role value differs from the old dark literal, that is a deliberate
  semantic color, not a layout change. Geometry and hit boxes stay fixed.
- After this slice, `rg 'OS_FLUENT2_DARK_' kernel/user/wayland_welcome.c`
  should be empty and `welcome_paint()` should read only `app->palette`.

### Slice 2 - Settings follows runtime appearance

Files: `kernel/user/wayland_welcome.c` only (request helpers around
5902-6024, `welcome_settings_page_refresh()` 6735-6799, startup at
11821-11849).

- Add the silent generic refresh and `welcome_theme_apply()`.
- Query at Settings startup before the first present; apply successful
  SET_ACCENT/SET_DWM_DARK results. Keep the existing page-entry queries and
  log strings for Settings.
- At this point Settings gets the full light/dark and accent behavior with no
  server changes, because Settings already has read access.

### Slice 3 - relax read authorization and enable desktop-control apps

Files: `kernel/include/abi/desktop_session.h` (comments/docs),
`kernel/user/wayland_framebuffer_demo.c`
(`desktop_requester_can_read_appearance()` near 6284,
`desktop_bootstrap_operation()` near 6270, GET/SET branches around
25544-25636, and the dispatch gates around 24969-24978),
`kernel/user/wayland_welcome.c` (generic refresh, startup, `keyboard_enter()`).

- Split each GET from its SET; allow GETs for the new appearance readers and
  the bootstrap identity; leave SET gating and persistence untouched.
- Add the generic startup and focus refresh for Welcome, File Manager, Task
  Manager, Terminal and Notification Center. Initial Welcome must work
  without an App Manager identity.
- Keep the existing Settings logs and tests working. No new capability yet,
  no new operation yet.

### Slice 4 - appearance capability for the remaining four built-ins

Files: `kernel/include/abi/os_app_catalog.h` (bit, generation 15, catalog
entries), `kernel/src/app_manager.c` (validation, endpoint requirement, arg,
handle), `kernel/user/wayland_framebuffer_demo.c` (snapshot allowlist and
read-helper membership), `kernel/user/wayland_welcome.c` (parse
`--appearance-endpoint=`; use it or the Desktop Session handle).

- Add `APPEARANCE_READ` (bit 11) only to Clock, Text Viewer, Image Viewer and
  Clipboard Example.
- Exempt appearance reads from the Clock-only and notification-only gates.
- Verify handle index alignment in `app_manager_launch_entry()`, especially
  for Clipboard Example, which can have both notification and appearance
  handles. Apps without a handle retain the dark fallback.

### Slice 5 - atomic appearance snapshot and live polling

Files: `kernel/include/abi/desktop_session.h` (operation 68 and pack macros),
`kernel/user/wayland_framebuffer_demo.c` (state field, generation, branch),
`kernel/user/wayland_welcome.c` (refresh helper, generation comparison, main
loop poll).

- Add `GET_APPEARANCE`; use it in the generic refresh with fallback to the
  legacy GETs; store the generation.
- Add finite-timeout polling for non-Settings apps and repaint only when the
  generation changes. No focus requirement. Keep the first-stage focus path
  as a fallback.
- This slice is additive; the design still works without it for the
  Settings-driven, focus-switch use case.

## Tests and compatibility

### Host tests

Add `tests/fluent2_app_theme_test.c` with a PowerShell runner modeled on
`scripts/test-fluent2-theme-host.ps1` (include the same pure headers the app
uses; do not copy palette tables into the test). Cover:

- accent ramp lookup for all four IDs plus an out-of-range fallback;
- `on_brand`/`on_selected` vs brand, hover, pressed and selected for every
  accent in light and dark; minimum 4.5:1 using WCAG relative luminance;
- `danger_text` on `danger_surface`, `warning` on canvas/layer,
  `success` on canvas/layer, `text_primary` on `warning_surface`, and
  `on_success` on `success_fill`; minimum 4.5:1;
- existing palette fields unchanged and new roles present in both tables;
- if Slice 5 lands, `OS_DESKTOP_APPEARANCE_PACK`/unpack round trips and the
  generation is nonzero.

The existing `tests/fluent2_theme_test.c` must continue to pass. Its checks
compare `os_fluent2_palette()` brand/danger values with the light/dark token
macros; preserve those values.

### QEMU and visual acceptance

No test was run for this audit. When implemented, extend the existing
acceptance rather than adding a parallel harness:

- `scripts/test-desktop-accent-qemu.ps1` and the Settings accent flow
  (`Test-QmpDesktopAccent` in `scripts/run-wayland-qemu.ps1`, around line
  2247) already drive the Color page and check the Settings log strings.
  After those checks, launch/focus another built-in and require a new
  non-Settings appearance marker that reflects the selected accent and
  light/dark state. Keep the existing marker strings unchanged.
- Add a boot-time marker for the initial Welcome that proves the
  no-App-Manager bootstrap read works. The Settings markers alone do not
  exercise that path.
- Use the existing QMP screenshot path to sample known flat regions of a
  Settings window after switching appearance: light `#f5f5f5` vs dark
  `#1f1f1f`, and a brand-filled control matching the selected accent ramp.
  Log-only checks would pass even if the renderer still used dark macros.
- Exercise at least one of Clock/Text Viewer/Image Viewer/Clipboard Example
  after Slice 4 to prove the narrow capability handle reaches the app and
  the appearance read is not rejected by the Clock/notification gates.
- Negative authorization coverage is a gap today: no test checks that a
  non-Settings caller gets `NOT_AUTHORIZED` for `SET_ACCENT` or
  `SET_DWM_DARK`. Add this either as a host test of a factored
  read/write policy predicate or as a test-only built-in smoke request. Do
  not weaken the write guard to make the positive tests easier.

Because the default persisted `dwm_dark` is light, the finished feature
intentionally changes built-in app content from the old unconditional dark
look to light by default. Existing visual baselines or screenshots that
assume dark app content will need rebaselining; the existing Settings log
markers and two-boot persistence tests should continue to pass.

### Compatibility and security rules

- **No new stored format.** Dark mode and accent continue to come from
  `.dwm-mode` and the versioned desktop settings record. Only the runtime
  palette is new, and it is never written to disk. Older settings records
  keep their current defaults.
- **No operation renumbering.** Existing op IDs and wire shapes stay; new op
  68 is additive. Capability bit 11 is additive but bumps the immutable app
  catalog generation 14 -> 15. Update the compositor snapshot allowlist and
  app-manager validation in the same slice.
- **Read-only ABI relaxation is required.** A non-Settings app cannot read
  accent or dark mode until the GET branches and the bootstrap/clock/
  notification gates are relaxed as described. The relaxation is limited to
  reads of this public preference. All SETs remain Settings-only; a
  bootstrap caller must never be allowed to write.
- **Least privilege.** Use `APPEARANCE_READ` for mode apps without a Desktop
  Session handle rather than granting them full `DESKTOP_CONTROL`. Add the
  argument and handle but no capability-bearing payload; requests carry no
  caps.
- **App content choice.** The app remains Fluent 2 regardless of the DWM
  window treatment. `dwm_theme` selects the titlebar/chrome style only;
  `dwm_dark` and accent select app content appearance. Do not relax
  `GET_DWM_THEME` for this feature.
- **Concurrent Fluent 2 work.** Do not edit or revert the in-progress
  materials/controls changes. Keep palette changes additive at the end of
  `os_fluent2_palette_t` and preserve existing token values; concurrent
  control chrome already reads `palette->on_brand` and will pick up the
  accent ramp once the app supplies the resolved palette.
- **Unknown/failed state is safe.** A missing appearance endpoint, an
  unsupported operation reply, or an invalid accent leaves the old palette
  and the dark fallback. Unknown capability bits in app-record flags remain
  informational. Never fail app startup because appearance is unavailable.

## File and function touch map

| Area | Current location | Planned change |
| --- | --- | --- |
| App palette type | `kernel/user/fluent2_tokens.h:80-143` | Append roles and semantic values; keep macros and existing values |
| Accent ramp | `kernel/user/desktop_accent.h:14-22` | Add ramp table and palette resolver; keep DWM chrome colors |
| App state | `kernel/user/wayland_welcome.c:442-447, 475-482` | Store derived palette, dark/accent, generation and endpoint handle |
| App request helpers | `wayland_welcome.c:5902-6024` | Apply palette on successful Settings SETs; silent generic read for all modes |
| Settings refresh | `wayland_welcome.c:6735-6799` | Preserve page queries/logs; startup refresh before first frame |
| App painting | `wayland_welcome.c:7272` and all draw call sites | Replace dark macros/literals by role; on-brand labels |
| Focus hook | `wayland_welcome.c:10061-10097` | Silent refresh and repaint when appearance changed |
| Startup | `wayland_welcome.c:11820-11882` | Initial appearance query before first `welcome_present()` |
| CLI handles | `wayland_welcome.c:11659-11726` | Parse `--appearance-endpoint=` |
| Dark/accent persistence | `wayland_framebuffer_demo.c:18118-18161` and desktop settings load | Unchanged; read state only |
| Read helpers | `wayland_framebuffer_demo.c:6270-6291` | Add appearance-read helper; preserve time-format helper |
| Dispatch gates | `wayland_framebuffer_demo.c:24969-24978` | Allow appearance reads for bootstrap, Clock and notification-only callers |
| GET/SET branches | `wayland_framebuffer_demo.c:25544-25636` | Split GET from SET; authorize GET; increment generation later |
| Snapshot allowlist | `wayland_framebuffer_demo.c:24650-24660` | Include `APPEARANCE_READ` |
| ABI docs | `kernel/include/abi/desktop_session.h:83-93, 422-548` | Document read availability; add operation 68 in later slice |
| Capability catalog | `kernel/include/abi/os_app_catalog.h:29-57, 107, 140-195` | Add bit 11, bump generation, grant to four entries |
| Launch plumbing | `kernel/src/app_manager.c:1605-1626, 1640-1643, 1699-1713, 1923-1944` | Validate, count, pass and install the narrow handle |
| Tests | `tests/fluent2_theme_test.c`, new app-theme host test, `scripts/run-wayland-qemu.ps1`, `scripts/test-desktop-accent-qemu.ps1` | Palette/contrast and propagation/negative coverage |
| Documentation | `docs/fluent2.md` | Update "Not yet implemented" after the feature lands (not part of this audit) |

## Guardrails for the next implementer

- Do not make the app palette a persisted record or add resolved color fields
  to Desktop Session. The pair is the ABI; the tokens are code.
- Do not relax GET_DWM_THEME, SET_ACCENT or SET_DWM_DARK for non-Settings
  callers. The only new authority is the narrow appearance read.
- Do not call the Settings-only request helpers from the generic startup path;
  their log strings are test markers and their guards intentionally require
  Settings mode.
- Do not add opacity or geometry changes to the macro replacement. Colors and
  text color roles only; all control rectangles and hit boxes remain as they
  are.
- Do not convert just the macro names. Use the role map, especially for text
  on brand/selected/danger/success; the existing "white text" was a
  dark-mode-only coincidence.
- Do not change existing `os_fluent2_palette()` values while adding the accent
  ramp; the blue row and the default palette must remain identical.
- Keep `app_manager.c` argv order and capability handle order synchronized;
  a count/order mismatch silently points apps at the wrong capability.
- Preserve the no-identity bootstrap read allowance only for appearance read
  operations. It exists for the initial kernel-launched Welcome, not for
  writes.
