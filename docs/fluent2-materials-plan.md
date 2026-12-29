# Fluent 2 materials: audit and next safe slices

Audit date: 2026-12-27. Baseline: `main` at `fdff91c7`. The Fluent 2 Acrylic
menu commit landed while this audit was in progress (it was uncommitted when
the review started); all line references are from `fdff91c7`, and its helper
is the code reviewed below.

> Follow-up: the menu compositing and source findings in this audit were
> addressed after the review: menu Acrylic now snapshots the composited scene
> and blends a non-premultiplied tint; Fluent 2 caption colors are premultiplied.
> The Dock and Dock launcher have since been moved to the same scene-snapshot
> Acrylic path. The desktop context menu and window actions menu now also
> resolve their light/dark Acrylic tint, shadow, stroke, text and accent hover
> rows through `kernel/user/fluent2_shell.h`, with host coverage in
> `tests/fluent2_shell_test.c`. The window switcher and keyboard interaction
> hint now use the same shell resolver for light/dark overlays. Low-resolution
> blur caching, wider material tests, the notification banner, Dock group
> selector, window snap picker and the remaining flyouts remain open.

This is a read-only audit and design document. It proposes code changes; it
does not implement them, and no QEMU or host test was run for this audit.

## Scope

The target is the desktop shell's material layer:

- the Fluent 2 Mica caption in server-side window decorations;
- Acrylic behind the shell's menus, the Dock and the Dock launcher;
- light/dark selection for those materials and their text;
- blur caching, low-resolution blur and wallpaper-cache fallbacks;
- shared rounded-rectangle geometry and its hit-box boundaries;
- host and QEMU/visual checks for the above.

Out of scope: a full light-theme app toolkit, a user-selectable app light/dark
mode, Acrylic for third-party client surfaces, motion/connected animations,
and changing the window treatment for Win11/Win10/Win7.

## What exists now

### Sources, caches and render order

`compositor_state_t` keeps the wallpaper bitmap and a full-screen wallpaper
cache in `kernel/user/wayland_framebuffer_demo.c` at lines 937-949.
`wallpaper_render_background()` (lines 6949-6980) allocates the cache on
first use, runs `wallpaper_render_background_uncached()` (lines 6906-6947) when
the cache misses, and keys reuse on dimensions, wallpaper id, wallpaper
generation and the custom-wallpaper flag. If allocation fails, it renders the
background directly and continues; there is no material fallback object.

`render_scene()` (lines 8325-8405) draws, in order:

1. wallpaper (line 8347);
2. desktop icons;
3. window decorations and surfaces;
4. the Dock (line 8381);
5. the desktop context menu, window actions menu and Dock launcher (lines
   8382-8384);
6. other overlays and the pointer.

The wallpaper cache therefore remains a clean copy of the desktop wallpaper,
while `scene_pixels` immediately before step 4/5 is the actual composited
backdrop. All material drawing is software into `scene_pixels`.

### Mica caption

`window_decoration_mica_caption()` (lines 4407-4471) is called from
`render_window_decoration()` (lines 4521-4524, 4546-4549 and 4558-4561) for
rounded, square and maximized/tiled windows. It samples the wallpaper cache
with nine taps on a 3x3 grid at +/-24 pixels, clips the result to the top
rounded shape and writes an opaque pixel. `window_decoration_fill_caption()`
(lines 4322-4353) then lays the caption colour over it. The Fluent 2 style
sets `mica_backdrop = 1` and caption alpha `0xcc` in `desktop_dwm.h`
(lines 103-124 and 184-204).

This is caption-only Mica. It does not blur the live scene and it is recomputed
for every window on every scene render. The nine-tap sparse kernel is not a
Gaussian blur and produces coarse ghosting on high-contrast wallpapers. The
caption tint also uses 8-bit alpha values such as `0xccf3f3f3` that are not
premultiplied, but `window_decoration_blend_rect()` (lines 4182-4201) calls
`blend_wayland_pixel()`, whose comment says it expects premultiplied channels
(lines 3444-3455). With a light tint the channel addition can clamp to white,
so the intended translucency is not what the style values describe.

A cache miss (malloc failure or a dimension mismatch) makes the helper return
without drawing. The existing tint still renders over whatever `scene_pixels`
contains, so the caption remains usable, but there is no explicit "flat Mica"
fallback.

### Partial Acrylic helper and menus

