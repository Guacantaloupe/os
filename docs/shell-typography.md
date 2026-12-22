# Desktop shell typography

The Dock, window chooser and server-side window titles use an antialiased
14-pixel Noto Sans raster atlas. The compositor draws the atlas directly into
its scene buffer. The atlas includes printable ASCII and Latin-1 characters.
Other Unicode characters use a replacement glyph. Full Unicode shaping,
bidirectional text and CJK font coverage remain unimplemented.

Built-in application windows use a second 9-pixel Noto Sans atlas at their
compact size and the 14-pixel atlas in larger windows. Labels retain their
original case and punctuation and wrap within the window. The compact atlas is
stored in `kernel/user/os_ui_font_data.h`. The Clock uses separately rasterized
28-pixel and 42-pixel digits.

The original font and its SIL Open Font License are in
`assets/fonts/noto-sans`. `UPSTREAM.txt` records the pinned upstream revision.
The generated atlas is `kernel/user/os_shell_font_data.h`.

To regenerate it, install Pillow and run
`python scripts/generate-os-shell-font.py` and
`python scripts/generate-os-shell-font.py --compact` and
`python scripts/generate-os-shell-font.py --clock`. The generator verifies the source
font checksum. Run `scripts/test-os-shell-font-host.ps1` to check decoding,
clipping and rendering. The Dock chooser QEMU test also captures a screenshot
alongside its serial log.
