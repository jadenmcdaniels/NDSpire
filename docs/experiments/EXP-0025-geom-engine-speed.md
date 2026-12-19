---
id: EXP-0025
title: 3D geometry engine speed, bit-identical to NooDS's Gpu3D (M6)
status: kept
area: geom
date: 2026-11-28
branch: m6/geom
bar: geometry several times cheaper, bit-identical (lists, registers, FIFO level, IRQ timing, hashes, states)
result: MKDS replay 9.10M -> 5.40M engine instructions per swap (-41%), Platinum 6.02M -> 5.21M; identical to the oracle
source: FINDINGS Part 18 (3D geometry engine); DEVNOTES "3D geometry speed"
---

## What was asked

Make the geometry engine (Gpu3D, src/noods/core/gpu/gpu_3d.cpp) several times cheaper with bit-identical output:
lists at swap, every readable register, FIFO fill level and IRQ timing, frame hashes and state files.

## How it was measured

- **Oracle**: NooDS's Gpu3D as on ba5e353, copied to src/video/geom/geom_ref.cpp/.h as `GeomRef` (side effects
  logged into a `GeomFx`). Not optimised.
- **Dual run** (`make pc GEOM=check`): every public call to both engines, compared after the call. Planted
  mutations (z off by one on 1 vertex in 512, quad-strip `crossed` on triangle strips, half-full DMA bit at 129)
  were each caught at the first affected call.
- **Replay bench** (tools/geombench): GX call streams of 4 swaps (GEOM_DUMP) replayed through Gpu3D alone under the
  ARM926 plugin (fill=118, write=6, word=6, writeback=60). Dumps: MKDS swaps 1080-1084, NSMB 3400-3404, Platinum
  3890-3894. Seconds instead of a 6-minute bench.
- Game bench: docs/BENCH.md "M6 3D geometry".

## Workload (MKDS bench window, per frame)

30,650 GXFIFO words (24,740 parameters, 5,900 command words), 13.7K commands, 7,290 vertices (3,444 VTX_16, 1,373
VTX_DIFF, 1,355 VTX_XY), 4,086 normals, 6,908 texture coordinates, 813 BEGIN_VTXS; 2,924 vertices and 1,076 polygons
reach the rasteriser. Platinum per swap: 9,073 vertices, 1,234 out (heavy clipping: intersection() numerators past
2^47 sent RecipS64 to its slow loop, 0.74M per swap). NSMB: 768 vertices, 475 out.

Start profile (ba5e353, MKDS): geom bucket 7,014,232 instructions / 55.4 model ms, plus memset 958K, memcpy 523K,
Vertex::operator* 385K, __udivmoddi4/__udivsi3 0.26M (RecipS64's 17-bit quotient always fell back to a real
division). About 1,250 instructions per submitted vertex all-in, 300 of them FIFO input.

## Steps (replay, engine instructions per swap incl. helpers; all kept, each identical to the oracle)

| step | MKDS | Platinum |
|---|---|---|
| start (NooDS) | 9.10M | - |
| runCommands without per-command copies, addVertex transform as smull/smlal rows, addPolygon without vertex copies when not culled and inside, per-light colour products precomputed | 7.67M | |
| FIFO hot members first, GXFIFO parameter word fast path (rest in writeGxFifoSlow), W = 1 as a multiply by 4096 | 6.94M | |
| clipper skips planes every vertex is inside, ping-pong buffers, no zero fill; small-quotient division for in-volume vertices with W >= 2^14; ring 1024 -> 512 entries | 5.96M | |
| texture-coordinate mode 1 inline, _Polygon copied in words, command-word fast path | 5.75M | 6.02M |
| ring position and pipe in registers; GeomRecipS64 without division | 5.50M | |
| GeomDiv32 for intersection() (one vertex in, one out) | 5.49M | 5.33M (0.74M slow division gone) |
| no memcpy calls in clipPolygonSlow (`optimize("no-tree-loop-distribute-patterns")`) | 5.40M | 5.21M |

Where MKDS's 5.40M goes after this pass: writeGxFifo 1.38M + writeGxFifoSlow 0.25M (~45 per word of FIFO
bookkeeping), runCommands 1.0M (~35 per command), addVertex 0.67M (92 per vertex), normalCmd 0.63M (153 per normal),
addPolygon 0.51M, processVertices 0.43M (fast path for 83% of vertices), clipping 0.4M. The FIFO's per-word state
keeps the input side above 1.5M; a 2.0M total needs batching that changes when GXSTAT fields move (not allowed in
this pass).

## Tried and not kept

- **A cache of lit normals**: 23% of MKDS's normals repeat within one vertex list, not enough to pay for the lookup.
  Not built.

## NooDS quirks kept (both engines)

- normalCmd `shininess[shininessLevel >> 5]` reads one past the table at level 1.0 (the low byte of viewport[0]).
- clipPolygon's `Vertex vertices[10]` overflows for a self-intersecting quad (UB in NooDS; ASan found it): both
  engines use GEOM_CLIP_MAX = 64, the only behaviour change and only where NooDS had none defined.
- addPolygon's 32-bit wrapping subtractions and int64 overflow of the cross/dot products kept.
- Zero-parameter commands in a packed word pushed and run as no-ops; GXSTAT FIFO count may be stale between batch
  ends and is not masked; loadState's buffer choice kept.
- spirits_ds draws no 3D in its scene (0 geometry calls in 1,700 frames).

Continued in EXP-0026 (geom2) and EXP-0027 (geom3).