`render_acrylic_blur_round_rect()` (lines 3835-3900) is the helper added in
`fdff91c7`. It has the same nine-tap wallpaper sampling and rounded-row clipping, and it
returns early when the wallpaper cache is missing or has different dimensions.
It writes blurred, opaque pixels and logs
`Fluent 2 Acrylic menu backdrop applied` once.

`render_desktop_context()` (lines 3902-3945) and `render_window_menu()`
(lines 3947-4015) use that helper only when `state->dwm_theme ==
OS_DESKTOP_DWM_FLUENT2`. Immediately after the helper, each calls
`dock_fill_round_rect()` with `0xcc202020` for the inner tint and
`0x80000000` for the offset shadow. This is the main blocker:

- `dock_fill_round_rect()` (lines 3678-3699) uses `dock_fill_rect()`
  (lines 3638-3654), which assigns the colour directly. It does not composite
  alpha.
- `framebuffer_pack()` (lines 3375-3404) discards the alpha byte when packing
  for the display. A pixel such as `0xcc202020` therefore becomes an opaque
  `#202020` pixel, and `0x80000000` becomes an opaque black shadow.
- The tint is painted after the blur, so it completely covers the blurred
  wallpaper. The helper's marker can still be present even though no Acrylic
  survives to the display.

The menu backdrop is also sourced from the wallpaper cache rather than from
the scene behind the menu. For the desktop context menu that is usually
equivalent, but a menu or flyout over a window would show unrelated wallpaper
instead of blurred window content. True Acrylic needs the composited scene
as it exists immediately before the panel is painted.

### Dock and Dock launcher

The Dock is drawn by `render_dock()` (lines 6285-6477) as an opaque
`0xff151c28` bar with a `0xff39495d` top line, opaque rounded item states and
opaque text. The launcher is drawn by `render_dock_launcher()` (lines
5366-5505); its shadow, border, inner face, search field and hover rows are
all opaque fills. The launcher's cell drawing at lines 5336-5364 and the Dock
status/tooltip at lines 6229-6283 also use fixed colours. Neither path checks
`dwm_theme` or `dwm_dark`.

Geometry is coupled to the shell in several places: `dock_height()` (line
3632), `dock_layout()` (lines 4655-4679), launcher button geometry (lines
4681-4690), `dock_launcher_geometry()` (lines 5147-5175), and the launcher
hit tests starting at line 5177. The Dock is full-width and flush with the
screen bottom today. The launcher is positioned above it and anchored to the
bottom. Materials should be added without changing those rectangles first.

The window actions menu and desktop context menu already branch on the Fluent
2 theme, but they use `OS_FLUENT2_DARK_STROKE`,
`OS_FLUENT2_DARK_SELECTED` and light-text colour literals regardless of
`state->dwm_dark`. The Dock and launcher likewise stay dark in light mode.
The window caption already selects light/dark styles through
`os_desktop_dwm_style_mode(state->dwm_theme, state->dwm_dark)` at line 4494.

### Geometry and tests today

Rounded row-inset maths is duplicated in `dock_fill_round_rect()`
(lines 3678-3699), `window_decoration_fill_top_rounded()` (lines 4291-4320),
`window_decoration_blend_round_rect()` (lines 4203-4227) and both blur
helpers (lines 3835 and 4407). The corner is a binary mask with no
anti-aliasing. Menu and launcher code uses adjacent radii such as 10/9 and
12/11; the Mica helper clamps its radius to the caption height rather than to
half the height. Those differences are small visually but make it easy for a
material fill and its border or shadow to disagree about the shape.

`tests/fluent2_theme_test.c` (run by
`scripts/test-fluent2-theme-host.ps1`) checks theme/token values only.
`scripts/run-wayland-qemu.ps1` requires the Mica and Acrylic log markers
around lines 3878-3881. The Settings pointer-speed flow opens the desktop
context menu after selecting Fluent 2 (lines 1190-1202), but neither that flow
nor any other check compares panel pixels against the backdrop. A marker that
is emitted before an opaque overwrite is a false positive for visual
correctness. The window actions menu, Dock, launcher and light mode are not
covered by material assertions.

## Design rules for the slices

1. **Fix compositing before changing appearance.** A material fill must write
   the final opaque panel pixels in one pass, or blend an explicitly
   unpremultiplied tint. It must not paint a blur and then overwrite it.
2. **Use the right source.** Mica samples cached wallpaper. Acrylic samples
   the current composited scene at the panel's location and blur margin. Never
   read and write the same pixels while blurring a panel.
