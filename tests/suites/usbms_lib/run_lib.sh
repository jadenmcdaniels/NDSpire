#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# nspire-usbms's own tests (third_party/nspire-usbms/tests, vendored with the library at 3dc1de2) in this tree, as the
# library's tests/run.sh runs them: usbms_test (msc.c, usbms.c, msfs over tests/fake_drive.c, AddressSanitizer and
# UBSan) on FAT16, FAT32 and FAT32 with 4 KB sectors (the exFAT image needs sudo for its loop mount: left out, as
# run.sh does without sudo; exfat-empty when mkfs.exfat is there), then fsck.vfat on the copies it wrote; os_test
# (usbms_nspire.c's TI layer against its fake OS). The images are made as tests/make_images.sh makes them (that
# script's own `rm -rf` is not run here: a fresh folder each time, under build/tests/usbms_lib), once, then reused.
# The calculator build of the demo is not repeated (make tns builds usbms_nspire.c). Prints the library's lines.
set -eu
exec </dev/null
cd "$(dirname "$0")/../../.."
L=third_party/nspire-usbms
W=build/tests/usbms_lib
mkdir -p $W
TOP=$(pwd)
cd $W
if [ ! -e build/images.done ]; then
    mkdir -p build
    F=$(mktemp -d build/files.XXXXXX)
    mkdir -p $F/GAMES $F/MANY $F/deep/a/b/c/d/e
    python3 -I - "$F" <<'PY'
import os, random, sys
root = sys.argv[1]
def put(rel, n, seed):
    r = random.Random(seed)
    with open(os.path.join(root, rel), "wb") as f:
        f.write(r.randbytes(n))
put("GAMES/Final Fantasy VII (USA) (Disc 1).chd", 24 * 1024 * 1024 + 4321, 1)
put("GAMES/Crème brûlée.exe", 3000, 2)
for i in range(300):
    put("MANY/f%03d.bin" % i, 100 + i, 100 + i)
put("deep/a/b/c/d/e/file.txt", 123, 3)
put("FRAG_A", 1024 * 1024, 4)
put("FRAG_B", 1024 * 1024, 5)
put("FRAG.bin", 3 * 1024 * 1024 + 17, 6)
PY
    ln -sfn "$(basename $F)" build/files
    export MTOOLS_SKIP_CHECK=1
    fat() {   # image sector_size size [FAT bits]: make_images.sh's fat32()
        local img=$1 ss=$2 size=$3 bits=${4:-32} spc=1
        [ "$bits" = 16 ] && spc=4
        truncate -s 0 "$img"; truncate -s "$size" "$img"
        mkfs.vfat -F "$bits" -S "$ss" -s "$spc" -n TESTDRIVE "$img" >/dev/null
        mcopy -i "$img" $F/FRAG_A ::/FRAG_A
        mcopy -i "$img" $F/FRAG_B ::/FRAG_B
        local free
        free=$(mdir -i "$img" ::/ | grep 'bytes free' | tr -cd '0-9')
        head -c $((free - 2621440)) /dev/zero > build/FILLER
        mcopy -i "$img" build/FILLER ::/FILLER
        mdel -i "$img" ::/FRAG_A
        mcopy -i "$img" $F/FRAG.bin ::/FRAG.bin
        mdel -i "$img" ::/FILLER
        mcopy -s -i "$img" $F/GAMES $F/MANY $F/deep ::/
        [ "$(mshowfat -i "$img" ::/FRAG.bin | grep -o '<[0-9-]*>' | wc -l)" -ge 2 ] || { echo "$img: FRAG.bin is not fragmented"; exit 1; }
    }
    fat build/fat32.img 512 96M
    fat build/fat32-4k.img 4096 300M
    fat build/fat16.img 512 96M 16
    : > build/FILLER
    python3 -I "$TOP/$L/tests/corrupt_image.py" build/fat32.img build/cycle-self.img self
    python3 -I "$TOP/$L/tests/corrupt_image.py" build/fat32.img build/cycle-tail.img tail
    if command -v mkfs.exfat >/dev/null; then
        truncate -s 0 build/exfat-empty.img; truncate -s 48M build/exfat-empty.img
        mkfs.exfat -L WRITETEST build/exfat-empty.img >/dev/null
    fi
    touch build/images.done
fi
mkdir -p build/w
SRC="msc.c usbms.c msfs/msfs_utf.c msfs/msfs_part.c msfs/msfs_fat.c msfs/msfs_exfat.c msfs/msfs_vol.c tests/fake_drive.c tests/usbms_test.c"
gcc -std=c11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Wl,--wrap=malloc -Wl,--wrap=time -I$TOP/$L $(for s in $SRC; do echo $TOP/$L/$s; done) -o build/usbms_test
imgs="build/fat16.img 512 build/fat32.img 512 build/fat32-4k.img 4096"
[ -f build/exfat-empty.img ] && imgs="$imgs build/exfat-empty.img 512"
build/usbms_test build/files $imgs
for img in build/w/*.img; do
    case "$img" in *exfat*) tool=fsck.exfat ;; *) tool=fsck.vfat ;; esac
    if command -v $tool >/dev/null; then
        $tool -n "$img" > build/fsck.log 2>&1 || { cat build/fsck.log; echo "$img: $tool found errors after the write tests"; exit 1; }
        echo "$tool -n $img: $(tail -n 1 build/fsck.log)"
    fi
done
gcc -std=gnu99 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -DUSBMS_OS_TEST -I$TOP/$L -I$TOP/third_party/nspire-usbshim -Wl,--wrap=malloc $TOP/$L/usbms_nspire.c $TOP/$L/tests/os_test.c -o build/os_test
build/os_test
echo "usbms_lib: done"
