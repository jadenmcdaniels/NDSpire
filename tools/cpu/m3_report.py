#!/usr/bin/env python3
"""The M3 report's numbers from the block interpreter's counters (docs/CPU-M3-REPORT.md).

    make pc CPU=block STATS=1
    build/pc/nds4nspire-headless ROM FRAMES args=KEYS loadstate=STATE cpustats=OUT.stats   (one per game window)
    python3 tools/cpu/m3_report.py mkds=OUT1.stats nsmb=OUT2.stats platinum=OUT3.stats

Prints markdown tables: guest instructions per frame, instruction mix, execution-weighted register histogram (ARM and
Thumb), block lengths, halted share, loads/stores by region, indirect branches, decode/invalidation rates and the
JIT projection with DESIGN.md 2.1's emission costs. A NooDS frame is 263 lines x 2130 cycles = 560,190 ARM9 cycles
(gpu.cpp scanline events); cycles_run counts the cycles of executed instructions (ARM7 doubled, as NooDS charges)."""
import sys

FRAME_CYCLES = 263 * 2130
KINDS = ["alu", "mul", "mull", "dspmul", "qarith", "clz", "ldr", "str", "ldrd", "strd", "ldm", "stm", "swp", "b", "bl",
         "blx_imm", "bx", "blx_reg", "bl_prefix", "bl_suffix", "swi", "mrs", "msr", "mrc", "mcr", "cop", "bkpt", "undef"]
# DESIGN.md 2.1 emission costs (host instructions per guest instruction, fast paths); see the report for the notes
COST = {"alu": 1, "mul": 1, "mull": 1, "dspmul": 1, "qarith": 1, "clz": 1, "ldr": 10, "str": 11, "ldrd": 12, "strd": 12,
        "ldm": 6 + 4, "stm": 6 + 4, "swp": 22, "b": 3, "bl": 3, "blx_imm": 3, "bx": 14, "blx_reg": 14, "bl_prefix": 0,
        "bl_suffix": 3, "swi": 40, "mrs": 2, "msr": 40, "mrc": 2, "mcr": 60, "cop": 1, "bkpt": 1, "undef": 1}
REGIONS = {"0": "ITCM/BIOS7", "1": "ITCM", "2": "main RAM", "dtcm": "DTCM", "3": "WRAM", "4": "I/O", "5": "palette",
           "6": "VRAM", "7": "OAM", "F": "BIOS9/high"}


def load(path):
    d = {}
    for line in open(path):
        k, v = line.split()
        d[k] = int(v)
    return d


