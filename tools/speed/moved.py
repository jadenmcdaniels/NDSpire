#!/usr/bin/env python3
"""What a change moved outside the part of the program it changed.
    tools/speed/moved.py OLD.elf NEW.elf [REGEX]
Lists the functions whose offset in a 4 KB page (their sets of the instruction cache) or size differs between two
links, without the ones REGEX names (default: the rasteriser's, src/video/r3d/r3df_* and r3dx_*). A function that moved
runs the same instructions and still costs more or less: 0.2 to 0.7 ms a frame in scenes a change does not touch
(EXP-0118). The programs: build/arm-pgo/nds4nspire.elf (the model's) and build/tns/nds4nspire.elf (the calculator's),
before and after. The pins and rooms in src/core/sram/*.ld are there to keep this list short: what is left in it is what
lies behind a changed function in the same object file."""
import collections
import re
import subprocess
import sys

# r3df_* and r3dx_*, and the static functions and data of those files that are not named so
RASTER = (r'r3df_|r3dx_|R3dx|_ZN8R3dxVram|v35_|ovl_|cap_|edge_|slots_now$|unflip_end$|texScratch$|paint$|prepOptional|applyOp|evalTrans|track$|'
          r'span_differs|ring_place|ensure_lut|rgba5to6|coLine|saveband|clrRow|direct$|ringFor|lastChange|shadow_pass2|transIdx|palWork|rcp32|entries$')


def functions(elf):
    found = collections.defaultdict(list)
    lines = [line.split() for line in subprocess.check_output(['arm-none-eabi-nm', '-n', '-S', elf], text=True).splitlines()]
    # (the model's link has an executable .bss, whose symbols nm calls functions)
    bss = min((int(word[0], 16) for word in lines if word[-1] == '__bss_start__'), default=1 << 32)
    for word in lines:
        if len(word) == 4 and word[2] in 'tTwW' and int(word[0], 16) < bss:
            found[word[3]].append((int(word[0], 16), int(word[1], 16)))
    return found


def main():
    if len(sys.argv) not in (3, 4):
        sys.exit(__doc__)
    old, new = functions(sys.argv[1]), functions(sys.argv[2])
    mine = re.compile(sys.argv[3] if len(sys.argv) == 4 else RASTER)
    same, moved, sizes, gone = 0, [], [], []
    for name, places in old.items():
        if mine.match(name):
            continue
        if name not in new:
            gone.append(name)
            continue
        for (a, size), (b, now) in zip(places, new[name]):
            if size != now:
                sizes.append((a, name, size, now))
            if (a - b) % 4096:
                moved.append((a, b - a, size, name))
            else:
                same += 1
    print(f'{same} functions keep their page offset, {len(moved)} do not, {len(sizes)} changed size, {len(gone)} are gone')
    runs = []
    for a, by, size, name in sorted(moved):
        if runs and runs[-1][0] == by and a - runs[-1][2] < 0x3000:
            runs[-1][2], runs[-1][3] = a + size, runs[-1][3] + 1
        else:
            runs.append([by, a, a + size, 1, name])
    for by, first, end, count, name in runs[:60]:
        print(f'  {first:06x}-{end:06x} by {by:+7d} ({by % 4096:4d} in the page): {count:4} from {name[:70]}')
    for _, name, size, now in sorted(sizes)[:40]:
        print(f'  size {size} -> {now}: {name[:80]}')
    if gone:
        print('  gone:', ', '.join(sorted(gone)[:20]))
    sys.exit(bool(moved))


if __name__ == '__main__':
    main()
