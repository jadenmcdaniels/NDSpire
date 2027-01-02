#!/bin/bash
# Written from scratch for NDSpire to generate FAT12/FAT16/FAT32/exFAT superfloppy, MBR, EBR, and GPT test images.
set -euo pipefail
exec </dev/null
W="${1:?usage: gen_images.sh WORKDIR}"
rm -rf "$W"
mkdir -p "$W/files/GAMES" "$W/files/MANY" "$W/files/deep/a/b/c/d/e"

python3 -I - "$W/files" <<'PY'
import os, random, sys
root = sys.argv[1]
def put(rel, n, seed):
    r = random.Random(seed)
    with open(os.path.join(root, rel), "wb") as f:
        f.write(r.randbytes(n))
put("GAMES/Final Fantasy VII (USA) (Disc 1).chd", 4 * 1024 * 1024 + 4321, 1)
put("GAMES/Crème brûlée.exe", 3000, 2)
for i in range(300):
    put("MANY/f%03d.bin" % i, 100 + i, 100 + i)
put("deep/a/b/c/d/e/file.txt", 123, 3)
put("FRAG_A", 512 * 1024, 4)
put("FRAG_B", 512 * 1024, 5)
put("FRAG.bin", 1536 * 1024 + 17, 6)
PY

export MTOOLS_SKIP_CHECK=1
make_pop_fat() {
	local img=$1 ss=$2 size=$3 bits=$4 spc=$5
	truncate -s "$size" "$img"
	mkfs.vfat -F "$bits" -S "$ss" -s "$spc" -n TESTDRV "$img" >/dev/null
	mcopy -i "$img" "$W/files/FRAG_A" ::/FRAG_A
	mcopy -i "$img" "$W/files/FRAG_B" ::/FRAG_B
	local free
	free=$(mdir -i "$img" ::/ | grep 'bytes free' | tr -cd '0-9')
	head -c $((free - 1310720)) /dev/zero > "$W/FILLER"
	mcopy -i "$img" "$W/FILLER" ::/FILLER
	mdel -i "$img" ::/FRAG_A
	mcopy -i "$img" "$W/files/FRAG.bin" ::/FRAG.bin
	mdel -i "$img" ::/FILLER
	rm -f "$W/FILLER"
	mcopy -s -i "$img" "$W/files/GAMES" "$W/files/MANY" "$W/files/deep" ::/
}

make_pop_fat "$W/fat16.img" 512 32M 16 4
make_pop_fat "$W/fat32.img" 512 48M 32 1
make_pop_fat "$W/fat32-4k.img" 4096 280M 32 1

python3 -I - "$W/fat32.img" "$W/cycle-self.img" "$W/cycle-tail.img" <<'PY'
import shutil, struct, sys
src, dst_self, dst_tail = sys.argv[1:]
for dst, kind in ((dst_self, 'self'), (dst_tail, 'tail')):
    shutil.copyfile(src, dst)
    with open(dst, 'r+b') as f:
        b = f.read(512)
        ss = struct.unpack_from('<H', b, 11)[0]
        spc = b[13]
        rsvd = struct.unpack_from('<H', b, 14)[0]
        nfats = b[16]
        fatsz = struct.unpack_from('<I', b, 36)[0]
        rootc = struct.unpack_from('<I', b, 44)[0]
        data = rsvd + nfats * fatsz
        f.seek((data + (rootc - 2) * spc) * ss)
        dirb = f.read(spc * ss)
        ent = next(dirb[p:p+32] for p in range(0, len(dirb), 32) if dirb[p:p+11] == b'FRAG    BIN')
        head = struct.unpack_from('<H', ent, 26)[0] | (struct.unpack_from('<H', ent, 20)[0] << 16)
        f.seek(rsvd * ss + head * 4)
        second = struct.unpack('<I', f.read(4))[0] & 0x0fffffff
        changes = {head: head} if kind == 'self' else {second: head}
        for fat in range(nfats):
            for c, nxt in changes.items():
                f.seek((rsvd + fat * fatsz) * ss + c * 4)
                f.write(struct.pack('<I', nxt))
PY

truncate -s 1440K "$W/rw_fat12.img" && mkfs.vfat -F 12 -S 512 -s 1 -n RW12 "$W/rw_fat12.img" >/dev/null
truncate -s 32M "$W/rw_fat16.img" && mkfs.vfat -F 16 -S 512 -s 4 -n RW16 "$W/rw_fat16.img" >/dev/null
truncate -s 48M "$W/rw_fat32.img" && mkfs.vfat -F 32 -S 512 -s 1 -n RW32 "$W/rw_fat32.img" >/dev/null
truncate -s 280M "$W/rw_fat32_4k.img" && mkfs.vfat -F 32 -S 4096 -s 1 -n RW324K "$W/rw_fat32_4k.img" >/dev/null
truncate -s 48M "$W/rw_exfat.img" && mkfs.exfat -L RWEXFAT "$W/rw_exfat.img" >/dev/null
# clusters below mkfs.exfat's 4 KB: the up-case table takes three or more of them
for c in 512 1K 2K; do
	truncate -s 48M "$W/rw_exfat_c$c.img" && mkfs.exfat -c $c -L RWEX$c "$W/rw_exfat_c$c.img" >/dev/null
done

python3 -I - "$W" <<'PY'
import os, struct, subprocess, sys, zlib

w = sys.argv[1]

def mk_part_img(path, size_bytes, kind):
    with open(path, 'wb') as f:
        f.truncate(size_bytes)
    if kind == 'fat32':
        subprocess.check_call(['mkfs.vfat', '-F', '32', '-S', '512', '-s', '1', '-n', 'PART32', path],
                              stdout=subprocess.DEVNULL)
    else:
        subprocess.check_call(['mkfs.exfat', '-L', 'PARTEX', path], stdout=subprocess.DEVNULL)

