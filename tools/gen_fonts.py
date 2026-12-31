#!/usr/bin/env python3
# Written from scratch for NDSpire's draw.h and uikit.h glyph formats.
"""Generate NDSpire's clean-room bitmap fonts (src/app/fonts.h) and antialiased UI fonts (src/app/ui_font.h).

Usage:
    python3 tools/gen_fonts.py          # write src/app/fonts.h and src/app/ui_font.h
    python3 tools/gen_fonts.py --check  # exit 0 iff committed headers match generator output
"""

import argparse
import math
import os
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONTS_H = os.path.join(REPO_ROOT, "src", "app", "fonts.h")
UI_FONT_H = os.path.join(REPO_ROOT, "src", "app", "ui_font.h")


# =============================================================================
# Part 1: Hand-crafted crisp 6x12 bitmap glyphs (printable ASCII 32..126)
# Cell: 6 px wide (col 5 always blank), 12 px tall (rows 0..11).
# Capitals/digits/ascenders: rows 2..8 (7 px, baseline row 8).
# Lowercase x-height: rows 4..8 (5 px); descenders: rows 9..10.
# =============================================================================

_RAW_6X12 = {
    32: (0, []),  # ' '
    33: (2, ["..#..", "..#..", "..#..", "..#..", "..#..", ".....", "..#.."]),  # !
    34: (2, [".#.#.", ".#.#.", ".#.#."]),  # "
    35: (2, [".#.#.", ".#.#.", "#####", ".#.#.", "#####", ".#.#.", ".#.#."]),  # #
    36: (1, ["..#..", ".####", "#.#..", ".###.", "..#.#", "####.", "..#.."]),  # $ (rows 1..7 -> extend)
    37: (2, ["##..#", "##.#.", "..#..", "..#..", ".#.##", "#..##", "....."]),  # %
    38: (2, [".##..", "#..#.", ".##..", "#.#.#", "#..#.", "#..#.", ".##.#"]),  # &
    39: (2, ["..#..", "..#..", ".#..."]),  # '
    40: (1, ["...#.", "..#..", ".#...", ".#...", ".#...", ".#...", ".#...", "..#..", "...#."]),  # (
    41: (1, [".#...", "..#..", "...#.", "...#.", "...#.", "...#.", "...#.", "..#..", ".#..."]),  # )
    42: (3, ["..#..", "#.#.#", ".###.", "#.#.#", "..#.."]),  # *
    43: (3, ["..#..", "..#..", "#####", "..#..", "..#.."]),  # +
    44: (7, ["..#..", "..#..", ".#..."]),  # ,
    45: (5, [".###."]),  # -
    46: (7, ["..#..", "..#.."]),  # .
    47: (2, ["....#", "...#.", "...#.", "..#..", ".#...", ".#...", "#...."]),  # /
    48: (2, [".###.", "#..##", "#.#.#", "#.#.#", "##..#", "#...#", ".###."]),  # 0
    49: (2, ["..#..", ".##..", "..#..", "..#..", "..#..", "..#..", ".###."]),  # 1
    50: (2, [".###.", "#...#", "....#", "..##.", ".#...", "#....", "#####"]),  # 2
    51: (2, [".###.", "#...#", "....#", "..##.", "....#", "#...#", ".###."]),  # 3
    52: (2, ["...#.", "..##.", ".#.#.", "#..#.", "#####", "...#.", "...#."]),  # 4
    53: (2, ["#####", "#....", "####.", "....#", "....#", "#...#", ".###."]),  # 5
    54: (2, [".###.", "#....", "####.", "#...#", "#...#", "#...#", ".###."]),  # 6
    55: (2, ["#####", "....#", "...#.", "..#..", ".#...", ".#...", ".#..."]),  # 7
    56: (2, [".###.", "#...#", "#...#", ".###.", "#...#", "#...#", ".###."]),  # 8
    57: (2, [".###.", "#...#", "#...#", ".####", "....#", "...#.", ".##.."]),  # 9
    58: (4, ["..#..", ".....", ".....", "..#.."]),  # :
    59: (4, ["..#..", ".....", ".....", "..#..", "..#..", ".#..."]),  # ;
    60: (3, ["...#.", "..#..", ".#...", "..#..", "...#."]),  # <
    61: (4, ["#####", ".....", "#####"]),  # =
    62: (3, [".#...", "..#..", "...#.", "..#..", ".#..."]),  # >
    63: (2, [".###.", "#...#", "....#", "..##.", "..#..", ".....", "..#.."]),  # ?
    64: (2, [".###.", "#...#", "#.###", "#.#.#", "#.###", "#....", ".###."]),  # @
    65: (2, [".###.", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"]),  # A
    66: (2, ["####.", "#...#", "#...#", "####.", "#...#", "#...#", "####."]),  # B
    67: (2, [".###.", "#...#", "#....", "#....", "#....", "#...#", ".###."]),  # C
    68: (2, ["####.", "#...#", "#...#", "#...#", "#...#", "#...#", "####."]),  # D
    69: (2, ["#####", "#....", "#....", "####.", "#....", "#....", "#####"]),  # E
    70: (2, ["#####", "#....", "#....", "####.", "#....", "#....", "#...."]),  # F
    71: (2, [".###.", "#...#", "#....", "#.###", "#...#", "#...#", ".###."]),  # G
    72: (2, ["#...#", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"]),  # H
    73: (2, [".###.", "..#..", "..#..", "..#..", "..#..", "..#..", ".###."]),  # I
    74: (2, ["..###", "...#.", "...#.", "...#.", "#..#.", "#..#.", ".##.."]),  # J
    75: (2, ["#...#", "#..#.", "#.#..", "##...", "#.#..", "#..#.", "#...#"]),  # K
    76: (2, ["#....", "#....", "#....", "#....", "#....", "#....", "#####"]),  # L
    77: (2, ["#...#", "##.##", "#.#.#", "#.#.#", "#...#", "#...#", "#...#"]),  # M
    78: (2, ["#...#", "##..#", "#.#.#", "#..##", "#...#", "#...#", "#...#"]),  # N
    79: (2, [".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."]),  # O
    80: (2, ["####.", "#...#", "#...#", "####.", "#....", "#....", "#...."]),  # P
    81: (2, [".###.", "#...#", "#...#", "#...#", "#.#.#", "#..#.", ".##.#"]),  # Q
    82: (2, ["####.", "#...#", "#...#", "####.", "#.#..", "#..#.", "#...#"]),  # R
    83: (2, [".###.", "#...#", "#....", ".###.", "....#", "#...#", ".###."]),  # S
    84: (2, ["#####", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.."]),  # T
    85: (2, ["#...#", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."]),  # U
    86: (2, ["#...#", "#...#", "#...#", "#...#", "#...#", ".#.#.", "..#.."]),  # V
    87: (2, ["#...#", "#...#", "#...#", "#.#.#", "#.#.#", "##.##", "#...#"]),  # W
    88: (2, ["#...#", "#...#", ".#.#.", "..#..", ".#.#.", "#...#", "#...#"]),  # X
    89: (2, ["#...#", "#...#", ".#.#.", "..#..", "..#..", "..#..", "..#.."]),  # Y
    90: (2, ["#####", "....#", "...#.", "..#..", ".#...", "#....", "#####"]),  # Z
    91: (1, [".###.", ".#...", ".#...", ".#...", ".#...", ".#...", ".#...", ".#...", ".###."]),  # [
    92: (2, ["#....", ".#...", ".#...", "..#..", "...#.", "...#.", "....#"]),  # \
    93: (1, [".###.", "...#.", "...#.", "...#.", "...#.", "...#.", "...#.", "...#.", ".###."]),  # ]
    94: (2, ["..#..", ".#.#.", "#...#"]),  # ^
    95: (9, ["#####"]),  # _
    96: (2, [".#...", "..#.."]),  # `
    97: (4, [".###.", "....#", ".####", "#...#", ".####"]),  # a
    98: (2, ["#....", "#....", "####.", "#...#", "#...#", "#...#", "####."]),  # b
    99: (4, [".###.", "#....", "#....", "#....", ".###."]),  # c
    100: (2, ["....#", "....#", ".####", "#...#", "#...#", "#...#", ".####"]),  # d
    101: (4, [".###.", "#...#", "#####", "#....", ".###."]),  # e
    102: (2, ["..##.", ".#...", "####.", ".#...", ".#...", ".#...", ".#..."]),  # f
    103: (4, [".####", "#...#", "#...#", ".####", "....#", "#...#", ".###."]),  # g
    104: (2, ["#....", "#....", "####.", "#...#", "#...#", "#...#", "#...#"]),  # h
    105: (2, ["..#..", ".....", ".##..", "..#..", "..#..", "..#..", ".###."]),  # i
    106: (2, ["...#.", ".....", "..##.", "...#.", "...#.", "...#.", "...#.", "#..#.", ".##.."]),  # j
    107: (2, ["#....", "#....", "#..#.", "#.#..", "##...", "#.#..", "#..#."]),  # k
    108: (2, [".##..", "..#..", "..#..", "..#..", "..#..", "..#..", ".###."]),  # l
    109: (4, ["##.#.", "#.#.#", "#.#.#", "#.#.#", "#.#.#"]),  # m
    110: (4, ["####.", "#...#", "#...#", "#...#", "#...#"]),  # n
    111: (4, [".###.", "#...#", "#...#", "#...#", ".###."]),  # o
    112: (4, ["####.", "#...#", "#...#", "####.", "#....", "#...."]),  # p
    113: (4, [".####", "#...#", "#...#", ".####", "....#", "....#"]),  # q
    114: (4, ["#.##.", "##..#", "#....", "#....", "#...."]),  # r
    115: (4, [".####", "#....", ".###.", "....#", "####."]),  # s
    116: (2, [".#...", ".#...", "####.", ".#...", ".#...", ".#..#", "..##."]),  # t
    117: (4, ["#...#", "#...#", "#...#", "#...#", ".####"]),  # u
    118: (4, ["#...#", "#...#", "#...#", ".#.#.", "..#.."]),  # v
    119: (4, ["#...#", "#...#", "#.#.#", "#.#.#", ".#.#."]),  # w
    120: (4, ["#...#", ".#.#.", "..#..", ".#.#.", "#...#"]),  # x
    121: (4, ["#...#", "#...#", "#...#", ".####", "....#", "#...#", ".###."]),  # y
    122: (4, ["#####", "...#.", "..#..", ".#...", "#####"]),  # z
    123: (1, ["..##.", ".#...", ".#...", ".#...", "#....", ".#...", ".#...", ".#...", "..##."]),  # {
    124: (1, ["..#..", "..#..", "..#..", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.."]),  # |
    125: (1, [".##..", "...#.", "...#.", "...#.", "....#", "...#.", "...#.", "...#.", ".##.."]),  # }
    126: (4, [".#..#", "#.##."]),  # ~
}

# Refine '$' and '%' in 6x12 so they align cleanly with rows 2..8 (and $ stem 1..9)
_RAW_6X12[36] = (1, ["..#..", ".####", "#.#..", "#.#..", ".###.", "..#.#", "..#.#", "####.", "..#.."])
_RAW_6X12[37] = (2, ["##..#", "##.#.", "...#.", "..#..", ".#...", "#..##", "...##"])


def build_6x12_glyphs():
    """Return list of 95 glyphs (ASCII 32..126), each a list of 12 uint16_t row bitmasks."""
    glyphs = []
    for code in range(32, 127):
        top, pat = _RAW_6X12[code]
        rows = [0] * 12
        for j, line in enumerate(pat):
            assert len(line) == 5, (code, line)
            r = top + j
            assert 0 <= r < 12, (code, r)
            bits = 0
            for i, ch in enumerate(line):
                if ch == "#":
                    bits |= 0x8000 >> i
            rows[r] = bits
        glyphs.append(rows)
    return glyphs


# =============================================================================
# Part 2: Analytical CSG/SDF vector glyph engine
# Used for:
#   - ui_font.h: uk_font (Regular) and uk_font_bold (Bold), 4-bit AA, 2 subpixel phases
#   - fonts.h:   font_8x16 and font_12x24 (1-bit crisp rasterization)
# =============================================================================

class Shape:
    """Base class for 2D analytical boolean shapes with bounding box culling."""
    __slots__ = ("bx0", "by0", "bx1", "by1")

    def contains(self, x, y):
        return False


class Rect(Shape):
    __slots__ = ()

    def __init__(self, x0, y0, x1, y1):
        self.bx0, self.bx1 = (x0, x1) if x0 <= x1 else (x1, x0)
        self.by0, self.by1 = (y0, y1) if y0 <= y1 else (y1, y0)

    def contains(self, x, y):
        return self.bx0 <= x <= self.bx1 and self.by0 <= y <= self.by1


class Ellipse(Shape):
    __slots__ = ("cx", "cy", "inv_rx", "inv_ry")

    def __init__(self, cx, cy, rx, ry):
        self.cx = cx
        self.cy = cy
        self.inv_rx = 1.0 / rx if rx > 1e-9 else 1e9
        self.inv_ry = 1.0 / ry if ry > 1e-9 else 1e9
        self.bx0 = cx - rx
        self.by0 = cy - ry
        self.bx1 = cx + rx
        self.by1 = cy + ry

    def contains(self, x, y):
        dx = (x - self.cx) * self.inv_rx
        dy = (y - self.cy) * self.inv_ry
        return dx * dx + dy * dy <= 1.0


def _in_rrect(x, y, x0, y0, x1, y1, rxl, rxr, ryt, ryb):
    if x < x0 or x > x1 or y < y0 or y > y1:
        return False
    # Top-left
    if rxl > 1e-6 and ryt > 1e-6 and x < x0 + rxl and y < y0 + ryt:
        dx = (x - (x0 + rxl)) / rxl
        dy = (y - (y0 + ryt)) / ryt
        return dx * dx + dy * dy <= 1.0
    # Top-right
    if rxr > 1e-6 and ryt > 1e-6 and x > x1 - rxr and y < y0 + ryt:
        dx = (x - (x1 - rxr)) / rxr
        dy = (y - (y0 + ryt)) / ryt
        return dx * dx + dy * dy <= 1.0
    # Bottom-left
    if rxl > 1e-6 and ryb > 1e-6 and x < x0 + rxl and y > y1 - ryb:
        dx = (x - (x0 + rxl)) / rxl
        dy = (y - (y1 - ryb)) / ryb
        return dx * dx + dy * dy <= 1.0
    # Bottom-right
    if rxr > 1e-6 and ryb > 1e-6 and x > x1 - rxr and y > y1 - ryb:
        dx = (x - (x1 - rxr)) / rxr
        dy = (y - (y1 - ryb)) / ryb
        return dx * dx + dy * dy <= 1.0
    return True


class RRectRing(Shape):
    """Outer-bounded rounded rectangle ring with exact stroke thicknesses (sv, sh) and optional cutout boxes."""
    __slots__ = (
        "x0", "y0", "x1", "y1",
        "rxl", "rxr", "ryt", "ryb",
        "ix0", "iy0", "ix1", "iy1",
        "irxl", "irxr", "iryt", "iryb",
        "has_hole", "cuts",
    )

    def __init__(self, x0, y0, x1, y1, radii, sv, sh, cuts=None):
        self.x0, self.y0, self.x1, self.y1 = x0, y0, x1, y1
        self.bx0, self.by0, self.bx1, self.by1 = x0, y0, x1, y1
        if isinstance(radii, (int, float)):
            rxl = rxr = ryt = ryb = float(radii)
        elif len(radii) == 2:
            rxl = rxr = float(radii[0])
            ryt = ryb = float(radii[1])
        else:
            rxl, rxr, ryt, ryb = [float(v) for v in radii]
        w = x1 - x0
        h = y1 - y0
        rxl = min(rxl, w * 0.5)
        rxr = min(rxr, w * 0.5)
        ryt = min(ryt, h * 0.5)
        ryb = min(ryb, h * 0.5)
        self.rxl, self.rxr, self.ryt, self.ryb = rxl, rxr, ryt, ryb
        self.ix0 = x0 + sv
        self.iy0 = y0 + sh
        self.ix1 = x1 - sv
        self.iy1 = y1 - sh
        self.has_hole = self.ix0 < self.ix1 and self.iy0 < self.iy1
        self.irxl = max(0.0, rxl - sv)
        self.irxr = max(0.0, rxr - sv)
        self.iryt = max(0.0, ryt - sh)
        self.iryb = max(0.0, ryb - sh)
        self.cuts = cuts or ()

    def contains(self, x, y):
        if not _in_rrect(x, y, self.x0, self.y0, self.x1, self.y1, self.rxl, self.rxr, self.ryt, self.ryb):
            return False
        if self.has_hole and _in_rrect(
            x, y, self.ix0, self.iy0, self.ix1, self.iy1, self.irxl, self.irxr, self.iryt, self.iryb
        ):
            return False
        for cx0, cy0, cx1, cy1 in self.cuts:
            if cx0 <= x <= cx1 and cy0 <= y <= cy1:
                return False
        return True


class Seg(Shape):
    """Anisotropic line segment with optional flush clipping box and optional endpoint extension."""
    __slots__ = ("sx0", "sy0", "sdx", "sdy", "slen2", "inv_rx", "inv_ry", "clip")

    def __init__(self, x0, y0, x1, y1, sv, sh, clip=None, extend=0.0):
        dx = x1 - x0
        dy = y1 - y0
        length = math.hypot(dx, dy)
        if extend > 0.0 and length > 1e-9:
            ux, uy = dx / length, dy / length
            x0 -= ux * extend
            y0 -= uy * extend
            x1 += ux * extend
            y1 += uy * extend
        rx = max(sv * 0.5, 1e-6)
        ry = max(sh * 0.5, 1e-6)
        self.inv_rx = 1.0 / rx
        self.inv_ry = 1.0 / ry
        self.sx0 = x0 * self.inv_rx
        self.sy0 = y0 * self.inv_ry
        self.sdx = (x1 - x0) * self.inv_rx
        self.sdy = (y1 - y0) * self.inv_ry
        self.slen2 = self.sdx * self.sdx + self.sdy * self.sdy
        self.clip = clip
        bx0 = min(x0, x1) - rx
        by0 = min(y0, y1) - ry
        bx1 = max(x0, x1) + rx
        by1 = max(y0, y1) + ry
        if clip is not None:
            bx0 = max(bx0, clip[0])
            by0 = max(by0, clip[1])
            bx1 = min(bx1, clip[2])
            by1 = min(by1, clip[3])
        self.bx0, self.by0, self.bx1, self.by1 = bx0, by0, bx1, by1

    def contains(self, x, y):
        if self.clip is not None:
            if not (self.clip[0] <= x <= self.clip[2] and self.clip[1] <= y <= self.clip[3]):
                return False
        px = x * self.inv_rx - self.sx0
        py = y * self.inv_ry - self.sy0
        if self.slen2 <= 1e-12:
            return px * px + py * py <= 1.0
        t = (px * self.sdx + py * self.sdy) / self.slen2
        if t < 0.0:
            t = 0.0
        elif t > 1.0:
            t = 1.0
        ex = px - t * self.sdx
        ey = py - t * self.sdy
        return ex * ex + ey * ey <= 1.0


class GlyphBuilder:
    """Metric-aware builder for a single glyph in outer-box coordinates."""

    def __init__(self, L, R, T, B, XT, DESC, sv, sh, is_bold=False):
        self.L = L
        self.R = R
        self.W = R - L
        self.CX = 0.5 * (L + R)
        self.T = T
        self.B = B
        self.H = B - T
        self.MID = 0.5 * (T + B)
        self.XT = XT
        self.XH = B - XT
        self.XMID = 0.5 * (XT + B)
        self.DESC = DESC
        self.sv = sv
        self.sh = sh
        self.is_bold = is_bold
        self.shapes = []

    def add(self, shape):
        self.shapes.append(shape)
        return shape

    def rect(self, x0, y0, x1, y1):
        return self.add(Rect(x0, y0, x1, y1))

    def vbar(self, xc, y0, y1, scale=1.0):
        hw = 0.5 * self.sv * scale
        return self.rect(xc - hw, y0, xc + hw, y1)

    def hbar(self, x0, x1, yc, scale=1.0):
        hh = 0.5 * self.sh * scale
        return self.rect(x0, yc - hh, x1, yc + hh)

    def ring(self, x0, y0, x1, y1, radii, sv_scale=1.0, sh_scale=1.0, cuts=None):
        return self.add(RRectRing(x0, y0, x1, y1, radii, self.sv * sv_scale, self.sh * sh_scale, cuts=cuts))

    def seg(self, x0, y0, x1, y1, sv_scale=1.0, sh_scale=1.0, clip=None, extend=0.0):
        return self.add(Seg(x0, y0, x1, y1, self.sv * sv_scale, self.sh * sh_scale, clip=clip, extend=extend))

    def dot(self, cx, cy, rx=None, ry=None):
        if rx is None:
            rx = self.sv * 0.62
        if ry is None:
            ry = self.sh * 0.62
        return self.add(Ellipse(cx, cy, rx, ry))


def build_vector_glyph(code, L, R, T, B, XT, DESC, sv, sh, is_bold=False):
    """Build analytical shape list for ASCII 32..126 and UI control slots 1,2,5,6,7,8."""
    g = GlyphBuilder(L, R, T, B, XT, DESC, sv, sh, is_bold=is_bold)
    W, H, CX, MID = g.W, g.H, g.CX, g.MID
    XH, XMID = g.XH, g.XMID
    # Standard corner radii for curved capitals and lowercase
    rx = min(W * 0.38, H * 0.24)
    ry = min(H * 0.26, W * 0.44)
    rx_b = min(W * 0.34, H * 0.22)
    ry_b = min(H * 0.21, W * 0.36)
    xrx = min(W * 0.36, XH * 0.30)
    xry = min(XH * 0.30, W * 0.38)
    ext = max(sv, sh) * 1.15
    box = (L, T, R, B)

    # --- UI control symbols (slots 1, 2, 5, 6, 7, 8) ---
    if code == 1:  # UK_ELLIPSIS: three distinct dots on baseline
        r_d = min(sv * (0.46 if not is_bold else 0.36), W * 0.115)
        ry_d = min(sh * (0.62 if not is_bold else 0.56), H * 0.09)
        y_d = B - ry_d
        xs = (L + r_d, CX, R - r_d)
        for xd in xs:
            g.rect(xd - r_d, y_d - ry_d, xd + r_d, y_d + ry_d)
        return g.shapes

    if code == 2:  # UK_DOT: centered middle dot
        rx_d = sv * (0.82 if not is_bold else 0.70)
        ry_d = sh * (0.86 if not is_bold else 0.76)
        g.dot(CX, MID, rx_d, ry_d)
        return g.shapes

    if code == 5:  # UK_ARROW_L (<-)
        x0, x1 = L - 0.02 * W, R + 0.02 * W
        head = W * 0.42
        g.hbar(x0 + sv * 0.35, x1, MID, scale=0.95)
        g.seg(x0 + sv * 0.35, MID, x0 + head, MID - H * 0.26, 0.90, 0.90)
        g.seg(x0 + sv * 0.35, MID, x0 + head, MID + H * 0.26, 0.90, 0.90)
        return g.shapes

    if code == 6:  # UK_ARROW_U (^)
        y0, y1 = T + H * 0.04, B - H * 0.04
        head_y = y0 + H * 0.30
        g.vbar(CX, y0 + sh * 0.35, y1, scale=0.95)
        g.seg(CX, y0 + sh * 0.35, L + W * 0.08, head_y, 0.90, 0.90)
        g.seg(CX, y0 + sh * 0.35, R - W * 0.08, head_y, 0.90, 0.90)
        return g.shapes

    if code == 7:  # UK_ARROW_R (->)
        x0, x1 = L - 0.02 * W, R + 0.02 * W
        head = W * 0.42
        g.hbar(x0, x1 - sv * 0.35, MID, scale=0.95)
        g.seg(x1 - sv * 0.35, MID, x1 - head, MID - H * 0.26, 0.90, 0.90)
        g.seg(x1 - sv * 0.35, MID, x1 - head, MID + H * 0.26, 0.90, 0.90)
        return g.shapes

    if code == 8:  # UK_ARROW_D (v)
        y0, y1 = T + H * 0.04, B - H * 0.04
        head_y = y1 - H * 0.30
        g.vbar(CX, y0, y1 - sh * 0.35, scale=0.95)
        g.seg(CX, y1 - sh * 0.35, L + W * 0.08, head_y, 0.90, 0.90)
        g.seg(CX, y1 - sh * 0.35, R - W * 0.08, head_y, 0.90, 0.90)
        return g.shapes

    if code == 32:  # ' '
        return g.shapes

    # --- Punctuation & Symbols (33..47) ---
    if code == 33:  # !
        g.vbar(CX, T, B - sh * 2.1)
        g.rect(CX - sv * 0.52, B - sh * 1.12, CX + sv * 0.52, B)
    elif code == 34:  # "
        dx = W * (0.22 if is_bold else 0.18)
        qs = 0.78 if is_bold else 0.96
        g.vbar(CX - dx, T, T + H * 0.34, scale=qs)
        g.vbar(CX + dx, T, T + H * 0.34, scale=qs)
    elif code == 35:  # #
        dx = W * 0.20
        dy = H * 0.16
        hs = 0.76 if is_bold else 0.95
        g.vbar(CX - dx, T + H * 0.04, B - H * 0.04, scale=hs)
        g.vbar(CX + dx, T + H * 0.04, B - H * 0.04, scale=hs)
        g.hbar(L - W * 0.02, R + W * 0.02, MID - dy, scale=hs)
        g.hbar(L - W * 0.02, R + W * 0.02, MID + dy, scale=hs)
    elif code == 36:  # $
        st = T + H * 0.08
        sb = B - H * 0.08
        sm = 0.5 * (st + sb)
        srx, sry = rx * 0.88, (sb - st) * 0.22
        ss = 0.86 if is_bold else 0.96
        g.ring(L, st, R, sm + sh * 0.48, (srx, sry), ss, ss, cuts=[(CX, st + sh * 1.25, R + 1, sm - sh * 0.48)])
        g.ring(L, sm - sh * 0.48, R, sb, (srx, sry), ss, ss, cuts=[(L - 1, sm + sh * 0.48, CX, sb - sh * 1.25)])
        g.vbar(CX, T - H * 0.06, B + H * 0.08, scale=0.78 if is_bold else 0.95)
    elif code == 37:  # %
        r = min(W * 0.25, H * 0.21)
        ps = 0.68 if is_bold else 0.88
        g.ring(L, T, L + 2 * r, T + 2 * r, r, ps, ps)
        g.ring(R - 2 * r, B - 2 * r, R, B, r, ps, ps)
        g.seg(R - sv * 0.45, T, L + sv * 0.45, B, 0.82 if is_bold else 0.94, 0.82 if is_bold else 0.94,
              clip=box, extend=ext)
    elif code == 38:  # &
        top_r = W * 0.36
        top_b = MID - sh * 0.05
        as_ = 0.82 if is_bold else 0.94
        g.ring(L + W * 0.05, T, R - W * 0.10, top_b + sh * 0.35, (top_r, (top_b - T) * 0.45), as_, as_)
        g.ring(L, MID - sh * 0.35, R - W * 0.08, B, (rx * 0.9, ry * 0.85), as_, as_,
               cuts=[(CX + W * 0.14, MID - sh * 0.35, R + 1, MID + H * 0.18)])
        g.seg(L + W * 0.26, MID - sh * 0.15, R - sv * 0.35, B, as_, as_, clip=box, extend=ext * 0.5)
    elif code == 39:  # '
        g.vbar(CX, T, T + H * 0.34, scale=0.95 if is_bold else 1.0)
    elif code == 40:  # (
        y0, y1 = T - H * 0.05, B + H * 0.12
        g.ring(L + W * 0.24, y0, R + W * 0.32, y1, (W * 0.52, (y1 - y0) * 0.42), 0.95, 0.95,
               cuts=[(R - W * 0.16, y0 - 1, R + W, y1 + 1)])
    elif code == 41:  # )
        y0, y1 = T - H * 0.05, B + H * 0.12
        g.ring(L - W * 0.32, y0, R - W * 0.24, y1, (W * 0.52, (y1 - y0) * 0.42), 0.95, 0.95,
               cuts=[(L - W, y0 - 1, L + W * 0.16, y1 + 1)])
    elif code == 42:  # *
        cy = T + H * 0.36
        rad_x = W * 0.38
        rad_y = H * 0.24
        g.vbar(CX, cy - rad_y, cy + rad_y, scale=0.86)
        g.seg(CX - rad_x, cy - rad_y * 0.52, CX + rad_x, cy + rad_y * 0.52, 0.84, 0.84)
        g.seg(CX - rad_x, cy + rad_y * 0.52, CX + rad_x, cy - rad_y * 0.52, 0.84, 0.84)
    elif code == 43:  # +
        arm = min(W * 0.44, H * 0.28)
        g.hbar(CX - arm, CX + arm, MID)
        g.vbar(CX, MID - arm, MID + arm)
    elif code == 44:  # ,
        w_d = sv * 0.55
        g.rect(CX - w_d, B - sh * 1.15, CX + w_d, B)
        g.seg(CX + w_d * 0.25, B - sh * 0.3, CX - sv * 0.55, B + H * 0.20, 0.85, 0.85)
    elif code == 45:  # -
        g.hbar(L + W * 0.10, R - W * 0.10, MID)
    elif code == 46:  # .
        w_d = sv * 0.58
        g.rect(CX - w_d, B - sh * 1.15, CX + w_d, B)
    elif code == 47:  # /
        g.seg(R - sv * 0.35, T - H * 0.04, L + sv * 0.35, B + H * 0.08, 0.92, 0.92,
              clip=(L, T - H * 0.04, R, B + H * 0.08), extend=ext)

    # --- Digits (48..57) ---
    elif code == 48:  # 0 (slashed/dotted zero: crisp center diagonal slash inside oval)
        g.ring(L, T, R, B, (rx, ry))
        g.seg(L + sv * 0.75, B - sh * 1.15, R - sv * 0.75, T + sh * 1.15, 0.72, 0.72)
    elif code == 49:  # 1
        x_stem = CX + W * 0.04
        g.vbar(x_stem, T, B)
        g.hbar(L + W * 0.08, R - W * 0.06, B - sh * 0.5)
        g.seg(x_stem - sv * 0.2, T + sh * 0.45, L + W * 0.14, T + H * 0.24, 0.92, 0.92,
              clip=(L, T, x_stem + sv * 0.5, B))
    elif code == 50:  # 2
        arch_b = MID + H * 0.08
        g.ring(L, T, R, arch_b, (rx, ry * 0.90), cuts=[(L - 1, T + H * 0.28, R - sv - 0.1, arch_b + 1),
                                                       (L - 1, MID - sh * 0.10, R + 1, arch_b + 1)])
        g.seg(R - sv * 0.48, MID - sh * 0.15, L + sv * 0.52, B - sh * 0.55, 0.95, 0.95,
              clip=(L, T + ry * 0.5, R, B - sh * 0.15), extend=ext * 0.6)
        g.rect(L, B - sh, R, B)
    elif code == 51:  # 3
        g.ring(L, T, R - W * 0.02, MID + sh * 0.5, (rx_b, ry_b),
               cuts=[(L - 1, T + H * 0.22, CX - W * 0.10, MID - sh * 0.5),
                     (L - 1, MID - sh * 0.5, CX - W * 0.18, MID + sh * 0.5)])
        g.ring(L, MID - sh * 0.5, R, B, (rx_b, ry_b),
               cuts=[(L - 1, MID + sh * 0.5, CX - W * 0.10, B - H * 0.22),
                     (L - 1, MID - sh * 0.5, CX - W * 0.18, MID + sh * 0.5)])
    elif code == 52:  # 4
        x_s = R - W * 0.22
        y_b = B - H * 0.28
        g.vbar(x_s, T, B)
        g.hbar(L, R, y_b)
        g.seg(x_s - sv * 0.15, T + sh * 0.2, L + sv * 0.45, y_b, 0.94, 0.94,
              clip=(L, T, x_s + sv * 0.5, y_b + sh * 0.5), extend=ext * 0.5)
    elif code == 53:  # 5
        g.rect(L + W * 0.04, T, R - W * 0.04, T + sh)
        g.rect(L + W * 0.04, T, L + W * 0.04 + sv, MID)
        bowl_t = MID - sh * 0.72
        g.ring(L, bowl_t, R, B, (rx, ry * 0.90),
               cuts=[(L - 1, bowl_t + sh, CX - W * 0.10, B - H * 0.22)])
    elif code == 54:  # 6
        g.ring(L, T, R, B, (rx, ry),
               cuts=[(CX + W * 0.06, T + H * 0.22, R + 1, MID - sh * 0.3)])
        g.ring(L, MID - sh * 0.70, R, B, (rx, ry * 0.85))
    elif code == 55:  # 7
        g.rect(L, T, R, T + sh)
        g.seg(R - sv * 0.52, T + sh * 0.5, L + W * 0.32, B, 0.96, 0.96,
              clip=(L, T + sh * 0.5, R, B), extend=ext)
    elif code == 56:  # 8
        g.ring(L + W * 0.04, T, R - W * 0.04, MID + sh * 0.5, (rx_b, ry_b))
        g.ring(L, MID - sh * 0.5, R, B, (rx_b, ry_b))
    elif code == 57:  # 9
        g.ring(L, T, R, B, (rx, ry),
               cuts=[(L - 1, MID + sh * 0.3, CX - W * 0.06, B - H * 0.22)])
        g.ring(L, T, R, MID + sh * 0.70, (rx, ry * 0.85))

    # --- Punctuation (58..64) ---
    elif code == 58:  # :
        w_d = sv * 0.58
        g.rect(CX - w_d, MID - H * 0.24 - sh * 0.55, CX + w_d, MID - H * 0.24 + sh * 0.55)
        g.rect(CX - w_d, B - sh * 1.15, CX + w_d, B)
    elif code == 59:  # ;
        w_d = sv * 0.58
        g.rect(CX - w_d, MID - H * 0.24 - sh * 0.55, CX + w_d, MID - H * 0.24 + sh * 0.55)
        g.rect(CX - w_d, B - sh * 1.15, CX + w_d, B)
        g.seg(CX + w_d * 0.25, B - sh * 0.3, CX - sv * 0.55, B + H * 0.20, 0.85, 0.85)
    elif code == 60:  # <
        dy = H * 0.28
        g.seg(R - W * 0.08, MID - dy, L + W * 0.08, MID, 0.94, 0.94)
        g.seg(L + W * 0.08, MID, R - W * 0.08, MID + dy, 0.94, 0.94)
    elif code == 61:  # =
        dy = H * 0.16
        g.hbar(L + W * 0.04, R - W * 0.04, MID - dy)
        g.hbar(L + W * 0.04, R - W * 0.04, MID + dy)
    elif code == 62:  # >
        dy = H * 0.28
        g.seg(L + W * 0.08, MID - dy, R - W * 0.08, MID, 0.94, 0.94)
        g.seg(R - W * 0.08, MID, L + W * 0.08, MID + dy, 0.94, 0.94)
    elif code == 63:  # ?
        g.ring(L + W * 0.02, T, R - W * 0.02, MID + sh * 0.5, (rx, ry * 0.85),
               cuts=[(L - 1, T + H * 0.25, CX - sv * 0.45, MID + sh + 1)])
        g.vbar(CX, MID - sh * 0.1, B - sh * 2.0)
        g.rect(CX - sv * 0.55, B - sh * 1.12, CX + sv * 0.55, B)
    elif code == 64:  # @
        os_ = 0.68 if is_bold else 0.80
        g.ring(L, T, R, B, (rx * 0.95, ry * 0.95), os_, os_,
               cuts=[(CX + W * 0.08, B - H * 0.26, R + 1, B - sh * 0.7)])
        ix0, iy0 = L + W * 0.24, T + H * 0.24
        ix1, iy1 = R - W * 0.20, B - H * 0.24
        is_ = 0.66 if is_bold else 0.78
        g.ring(ix0, iy0, ix1, iy1, ((ix1 - ix0) * 0.42, (iy1 - iy0) * 0.42), is_, is_)
        g.rect(ix1 - sv * is_, iy0, ix1, iy1 + sh * 0.30)

    # --- Uppercase Letters (65..90) ---
    elif code == 65:  # A
        g.seg(CX, T + sh * 0.35, L + sv * 0.50, B, 0.95, 0.95, clip=box, extend=ext)
        g.seg(CX, T + sh * 0.35, R - sv * 0.50, B, 0.95, 0.95, clip=box, extend=ext)
        g.rect(CX - sv * 0.42, T, CX + sv * 0.42, T + sh)
        y_bar = B - H * 0.31
        frac = (y_bar - T) / H
        inset = (1.0 - frac) * (W * 0.44)
        g.hbar(L + inset, R - inset, y_bar)
    elif code == 66:  # B
        g.ring(L, T, R - W * 0.06, MID + sh * 0.5, (0.0, rx_b, ry_b, ry_b))
        g.ring(L, MID - sh * 0.5, R, B, (0.0, rx_b, ry_b, ry_b))
    elif code == 67:  # C
        cut_y = H * 0.25
        g.ring(L, T, R, B, (rx, ry), cuts=[(CX + W * 0.08, T + cut_y, R + 1, B - cut_y)])
    elif code == 68:  # D
        g.ring(L, T, R, B, (0.0, rx * 1.15, ry * 1.15, ry * 1.15))
    elif code == 69:  # E
        g.rect(L, T, L + sv, B)
        g.rect(L, T, R, T + sh)
        g.hbar(L, R - W * 0.12, MID)
        g.rect(L, B - sh, R, B)
    elif code == 70:  # F
        g.rect(L, T, L + sv, B)
        g.rect(L, T, R, T + sh)
        g.hbar(L, R - W * 0.12, MID)
    elif code == 71:  # G
        cut_y = H * 0.25
        g.ring(L, T, R, B, (rx, ry), cuts=[(CX + W * 0.08, T + cut_y, R + 1, MID - sh * 0.15)])
        g.rect(R - sv, MID - sh * 0.15, R, B - ry * 0.35)
        g.rect(CX + W * 0.04, MID - sh * 0.15, R, MID + sh * 0.85)
    elif code == 72:  # H
        g.rect(L, T, L + sv, B)
        g.rect(R - sv, T, R, B)
        g.hbar(L, R, MID)
    elif code == 73:  # I
        g.vbar(CX, T, B)
        g.rect(L + W * 0.12, T, R - W * 0.12, T + sh)
        g.rect(L + W * 0.12, B - sh, R - W * 0.12, B)
    elif code == 74:  # J
        g.rect(R - sv, T, R, B - ry)
        g.rect(CX - W * 0.10, T, R, T + sh)
        g.ring(L, MID - H * 0.05, R, B, (rx, rx, 0.0, ry),
               cuts=[(L - 1, MID - H * 0.10, R - sv, B - H * 0.25)])
    elif code == 75:  # K
        g.rect(L, T, L + sv, B)
        g.seg(L + sv * 0.80, MID + H * 0.06, R - sv * 0.45, T, 0.94, 0.94, clip=box, extend=ext)
        g.seg(L + sv * 1.00, MID - H * 0.04, R - sv * 0.40, B, 0.94, 0.94, clip=box, extend=ext)
    elif code == 76:  # L
        g.rect(L, T, L + sv, B)
        g.rect(L, B - sh, R, B)
    elif code == 77:  # M
        ms = 0.80 if is_bold else 0.94
        msv = sv * ms
        g.rect(L, T, L + msv, B)
        g.rect(R - msv, T, R, B)
        g.seg(L + msv * 0.55, T + sh * 0.35, CX, B - H * 0.34, ms * 0.92, ms * 0.92, clip=box, extend=ext * 0.4)
        g.seg(R - msv * 0.55, T + sh * 0.35, CX, B - H * 0.34, ms * 0.92, ms * 0.92, clip=box, extend=ext * 0.4)
    elif code == 78:  # N
        ns = 0.90 if is_bold else 0.96
        nsv = sv * ns
        g.rect(L, T, L + nsv, B)
        g.rect(R - nsv, T, R, B)
        g.seg(L + nsv * 0.50, T + sh * 0.40, R - nsv * 0.50, B - sh * 0.40, ns * 0.95, ns * 0.95,
              clip=box, extend=ext * 0.6)
    elif code == 79:  # O
        g.ring(L, T, R, B, (rx, ry))
    elif code == 80:  # P
        g.rect(L, T, L + sv, B)
        g.ring(L, T, R, MID + sh * 0.55, (0.0, rx_b, ry_b, ry_b))
    elif code == 81:  # Q
        g.ring(L, T, R, B, (rx, ry))
        g.seg(CX + W * 0.06, B - H * 0.24, R, B + H * 0.14, 0.90, 0.90)
    elif code == 82:  # R
        g.rect(L, T, L + sv, B)
        g.ring(L, T, R - W * 0.03, MID + sh * 0.52, (0.0, rx_b, ry_b, ry_b))
        g.seg(CX + W * 0.04, MID + sh * 0.25, R - sv * 0.45, B, 0.95, 0.95,
              clip=(L, MID, R, B), extend=ext * 0.6)
    elif code == 83:  # S
        s_cut = H * 0.22
        g.ring(L, T, R, MID + sh * 0.5, (rx_b, ry_b),
               cuts=[(CX + W * 0.04, T + s_cut, R + 1, MID - sh * 0.5)])
        g.ring(L, MID - sh * 0.5, R, B, (rx_b, ry_b),
               cuts=[(L - 1, MID + sh * 0.5, CX - W * 0.04, B - s_cut)])
    elif code == 84:  # T
        g.rect(L, T, R, T + sh)
        g.vbar(CX, T, B)
    elif code == 85:  # U
        g.ring(L, T, R, B, (rx, rx, 0.0, ry), cuts=[(L + sv, T - 1, R - sv, B - ry)])
    elif code == 86:  # V
        g.seg(L + sv * 0.50, T, CX, B - sh * 0.35, 0.95, 0.95, clip=box, extend=ext)
        g.seg(R - sv * 0.50, T, CX, B - sh * 0.35, 0.95, 0.95, clip=box, extend=ext)
        g.rect(CX - sv * 0.42, B - sh, CX + sv * 0.42, B)
    elif code == 87:  # W
        ws = 0.78 if is_bold else 0.92
        wsv = sv * ws
        x_bl = L + W * 0.24
        x_br = R - W * 0.24
        g.seg(L + wsv * 0.48, T, x_bl, B - sh * 0.30, ws, ws, clip=box, extend=ext)
        g.seg(R - wsv * 0.48, T, x_br, B - sh * 0.30, ws, ws, clip=box, extend=ext)
        g.seg(x_bl, B - sh * 0.30, CX, T + H * 0.38, ws * 0.95, ws * 0.95, clip=box, extend=ext * 0.4)
        g.seg(x_br, B - sh * 0.30, CX, T + H * 0.38, ws * 0.95, ws * 0.95, clip=box, extend=ext * 0.4)
    elif code == 88:  # X
        g.seg(L + sv * 0.50, T, R - sv * 0.50, B, 0.94, 0.94, clip=box, extend=ext)
        g.seg(R - sv * 0.50, T, L + sv * 0.50, B, 0.94, 0.94, clip=box, extend=ext)
    elif code == 89:  # Y
        g.seg(L + sv * 0.50, T, CX, MID + H * 0.04, 0.94, 0.94, clip=(L, T, R, MID + sh * 0.4), extend=ext)
        g.seg(R - sv * 0.50, T, CX, MID + H * 0.04, 0.94, 0.94, clip=(L, T, R, MID + sh * 0.4), extend=ext)
        g.vbar(CX, MID - sh * 0.1, B)
    elif code == 90:  # Z
        g.rect(L, T, R, T + sh)
        g.rect(L, B - sh, R, B)
        g.seg(R - sv * 0.52, T + sh * 0.5, L + sv * 0.52, B - sh * 0.5, 0.95, 0.95,
              clip=(L, T + sh * 0.5, R, B - sh * 0.5), extend=ext)

    # --- Brackets & Symbols (91..96) ---
    elif code == 91:  # [
        y0, y1 = T - H * 0.05, B + H * 0.12
        g.rect(L + W * 0.24, y0, L + W * 0.24 + sv, y1)
        g.rect(L + W * 0.24, y0, R - W * 0.14, y0 + sh)
        g.rect(L + W * 0.24, y1 - sh, R - W * 0.14, y1)
    elif code == 92:  # \
        g.seg(L + sv * 0.35, T - H * 0.04, R - sv * 0.35, B + H * 0.08, 0.92, 0.92,
              clip=(L, T - H * 0.04, R, B + H * 0.08), extend=ext)
    elif code == 93:  # ]
        y0, y1 = T - H * 0.05, B + H * 0.12
        g.rect(R - W * 0.24 - sv, y0, R - W * 0.24, y1)
        g.rect(L + W * 0.14, y0, R - W * 0.24, y0 + sh)
        g.rect(L + W * 0.14, y1 - sh, R - W * 0.24, y1)
    elif code == 94:  # ^
        g.seg(CX, T + sh * 0.35, L + W * 0.08, T + H * 0.40, 0.92, 0.92)
        g.seg(CX, T + sh * 0.35, R - W * 0.08, T + H * 0.40, 0.92, 0.92)
    elif code == 95:  # _
        g.rect(L - W * 0.04, B + H * 0.06, R + W * 0.04, B + H * 0.06 + sh)
    elif code == 96:  # `
        g.seg(CX - W * 0.18, T, CX + W * 0.16, T + H * 0.22, 0.90, 0.90)

    # --- Lowercase Letters (97..122, used in font_8x16 and font_12x24) ---
    elif code == 97:  # a
        g.ring(L + W * 0.04, XT, R, B, (xrx, xry),
               cuts=[(L - 1, XT + XH * 0.28, R - sv, XMID - sh * 0.35)])
        g.ring(L, XMID - sh * 0.45, R, B, (xrx, xry * 0.85))
    elif code == 98:  # b
        g.rect(L, T, L + sv, B)
        g.ring(L, XT, R, B, (0.0, xrx, xry, xry))
    elif code == 99:  # c
        cut = XH * 0.26
        g.ring(L, XT, R, B, (xrx, xry), cuts=[(CX + W * 0.08, XT + cut, R + 1, B - cut)])
    elif code == 100:  # d
        g.rect(R - sv, T, R, B)
        g.ring(L, XT, R, B, (xrx, 0.0, xry, xry))
    elif code == 101:  # e
        g.ring(L, XT, R, B, (xrx, xry), cuts=[(CX + W * 0.08, XMID + sh * 0.4, R + 1, B - XH * 0.26)])
        g.hbar(L, R, XMID)
    elif code == 102:  # f
        fx = L + W * 0.36
        g.ring(fx - sv * 0.5, T, R + W * 0.10, T + H * 0.45, (xrx * 0.85, 0.0, xry * 0.85, 0.0),
               cuts=[(fx + sv * 0.5, T + sh, R + W, T + H), (R - W * 0.08, T - 1, R + W, T + H)])
        g.vbar(fx, T + xry * 0.5, B)
        g.hbar(L + W * 0.06, R - W * 0.10, XT + sh * 0.5)
    elif code == 103:  # g
        g.ring(L, XT, R, B, (xrx, 0.0, xry, xry))
        g.rect(R - sv, XT, R, DESC - xry * 0.5)
        g.ring(L, B - XH * 0.35, R, DESC, (xrx, xrx, 0.0, xry * 0.9),
               cuts=[(L - 1, B - XH * 0.4, R - sv, DESC - sh * 1.4)])
    elif code == 104:  # h
        g.rect(L, T, L + sv, B)
        g.ring(L, XT, R, B, (0.0, xrx, xry, 0.0), cuts=[(L + sv, XT + xry, R - sv, B + 1)])
    elif code == 105:  # i
        g.vbar(CX, XT, B)
        g.rect(L + W * 0.14, XT, CX + sv * 0.5, XT + sh)
        g.rect(L + W * 0.14, B - sh, R - W * 0.14, B)
        g.rect(CX - sv * 0.52, T, CX + sv * 0.52, T + sh * 1.05)
    elif code == 106:  # j
        jx = CX + W * 0.12
        g.vbar(jx, XT, DESC - xry * 0.6)
        g.rect(L + W * 0.16, XT, jx + sv * 0.5, XT + sh)
        g.ring(L, B - XH * 0.2, jx + sv * 0.5, DESC, (xrx, xrx, 0.0, xry * 0.9),
               cuts=[(L - 1, B - XH * 0.3, jx - sv * 0.5, DESC - sh * 1.3)])
        g.rect(jx - sv * 0.52, T, jx + sv * 0.52, T + sh * 1.05)
    elif code == 107:  # k
        g.rect(L, T, L + sv, B)
        g.seg(L + sv * 0.80, XMID + XH * 0.12, R - sv * 0.45, XT, 0.94, 0.94, clip=(L, XT, R, B), extend=ext)
        g.seg(L + sv * 1.00, XMID - XH * 0.06, R - sv * 0.40, B, 0.94, 0.94, clip=(L, XT, R, B), extend=ext)
    elif code == 108:  # l
        g.vbar(CX, T, B)
        g.rect(L + W * 0.14, T, CX + sv * 0.5, T + sh)
        g.rect(L + W * 0.14, B - sh, R - W * 0.14, B)
    elif code == 109:  # m
        ms = 0.88 if sv >= 1.5 else 1.0
        msv = sv * ms
        mrx = min((CX - L) * 0.42, xrx * 0.72)
        mry = min(XH * 0.32, xry * 0.85)
        g.ring(L, XT, CX + msv * 0.5, B, (0.0, mrx, mry, 0.0), ms, 1.0,
               cuts=[(L + msv, XT + mry, CX - msv * 0.5, B + 1)])
        g.ring(CX - msv * 0.5, XT, R, B, (0.0, mrx, mry, 0.0), ms, 1.0,
               cuts=[(CX + msv * 0.5, XT + mry, R - msv, B + 1)])
    elif code == 110:  # n
        g.ring(L, XT, R, B, (0.0, xrx, xry, 0.0), cuts=[(L + sv, XT + xry, R - sv, B + 1)])
    elif code == 111:  # o
        g.ring(L, XT, R, B, (xrx, xry))
    elif code == 112:  # p
        g.rect(L, XT, L + sv, DESC)
        g.ring(L, XT, R, B, (0.0, xrx, xry, xry))
    elif code == 113:  # q
        g.rect(R - sv, XT, R, DESC)
        g.ring(L, XT, R, B, (xrx, 0.0, xry, xry))
    elif code == 114:  # r
        rx_l = L + W * 0.08
        g.rect(rx_l, XT, rx_l + sv, B)
        g.ring(rx_l, XT, R, XT + XH * 0.65, (0.0, xrx, xry, 0.0),
               cuts=[(rx_l + sv, XT + sh * 1.4, R + 1, XT + XH), (R - sv * 0.1, XT + xry * 0.7, R + 1, XT + XH)])
    elif code == 115:  # s
        s_cut = XH * 0.24
        g.ring(L, XT, R, XMID + sh * 0.5, (xrx * 0.9, xry * 0.8),
               cuts=[(CX + W * 0.05, XT + s_cut, R + 1, XMID - sh * 0.5)])
        g.ring(L, XMID - sh * 0.5, R, B, (xrx * 0.9, xry * 0.8),
               cuts=[(L - 1, XMID + sh * 0.5, CX - W * 0.05, B - s_cut)])
    elif code == 116:  # t
        tx = L + W * 0.36
        g.vbar(tx, T + H * 0.08, B - xry * 0.5)
        g.hbar(L + W * 0.08, R - W * 0.08, XT + sh * 0.5)
        g.ring(tx - sv * 0.5, B - XH * 0.45, R, B, (xrx * 0.8, 0.0, 0.0, xry * 0.8),
               cuts=[(tx + sv * 0.5, B - XH, R + 1, B - sh)])
    elif code == 117:  # u
        g.ring(L, XT, R, B, (xrx, 0.0, 0.0, xry), cuts=[(L + sv, XT - 1, R - sv, B - xry)])
    elif code == 118:  # v
        g.seg(L + sv * 0.50, XT, CX, B - sh * 0.35, 0.95, 0.95, clip=(L, XT, R, B), extend=ext)
        g.seg(R - sv * 0.50, XT, CX, B - sh * 0.35, 0.95, 0.95, clip=(L, XT, R, B), extend=ext)
        g.rect(CX - sv * 0.50, B - sh, CX + sv * 0.50, B)
    elif code == 119:  # w
        ws = 0.86
        wsv = sv * ws
        x_bl = L + W * 0.24
        x_br = R - W * 0.24
        g.seg(L + wsv * 0.48, XT, x_bl, B - sh * 0.30, ws, ws, clip=(L, XT, R, B), extend=ext)
        g.seg(R - wsv * 0.48, XT, x_br, B - sh * 0.30, ws, ws, clip=(L, XT, R, B), extend=ext)
        g.seg(x_bl, B - sh * 0.30, CX, XT + XH * 0.32, ws * 0.95, ws * 0.95, clip=(L, XT, R, B), extend=ext * 0.4)
        g.seg(x_br, B - sh * 0.30, CX, XT + XH * 0.32, ws * 0.95, ws * 0.95, clip=(L, XT, R, B), extend=ext * 0.4)
    elif code == 120:  # x
        g.seg(L + sv * 0.50, XT, R - sv * 0.50, B, 0.94, 0.94, clip=(L, XT, R, B), extend=ext)
        g.seg(R - sv * 0.50, XT, L + sv * 0.50, B, 0.94, 0.94, clip=(L, XT, R, B), extend=ext)
    elif code == 121:  # y
        g.seg(L + sv * 0.50, XT, CX, B - sh * 0.35, 0.94, 0.94, clip=(L, XT, R, B), extend=ext)
        g.seg(R - sv * 0.50, XT, L + W * 0.22, DESC, 0.94, 0.94, clip=(L, XT, R, DESC), extend=ext)
    elif code == 122:  # z
        g.rect(L, XT, R, XT + sh)
        g.rect(L, B - sh, R, B)
        g.seg(R - sv * 0.52, XT + sh * 0.5, L + sv * 0.52, B - sh * 0.5, 0.95, 0.95,
              clip=(L, XT + sh * 0.5, R, B - sh * 0.5), extend=ext)

    # --- Braces & Symbols (123..126) ---
    elif code == 123:  # {
        y0, y1 = T - H * 0.05, B + H * 0.12
        ym = 0.5 * (y0 + y1)
        bx = CX + W * 0.02
        g.vbar(bx, y0 + sh * 0.7, ym - sh * 0.4, scale=0.92)
        g.vbar(bx, ym + sh * 0.4, y1 - sh * 0.7, scale=0.92)
        g.rect(bx - sv * 0.46, y0, R - W * 0.08, y0 + sh)
        g.rect(bx - sv * 0.46, y1 - sh, R - W * 0.08, y1)
        g.hbar(L + W * 0.08, bx + sv * 0.2, ym, scale=0.95)
    elif code == 124:  # |
        g.vbar(CX, T - H * 0.06, B + H * 0.14)
    elif code == 125:  # }
        y0, y1 = T - H * 0.05, B + H * 0.12
        ym = 0.5 * (y0 + y1)
        bx = CX - W * 0.02
        g.vbar(bx, y0 + sh * 0.7, ym - sh * 0.4, scale=0.92)
        g.vbar(bx, ym + sh * 0.4, y1 - sh * 0.7, scale=0.92)
        g.rect(L + W * 0.08, y0, bx + sv * 0.46, y0 + sh)
        g.rect(L + W * 0.08, y1 - sh, bx + sv * 0.46, y1)
        g.hbar(bx - sv * 0.2, R - W * 0.08, ym, scale=0.95)
    elif code == 126:  # ~
        amp = H * 0.09
        pts = [
            (L + W * 0.04, MID + amp),
            (L + W * 0.30, MID - amp),
            (R - W * 0.30, MID + amp),
            (R - W * 0.04, MID - amp),
        ]
        for (x0, y0), (x1, y1) in zip(pts, pts[1:]):
            g.seg(x0, y0, x1, y1, 0.90, 0.90)

    return g.shapes


def rasterize_mono_1bit(shapes, w, h, samples=3):
    """Rasterize analytical shapes into a 1-bit bitmap of w x h (list of h uint16_t rows, MSB = col 0)."""
    rows = [0] * h
    if not shapes:
        return rows
    # Precompute sample offsets in [0, 1)
    step = 1.0 / samples
    offs = [(i + 0.5) * step for i in range(samples)]
    thresh = (samples * samples + 1) // 2
    for j in range(h):
        # Quick y-cull
        y_shapes = [s for s in shapes if s.by0 <= j + 1.0 and s.by1 >= j]
        if not y_shapes:
            continue
        bits = 0
        for i in range(w):
            xy_shapes = [s for s in y_shapes if s.bx0 <= i + 1.0 and s.bx1 >= i]
            if not xy_shapes:
                continue
            hits = 0
            for oy in offs:
                py = j + oy
                for ox in offs:
                    px = i + ox
                    for s in xy_shapes:
                        if s.contains(px, py):
                            hits += 1
                            break
            if hits >= thresh:
                bits |= 0x8000 >> i
        rows[j] = bits
    return rows


def rasterize_aa4(shapes, dx=0.0, samples=10):
    """Rasterize analytical shapes shifted horizontally by +dx into a trimmed 4-bit alpha bitmap.

    Returns (gx, gy, gw, gh, packed_bytes).
    Packed format: low nibble = even x, high nibble = odd x, bpr = (gw + 1) // 2.
    """
    if not shapes:
        return 0, 0, 0, 0, b""
    min_x = min(s.bx0 for s in shapes) + dx
    max_x = max(s.bx1 for s in shapes) + dx
    min_y = min(s.by0 for s in shapes)
    max_y = max(s.by1 for s in shapes)
    x0 = int(math.floor(min_x))
    x1 = int(math.ceil(max_x))
    y0 = int(math.floor(min_y))
    y1 = int(math.ceil(max_y))
    if x1 <= x0 or y1 <= y0:
        return 0, 0, 0, 0, b""

    step = 1.0 / samples
    offs = [(i + 0.5) * step for i in range(samples)]
    denom = float(samples * samples)
    grid = []
    for py in range(y0, y1):
        y_shapes = [s for s in shapes if s.by0 <= py + 1.0 and s.by1 >= py]
        row = [0] * (x1 - x0)
        if y_shapes:
            for ix, px in enumerate(range(x0, x1)):
                sx_lo = px - dx
                sx_hi = px + 1.0 - dx
                xy_shapes = [s for s in y_shapes if s.bx0 <= sx_hi and s.bx1 >= sx_lo]
                if not xy_shapes:
                    continue
                hits = 0
                for oy in offs:
                    qy = py + oy
                    for ox in offs:
                        qx = sx_lo + ox
                        for s in xy_shapes:
                            if s.contains(qx, qy):
                                hits += 1
                                break
                if hits:
                    cov = hits / denom
                    # Quantize coverage to 4-bit alpha 0..15
                    a = int(round(cov * 15.0))
                    if a > 15:
                        a = 15
                    row[ix] = a
        grid.append(row)

    # Trim empty outer rows and columns
    top = 0
    bot = len(grid)
    while top < bot and not any(grid[top]):
        top += 1
    while bot > top and not any(grid[bot - 1]):
        bot -= 1
    if top >= bot:
        return 0, 0, 0, 0, b""
    left = x1 - x0
    right = 0
    for r in range(top, bot):
        row = grid[r]
        for c, v in enumerate(row):
            if v:
                if c < left:
                    left = c
                if c + 1 > right:
                    right = c + 1
    gw = right - left
    gh = bot - top
    gx = x0 + left
    gy = y0 + top

    bpr = (gw + 1) // 2
    out = bytearray(gh * bpr)
    for j in range(gh):
        row = grid[top + j]
        base = j * bpr
        for i in range(gw):
            a = row[left + i]
            if a:
                if i & 1:
                    out[base + (i >> 1)] |= a << 4
                else:
                    out[base + (i >> 1)] |= a
    return gx, gy, gw, gh, bytes(out)


def build_bitmap_font_8x16():
    """Generate 95 crisp 8x16 glyphs (ASCII 32..126)."""
    # 7x11 cap box: cols 0..6 (L=0.0, R=7.0), rows 2..12 (T=2.0, B=13.0), x-height rows 5..12, descenders to 15.0
    # Slightly over-1.0 stroke ensures thin stems never drop out under 1-bit thresholding.
    glyphs = []
    for code in range(32, 127):
        shapes = build_vector_glyph(code, L=0.0, R=7.0, T=2.0, B=13.0, XT=5.0, DESC=15.0, sv=1.12, sh=1.08)
        glyphs.append(rasterize_mono_1bit(shapes, 8, 16, samples=3))
    return glyphs


def build_bitmap_font_12x24():
    """Generate 95 crisp 12x24 glyphs (ASCII 32..126)."""
    # 10x16 cap box: cols 1..10 (L=1.0, R=11.0), rows 3..18 (T=3.0, B=19.0), x-height rows 7..18, descenders to 22.0
    glyphs = []
    for code in range(32, 127):
        shapes = build_vector_glyph(code, L=1.0, R=11.0, T=3.0, B=19.0, XT=7.0, DESC=22.0, sv=2.0, sh=2.0)
        glyphs.append(rasterize_mono_1bit(shapes, 12, 24, samples=3))
    return glyphs


def build_uk_font(is_bold):
    """Build uk_font (Regular) or uk_font_bold (Bold) tables."""
    # Advance: 416 = 6.50 px (exact alignment with phases=2: 0.0 and 0.5 px, zero rounding jitter)
    # Cap height: 9 px above baseline (T = -9.0, B = 0.0 -> pixel rows -9..-1)
    # Centered at CX = 3.25 in [0.0, 6.50]
    advance = 416
    phases = 2
    if not is_bold:
        L, R = 0.70, 5.80   # 5.10 px ink width, 1.40 px inter-letter gap
        sv, sh = 1.12, 1.00
    else:
        L, R = 0.50, 6.00   # 5.50 px ink width, 1.00 px inter-letter gap
        sv, sh = 1.66, 1.38
    T, B = -9.0, 0.0
    XT, DESC = -6.0, 2.0

    active_codes = [1, 2, 5, 6, 7, 8] + list(range(32, 97)) + list(range(123, 127))
    glyphs = [(0, 0, 0, 0, 0)] * (128 * phases)
    bits_blob = bytearray()
    dedup = {}

    for code in active_codes:
        shapes = build_vector_glyph(code, L=L, R=R, T=T, B=B, XT=XT, DESC=DESC, sv=sv, sh=sh, is_bold=is_bold)
        for ph in range(phases):
            dx = ph * 0.5
            gx, gy, gw, gh, packed = rasterize_aa4(shapes, dx=dx, samples=10)
            if gw == 0 or gh == 0:
                glyphs[code * phases + ph] = (0, 0, 0, 0, 0)
            else:
                off = dedup.get(packed)
                if off is None:
                    off = len(bits_blob)
                    bits_blob.extend(packed)
                    dedup[packed] = off
                assert off <= 0xFFFF, f"bits offset overflow: {off}"
                assert -128 <= gx <= 127 and -128 <= gy <= 127, (code, ph, gx, gy)
                assert 0 <= gw <= 255 and 0 <= gh <= 255, (code, ph, gw, gh)
                glyphs[code * phases + ph] = (off, gx, gy, gw, gh)

    # Map lowercase a-z (97..122) to uppercase A-Z (65..90) glyph descriptors (zero extra bitmap bytes)
    for c in range(97, 123):
        uc = c - 32
        for ph in range(phases):
            glyphs[c * phases + ph] = glyphs[uc * phases + ph]

    adv_table = [0] * 128
    for c in list(range(1, 9)) + list(range(32, 127)):
        adv_table[c] = advance

    return glyphs, bytes(bits_blob), adv_table


# =============================================================================
# C Header Emitters
# =============================================================================

def format_fonts_h():
    f6 = build_6x12_glyphs()
    f8 = build_bitmap_font_8x16()
    f12 = build_bitmap_font_12x24()

    # Map 0..255 -> index in 0..94 (space=0, '?'=31)
    qmark = ord("?") - 32
    fmap = [qmark] * 256
    for c in range(32, 127):
        fmap[c] = c - 32
    fmap[0xA0] = 0          # NBSP -> space
    fmap[0xC9] = ord("E") - 32
    fmap[0xE9] = ord("e") - 32

    lines = [
        "/* Written from scratch for NDSpire's draw.h glyph format (generated by tools/gen_fonts.py). */",
        "#ifndef APP_FONTS_H",
        "#define APP_FONTS_H",
        "#include <stdint.h>",
        "",
        "struct Font {",
        "    int w, h;",
        "    const uint16_t *rows;",
        "    const uint8_t *map;",
        "};",
        "",
        "extern const struct Font font_6x12, font_8x16, font_12x24;",
        "",
        "#ifdef FONTS_DATA",
        "",
        "static const uint8_t font_ascii_map[256] = {",
    ]
    for i in range(0, 256, 16):
        chunk = ", ".join(f"{v:2d}" for v in fmap[i : i + 16])
        lines.append(f"    {chunk},")
    lines.append("};")
    lines.append("")

    for name, w, h, glyphs in (
        ("font_6x12", 6, 12, f6),
        ("font_8x16", 8, 16, f8),
        ("font_12x24", 12, 24, f12),
    ):
        total = len(glyphs) * h
        lines.append(f"static const uint16_t {name}_rows[{total}] = {{")
        for idx, rows in enumerate(glyphs):
            ch = chr(32 + idx)
            label = "SP" if idx == 0 else ("\\/" if ch == "/" else ch)
            if ch == "*":
                label = "STAR"
            vals = ", ".join(f"0x{r:04X}u" for r in rows)
            lines.append(f"    {vals}, /* {32 + idx:3d} {label} */")
        lines.append("};")
        lines.append(f"const struct Font {name} = {{ {w}, {h}, {name}_rows, font_ascii_map }};")
        lines.append("")

    lines.append("#endif /* FONTS_DATA */")
    lines.append("#endif /* APP_FONTS_H */")
    lines.append("")
    return "\n".join(lines)


def _emit_uk_face(lines, sym, glyphs, bits_blob, adv_table):
    lines.append(f"static const struct uk_glyph {sym}_glyphs[256] = {{")
    for i in range(0, 256, 4):
        parts = [f"{{{b:4d},{x:3d},{y:3d},{w:2d},{h:2d}}}" for (b, x, y, w, h) in glyphs[i : i + 4]]
        lines.append("    " + ", ".join(parts) + ",")
    lines.append("};")
    lines.append(f"static const uint8_t {sym}_bits[{len(bits_blob)}] = {{")
    for i in range(0, len(bits_blob), 16):
        chunk = ", ".join(f"0x{b:02X}" for b in bits_blob[i : i + 16])
        lines.append(f"    {chunk},")
    lines.append("};")
    lines.append(f"static const uint16_t {sym}_adv[128] = {{")
    for i in range(0, 128, 16):
        chunk = ", ".join(f"{v:3d}" for v in adv_table[i : i + 16])
        lines.append(f"    {chunk},")
    lines.append("};")
    lines.append(f"const struct uk_font {sym} = {{ {sym}_glyphs, {sym}_bits, {sym}_adv, 0, 0, 13, 4, 2 }};")
    lines.append("")


def format_ui_font_h():
    reg = build_uk_font(is_bold=False)
    bold = build_uk_font(is_bold=True)
    lines = [
        "/* Written from scratch for NDSpire's uikit.h glyph format (generated by tools/gen_fonts.py). */",
        "/* Included only by src/app/uikit.c. Strictly monospaced (6.50 px advance, 9 px cap height, 4-bit AA, 2 phases). */",
        "",
    ]
    _emit_uk_face(lines, "uk_font", *reg)
    _emit_uk_face(lines, "uk_font_bold", *bold)
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser(description="Generate NDSpire font headers.")
    ap.add_argument("--check", action="store_true", help="Verify generated headers match files on disk.")
    args = ap.parse_args()

    outputs = [
        (FONTS_H, format_fonts_h()),
        (UI_FONT_H, format_ui_font_h()),
    ]

    if args.check:
        bad = 0
        for path, want in outputs:
            try:
                with open(path, "r", encoding="utf-8") as f:
                    got = f.read()
            except OSError as e:
                print(f"MISSING: {path}: {e}", file=sys.stderr)
                bad = 1
                continue
            if got != want:
                print(f"OUT OF SYNC: {path} (run python3 tools/gen_fonts.py)", file=sys.stderr)
                bad = 1
        if bad:
            sys.exit(1)
        print("gen_fonts.py --check: OK")
        return

    for path, content in outputs:
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(content)
        print(f"wrote {os.path.relpath(path, REPO_ROOT)} ({len(content)} bytes)")


if __name__ == "__main__":
    main()