3. **Gate by theme and mode.** New shell materials apply only when
   `dwm_theme == OS_DESKTOP_DWM_FLUENT2`; the other window themes keep their
   current shell rendering. Choose light or dark tokens from `dwm_dark`.
4. **Keep behaviour stable.** Material work must not change window work areas,
   launcher/menu hit boxes, Dock auto-hide logic or pointer/keyboard tests.
5. **Make failure explicit.** Every material draw returns whether the material
   or the opaque fallback was used. Missing caches, failed allocations and
   out-of-range dimensions all take the same visible fallback path.
6. **Keep the cache cost bounded and predictable.** Do not allocate a
   full-resolution blurred scene buffer per frame or per panel.

## Proposed shared building blocks

### Material style tokens

Add a small material style table next to the existing Fluent 2 tokens in
`kernel/user/fluent2_tokens.h` (or a new header-only
`kernel/user/fluent2_materials.h`). The existing `os_fluent2_palette()` is
already available for app/shell neutrals and is currently unused by the
compositor. A material style should carry, for light and dark:

- tint and opacity (stored as an explicit colour plus alpha, not assumed
  premultiplied);
- opaque fallback face and border;
- primary, secondary and disabled text;
- item hover, pressed and selected fills;
- blur radius as a token.

The style lookup should take the material kind (Mica caption, menu/flyout,
Dock, launcher) and `dark`. The current dark `0xcc202020`,
`0x80000000`, `OS_FLUENT2_DARK_SELECTED` and light-text literals are the
starting values, not necessarily the final look. The window caption's
active/inactive colours stay in `desktop_dwm.h`; only the compositing maths
changes for it.

### Compositing primitives

Add an explicitly unpremultiplied alpha-over operation (the existing
`os_fluent2_composite(foreground, background, alpha)` is the right model) and
rounded-rect fill/blend helpers that use it. Keep
`blend_wayland_pixel()` for Wayland client surfaces, whose format is
premultiplied. Do not pass the `0xcc...` Fluent token values to it. A
shadow is black with an alpha, composited with the same operation; it is not
an opaque black fill.

`dock_fill_rect()` can stay as the legacy opaque primitive. New material code
should not use it for translucent colours. Border and hover-row fills should
also use the compositing helper when their alpha is not `0xff`.

### Blur sources

**Mica/wallpaper source.** A full-screen, low-resolution blurred wallpaper
proxy cached alongside `wallpaper_cache` is enough. At 1280x800 the existing
cache is 4 MiB; a quarter-resolution proxy is 320x200, about 256 KiB. It is
rebuilt only when the wallpaper key changes and sampled with bilinear
interpolation. Downsample with area averaging, then use two or three separable
box passes to approximate a smoother kernel. Keep the existing 24-pixel
radius as the initial token value and tune it only with visual evidence.

**Acrylic/scene source.** Build a small blurred crop from `scene_pixels` for
the panel being drawn, including a margin of at least the blur radius, before
writing any panel pixels. Blur at low resolution and upsample bilinearly.
A reusable scratch allocation sized to the largest visible panel is enough;
the Dock (about 1280x48) and launcher (about 520x440) produce small
quarter-resolution buffers. This avoids a full-screen scene copy and avoids
stale full-frame scene caches. Single-frame scratch means no cross-frame
invalidation is needed.

The panel must clamp source reads to the screen, use the actual pre-panel
scene, and never read the panel's own partially painted rows. For example, a
Dock draw may use window content behind it, and a launcher draw after the
Dock may legitimately blur the already-composited Dock.

### Fallback

Introduce one draw result such as `MATERIAL_APPLIED` / `MATERIAL_FALLBACK`.
When the wallpaper cache is absent or has the wrong dimensions, or when a
scratch allocation fails:

- draw the opaque fallback face plus the normal border and text so the panel
  stays fully legible;
- do not leave alpha bytes in the final scene;
- log a distinct fallback marker (one-shot per material kind, not once for
  the whole process);
- only emit the existing "backdrop applied" marker after the blended material
  pixels were actually written.

For Mica this means a flat, opaque caption fallback rather than translucent
text over unrelated window content. For menus, Dock and launcher it means the
light/dark layer colour, not the translucent tint.

## Slices

### Slice 1 - make the Acrylic menu path real

Files: `kernel/user/wayland_framebuffer_demo.c` (`render_acrylic_blur_round_rect`,
`render_desktop_context`, `render_window_menu`), plus the compositing helper
from the new header if it is split out.

- Replace the blur-then-`dock_fill_round_rect` overwrite with a fill that
  composites the unpremultiplied tint over the blurred pixels (or writes the
  final tinted pixel once).