def main(argv):
    games = []
    for a in argv:
        name, path = a.split("=", 1)
        games.append((name, load(path)))
    out = []
    p = out.append
    p("| game | CPU | guest insns/frame | Thumb | batches/frame | insns/batch | halted | blocks entered/frame | "
      "insns/block entry | linked | decoded blocks/frame | invalidated blocks/frame |")
    p("|---|---|---|---|---|---|---|---|---|---|---|---|")
    for g, d in games:
        f = d["frames"]
        for c in ("arm9", "arm7"):
            n = d[c + ".insns"]
            be = max(1, d[c + ".blocks_entered"])
            p("| %s | %s | %d | %.1f%% | %d | %.1f | %.1f%% | %d | %.1f | %.0f%% | %.1f | %.2f |" % (
                g, c.upper(), n // f, 100.0 * d[c + ".thumb_insns"] / max(1, n), d[c + ".batches"] // f,
                n / max(1, d[c + ".batches"]), 100.0 * (1 - d[c + ".cycles_run"] / (f * FRAME_CYCLES)), be // f, n / be,
                100.0 * d[c + ".links_followed"] / be, d[c + ".blocks_decoded"] / f, d[c + ".invalidated_blocks"] / f))
    p("")
    p("Instruction mix (share of executed guest instructions; cond-failed counted in their class and apart):")
    p("")
    p("| game | CPU | " + " | ".join(["ALU", "MUL", "LDR", "STR", "LDM", "STM", "B", "BL", "BX/BLX", "other"]) + " | cond failed |")
    p("|---|---|" + "---|" * 11)
    for g, d in games:
        for c in ("arm9", "arm7"):
            n = max(1, d[c + ".insns"])
            k = lambda *names: sum(d.get(c + ".kind." + x, 0) for x in names) * 100.0 / n
            shown = ["alu", "mul", "mull", "dspmul", "qarith", "clz", "ldr", "ldrd", "str", "strd", "ldm", "stm", "b",
                     "bl", "blx_imm", "bl_prefix", "bl_suffix", "bx", "blx_reg"]
            other = 100.0 - k(*shown)
            p("| %s | %s | %.1f | %.1f | %.1f | %.1f | %.1f | %.1f | %.1f | %.1f | %.1f | %.1f | %.1f%% |" % (
                g, c.upper(), k("alu", "clz", "qarith"), k("mul", "mull", "dspmul"), k("ldr", "ldrd"), k("str", "strd"),
                k("ldm"), k("stm"), k("b"), k("bl", "blx_imm", "bl_prefix", "bl_suffix"), k("bx", "blx_reg"), other,
                100.0 * d[c + ".cond_failed"] / n))
    p("")
    p("Execution-weighted register references (an instruction reading or writing a register counts once for it), "
      "share of all references, both CPUs of the three windows summed, per instruction set:")
    p("")
    for mode in ("arm", "thumb"):
        tot = [0] * 16
        for g, d in games:
            for c in ("arm9", "arm7"):
                for r in range(16):
                    tot[r] += d.get("%s.reg.%s.r%d" % (c, mode, r), 0)
        s = max(1, sum(tot))
        order = sorted(range(16), key=lambda r: -tot[r])
        p("- %s: " % mode.upper() + ", ".join("r%d %.1f%%" % (r, 100.0 * tot[r] / s) for r in order[:10]) +
          "; top 7 (excluding pc) cover %.1f%%" % (100.0 * sum(tot[r] for r in [x for x in order if x != 15][:7]) / s))
    p("")
    p("Per game, ARM9 ARM-state top 8: " + "; ".join(
        "%s: %s" % (g, ", ".join("r%d" % r for r in sorted(range(15), key=lambda r: -d.get("arm9.reg.arm.r%d" % r, 0))[:8]))
        for g, d in games))
    p("")
    p("Block lengths (static records of the blocks entered, weighted by entries):")
    p("")
    p("| game | CPU | mean | p50 | p90 | share of entries at the 64 cap |")
    p("|---|---|---|---|---|---|")
    for g, d in games:
        for c in ("arm9", "arm7"):
            h = {int(k.split(".")[-1]): v for k, v in d.items() if k.startswith(c + ".blocklen.")}
            tot = sum(h.values())
            if not tot:
                continue
            acc, p50, p90 = 0, None, None
            for n in sorted(h):
                acc += h[n]
                if p50 is None and acc >= tot * 0.5: p50 = n
                if p90 is None and acc >= tot * 0.9: p90 = n
            mean = sum(n * v for n, v in h.items()) / tot
            p("| %s | %s | %.1f | %d | %d | %.2f%% |" % (g, c.upper(), mean, p50, p90, 100.0 * h.get(64, 0) / tot))
    p("")
    p("Loads and stores per frame by region (address top byte; DTCM by host address):")
    p("")
    mem = lambda d, c, key: d.get("%s.mem.load.%s" % (c, key), 0) + d.get("%s.mem.store.%s" % (c, key), 0)
    # regions with no access in any row are left out (top byte 0: the games use ITCM at 0x01xxxxxx, the BIOS is HLE)
    regions = [key for key in REGIONS if any(mem(d, c, key) for _, d in games for c in ("arm9", "arm7"))]
    p("| game | CPU | loads | stores | " + " | ".join(REGIONS[k] for k in regions) + " | indirect branches |")
    p("|---|---|---|---|" + "---|" * (len(regions) + 1))
    for g, d in games:
        f = d["frames"]
        for c in ("arm9", "arm7"):
            cells = []
            for key in regions:
                v = mem(d, c, key)
                cells.append("%d" % (v // f))
            p("| %s | %s | %d | %d | %s | %d |" % (g, c.upper(), d[c + ".loads"] // f, d[c + ".stores"] // f,
                                                   " | ".join(cells), d[c + ".indirect"] // f))
    p("")
    p("JIT projection with DESIGN.md 2.1's fast-path emission costs (host instructions per guest instruction):")
    p("")
    p("| game | CPU | class costs | + operands outside 7 pinned registers | + 2 per live-flag check and slow call | total |")
    p("|---|---|---|---|---|---|")
    for g, d in games:
        for c in ("arm9", "arm7"):
            n = max(1, d[c + ".insns"])
            base = sum(COST[k] * d.get(c + ".kind." + k, 0) for k in KINDS) / n
            refs = [d.get("%s.reg.arm.r%d" % (c, r), 0) + d.get("%s.reg.thumb.r%d" % (c, r), 0) for r in range(16)]
            pinned = sorted(range(15), key=lambda r: -refs[r])[:7]
            extra = sum(refs[r] for r in range(15) if r not in pinned) / n
            # checks: backward branches, calls, indirect branches, SWI (half assumed flags-live: +2 each on average),
            # slow calls: I/O accesses
            io = sum(d.get("%s.mem.%s.4" % (c, w), 0) for w in ("load", "store"))
            checks = (d.get(c + ".kind.b", 0) * 0.5 + d.get(c + ".kind.bl", 0) + d.get(c + ".indirect", 0) +
                      d.get(c + ".kind.swi", 0)) * 2 / n + io * 2 / n
            p("| %s | %s | %.2f | %.2f | %.2f | %.2f |" % (g, c.upper(), base, extra, checks, base + extra + checks))
    print("\n".join(out))


if __name__ == "__main__":
    main(sys.argv[1:])
