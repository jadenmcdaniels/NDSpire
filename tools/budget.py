#!/usr/bin/env python3
"""Per-frame budget model behind docs/DESIGN.md sections 1.3 and 5.

Run: python3 tools/budget.py            (all tables)
     python3 tools/budget.py --cpu 7.0  (host instructions per guest instruction at M6)

Units: millions of host ARM instructions per DS frame on the ARM926 model.
Time: instructions x CPI / MHz, plus a fixed 0.63 ms per frame (frontend and
interrupts, pocketsnes tests/calc_speed.sh:18-20) and the output time per
shown frame. Nothing here is measured on nds4nspire yet: the NooDS columns are
measured (nds-nspire 1ee2cbf, build/speed-arm/games_bench.txt); every other
number is a target with its basis in DESIGN.md section 5. Re-run after every
milestone with the measured rows.
"""
import argparse

FRAME_MS = 560190 / 33513982 * 1000      # one DS frame: 16.715 ms
FIXED_MS = 0.63                          # per frame, shown or not
OUT_SDRAM_MS = 1.71                      # turn of a 256x192 RGB565 frame in SDRAM: 2.0 ms measured per
                                         # 256x224 shown frame (pocketsnes calc_speed.sh:20) x 49152/57344
OUT_SRAM_MS = 0.86                       # 8-line band in on-chip SRAM, turned (M7 target, not counted)

# Guest instructions per DS frame, ARM9 + ARM7 (NooDS split builds, 1ee2cbf)
GUEST = {"nsmb": 133217 + 35484, "mkds": 192385 + 42883, "plat": 164996 + 24009}

def ms(m_instr, cpi=2.58, mhz=396.0):
    return m_instr * 1e6 * cpi / (mhz * 1e6) * 1000

def rows(cpu_factor, game):
    """Subsystem rows at M6 (release). Returns (fixed_rows, render_rows) in M instr."""
    cpu = GUEST[game] * cpu_factor / 1e6
    common = {"cpu": cpu, "sched": 0.11, "div": 0.04, "spu": 0.02, "libc": 0.15,
              "mem": 0.10, "dma": 0.05, "other": 0.10}
    if game == "nsmb":
        common["div"] = 0.02
        fixed = dict(common, geom=0.13)
        render = {"2d": 1.11, "raster": 0.19, "post3d": 0.03}
    elif game == "mkds":
        fixed = dict(common, geom=0.80)
        render = {"2d": 0.40, "raster": 2.55, "post3d": 0.0}
    else:  # Platinum: 3D frame (geometry + 3D) and the other frame (2D clean, no 3D)
        fixed = dict(common)
        render = {"2d": 0.30, "raster": 1.80, "post3d": 0.15, "geom": 0.60}
    return fixed, render

def frame_ms(m, shown, out_ms, cpi=2.58, mhz=396.0):
    t = ms(m, cpi, mhz) + FIXED_MS
    if shown:
        t += out_ms * 396.0 / mhz
    return t

def report(cpu_factor, label, out_ms=OUT_SDRAM_MS, mhz=396.0, cpi=2.58, quiet=False):
    res = {}
    for g in ("nsmb", "mkds", "plat"):
        fx, rd = rows(cpu_factor, g)
        F, R = sum(fx.values()), sum(rd.values())
        if g == "plat":
            t3d = frame_ms(F + R, True, out_ms, cpi, mhz)
            tother = frame_ms(F, False, out_ms, cpi, mhz)    # 2D dirty skip: nothing drawn or flipped
            speed = 2 * FRAME_MS / (t3d + tother)
            res[g] = dict(fixed=F, render=R, t_render=t3d, t_skip=tother, speed=speed)
            if not quiet:
                print(f"  {label:10s} plat: 3D frame {F+R:.2f}M {t3d:.1f} ms, other {F:.2f}M {tother:.1f} ms,"
                      f" {t3d+tother:.1f} ms per 2 frames -> {min(speed,1)*100:.0f}% speed")
        else:
            # geometry-lite on skipped frames (MKDS only): geometry 0.80 -> 0.15
            lite = 0.65 if (g == "mkds") else 0.0
            tr = frame_ms(F + R, True, out_ms, cpi, mhz)
            ts = frame_ms(F, False, out_ms, cpi, mhz)
            tsl = frame_ms(F - lite, False, out_ms, cpi, mhz)
            res[g] = dict(fixed=F, render=R, t_render=tr, t_skip=ts, t_skip_lite=tsl)
            if not quiet:
                print(f"  {label:10s} {g}: rendered {F+R:.2f}M {tr:.1f} ms -> {min(60, 60*FRAME_MS/tr):.1f} fps"
                      f" ({min(1,FRAME_MS/tr)*100:.0f}%); skipped {F:.2f}M {ts:.1f} ms (lite {tsl:.1f})")
                for n in (1, 2, 3):
                    avg = (tr + n * (tsl if g == "mkds" else ts)) / (n + 1)
                    sp = min(1.0, FRAME_MS / avg)
                    print(f"      fs{n}: {avg:.1f} ms avg -> {sp*100:.0f}% speed, {60*sp:.1f} game fps,"
                          f" {60*sp/(n+1):.1f} shown")
                if g == "nsmb":
                    r = (FRAME_MS - ts) / (tr - ts)
                    print(f"      auto: 100% speed while rendering {min(1,r)*100:.0f}% of frames ({60*min(1,r):.0f} shown fps)")
    return res

