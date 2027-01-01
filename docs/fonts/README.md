<!-- Written from scratch for NDSpire's draw.h and uikit.h glyph formats. -->
# Fonts

All fonts bundled in NDSpire are generated from scratch by [`tools/gen_fonts.py`](../../tools/gen_fonts.py) using only
the Python standard library, and are covered by NDSpire's own licence (`LICENSING.md`: GPL-3.0-or-later and CC0 1.0).

## Generated headers

- **`src/app/fonts.h`** (`struct Font` for `src/app/draw.c`):
  1-bit monospace bitmap fonts covering printable ASCII (`32..126`) in three sizes:
  - `font_6x12` (6×12 cell, hand-crafted 5×7 cap / 5×5 x-height pixel bitmaps)
  - `font_8x16` (8×16 cell, rasterized from analytical stroke/arc definitions)
  - `font_12x24` (12×24 cell, rasterized from analytical stroke/arc definitions)
- **`src/app/ui_font.h`** (`struct uk_font` for `src/app/uikit.c`):
  4-bit antialiased monospaced UI fonts in Regular (`uk_font`) and Bold (`uk_font_bold`), 6.50 px fixed advance
  (`416 / 64` px), 9 px cap height (`ascent = 13`, `descent = 4`), 2 horizontal subpixel phases (`0.0` and `0.5` px),
  covering uppercase/punctuation/digits (`32..126`, with lowercase mapped to uppercase) and UI control slots (`1`
  ellipsis, `2` middle dot, `5..8` arrows).

## Regenerating and verifying

```sh
python3 tools/gen_fonts.py          # regenerate src/app/fonts.h and src/app/ui_font.h
python3 tools/gen_fonts.py --check  # verify committed headers match generator output
```
