#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The brief's point 4 (branch fe/usbdrive): the three bench games played from the PC's pretend USB drive
# (src/app/dev/dev_host.c: nspire-usbms's fake_drive.c under the real msc.c, usbms.c and FatFs, an OS tick of virtual
# time per bulk transfer) for their first FRAMES emulated frames with the noods_games key scripts, the fake USB sound
# adapter streaming beside the drive. Prints, per game, the ROM reads from the drive in play (count, bytes, time
# inside them, the longest) and their spread over the seconds, and what the sound bracket did (calls, the ones its
# ring ran dry in) and the adapter's underruns.
#   tools/usbdrive/measure.sh [CACHE_KB] [FRAMES]       (default 4096 KB, 3600 frames = the first minute)
#   CALC=1 tools/usbdrive/measure.sh ...                 the same games from the calculator's folder (the .ndz read in
#                                                        place): the baseline for the adapter's underruns
# The drive's image is made once from the main checkout's build/ndz-usb copies (read in place by mcopy) into
# build/usbdrive/drive.img (derived, under build/ only, git-ignored). Logs: build/usbdrive/<game>_<cache>.log.
set -u
cd "$(dirname "$0")/../.." || exit 2
CACHE=${1:-4096}
FRAMES=${2:-3600}
SRC=build/ndz-usb
OUT=build/usbdrive
IMG=$OUT/drive.img
mkdir -p $OUT/games
if [ ! -s "$IMG" ]; then
    truncate -s 0 $IMG && truncate -s 160M $IMG && mkfs.vfat -F 32 -n NDSDRIVE $IMG >/dev/null || exit 1
    export MTOOLS_SKIP_CHECK=1
    mmd -i $IMG ::/nds && for g in nsmb mkds platinum; do mcopy -i $IMG "$SRC/$g.ndz" ::/nds/$g.ndz || exit 1; done
fi
for g in nsmb mkds platinum; do
    ln -sf "$SRC/$g.ndz" $OUT/games/$g.ndz.tns
    game=usb:/nds/$g.ndz
    usb="--usb $IMG"
    # (the calculator's game with a drive in before the start, never offered: the port's host end has something on
    # it at the open, so the core mixes for the adapter that comes, as in the drive's runs: review-fe2 N6's rule)
    [ -n "${CALC:-}" ] && game=$OUT/games/$g.ndz.tns && usb="--usb-before $IMG"
    log=$OUT/${g}_$CACHE${CALC:+_calc}.log
    : > $log
    printf 'gamekeys tests/suites/noods_games/%s.keys\nwait 5\naudio plug 48000\nwaitframe %s 2000000\naudio log\ndrive log\nquit\n' \
        "$g" "$FRAMES" > $OUT/$g.script
    # (a fresh files folder: no battery save of an earlier run)
    files=$(mktemp -d $OUT/files.XXXXXX)
    build/pc/nds4nspire --exact-cpu --games $OUT/games --files $files $usb --game $game --frameskip 1 --seen-help \
        --cache "$CACHE" --log $log --script $OUT/$g.script >/dev/null 2>&1
    python3 -I - "$log" "$g" "$CACHE" <<'PY'
import re, sys
log, g, cache = sys.argv[1:4]
secs = []
tot = None
under = ('?', '?')
for l in open(log, errors='replace'):
    m = re.match(r'drive second (\d+): (\d+) reads, (\d+) bytes, (\d+) ms inside; bracket calls (\d+), ring dry (\d+)', l)
    if m: secs.append(tuple(int(x) for x in m.groups()))
    m = re.match(r'drive reads in play: (\d+) reads, (\d+) bytes, (\d+) ms inside, longest (\d+) ms', l)
    if m: tot = tuple(int(x) for x in m.groups())
    m = re.match(r'fake usb: .* (\d+) underrun frames, (\d+) gaps', l)
    if m: under = m.groups()
if not tot:
    print(f'{g} (from the calculator) cache {cache} KB: adapter underrun frames {under[0]}, gaps {under[1]}'); sys.exit(0)
if not secs:
    print(f'{g}: no measure (see {log})'); sys.exit(0)
reads = [s[1] for s in secs]
busy = [s for s in secs if s[1]]
dry = sum(s[5] for s in secs)
calls = sum(s[4] for s in secs)
print(f'{g:9s} cache {cache} KB: {tot[0]} reads in {len(secs)} s of game time ({tot[0]/max(1,len(secs)):.1f}/s; '
      f'seconds with reads {len(busy)}, most in one second {max(reads)}), {tot[1]/max(1,tot[0])/1024:.1f} KB a read, '
      f'{tot[2]} ms inside ({tot[2]/max(1,len(secs)):.0f} ms per game second), longest {tot[3]} ms; '
      f'bracket calls {calls}, ring dry {dry}; adapter underrun frames {under[0]}, gaps {under[1]}')
print('  reads per second: ' + ' '.join(str(r) for r in reads))
PY
done