def kernels():
    """WI-3: the per-pixel costs of section 5 re-derived from the committed kernels (tools/bench/counts.txt,
    measured by tools/bench/bench.sh under the ARM926 plugin). The design's assumptions are quoted beside them."""
    import os
    c = {}
    for l in open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "bench", "counts.txt")):
        if l.strip() and not l.startswith("#"):
            n, v = l.split()
            c[n] = int(v)
    px = 256 * 192
    per = {k: v / px for k, v in c.items() if k != "xform"}
    per["xform"] = c["xform"] / 6400
    print("Kernel counts (instructions per pixel; xform per vertex) vs the design's assumption:")
    assume = {"bg4": "5.3 (0.7 x 7 + 0.3 x 1.25)", "ext": "6.0 (0.7 x 8 + 0.3 x 1.25)", "flat": "- (untextured)",
              "tex": "18.1 (flat-colour textured)", "gour": "38.1 (Gouraud textured; kernel untextured)", "dfail": "13.1", "xform": "120-200 per vertex (all of geometry)"}
    for k in c:
        print(f"  {k:6s} {c[k]:9d} insns  {per[k]:7.2f} per {'vertex' if k == 'xform' else 'px'}   design: {assume.get(k, '-')}")
    nsmb2d = c["bg4"] + 2 * c["ext"] + 0.06e6 + 0.10e6 + 0.10e6
    print(f"  NSMB 2D row from kernels: BG1 text {c['bg4']/1e6:.2f} + 2 x ext {2*c['ext']/1e6:.2f} + OBJ 0.06 + 3D merge 0.10"
          f" + effects 0.10 = {nsmb2d/1e6:.2f}M (section 5: 1.11M)")
    goutex = per["tex"] + per["gour"] - per["flat"]      # Gouraud textured = textured + (Gouraud - flat)
    print(f"  MKDS raster mix (75K fragments): Gouraud textured {goutex:.1f} per px; "
          f"{75000*(0.5*per['tex']+0.35*goutex+0.15*per['dfail'])/1e6:.2f}M from the span kernels"
          f" (section 5: 75K x 25 = 1.9M of 2.55M)")
    print(f"  post-passes: fog {c['fog']/1e6:.2f}M, edge {c['edge']/1e6:.2f}M as full-screen scalar passes"
          " (section 5: flagged pixels only, 0.03 / 0.15)")

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cpu", type=float, default=5.7, help="host per guest instruction at M6")
    ap.add_argument("--kernels", action="store_true", help="re-derive the pixel costs from tools/bench/counts.txt")
    ap.add_argument("--fastmem", type=float, default=4.1, help="host per guest instruction at M7")
    a = ap.parse_args()
    if a.kernels:
        kernels()
        return
    print(f"DS frame {FRAME_MS:.3f} ms; 1M instructions = {ms(1):.3f} ms at CPI 2.58, 396 MHz")
    print(f"Emulation time left at 60 fps: {FRAME_MS-FIXED_MS-OUT_SDRAM_MS:.2f} ms ="
          f" {(FRAME_MS-FIXED_MS-OUT_SDRAM_MS)/ms(1):.2f}M instructions")
    print("\nM6 release, full detail (output 1.71 ms per shown frame):")
    report(a.cpu, "M6")
    print("\nM6 at CPI 2.3 and 3.2:")
    report(a.cpu, "CPI 2.3", cpi=2.3)
    report(a.cpu, "CPI 3.2", cpi=3.2)
    print(f"\nM7 fastmem ({a.fastmem} host per guest):")
    report(a.fastmem, "M7")
    print("\nM7 at 432 MHz:")
    report(a.fastmem, "M7 432", mhz=432.0)
    print("\nM6 on USB power (288 MHz):")
    report(a.cpu, "USB", mhz=288.0)

if __name__ == "__main__":
    main()
