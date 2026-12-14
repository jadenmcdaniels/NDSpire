#!/usr/bin/env python3
"""ndz.py: pack a decrypted .nds dump into .ndz (WI-5; format in DEVNOTES.md "ROM pipeline").

  ndz.py [-o DIR] [--split MIB] [--gamedb gamedb.bin] [--strict] game.nds ...   pack (default DIR build/ndz)
  ndz.py --info x.ndz        print the header      ndz.py --verify x.ndz game.nds   byte-exact check
Output never goes anywhere but DIR (default build/ndz/ of the repo)."""
import os, sys, struct, zlib, argparse

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamedb

PAGE = 0x8000
HDR_FIXED = 0x40
CART_HDR = 0x200
BANNER = 0x840
TABLE_OFF = HDR_FIXED + CART_HDR + BANNER  # 0xA80
SECURE = 0xE7FFDEFF


def trim_size(rom):
    used = struct.unpack_from("<I", rom, 0x80)[0] if len(rom) >= 0x84 else 0
    return len(rom) if used < 0x200 or used > len(rom) else used


def check_secure(rom, strict):
    """Refuse encrypted dumps; homebrew without a secure area passes unless --strict."""
    if len(rom) < 0x4008:
        if strict:
            raise SystemExit("no secure area (file shorter than 0x4008)")
        return
    if rom[0x4000:0x4008] == b"encryObj":
        raise SystemExit("encrypted secure area (encryObj at 0x4000): decrypt the dump first")
    if struct.unpack_from("<I", rom, 0x4000)[0] != SECURE and strict:
        raise SystemExit("0xE7FFDEFF marker missing at 0x4000")


def pack(rom, db, split=0, strict=False):
    """Returns the logical byte stream (header + table + pages) and the info dict."""
    check_secure(rom, strict)
    n = trim_size(rom)
    data = rom[:n]
    pages = (n + PAGE - 1) // PAGE
    code = bytes(rom[0x0C:0x10])
    t, lg, cid, found = gamedb.lookup(db, code)
    hdr = bytearray(rom[:CART_HDR]).ljust(CART_HDR, b"\0")
    boff = struct.unpack_from("<I", rom, 0x68)[0]
    banner = bytes(rom[boff:boff + BANNER]) if boff and boff + BANNER <= len(rom) else b""
    banner = banner.ljust(BANNER, b"\0")
    hsize = TABLE_OFF + 4 * (pages + 1)
    body = bytearray()
    offs = []
    for i in range(pages):
        pg = data[i * PAGE:(i + 1) * PAGE].ljust(PAGE, b"\0")
        co = zlib.compressobj(9, zlib.DEFLATED, -15)
        z = co.compress(pg) + co.flush()
        if len(z) >= PAGE:
            z = pg
        offs.append(hsize + len(body))
        body += z
    offs.append(hsize + len(body))
    total = hsize + len(body)
    part = split if split and total > split else 0
    fixed = struct.pack("<4sIIIIIII4sBBHI", b"NDZ1", hsize, n, PAGE, pages, zlib.crc32(data),
                        1 if part else 0, part, code, t, lg, 0, cid)
    fixed += struct.pack("<I", len(rom)).ljust(HDR_FIXED - len(fixed), b"\0")
    stream = bytearray(fixed) + hdr + banner + b"".join(struct.pack("<I", o) for o in offs) + body
    return bytes(stream), dict(rom=n, orig=len(rom), pages=pages, code=code, type=t, log2=lg,
                               chip=cid, found=found, part=part, size=total)


def write_parts(path, stream, part):
    if not part:
        open(path, "wb").write(stream); return [path]
    names = []
    for k in range(0, len(stream), part):
        p = path if k == 0 else "%s.%d" % (path, k // part)
        open(p, "wb").write(stream[k:k + part]); names.append(p)
    return names


def read_logical(path):
    """Logical stream of a (possibly split) .ndz."""
    s = open(path, "rb").read()
    part = struct.unpack_from("<I", s, 28)[0]
    if part:
        k = 1
        while os.path.exists("%s.%d" % (path, k)):
            s += open("%s.%d" % (path, k), "rb").read(); k += 1
    return s


def unpack(s):
    magic, hsize, n, page, pages = struct.unpack_from("<4sIIII", s, 0)
    assert magic == b"NDZ1" and page == PAGE
    offs = struct.unpack_from("<%dI" % (pages + 1), s, TABLE_OFF)
    out = bytearray()
    for i in range(pages):
        z = s[offs[i]:offs[i + 1]]
        out += z if len(z) == PAGE else zlib.decompress(z, -15)
    return bytes(out[:n])


def info(s):
    (magic, hsize, n, page, pages, crc, flags, part, code, t, lg, _, cid, orig) = \
        struct.unpack_from("<4sIIIIIII4sBBHII", s, 0)
    return dict(rom=n, orig=orig, pages=pages, crc=crc, part=part, code=code.decode("ascii", "replace"),
                type=gamedb.NAMES[t], save=(1 << lg) if t else 0, chip=cid, hsize=hsize)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("files", nargs="*")
    ap.add_argument("-o", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "build", "ndz"))
    ap.add_argument("--split", type=float, default=0, help="part size in MiB (0 = one file)")
    ap.add_argument("--gamedb")
    ap.add_argument("--strict", action="store_true", help="require the 0xE7FFDEFF marker")
    ap.add_argument("--info", metavar="NDZ")
    ap.add_argument("--verify", nargs=2, metavar=("NDZ", "NDS"))
    a = ap.parse_args()
    if a.info:
        print(info(read_logical(a.info))); return
    if a.verify:
        rom = open(a.verify[1], "rb").read()
        ok = unpack(read_logical(a.verify[0])) == rom[:trim_size(rom)]
        print("verify:", "OK" if ok else "MISMATCH"); sys.exit(0 if ok else 1)
    db = open(a.gamedb, "rb").read() if a.gamedb else gamedb.default_blob()
    os.makedirs(a.o, exist_ok=True)
    for f in a.files:
        rom = open(f, "rb").read()
        stream, i = pack(rom, db, int(a.split * 1048576), a.strict)
        out = os.path.join(a.o, os.path.splitext(os.path.basename(f))[0] + ".ndz")
        write_parts(out, stream, i["part"])
        print("%s: %s rom %.2f MiB (file %.2f) -> %d B = %.2f MiB, save %s %d, %d pages" % (
            out, i["code"].decode(), i["rom"] / 1048576, i["orig"] / 1048576, i["size"], i["size"] / 1048576,
            gamedb.NAMES[i["type"]], (1 << i["log2"]) if i["type"] else 0, i["pages"]))


if __name__ == "__main__":
    main()
