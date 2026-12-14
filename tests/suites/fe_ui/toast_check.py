"""fe/polish2: the toasts' shots (tests/suites/fe_ui/toast.script): the toast's white type in its band at the bottom, the
HUD's grey type where it was (never covered), the band empty again after the toast's time."""
import sys
from PIL import Image

d = sys.argv[1]
INK, HUD, ANY = 'ink', 'hud', 'any'


def count(name, box, kind):
    """pixels in box of kind INK (the toast's white type: all channels over 200) or HUD (the HUD's grey type: grey, 60-190)"""
    im = Image.open(f"{d}/{name}.png").convert("RGB")
    x0, y0, x1, y1 = box
    n = 0
    for y in range(y0, y1):
        for x in range(x0, x1):
            r, g, b = im.getpixel((x, y))
            if kind == INK: n += min(r, g, b) > 200
            elif kind == HUD: n += 60 < g < 190 and abs(r - g) < 12 and abs(b - g) < 12
            else: n += max(r, g, b) > 0
    return n


bad = 0
def want(ok, what):
    global bad
    if not ok:
        print("FAILED: " + what)
        bad += 1

# L1: the band under the picture (y 216-239), the HUD's band at the top (y 0-23)
for s in ("p2_L1_saved", "p2_L1_slot2_replaces", "p2_L1_swap_saved"):
    want(count(s, (0, 216, 320, 240), INK) > 20, s + ": the toast's type in the bottom band")
    want(count(s, (0, 0, 320, 24), HUD) > 20, s + ": the HUD's type at the top")
want(count("p2_L1_gone", (0, 218, 320, 240), ANY) == 0, "p2_L1_gone: the band empty after 1.2 s")
want(count("p2_L1_gone", (0, 0, 320, 24), HUD) > 20, "p2_L1_gone: the HUD")
# L2 (inset): the band under the big screen (x 0-255), the HUD beside it (x 256-319, y 216-239)
for s in ("p2_L2_loaded", "p2_L2_swap_saved"):
    want(count(s, (0, 216, 256, 240), INK) > 20, s + ": the toast under the big screen")
    want(count(s, (256, 216, 320, 240), HUD) > 10, s + ": the HUD beside it")
# L3 (side by side): the bottom margin, the HUD's band at the top
for s in ("p2_L3_slot3", "p2_L3_swap_slot4"):
    want(count(s, (0, 216, 320, 240), INK) > 10, s + ": the toast in the bottom margin")
    want(count(s, (0, 0, 320, 14), HUD) > 10, s + ": the HUD at the top")
# L4 (stacked): over the bottom screen's last lines (x 80-239), the HUD in the left margin's top (0-79, 0-39)
for s in ("p2_L4_notice_empty", "p2_L4_notice_still", "p2_L4_swap_slot2"):
    want(count(s, (80, 216, 240, 240), INK) > 10, s + ": the toast over the bottom screen's edge")
    want(count(s, (0, 0, 80, 40), HUD) > 10, s + ": the HUD in the left margin")
want(count("p2_L4_swap_nohud_loaded", (0, 0, 80, 40), HUD) == 0, "HUD off: none")
want(count("p2_L4_swap_nohud_loaded", (80, 216, 240, 240), INK) > 10, "HUD off: the toast all the same")
print("toast shots: %d failed" % bad)
sys.exit(1 if bad else 0)