- Composite the offset shadow with its alpha instead of writing opaque black.
- Return and handle material success/failure. Add the opaque fallback path.
- Keep the existing dark menu look and the existing marker text for
  compatibility, but emit success only for pixels that actually contain the
  material. Add a fallback marker.
- Do not change menu rectangles, text positions, row hover hit testing or
  theme selection yet.

Temporary limitation: this slice can still blur the wallpaper, because that
proves the compositing path without a scene-snapshot refactor. Slice 3
replaces the source with the live scene.

Verification: with a high-contrast wallpaper, the blank part of an open context
menu must contain more than one colour and change with the wallpaper behind
it; it must not be a flat `#202020`. Check the shadow edge is translucent and
the text remains readable. This is the first slice because the current
Acrylic and its test marker are not trustworthy until the overwrite is gone.

### Slice 2 - cached low-resolution Mica caption

Files: `compositor_state_t` fields near lines 945-949,
`wallpaper_render_background()` / a new wallpaper-proxy update,
`window_decoration_mica_caption()`, `render_window_decoration()`, and every
wallpaper-cache free path (currently lines 38051, 38077 and 38126).

- Add a low-resolution blurred wallpaper proxy with wallpaper id, generation,
  custom flag and dimension keys. Rebuild it from the same source as
  `wallpaper_cache`; free and reset it beside the cache.
- Replace the per-pixel nine-tap loop with one bilinear proxy lookup per
  caption pixel. Sample with clamping at the screen edges, preserving the
  rounded caption clip.
- Composite the caption tint over the blurred pixels with the unpremultiplied
  helper. Scope the change to the Fluent 2 / `mica_backdrop` path first so
  Win11, Win10 and Win7 captions are not retinted accidentally.
- On proxy or cache failure, draw the flat caption fallback. Keep the
  caption buttons, active/inactive style selection and layer order
  (`window_decoration_shadow` below the caption) intact.

The performance target is to remove the per-frame nine-tap loop from every
window caption. At 1280x800 a 1200-pixel-wide caption currently performs about
345,600 wallpaper taps per frame; one bilinear lookup per pixel is about
38,400, and the blur itself runs only when the wallpaper key changes. Keep
the existing 4 MiB wallpaper cache untouched.

Risks: stale proxies after a wallpaper cycle or custom-image replacement,
missing frees on resize/teardown, and hidden dependence on the cache's
generation being bumped by every wallpaper setter. Tests must cover wallpaper
change and resize invalidation, not just first paint. The initial caption may
be one frame behind if the proxy is built lazily; build it synchronously from
the same cache miss so the first present is already correct.

### Slice 3 - scene-backed Acrylic for the shell menus

Files: `render_acrylic_blur_round_rect()` or its replacement,
`render_desktop_context()`, `render_window_menu()`, and the shared material
style path.

- Snapshot the panel crop from `scene_pixels` (including the blur margin)
  into the low-resolution scratch buffer before drawing the panel.
- Blur the crop, upsample, then composite the light/dark tint. Use the
  material style for the tint, fallback, border, hover/selected rows and text
  so light mode no longer paints a dark menu with dark-theme text.
- Keep the existing draw order: the panel's source includes the Dock and
  windows already painted beneath it. Do not include the panel itself.
- Preserve current panel geometry, row heights and hit testing. Only the
  pixels and colour selection change.

This is the correctness fix for "Acrylic over a window": a menu opened over a
window must blur that window, not the desktop wallpaper underneath. It also
makes the visible material depend on a bounded, testable buffer rather than on
the global wallpaper cache.

Risks: reading from a buffer that is being written in place, using a stale
snapshot after another overlay changes, and source reads outside the screen
or panel margin. Use a separate scratch buffer and clamp every sample. Do not
add noise or moving luminosity layers in this slice; deterministic pixels
make the visual checks meaningful.

### Slice 4 - Dock and launcher Acrylic, with light/dark selection

Files: `render_dock()`, `render_dock_launcher()`, `render_dock_status()`,
`render_dock_tooltip()`, `dock_launcher_draw_cell()`, and the shared style
lookup.

- Replace the opaque Dock bar, top line and item backgrounds only for Fluent
  2. The Dock is drawn after the windows and before the menus, so its scene
  source is already the composited backdrop. Add the translucent top stroke
  and use the material text/item tokens.
- Replace the launcher's opaque shadow, border, inner face, search field and
  hover row with material fills. The launcher draws after the Dock, so its
  source correctly includes the Dock material when they overlap.
