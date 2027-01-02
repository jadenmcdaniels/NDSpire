#!/bin/bash
# Written from scratch for NDSpire to verify all msfs-written FAT/exFAT images with fsck.fat -n and fsck.exfat -n.
set -euo pipefail
exec </dev/null
W="${1:?usage: check_fsck.sh WORKDIR}"

check_fsck() {
	local img=$1 tool=$2 skip_sectors=${3:-0} trim_tail=${4:-0}
	local target=$img
	if [ "$skip_sectors" -gt 0 ] || [ "$trim_tail" -gt 0 ]; then
		target="$W/_extracted.img"
		python3 -I - "$img" "$target" "$skip_sectors" "$trim_tail" <<'PY'
import os, sys
src, dst, skip, tail = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
sz = os.path.getsize(src)
length = sz - (skip + tail) * 512
with open(src, 'rb') as fi, open(dst, 'wb') as fo:
    fi.seek(skip * 512)
    left = length
    while left > 0:
        b = fi.read(min(left, 1024 * 1024))
        if not b: break
        fo.write(b)
        left -= len(b)
PY
	fi
	if ! "$tool" -n "$target" > "$W/fsck.log" 2>&1; then
		cat "$W/fsck.log" >&2
		echo "FSCK FAILED on $img ($tool)" >&2
		exit 1
	fi
	echo "  PASS $tool -n $(basename "$img"): $(tail -n 1 "$W/fsck.log")"
	if [ "$skip_sectors" -gt 0 ] || [ "$trim_tail" -gt 0 ]; then
		rm -f "$target"
	fi
}

check_fsck "$W/rw_fat12.img" fsck.fat 0 0
check_fsck "$W/rw_fat16.img" fsck.fat 0 0
check_fsck "$W/rw_fat32.img" fsck.fat 0 0
check_fsck "$W/rw_fat32_4k.img" fsck.fat 0 0
check_fsck "$W/rw_exfat.img" fsck.exfat 0 0
for c in 512 1K 2K; do check_fsck "$W/rw_exfat_c$c.img" fsck.exfat 0 0; done
for img in "$W"/model_*.img; do
	case "$img" in *exfat*) check_fsck "$img" fsck.exfat 0 0 ;; *) check_fsck "$img" fsck.fat 0 0 ;; esac
done
check_fsck "$W/rw_mbr_fat32.img" fsck.fat 2048 0
check_fsck "$W/rw_mbr_ebr_fat32.img" fsck.fat 4096 0
check_fsck "$W/rw_mbr_exfat.img" fsck.exfat 2048 0
check_fsck "$W/rw_gpt_fat32.img" fsck.fat 2048 64
check_fsck "$W/rw_gpt_exfat.img" fsck.exfat 2048 64
check_fsck "$W/fat16_rootfull.img" fsck.fat 0 0
