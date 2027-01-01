<!-- Written for NDSpire (#115) from GBATEK "DS Sound" and this emulator's sound unit behavior. -->
# The sound unit's behaviour, in words

What the reference model for `tests/suites/spu_mix` must do. The hardware is described in GBATEK, "DS Sound"
(https://problemkaputt.de/gbatek.htm: "DS Sound Channels 0..15", "DS Sound Control Registers", "DS Sound Capture",
"DS Sound Block Diagrams", "DS Sound Notes"); this page fixes the numbers and the corner cases as this emulator has them,
since the model must equal it to the bit. Where the two differ, this page wins (marked **E**: the emulator's own choice).
It holds facts only: no code was copied into it.

## Time

One output sample is made every 512 ticks of the sound clock (16.76 MHz). Within one sample the order is: channels 0 to
15 (each: its current value is taken, then its timer runs and steps it), capture unit 0, capture unit 1, the output stage
(**E**: channels are sampled at the start of the 512-tick window with no hardware FIFO startup delay).

## Registers

Offsets from 0x04000400. Channel n is at n * 0x10.

| Offset | Register | Bits kept on a write |
|---|---|---|
| +0x0 | SOUNDxCNT (32) | 0xFF7F837F. 0-6 volume, 8-9 divider, 15 hold, 16-22 pan, 24-26 duty, 27-28 repeat, 29-30 format, 31 start/busy |
| +0x4 | SOUNDxSAD (32) | 0x07FFFFFC |
| +0x8 | SOUNDxTMR (low 16), SOUNDxPNT (high 16, in words) | all |
| +0xC | SOUNDxLEN (32, in words) | 0x003FFFFF |
| 0x100 | SOUNDCNT (16) | 0xBF7F. 0-6 master volume, 8-9 left output, 10-11 right output, 12 / 13 channel 1 / 3 not to the mixer, 15 master enable |
| 0x104 | SOUNDBIAS (16) | 0x03FF |
| 0x108 | SNDCAP0CNT (byte 0), SNDCAP1CNT (byte 1) | 0x8F each |
| 0x110, 0x118 | SNDCAP0DAD, SNDCAP1DAD (32) | 0x07FFFFFC |
| 0x114, 0x11C | SNDCAP0LEN, SNDCAP1LEN (16, in words) | all |

Everything is 0 in a new unit. Reads give the register back as kept: SOUNDxCNT with its busy bit, SOUNDCNT, SOUNDBIAS,
SNDCAPxCNT with its busy bit, SNDCAPxDAD. The others are write-only.

### Register writes

A write has the offset of a register above, a mask of the byte lanes written and a value already in its lanes. Bits
outside the mask or outside "bits kept" do not change. A write to +0x8 is a write to TMR when the mask touches the low
half, then one to PNT when it touches the high half. A write to 0x108 is one to unit 0 when the mask touches byte 0, then
one to unit 1 when it touches byte 1; each takes the whole byte.

Beside its busy bit (bit 31) each channel has a hidden "playing" flag (**E**): only a playing channel sounds and steps.

- **SOUNDxCNT.** When this write changes bit 31 from 0 to 1, the master enable is on, and SAD is not 0 (**E**) or the format is 3:
  the channel starts. Otherwise, if bit 31 is now 0, it stops playing. Otherwise nothing: a busy bit set while the master
  enable is off, or written again while set, starts nothing. All other fields act at once on a playing channel. Hold has
  no effect (**E**).
- **SOUNDxSAD.** With format 3: only the register. Else, when SAD is not 0, the master enable is on and bit 31 is set, the
  channel starts (again); when any of these fails it stops playing (bit 31 stays) (**E**).
- **SOUNDxTMR, SOUNDxPNT, SOUNDxLEN.** Only the register. A new TMR is used at the next reload, new PNT and LEN at the
  next comparison.
- **SOUNDCNT.** When this write turns the master enable on, every channel with bit 31 set, and SAD not 0 or format 3,
  starts (**E**). When the master enable is off after it, no channel plays. Busy bits never change here.
- **SOUNDBIAS.** Only the register.
- **SNDCAPxCNT.** When bit 7 goes from 0 to 1, the unit's position becomes DAD and its timer the TMR of channel 1 (unit
  0) or channel 3 (unit 1).
- **SNDCAPxDAD.** The register, and always also position and timer as at a start (**E**).
- **SNDCAPxLEN.** Only the register.

**A channel's start:** its position becomes SAD, its timer TMR, and it plays. Format 2 (ADPCM): the 32-bit header at
SAD is read; the decoder's value is its low 16 bits, signed; the index its bits 16 to 22, at most 88; the low nibble is
next; the position moves on by 4. Format 3: channels 8 to 13 go to duty step 0; channels 14 and 15 set the noise register
to 0x7FFF. Formats 0, 1 and 3 leave the ADPCM decoder's values as they were; nothing touches the remembered loop values (**E**).

## A channel's sample

**The value taken** (before the timer runs):

- Format 0: the signed byte at the position, times 256. Format 1: the signed 16-bit word at the position (little-endian;
  16-bit accesses ignore address bit 0, 32-bit ones bits 0 and 1).
- Format 2: the decoder's value.
- Format 3, channels 8 to 13: of the 8 duty steps, the first 7 - duty are low, the others high (**E** for duty 7, which is
  always high here; GBATEK's notes have it always low). Channels 14 and 15: low when
  the noise register's last step shifted a 1 out, else high (high after a start). High is 0x7FFF, low is -0x7FFF.
- Format 3 on channels 0 to 7: 0.

**The timer** is 16 bits wide and counts up by 512 a sample. Each time it passes 0xFFFF, TMR is added to what is left, and
the channel makes one step; if that addition passes 0xFFFF again, another reload and step follow, and so on.

**A step:**

- Formats 0 / 1: the position moves by 1 / 2.
- Format 2: when the position is the loop start (SAD + 4 * PNT) and the low nibble is next, the decoder's value and index are
  remembered for the loop first. Then one nibble is decoded with the IMA step table (89 entries, 7 to 32767): the
  difference is step/8, plus step/4, step/2 and step/1 for bits 0, 1, 2 of the nibble, each division rounded down by itself.
  **E: bit 3 set adds the difference, clear subtracts it** (GBATEK has it the other way round; this only inverts phase
  when the header's initial sample is 0, and otherwise shifts deltas relative to the un-inverted initial value). The value is held at 0x7FFF when adding, at -0x7FFF when subtracting (so -0x8000 from a header
  stays until a subtraction). The index moves by -1, -1, -1, -1, 2, 4, 6, 8 for the low three bits, within 0 to 88.
  After the low nibble the high one is next; after the high one the position moves by 1 and the low one is next.
- Format 3, channels 8 to 13: the next of the 8 duty steps. Channels 14 and 15: the 15-bit noise register shifts right by
  one; when a 1 falls out it is then XORed with 0x6000. Channels 0 to 7: nothing.

**The end**, looked at after every step of formats 0, 1 and 2: the position is at or past SAD + 4 * (PNT + LEN).

- Repeat mode 1: the position becomes the loop start; for ADPCM the remembered value and index come back and the low nibble
  is next.
- Every other mode (0, 2, 3; **E** for 0 and 3): the busy bit is cleared, the channel stops playing, and it makes no
  further step in this sample (the reload that led to this step has been made). The value taken still counts in this sample.

**Volume.** With x the value taken, s = 4, 3, 2, 0 for divider 0, 1, 2, 3, and volume and pan where 127 counts as 128:
A = x * 2^s * volume, exact. Left is A * (128 - pan) / 128 rounded toward zero, then / 8 rounded down (toward minus infinity)
(**E**: mixed trunc-zero and arithmetic shift); right the same with pan. Both have 8 bits after the point.

Channel 1's and channel 3's left and right are remembered for the output stage (0 when they do not play). They join the mixer
unless SOUNDCNT bit 12 (channel 1) or 13 (channel 3) is set. All other playing channels always join it. The mixer is a plain
sum, wide enough never to overflow.

## Capture

Unit 0 records the mixer's left sum, unit 1 its right sum, of this same sample (**E**: SNDCAPxCNT bits 0 and 1, add and
source, have no effect). While bit 7 is set the unit's timer works as a channel's, with the TMR of channel 1 (unit 0) or 3
(unit 1). For each reload: the sum is held within -0x800000 to 0x7FFFFF; bit 3 set stores its bits 16 to 23 as a byte and
moves the position by 1; bit 3 clear stores bits 8 to 23 as a 16-bit word and moves it by 2. When the position is then at or
past DAD + 4 * LEN: with bit 2 set (one-shot) bit 7 is cleared, else the position becomes DAD. **E:** the reloads still
due in this sample go on after bit 7 is cleared, each with its store (and the check again). LEN 0 has no special case (**E**: GBATEK counts it as 1).

Stores are seen by every later read, in the same sample only by unit 1 (which reads nothing), so by channels from the next
sample on.

## The output stage

Left output: SOUNDCNT bits 8-9: 0 the mixer, 1 channel 1, 2 channel 3, 3 channel 1 plus channel 3. Right: bits 10-11, the
same with the right values. With the master volume v (127 counts as 128): out = sum * v / 128 rounded toward zero, then / 256
rounded down (**E**: mixed trunc-zero and arithmetic shift). The master enable is not looked at here (without it nothing plays).

- 16-bit output (**E**: the emulator's default; hardware PWM DAC is 10-bit): out + 64 * SOUNDBIAS, held within 0 to 0xFFFF, minus 0x8000.
- 10-bit output: out / 64 rounded down, plus SOUNDBIAS, held within 0 to 0x3FF, minus 0x200, times 64.

## The saved state

665 bytes, little-endian, no padding. The model reads and writes it, so that its state can be compared with the emulator's
and handed over. Bytes 0-61 and 358-382 belong to the GBA's sound and 657-664 are two empty queues: 0 in a new unit; the
model keeps what it loaded and writes it back.

| Offset | Content |
|---:|---|
| 62 | 16 bits: the playing flags, bit n = channel n |
| 64 / 128 | 16 x 32 bits: the ADPCM values / the remembered loop values |
| 192 / 208 | 16 x 8 bits: the ADPCM indexes / the remembered loop indexes |
| 224 | 16 x 8 bits: 1 when the high nibble is next |
| 240 | 6 x 8 bits: the duty steps of channels 8 to 13 |
| 246 | 2 x 16 bits: the noise registers of channels 14 and 15; bit 15 is the bit the last step shifted out |
| 250 / 314 | 16 x 32 bits: the positions / 16 x 16 bits: the timers |
| 346 / 354 | 2 x 32 bits: the capture units' positions / 2 x 16 bits: their timers |
| 383 / 447 | 16 x 32 bits: SOUNDxCNT / SOUNDxSAD |
| 511 / 543 | 16 x 16 bits: SOUNDxTMR / SOUNDxPNT |
| 575 | 16 x 32 bits: SOUNDxLEN |
| 639 / 641 | 16 bits each: SOUNDCNT / SOUNDBIAS |
| 643 | 2 x 8 bits: SNDCAPxCNT |
| 645 / 653 | 2 x 32 bits: SNDCAPxDAD / 2 x 16 bits: SNDCAPxLEN |