- Select tokens from `dwm_dark`, so Fluent 2 light mode gets a light panel,
  dark text and light-mode item states. Do not recolour application icons.
- Leave Dock/launcher geometry, placement, auto-hide and window work areas
  unchanged in this slice.
- Non-Fluent themes keep their existing opaque shell colours.

The Dock is full-width today. Applying material to that same rectangle is a
deliberate low-risk step; a floating, rounded Dock is Slice 5b.

Risks: light-mode text contrast over bright blurred wallpapers, hover and
selected row overlap, and changed visual weight of the active-window
indicator. The launcher's search field and pinned/recent headings need their
own token checks. The Dock tooltip can remain a solid tooltip in this slice if
keeping scope small is more important than consistency.

### Slice 5 - shared rounded geometry and optional floating Dock

Files: the four duplicated rounded-row implementations listed above,
`render_acrylic_blur_round_rect()` / the material panel, and the menu and
launcher border/shadow drawing.

- First, extract one row-inset helper (top-only and all-corners variants) and
  reuse it for fills, blends, blur clipping and shadows. Initially keep the
  current numeric radii so any visual change is attributable.
- Then adopt radius tokens (for example menus at 8 px, launcher at 12 px) only
  after the material slices pass. Add partial-coverage blending at the corner
  edge pixels so the shape is anti-aliased. Keep hit-box maths integer and
  unchanged.
- Use the same border/shape geometry for the outer stroke, inner material and
  shadow so there are no 1-pixel gaps.

**Slice 5b (optional, higher risk): floating rounded Dock.** This is not
required to make the materials complete. If chosen, first add one authoritative
Dock rectangle helper and use it from `dock_height()`, `dock_layout()`,
`desktop_dock_visible()`, the launcher geometry and every Dock/status/tooltip
hit test. Then update work-area consumers so maximized/tiled windows respect
the new inset. QEMU click coordinates and existing window-size expectations
will need revalidation. Keep this separate from material correctness so a
geometry regression can be reverted without losing Acrylic.

### Slice 6 - acceptance, documentation and evidence

- Add a focused host test (see below) before or alongside Slice 1 so the
  compositing and fallback rules are executable.
- Extend the existing QEMU Settings acceptance to capture and inspect material
  snapshots. A focused material profile is preferable to growing the
  pointer-speed flow, but preserve the existing marker checks either way.
- Correct `docs/fluent2.md`: it now lists menu Acrylic as implemented, but
  the tint overwrite described above hides the blur. Update that claim after
  Slice 1 and the remaining Mica/Acrylic limitations after later slices. Also
  update the compositor design's current-behaviour section if user-visible
  shell behaviour changes. That documentation update is intentionally not
  part of this audit.

## Test plan

### Host tests

Create `tests/fluent2_materials_test.c` with a PowerShell runner mirroring
`scripts/test-fluent2-theme-host.ps1` (proposed name:
`scripts/test-fluent2-materials-host.ps1`). Put the pure compositing, style
selection, blur and rounded-mask helpers in a header so the test includes the
same code the compositor uses instead of copying a second implementation.

Cover at least:

- unpremultiplied alpha-over at alpha 0, alpha 255, a mid alpha and each
  channel; compositing a tint over a known blurred colour;
- light and dark style selection, including that non-Fluent themes do not
  select the new shell material path;
- opaque fallback result when the source handle is null, the dimensions do
  not match, or scratch allocation is refused by a test hook;
- no pixels are written outside the panel rectangle or outside the screen;
- rounded-shape clipping at each corner, top-only versus all-corners, and
  radius clamping for short panels;
- a uniform input blurring to the same colour, an impulse spreading across
  the kernel, and repeated runs producing identical pixels;
- downsample/upsample of a known two-colour pattern landing within a stated
  tolerance, and the low-resolution blur agreeing with a reference
  full-resolution box blur within a stated tolerance.

The existing `fluent2_theme_test.c` can remain focused on tokens and DWM
styles; material maths should not be bolted into it if it makes that test
depend on memory or compositor helpers.

### QEMU and visual tests

The existing Settings path can select Fluent 2 and open the desktop context
menu (the current script does this in `Send-QmpPointerSpeedSmoke`).
Extend or add a focused profile that:

1. Selects the Fluent 2 window theme and both DWM modes using the Settings
   THEME controls. The mode controls already exist at
   `wayland_welcome.c` lines 7483-7488 and 9893-9899, and the compositor logs
   `Settings: DWM window mode changed to ...` (lines 25416-25443).