def write_mbr_disk(disk_path, part_path, part_type, part_lba=2048):
    psz = os.path.getsize(part_path)
    psec = psz // 512
    total = (part_lba + psec) * 512
    with open(disk_path, 'wb') as f:
        f.truncate(total)
        mbr = bytearray(512)
        struct.pack_into('<BBBBBBBBII', mbr, 446, 0x00, 0, 2, 0, part_type, 0, 0, 0, part_lba, psec)
        mbr[510] = 0x55; mbr[511] = 0xAA
        f.write(mbr)
        f.seek(part_lba * 512)
        with open(part_path, 'rb') as pf:
            while True:
                b = pf.read(1024 * 1024)
                if not b: break
                f.write(b)

def write_ebr_disk(disk_path, part_path, part_type):
    psz = os.path.getsize(part_path)
    psec = psz // 512
    ext_lba = 2048
    log_off = 2048
    ext_sec = log_off + psec
    total = (ext_lba + ext_sec) * 512
    with open(disk_path, 'wb') as f:
        f.truncate(total)
        mbr = bytearray(512)
        struct.pack_into('<BBBBBBBBII', mbr, 446, 0x00, 0, 0, 0, 0x0F, 0, 0, 0, ext_lba, ext_sec)
        mbr[510] = 0x55; mbr[511] = 0xAA
        f.write(mbr)
        ebr = bytearray(512)
        struct.pack_into('<BBBBBBBBII', ebr, 446, 0x00, 0, 0, 0, part_type, 0, 0, 0, log_off, psec)
        ebr[510] = 0x55; ebr[511] = 0xAA
        f.seek(ext_lba * 512)
        f.write(ebr)
        f.seek((ext_lba + log_off) * 512)
        with open(part_path, 'rb') as pf:
            while True:
                b = pf.read(1024 * 1024)
                if not b: break
                f.write(b)

def write_gpt_disk(disk_path, part_path, part_lba=2048):
    psz = os.path.getsize(part_path)
    psec = psz // 512
    total_sec = part_lba + psec + 64
    with open(disk_path, 'wb') as f:
        f.truncate(total_sec * 512)
        mbr = bytearray(512)
        struct.pack_into('<BBBBBBBBII', mbr, 446, 0x00, 0, 2, 0, 0xEE, 0xFF, 0xFF, 0xFF, 1, min(total_sec - 1, 0xFFFFFFFF))
        mbr[510] = 0x55; mbr[511] = 0xAA
        f.write(mbr)
        entries = bytearray(128 * 128)
        dummy_guid = bytes.fromhex('6DFD5706ABA4C44384E50933C84B4F4F')
        entries[0:16] = dummy_guid
        entries[16:32] = bytes(range(1, 17))
        struct.pack_into('<QQQ', entries, 32, 40, 55, 0)
        ms_guid = struct.pack('<IHH', 0xEBD0A0A2, 0xB9E5, 0x4433) + bytes([0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7])
        off = 128
        entries[off:off+16] = ms_guid
        entries[off+16:off+32] = bytes(range(17, 33))
        struct.pack_into('<QQQ', entries, off + 32, part_lba, part_lba + psec - 1, 0)
        entries_crc = zlib.crc32(entries) & 0xFFFFFFFF
        hdr = bytearray(512)
        hdr[0:8] = b'EFI PART'
        struct.pack_into('<IIIIQQQQ', hdr, 8, 0x00010000, 92, 0, 0, 1, total_sec - 1, 34, total_sec - 34)
        hdr[56:72] = bytes(range(33, 49))
        struct.pack_into('<QIII', hdr, 72, 2, 128, 128, entries_crc)
        hdr_crc = zlib.crc32(hdr[0:92]) & 0xFFFFFFFF
        struct.pack_into('<I', hdr, 16, hdr_crc)
        f.seek(512)
        f.write(hdr)
        f.seek(2 * 512)
        f.write(entries)
        f.seek(part_lba * 512)
        with open(part_path, 'rb') as pf:
            while True:
                b = pf.read(1024 * 1024)
                if not b: break
                f.write(b)

p32 = os.path.join(w, '_p32.img')
pex = os.path.join(w, '_pex.img')
mk_part_img(p32, 48 * 1024 * 1024, 'fat32')
mk_part_img(pex, 48 * 1024 * 1024, 'exfat')

write_mbr_disk(os.path.join(w, 'rw_mbr_fat32.img'), p32, 0x0C)
write_ebr_disk(os.path.join(w, 'rw_mbr_ebr_fat32.img'), p32, 0x0C)
write_mbr_disk(os.path.join(w, 'rw_mbr_exfat.img'), pex, 0x07)
write_gpt_disk(os.path.join(w, 'rw_gpt_fat32.img'), p32)
write_gpt_disk(os.path.join(w, 'rw_gpt_exfat.img'), pex)
os.remove(p32)
os.remove(pex)
PY

truncate -s 32M "$W/exfat_corrupt.img" && mkfs.exfat -L CORRUPT "$W/exfat_corrupt.img" >/dev/null
truncate -s 32M "$W/fat16_rootfull.img" && mkfs.vfat -F 16 -S 512 -s 4 -n ROOTFULL "$W/fat16_rootfull.img" >/dev/null
truncate -s 36M "$W/fuzz_fat32.img" && mkfs.vfat -F 32 -S 512 -s 1 -n FUZZ32 "$W/fuzz_fat32.img" >/dev/null
truncate -s 16M "$W/fuzz_exfat.img" && mkfs.exfat -L FUZZEX "$W/fuzz_exfat.img" >/dev/null
