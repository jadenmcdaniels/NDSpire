---
id: EXP-0064
title: The span resolve (r3d7) - resolve each line's opaque spans before shading
status: dropped
area: r3d
date: 2026-12-05
branch: perf/dec05-spans
bar: 30% of Twinleaf's pixel visits saved and 8 ms off a drawing frame
result: at most 28.7% of visits saved, estimated 0.6-2.8 ms with real costs (4.5-6.8 ms with none); stopped at stage 0
source: DEVNOTES "The span resolve (r3d7): sized on the PC, stopped at stage 0"
---

## The idea

Keep the walker in polygon order, but resolve each line's spans before shading them: an opaque span of constant
depth against a segment of constant depth is one comparison for the whole overlap; lost and overwritten parts are
never visited; every other span first materialises the pending pixels it touches and then runs as today.

A span is *eligible* (its effect is "if (old > d) write (c_i, d, a_i)" with one d) when it is not translucent or
shadow, not a mask, depth test not equal, not hidden-only, `dD == 0`, and every texel it can read is opaque:
untextured, decal, a palette with no transparent entry, or every texture row in its T range opaque. Uncached
textures and W-buffered spans are not eligible.

## How it was sized

A probe in the counting builds only (inside `OCC_CALL`): per line and pixel it tracks clear / pending /
materialised, and on every kernel call of the real eager run does what the resolve would. Its simulated depth and
attribute planes were compared with the real ones after each call: 0 mismatches on all four scenes, so its
"lost" and "overwritten" counts are exact. Variants: lazy (opaque non-eligible spans read only depth), closed
form (depth slopes), holes (alpha-tested spans skip pixels whose depth already fails).

PC build, `r3dstats=1`, fast timing, per drawing frame:

| scene | visits | eligible | saved: base design | + lazy | + lazy + slopes | all three |
|---|---:|---:|---:|---:|---:|---:|
| Twinleaf (128 frames) | 126,382 | 52.0% | 14.0% | 24.7% | 26.7% | 28.7% |
| house route (184) | 76,170 | 52.3% | 13.9% | 23.9% | 28.0% | 28.1% |
| NSMB 1-1 (309) | 697 | 12.7% | 6.3% | 8.1% | 46.0% | 46.0% |
| MKDS (309) | 104,152 | 1.5% | 0.3% | 0.6% | 0.6% | 0.6% |

Twinleaf's non-eligible visits: transparent texels 29.2%, translucent 11.7%, depth slopes 7.1%.

Estimate: at most 4.5 ms off a drawing frame for the base design and 6.8 ms with all variants, charging nothing
for records, resolve and segment set-ups; with them about 0.6 ms and 2.8 ms. Bar 8 ms.

## Why it does not pay

The eligible spans are the scene's top layer: of Twinleaf's 8.4M eligible visits 7.5M pass the depth test and
only 1.4M of those are overwritten later. The overdraw is in the other half (foliage and fences with alpha-tested
textures, translucent polygons), where the texel must be read to know coverage. The resolve also adds work:
a segment shaded from its middle needs the perspective factor at its first pixel (a division) and a call;
Twinleaf has 3,849 shaded segments a drawing frame for the 2,350 eligible kernel calls they replace. Records
written in polygon order and read in line order lose texture/LUT locality (as EXP-0061 measured).

## Pitfalls for whoever comes back

- The lazy variant's "a write changes the depth" holds only for depth test less (an equal-test write may leave
  the depth word unchanged).
- Row opacity flags come from the texture's own LUT and stay valid with the pre-modulated LUT only because
  modulation by alpha 63 keeps alpha.
- A deferred span's attribute depends on pixel index; a segment cut from its middle must move its bounds too.

Kept: the probe (counting builds only).