2. Captures snapshots with `Save-QemuDisplaySnapshot` from
   `scripts/qemu-qmp-screenshot.ps1` for:
   - the desktop context menu in light and dark mode;
   - the window actions menu in light and dark mode;
   - the Dock with and without the launcher open, in both modes.
3. Uses a high-contrast custom wallpaper through the existing BMP wallpaper
   import path (the File Manager wallpaper import and
   `tests/bmp_preview_fixture.py` already exercise it), or a known split
   bright/dark client area, so a blur can be distinguished from a flat fill.
4. Runs a small PPM sampler (a new script or an extension of the existing
   fixture checker) over panel regions that contain no text or icons. Assert
   that the blank regions are not one flat colour, that their colours change
   with the backdrop, and that light and dark panel interiors differ. A test
   that only looks for the "backdrop applied" log marker is not sufficient.

The window actions menu over a window is the direct check for the scene
source: its interior should contain blurred window colours, not just blurred
desktop wallpaper. The launcher over a window is the equivalent check after
the Dock slice; it also verifies that the Draw order does not feed the panel
back into its own blur. Keep screenshot assertions tolerant of font/icon
changes by sampling away from controls and by using colour-variation and
mean-luma ranges rather than exact RGB values.

The existing host theme test and the full Wayland acceptance still need to
pass. Per the repository evidence policy, a promoted desktop gate needs
consecutive passes; record both serial logs and the snapshot paths under
`build/`. AArch64 builds should be checked after the source changes since the
compositor code is shared, although the first visual evidence can be x86-64.
No QEMU run was performed for this audit, so none of the above is claimed to
pass yet.

## File and function touch map

| Area | Current location | Planned change |
| --- | --- | --- |
| Wallpaper cache and fallback | `compositor_state_t` fields; `wallpaper_render_background*` | Add low-resolution Mica proxy; key/free it with the cache. |
| Caption Mica | `window_decoration_mica_caption`; `render_window_decoration` | Cached proxy lookup, correct unpremultiplied tint, explicit fallback. |
| Menu material | `render_acrylic_blur_round_rect`; `render_desktop_context`; `render_window_menu` | Scene-backed blur, blended tint/shadow, light/dark style, fallback. |
| Dock | `render_dock`; `render_dock_status`; `render_dock_tooltip`; `dock_layout` | Acrylic face, light/dark text/states, no geometry change in material slice. |
| Launcher | `render_dock_launcher`; `dock_launcher_draw_cell`; `dock_launcher_geometry` and hit tests | Acrylic face, light/dark states; keep geometry until Slice 5b. |
| Alpha/rounded helpers | `dock_fill_rect`; `dock_fill_round_rect`; `window_decoration_*`; blur helpers | Explicit unpremultiplied compositing; shared row-inset and coverage. |
| Tokens | `fluent2_tokens.h`; `desktop_dwm.h` | Material style values and selection. |
| Tests | `tests/fluent2_theme_test.c`; `scripts/test-fluent2-theme-host.ps1`; `scripts/run-wayland-qemu.ps1` | New material host test; QEMU snapshots/pixel checks; keep existing markers. |
| Docs | `docs/fluent2.md`; this file | Mark materials implemented only after verification; keep this plan as the roadmap. |

## Guardrails for the next implementer

- Do not treat the existing "Fluent 2 Acrylic menu backdrop applied" marker as
  proof of Acrylic; it is emitted before the current overwrite and nothing
  checks pixels.
- Do not broaden the menu helper by making `dock_fill_rect` blend globally.
  Many legacy call sites depend on opaque writes; use a compositing helper
  explicitly.
- Do not change `dwm_theme`/`dwm_dark` persistence formats or the Settings
  page merely to draw materials; derive the look from existing state.
- Do not change Dock work area or window maximize/tile sizes in a material
  slice. The QEMU acceptance has hard-coded geometry and coordinates.
- Do not add a full-resolution or per-frame full-screen blur cache; the
  existing wallpaper cache already copies 4 MiB per scene render.
- Keep fallback pixels opaque. A translucent tint left in `scene_pixels` is
  not visible as alpha after `framebuffer_pack`; it is either ignored or
  displayed as an unrelated opaque colour.
- The VIRGL2 capset changes in `kernel/user/virtio_gpu_2d.c` and the
  QEMU runner's related checks landed in the same commit (`fdff91c7`) but are
  outside the material work. Do not mix them into material slices.
