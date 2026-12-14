#!/usr/bin/env python3
"""gamedb.py: SeedlessDS game_database.xml -> gamedb.bin (WI-5, DEVNOTES "ROM pipeline").

gamedb.bin = N entries of 8 bytes, no header, sorted by game code (memcmp order):
  0..3  game code, the 4 ASCII bytes of the cartridge title (ROM header 0x0C)
  4     save type << 5 | log2(save size); type 0 none, 1 EEPROM, 2 FLASH, 3 FRAM, 4 NAND;
        type none has size field 0
  5..7  save chip ID (FLASH JEDEC id, e.g. 0x204013), little endian, 0 if the XML has none
Usage: gamedb.py [-o out.bin] [--xml game_database.xml] | --check data/gamedb.bin"""
import os, sys, struct, argparse
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
# SeedlessDS's app/src/main/assets/game_database.xml (derived from melonDS's game database, GPL-3.0-or-later):
# --xml, else $NDSPIRE_REF/ds-ref/SeedlessDS/...
XML = os.path.join(os.environ.get("NDSPIRE_REF", ""), "ds-ref/SeedlessDS/app/src/main/assets/game_database.xml")
TYPES = {"none": 0, "EEPROM": 1, "FLASH": 2, "FRAM": 3, "NAND": 4}
NAMES = {v: k for k, v in TYPES.items()}
UNKNOWN = (2, 19, 0)  # unknown game code: FLASH 512 KB


def build(xml_path):
    ents = {}
    for c in ET.parse(xml_path).getroot().iter("cartridge"):
        code = c.get("title").encode("ascii")
        assert len(code) == 4, code
        sv = c.find("./slot1/save")
        if sv is None:
            t, lg, cid = 0, 0, 0
        else:
            t = TYPES[sv.get("type")]
            size = int(sv.get("size"), 0)
            assert size & (size - 1) == 0 and 0 < size < (1 << 31), (code, size)
            lg = size.bit_length() - 1
            cid = int(sv.get("id"), 16) if sv.get("id") else 0
            assert cid < (1 << 24)
        assert code not in ents, code
        ents[code] = (t, lg, cid)
    out = bytearray()
    for code in sorted(ents):
        t, lg, cid = ents[code]
        out += code + bytes([t << 5 | lg]) + struct.pack("<I", cid)[:3]
    return bytes(out)


def lookup(blob, code):
    """(type, log2 size, chip id, found) for a 4-byte game code; unknown -> FLASH 512 KB."""
    lo, hi = 0, len(blob) // 8
    while lo < hi:
        m = (lo + hi) // 2
        e = blob[m * 8:m * 8 + 8]
        if e[:4] == code:
            return (e[4] >> 5, e[4] & 31, e[5] | e[6] << 8 | e[7] << 16, True)
        if e[:4] < code:
            lo = m + 1
        else:
            hi = m
    return UNKNOWN + (False,)


def default_blob():
    p = os.path.join(HERE, "..", "data", "gamedb.bin")
    if os.path.exists(p):
        return open(p, "rb").read()
    return build(XML)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("-o", default=os.path.join(HERE, "..", "data", "gamedb.bin"))
    ap.add_argument("--xml", default=XML)
    ap.add_argument("--check", metavar="BIN")
    a = ap.parse_args()
    if a.check:
        if not os.path.exists(a.xml):
            print("xml absent, skipped"); sys.exit(0)
        ok = build(a.xml) == open(a.check, "rb").read()
        print("gamedb.bin up to date" if ok else "gamedb.bin STALE"); sys.exit(0 if ok else 1)
    b = build(a.xml)
    open(a.o, "wb").write(b)
    print("%s: %d entries, %d bytes" % (a.o, len(b) // 8, len(b)))
