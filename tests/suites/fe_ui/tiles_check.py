"""fe/trim (2026-12-13: the on-chip memory and JIT settings were never turned off, so their switches are gone): the
SETTINGS page and the MORE page (no game) as drawn without the Fast CPU and On-chip memory tiles. Tiles are three a row
from y 36, 45 apart, 29 high, at x 8 / 112 / 216, 96 wide (src/app/uikit.h UK_TOP, UK_TILE_PITCH, UK_TILE_BLOCK,
uikit.c uk_tile_x / uk_tile_w). SETTINGS: nine tiles in three rows, the fourth row (the Fast CPU tile's place before)
empty. MORE without a game: five tiles (Touch peek, Sound device, How to play / About, CPU speed), the sixth place
(On-chip memory's neighbour before: CPU speed sat there) and the third row empty.
    python3 -I tests/suites/fe_ui/tiles_check.py SETTINGS.png MORE.png"""
import sys
from PIL import Image

X = (8, 112, 216)
W, H, TOP, PITCH = 96, 29, 36, 45


def inked(im, col, row):
    """pixels in the tile's place that are not the page's white"""
    x0, y0 = X[col], TOP + row * PITCH
    n = 0
    for y in range(y0, y0 + H):
        for x in range(x0, x0 + W):
            if min(im.getpixel((x, y))) < 200:
                n += 1
    return n


bad = 0


def want(ok, what):
    global bad
    if not ok:
        print("FAILED: " + what)
        bad += 1


settings = Image.open(sys.argv[1]).convert("RGB")
more = Image.open(sys.argv[2]).convert("RGB")
for i in range(9):
    want(inked(settings, i % 3, i // 3) > 30, "settings: tile %d drawn" % i)
for c in range(3):
    want(inked(settings, c, 3) == 0, "settings: the fourth row's place %d empty" % c)
for i in range(5):
    want(inked(more, i % 3, i // 3) > 30, "more: tile %d drawn" % i)
want(inked(more, 2, 1) == 0, "more: the sixth place empty")
for c in range(3):
    want(inked(more, c, 2) == 0, "more: the third row's place %d empty" % c)
print("tiles: %d failed" % bad)
sys.exit(1 if bad else 0)
