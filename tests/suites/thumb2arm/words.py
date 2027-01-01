#!/usr/bin/env python3
# Written for NDSpire (#115) from the ARM Architecture Reference Manual, ARM DDI 0100I, and the interface in thumb2arm.h.
"""The ARM word of every Thumb halfword, by another way than thumb_to_arm: each one is written down as ARM assembler text
and arm-none-eabi-as makes the word. Prints the digest per group of 4,096 halfwords that analyze_records holds
thumb_to_arm to (words_want); words.py FILE also writes the 65,536 words. Only what has no assembler text is a .word."""
import subprocess
import sys
import tempfile
from pathlib import Path

COND = 'eq ne cs cc mi pl vs vc hi ls ge lt gt le'.split()
ALU = 'and eor lsl lsr asr adc sbc ror tst neg cmp cmn orr mul bic mvn'.split()


def rlist(bits):
    return '{%s}' % ', '.join('r%d' % i for i in range(16) if bits >> i & 1)


def multiple(name, base, bits, wb='!'):
    if bits:
        return '%s %s%s, %s' % (name, base, wb, rlist(bits))
    # an empty list has no text: the same instruction with r0 in the list, less that bit
    return (name, base, wb)


def arm(h):
    a, b, c, i5, i8 = h & 7, h >> 3 & 7, h >> 6 & 7, h >> 6 & 31, h & 255
    d, top = h >> 8 & 7, h >> 12
    if h >> 11 < 3:
        n = i5 or (0 if h >> 11 == 0 else 32)
        return 'movs r%d, r%d%s' % (a, b, ', %s #%d' % (('lsl', 'lsr', 'asr')[h >> 11], n) if n else '')
    if top == 1:
        return '%ss r%d, r%d, %s%d' % ('sub' if h >> 9 & 1 else 'add', a, b, '#' if h >> 10 & 1 else 'r', c)
    if top in (2, 3):
        return ('movs r%d, #%d' % (d, i8), 'cmp r%d, #%d' % (d, i8), 'adds r%d, r%d, #%d' % (d, d, i8), 'subs r%d, r%d, #%d' % (d, d, i8))[h >> 11 & 3]
    if h >> 10 == 0x10:
        op = ALU[h >> 6 & 15]
        if op in ('lsl', 'lsr', 'asr', 'ror'):
            return 'movs r%d, r%d, %s r%d' % (a, a, op, b)
        if op in ('tst', 'cmp', 'cmn'):
            return '%s r%d, r%d' % (op, a, b)
        return {'neg': 'rsbs r%d, r%d, #0' % (a, b), 'mvn': 'mvns r%d, r%d' % (a, b), 'mul': 'muls r%d, r%d, r%d' % (a, b, a)}.get(
            op, '%ss r%d, r%d, r%d' % (op, a, a, b))
    if h >> 10 == 0x11:
        x, m = a | (h >> 4 & 8), h >> 3 & 15
        return ('add r%d, r%d, r%d' % (x, x, m), 'cmp r%d, r%d' % (x, m), 'mov r%d, r%d' % (x, m), '%s r%d' % ('blx' if h & 0x80 else 'bx', m))[h >> 8 & 3]
    if h >> 11 == 9:
        return 'ldr r%d, [pc, #%d]' % (d, i8 * 4)
    if top == 5:
        return '%s r%d, [r%d, r%d]' % (('str', 'strh', 'strb', 'ldrsb', 'ldr', 'ldrh', 'ldrb', 'ldrsh')[h >> 9 & 7], a, b, c)
    if top in (6, 7, 8):
        name, scale = {6: ('str', 4), 7: ('strb', 1), 8: ('strh', 2)}[top]
        return '%s r%d, [r%d, #%d]' % (name.replace('st', 'ld', 1) if h & 0x800 else name, a, b, i5 * scale)
    if top == 9:
        return '%s r%d, [sp, #%d]' % ('ldr' if h & 0x800 else 'str', d, i8 * 4)
    if top == 10:
        return 'add r%d, %s, #%d, 30' % (d, 'sp' if h & 0x800 else 'pc', i8)
    if h >> 8 == 0xB0:
        return '%s sp, sp, #%d, 30' % ('sub' if h & 0x80 else 'add', h & 127)
    if h >> 9 == 0x5A:
        return multiple('stmdb', 'sp', i8 | (h & 0x100) << 6)
    if h >> 9 == 0x5E:
        return multiple('ldmia', 'sp', i8 | (h & 0x100) << 7)
    if top == 12:
        return multiple('ldmia' if h & 0x800 else 'stmia', 'r%d' % d, i8, '' if h & 0x800 and i8 >> d & 1 else '!')
    if top == 13 and h >> 8 & 15 < 14:
        return '.word 0x%x' % ((h >> 8 & 15) << 28 | 0xA << 24 | (i8 - (i8 & 128) * 2) & 0xFFFFFF)
    if h >> 8 == 0xDF:
        return 'svc #0x%x' % (i8 << 16)
    if h >> 11 == 28:
        return '.word 0x%x' % (0xEA << 24 | (h & 0x7FF) - (h & 0x400) * 2 & 0xFFFFFF)
    if h >> 12 == 15 or h >> 11 == 29 and not h & 1:
        return '.word 0x%x' % (0xE6000010 | h << 5)
    return '.word 0x%x' % (0xE7F000F0 | (h & 0xFFF) << 8 | h >> 12)


def words():
    text, less = ['.arm', '.syntax unified'], []
    for h in range(65536):
        t = arm(h)
        if isinstance(t, tuple):
            t, x = '%s %s%s, {r0}' % t, h
            less.append(x)
        text.append(t)
    with tempfile.TemporaryDirectory() as d:
        src, obj, out = Path(d, 'w.s'), Path(d, 'w.o'), Path(d, 'w.bin')
        src.write_text('\n'.join(text) + '\n')
        # (its remarks on MUL Rd, Rm, Rd and BX PC are right, and no matter here)
        subprocess.run(['arm-none-eabi-as', '-march=armv5te', '-o', obj, src], check=True, stderr=subprocess.DEVNULL)
        subprocess.check_call(['arm-none-eabi-objcopy', '-O', 'binary', obj, out])
        data = bytearray(out.read_bytes())
    for h in less:
        data[4 * h] &= 0xFE
    assert len(data) == 4 * 65536
    return bytes(data)


def digest(data):
    x = 0x811C9DC5                       # FNV-1a over whole words
    for i in range(0, len(data), 4):
        x = (x ^ int.from_bytes(data[i:i + 4], 'little')) * 0x01000193 & 0xFFFFFFFF
    return x


if __name__ == '__main__':
    w = words()
    if len(sys.argv) > 1:
        Path(sys.argv[1]).write_bytes(w)
    print(', '.join('0x%08Xu' % digest(w[g * 16384:(g + 1) * 16384]) for g in range(16)))
