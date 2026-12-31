# Sound, DMA, scheduler events, card transfers: audit report

Tree: `ccf98d0` (main + PR #54). All file:line numbers are that tree's. None of this is in the program; raw log: [`raw/sound-dma-events.md`](raw/sound-dma-events.md).

Six of the nine findings were built as prototypes and timed. Together they save 1.3 to 3.2 ms a frame in every NSMB, Mario Kart and
boot scene, and they make four scenes, three of them Platinum's, 0.12 to 0.15 ms slower. That loss is only partly explained (section 10)
and has to be solved before anything ships. Super Mario 64 DS gets 1.2 ms slower for a reason that is known and simple to fix (next section).

## How to read the numbers

- **MEASURED**: model ms per frame from a timed run. **COUNTED**: from a counter on the PC build or from the baseline's profile.
  **ESTIMATED**: reasoned, nothing was run.
- **Final build**: all six prototypes together, layout 0, whole bench window, against `audit-base`. Both sides have their profile (I
  retrained `spu gpu dma interp_glue`) and the new side has a link order padded by hand (section 10). These are the numbers to trust.
- **One switch off**: the final binary with one prototype switched off, against all on. Both sides are profiled, but the profile was
  trained with the new paths on, so the old path may be compiled as cold code. That probably overstates the gain a little.
- **Split without profile**: one binary in which those four modules have no profile on either side. It overstates: over the same 60 NSMB
  frames it says -2.671 ms, while a profiled build against the real baseline says -1.974. Use it for proportions only.
- **Layout 1** was run for Platinum only. For every other scene the second layout is missing.
- Nothing was run on a calculator.

### Final build, all six prototypes, layout 0 (MEASURED)

| Scene | Base ms | New ms | Change | Noise band |
|---|---:|---:|---:|---:|
| platinum-boot | 12.978 | 9.759 | -3.219 | 0.428 |
| nsmb-map | 74.087 | 71.354 | -2.733 | 0.301 |
| nsmb-intro | 76.924 | 74.430 | -2.494 | 0.512 |
| mkds | 76.554 | 74.096 | -2.457 | 0.363 |
| speedtrap | 36.140 | 33.923 | -2.217 | 0.325 |
| nsmb-intro2 | 42.414 | 40.320 | -2.094 | 0.190 |
| nsmb | 22.303 | 20.293 | -2.009 | 0.156 |
| nsmb-boot | 28.043 | 26.140 | -1.903 | 0.079 |
| mkds-menu-L3 | 11.313 | 9.931 | -1.382 | 0.050 |
| spirits_ds | 12.041 | 10.696 | -1.345 | 0.050 |
| mkds-boot | 16.751 | 15.414 | -1.337 | 0.309 |
| nmap | 16.587 | 15.925 | -0.663 | 0.602 |
| plat-bag | 8.068 | 7.495 | -0.573 | 0.030 |
| minecraftds | 28.991 | 28.569 | -0.422 | 0.109 |
| jamclown | 52.169 | 51.879 | -0.290 | 0.431 (inside) |
| delve | 76.629 | 76.936 | +0.308 | 0.367 (inside) |
| plat-door | 13.716 | 13.836 | **+0.120** | 0.074 |
| plat-walk-long | 16.470 | 16.608 | **+0.138** | 0.077 |
| platinum | 22.117 | 22.260 | **+0.143** (layout 1: +0.144) | 0.086 |
| traffic_escape | 14.424 | 14.570 | **+0.146** | 0.053 |

**The held-out scenes, run later with the same build** (layout 0, whole windows; hashes equal the base's):

| Scene | Base ms | New ms | Change | Noise band |
|---|---:|---:|---:|---:|
| acww | 66.319 | 63.883 | -2.436 | 0.359 |
| cvdos | 37.376 | 35.874 | -1.502 | 0.209 |
| zeldaph | 109.797 | 109.715 | -0.082 | 0.742 (inside) |
| mph | 47.867 | 47.868 | +0.001 | 0.272 (inside) |
| sm64ds | 38.963 | 40.186 | **+1.223** | 0.36 today (2.943 in the file is out of date) |

**Why sm64ds loses, and the fix.** Its sound output is "channel 1 + channel 3" on both sides, at every one of its 547 samples a frame (seen in the instruction counts of `Spu::windowSelect`). The capture loop (`capRun`) refuses that selection, but only after its whole set-up, and `deferRun` asks it again
at the next sample. COUNTED: 357 calls a frame of 258 instructions, and not one gets as far as the loop. All samples are still mixed one by one as before. So:
1. Let the loop do selection 3: left = left of channel 1 + left of channel 3, the same for right (`windowSelect`, case 3; both are kept apart in `winCh` already).
2. Test the selection first, before the units are read.
3. After a refusal do not ask again within the same `deferRun`: mix the rest of the run one by one.
4. If the loop can never serve the game's settings (selection, 8-bit unit, rate), let `deferAhead` return 0 so that nothing is deferred. Work that out when SOUNDCNT, SNDCAPCNT or SOUNDTMR 1 and 3 are written, not at each sample.

Not run with the final build: rockwrestler.

### What was checked for exactness on the final source

- 21 scenes (all but the held-out ones), PC build, against the **untouched** baseline binary: every frame's picture, all sound samples of
  the run, and a save state after the last frame. All byte-identical.
- `SPU=check` (NooDS's mixer beside ours at every sample): 4.45 million samples over 8 scenes, 0 differing. That build has deferral
  compiled out, so it covers the reverb rule (section 1) and the silent channels (section 7), not deferral itself.
- Suites, host and ARM: `spu_mix line_quick gx_dma snd_drv dl_watch tlb jit_io7 irq_memo`: 0 failed. `ev_switch`: **1 check fails** on both
  targets because of section 3 (explained there); on the clean tree it passes (run on the host only).
- Checked a second time, ARM program rebuilt from the final patch alone: nsmb, mkds and platinum, 69 frames each: every picture, all sound and the save
  state identical to the baseline program. 40 frames: nsmb 23.521 to 21.527, mkds 85.655 to 83.141, platinum 28.146 to 28.319.
- The five held-out scenes, ARM program, 69 frames each: every picture, all sound and the save state identical.
- **Not checked**: ARM pictures of the other scenes, and `jit_lockstep`, `jit_ident`, `snd_shadow_games` and the game
  suites were not run.

---

## 1. Sound samples are never deferred while a capture unit runs

Issue: [#64] (1.9).

Kind: NOT PROPERLY DONE. Touches EXP-0039, EXP-0084 (P6), "spu-late".

### 1.1 What is wrong today

Every sound sample is a scheduler event, every 1,024 cycles, 547 a frame. "spu-late" already removes most of them while the ARM7 is
halted, but it switches itself off as soon as a capture unit is on:

- `Spu::deferGate` ([`spu.h:303`]) sets `deferGo` to `deferOn || (deferN && !capturing())`, so `Spu::runSample` ([`spu.cpp:593`]) takes the plain path.
- `Spu::deferAhead` ([`spu.cpp:708`]) returns 0 when `capturing()`.
- Each event then runs `mixSample` ([`spu.cpp:617`]), `windowSample` ([`spu.cpp:1544`]), `captureSample` ([`spu.cpp:2485`]), `windowSelect` ([`spu.cpp:1609`]), `outputSample` ([`spu.cpp:2581`]).

NSMB and Mario Kart capture all the time: the SDK's output effect records the mix into two buffers, the ARM9 works on them, and channels
1 and 3 play them back. Their registers never vary: both units on, 16 bit, looping, 512 words, SOUNDTMR 0xFE00, left output from
channel 1, right from channel 3.

EXP-0084 dropped the idea because "capture stores are guest memory the ARM7 reads". With `sndhle=3` that is no longer true. COUNTED: the
ARM7 is halted at 546.5 of the 547 samples, and the reader is the ARM9's effect callback, about once a frame.

| COUNTED, base profile, ms a frame | runSample | windowSelect | Core::schedule (all events) |
|---|---:|---:|---:|
| nsmb | 0.817 | 0.211 | 0.327 |
| nsmb-map | 1.119 | 0.265 | 0.357 |
| nsmb-intro | 1.096 | 0.271 | 0.409 |
| mkds | 1.097 | 0.256 | 0.385 |
| mkds-menu-L3 | 0.704 | 0.182 | 0.287 |

On top of that each event costs its dispatch and, while the ARM9 runs, the end of a slice (`stub_run`, 0.32 to 0.55 ms for all events).

A second gap: `Spu::captureLocked` ([`spu.cpp:1441`]) lets the two playback channels be decoded ahead only at SOUNDTMR 0xFE00. Platinum's
opening uses 64489, so there channels 1 and 3 are mixed one sample at a time through `windowOthers` ([`spu.cpp:1575`]), 496 samples a frame.

### 1.2 Numbers

- Final build: every capture scene in the table above (nsmb*, mkds*, platinum-boot), but together with the other prototypes.
- Alone, NSMB, split without profile, first 60 frames: 24.486 to 22.728, **-1.758** (overstated). With section 2 and 3 on top: 22.041.
- COUNTED with the prototype: 95 to 97% of the samples of NSMB and Mario Kart are mixed in one loop; 5 to 6 deferrals and 1 to 3 guard hits a frame.

### 1.3 How to build it

**State** (all fits in padding, so `sizeof(Core)` stays 9,487,408 and no member moves):
- after `deferGo` ([`spu.h:310`]): `uint8_t capOk` (the feature is on: block CPU with slices, loose timing, the switch) and
  `uint8_t capHold` (samples left without deferral).
- after `endAt[16]` ([`spu.h:340`]): `uint8_t capGuard, capP0, capPn` (guard armed; the guarded 16 KB pages of main RAM are `capP0` to `capP0 + capPn`,
  counted modulo 256, which is one 4 MB mirror).

**Step 1, the gates.** In `deferGate`, `deferGateOk` ([`spu.h:136`]) and `deferSample` ([`spu.cpp:723`]) replace `!capturing()` by `(capOk || !capturing())`.

**Step 2, `deferEvent` ([`spu.cpp:734`]).** Defer the event's own sample too:
1. Run the samples deferred earlier (`(deferEnd - nextSample) >> 10` of them), clear `deferOn` and `capGuard`.
2. Ask `deferAhead` for `r`, the number of samples *from this one on* that may wait.
3. If `r > 0`: `nextSample = now`, `deferOn = 1`, `deferEnd = now + 1024 * r`. Otherwise mix this sample now, `nextSample = now + 1024`, `r = 1`.
4. `spuWake = deferOn`, and schedule the next event at `+1024 * r`.

**Step 3, `deferAhead`.** Return 0 when the ARM7 runs, in a silent mode, or while capturing without `capOk`. While capturing with `capHold > 0`,
count it down and return 0. With no window open: nothing enabled and no capture gives `deferN + 1`; nothing enabled with capture gives 0;
otherwise open one with `startWindow` ([`spu.cpp:1456`]), 0 if it refuses. Return 0 if any enabled channel is not in `winA`. Else
`r = min(winLen - winPos, deferN + 1)`, and while capturing ask step 4.

**Step 4, arm the guard.** For each unit that is on: refuse if it is one-shot (SNDCAPCNT bit 2) or its position is outside its buffer. Take the
lowest start and highest end of the buffers; refuse outside 0x02000000-0x02FFFFFF or over 64 KB apart. Set `capP0`, `capPn`, `capGuard`, and set the
ARM9's software-TLB entries of those pages to `TLB_UNFILLED`. An entry's index is `(0x02000000 >> 14) + page`; main RAM has four mirrors, so
also `+0x100`, `+0x200`, `+0x300`. Put that function next to `blk_vram_guard` ([`interp_glue.cpp:966`]), which does the same for due 2D lines.

**Step 5, the guard's hit.** `BlkGlue::tlb_fill` ([`interp_glue.cpp:565`]) is the only place where an entry is filled, and every fast path must go there for an
unfilled entry. At its top: if `capGuard` is set, the CPU is the ARM9 and the index is in main RAM, call `capTouch(index & 0xFF)`. If the page is
a guarded one, `capTouch` calls `deferExit(now)`, sets `capHold = 8` and clears `capGuard`. `now` is `Core::globalCycles`, which holds the access's own start time
there (`jit_sync_out`, [`jit.c:1200`]). `deferExit` puts the event back at the next sample; `jit_after_slow` ([`jit.c:1286`]) then shortens the running slice by itself.

**Step 6, everything that must bring the samples up to date first:**

| What | Where | State today |
|---|---|---|
| Sound register read or write (ARM7 DMA, HLE driver), so also a channel or capture start | `syncLate` ([`spu.h:116`]) in every accessor | there |
| ARM7 wakes | `Interpreter::unhaltAct` ([`interpreter.cpp:273`]), `spu_defer_wake` ([`spu.cpp:704`]) | there |
| HLE sound driver runs | `sndHleSpuSync` ([`snd_hle.cpp:873`]) from `iterate` ([`snd_hle.cpp:593`]) and `toSilent` ([`snd_hle.cpp:677`]) | there |
| State save and load | [`save_states.cpp:89`] and 136, [`noods_core.cpp:657`] and 678 | there |
| Frontend reads the sound ring | `deferDrain` ([`spu.h:139`]) | there |
| Clock reset | `lateShift` ([`spu.h:119`]) | there |
| ARM9 load or store in a guarded page | step 5 | **new** |
| DMA of either CPU that can reach a guarded page | top of `Dma::transfer` ([`dma.cpp:130`]) | **new** |
| ARM9 BIOS call (reads and writes past the TLB) | `interp_g_swi` ([`interp_glue.cpp:1118`]), before `execute` | **new** |
| Cheats | `ActionReplay::applyCheats` ([`action_replay.cpp:95`]) | **new** |

The last three only mix what is due (`deferMix(now)`); the guard stays. A one-shot channel's end needs nothing: its busy bit is only visible through a
register read, which syncs. The ARM7 cannot read a buffer without waking. For the DMA test a range `[a, a + bytes)` hits when `a >> 24 == 2` and
`((((a + bytes) >> 14) - capP0) & 0xFF) <= capPn + (((a + bytes) >> 14) - (a >> 14))`; treat a counting-down transfer as a hit.

**Step 7, the loop.** In `deferRun` ([`spu.cpp:777`]), for runs with capture or output selection: split the run at the next one-shot end (`endAt[i] - winPos`),
run the part before it in one loop and the ending sample through `mixSample`. The loop, for `n` samples:
1. For each unit: value = `winMix` left (unit 0) or right (unit 1), clamped to -0x800000..0x7FFFFF, `>> 8`, stored as a halfword; wrap at the buffer's end. At
   TMR 0xFE00 it stores once a sample and its timer does not change; below that add 512 a sample and store when the 16-bit timer overflows, then add TMR.
2. Output: left and right from `winMix` or `winCh[0/1]` as SOUNDCNT bits 8-11 say, then `outputSample`'s volume, bias and clamp, into the ring.
3. Advance `sndCapCurrent`, `sndCapTimers`, `tapWrite`, `tapCount`, `winPos`.

Doing one unit after the other is allowed because no channel of the window can read what it stores (that is what `winA` means).

**Left to the old path** (one `mixSample` a sample; asking again at every sample is what makes sm64ds slower, see "How to read the numbers"): 8-bit units, TMR above 0xFE00, a buffer page that is not plainly writable (`storePtr7h` returns null:
decoded code or a watched display list), two overlapping buffers, output "channel 1 + 3", no ring. Not deferred at all: one-shot units, buffers
outside main RAM, a channel that is not decoded ahead.

**Step 8, the reverb rule at any rate** (`captureLocked`). Channel and unit share one reload value. If their timers are also equal, both take the same steps in
every sample. Let `P` be the steps before the window's last sample: `n - 1` at 0xFE00 (there the timers only need to be >= 0xFE00); otherwise with
`x = (n - 1) * 512` and `t0 = 0x10000 - timer`, `P = 0` if `x < t0`, else `(x - t0) / (0x10000 - TMR) + 1`. With `d` = unit position minus channel position, modulo the
length `l` in bytes, the channel may go ahead when `2P < l` and (`d == 0` or `d > 2P`).

### 1.4 Traps

- My first version drained at **every** DMA. NSMB has 192 H-blank DMAs a frame, so the loop ran in 230 tiny pieces: 107,000 instructions a frame
  instead of 21,000. Test the address first.
- Lines inserted into spu.h and memory.h shifted the inline functions below them. The profile is keyed on line numbers: 15 modules silently lost it and
  Platinum looked 0.6 ms slower. Keep header line numbers (extend lines, add at the end) and read `build/arm-pgo/nopgo.txt` after every build.
- I first kept the hold as a time. That needs the clock-reset shift and 4 more bytes in Core. A count of samples does the same.
- `spu_mix` compiles spu.cpp alone: functions moved to a new file need stubs under `SPU_UNIT_CORE`, or it does not link.
- Remaining theoretical difference: today a sample's store appears at the first check point after its time, with the guard at the exact access time. They
  differ only if the ARM9 touches the halfword being captured inside that same block. No scene showed it.

### 1.5 How to test

Whole runs with the switch off and on, and against an untouched binary: pictures, sound, end state. `SPU=check` for step 8. `spu_mix`, `ev_switch`
(its deferral test), `snd_shadow_games`, `jit_lockstep`. Add a case to `ev_switch`: capture on, ARM9 reads and writes a buffer between events, against one event a sample.

### 1.6 Order

First. Sections 2 and 3 do nothing in capture games without it, because an event every 1,024 cycles never leaves a 2,130-cycle line free.
Retrain `spu`, `interp_glue`, `dma`.

---

## 2. Quiet scanlines cost two events each while both CPUs are halted

Issue: [#64] (1.9).

Kind: NOT ADDRESSED (EXP-0040, "Not done": "line events while both CPUs are halted").

### 2.1 What is wrong today

Every line runs `Gpu::scanline256` ([`gpu.cpp:439`]) and `Gpu::scanline355` ([`gpu.cpp:685`]), 526 events a frame, also when both CPUs sleep and nobody can see VCOUNT move.
`rangeIdleLines` ([`gpu.cpp:724`]) and `batchIdleLines` ([`gpu.cpp:814`]) pass over such lines, but only between the replayed H-blank interrupts of Platinum.

COUNTED, lines of 263 with both CPUs halted: plat-bag 231, mkds-menu-L3 231, platinum-boot 229, speedtrap 217, traffic_escape 215, jamclown 211, spirits_ds 204,
nsmb-boot 179, nsmb 175, mkds-boot 164, nsmb-intro2 149, mkds 145, minecraftds 96, nsmb-intro 89, nsmb-map 69, platinum 10.
In plat-bag 526 of the 554 events of a frame are line events.

### 2.2 Numbers

- plat-bag, one switch off, 60 frames: 8.953 to 8.507, **-0.445** (probably slightly overstated).
- NSMB, split without profile, 60 frames: on top of section 1, 22.728 to 22.041, **-0.687**; without section 1 only -0.021. All of NSMB's gain needs section 3.
- traffic_escape gets slower: 26,400 instructions and 0.191 ms a frame of refused attempts (2.4).
- COUNTED, lines passed over a frame: plat-bag 215, mkds-menu 207, nsmb 160, nsmb-intro2 137, mkds 129, minecraftds 97, nsmb-intro 83, nsmb-map 64.

### 2.3 How to build it

At the end of `scanline256`'s quick path (before [`gpu.cpp:491`]), if both CPUs are halted, call a new `Gpu::haltLines()`. It returns `count`, the lines passed
over; then schedule the next H-blank at `2130 * (count + 1)`. Inside, `t` is the current time and `first = vCount + 1`:

1. Refuse with a 2D thread, a frameskip count, `displayCapture`, `lineQuickOff`, a set V-count flag (DISPSTAT bit 2) on either CPU, or display mode 3 on either
   engine. Refuse if a CPU has the H-blank interrupt on in DISPSTAT **and** in IE. (In DISPSTAT only: the request bit is already set by this line, so nothing changes.)
2. Walk the queue from index 1 (index 0 is this running event). The next line start must be at `t + 594`. `stop` is the time from now to the **first** event that is
   not a line start. Refuse if `stop <= 2130`.
3. `end` = 192 for visible lines, else 262; 143 if `first <= 143`; 215 if not visible and `first <= 215`. Refuse for `first == 192`. Cut `end` at both CPUs' V-count lines.
   Then `end = min(end, first + (stop - 1) / 2130)`.
4. 3D: the line is a 3D line if `dirty3D`, DISPCNT bit 3 and (`first < 144` or `first >= 215`); its 3D line `d3` is `first + 48` or `first - 215`. Refuse if it is not being drawn
   (`draw3D` false) or `canFastNoop(d3)` ([`gpu_3d_renderer.h:56`]) is false; refuse a visible line of a drawn engine A with 3D on while `draw3D` is false.
5. 2D, each engine: a drawn one needs `g2dDue` and `canLineDueFast(first)`, and `idleEnd` ([`gpu_2d.h:110`]) cuts `end` at window edges. A hidden one needs `dueN == 0`,
   no display mode 0 or 3 and no line in the range with `fbFlag24` set.
6. `count = end - first`. Drawn engines: `idleDue(first, count)`. Hidden ones: `internalX += PB * count`, `internalY += PD * count` for BG2 / BG3 as `skipPlan` says, and `skipped2D += count`.
   3D: `advanceFastNoop(d3 + count - 1)`. Video counters by `count`. `vCount = end - 1`.
7. Move the line-start event: remove it and insert it at its time `+ 2130 * count`. Ties keep their order, because the real events would also have been queued after everything queued now.

### 2.4 Traps

- `EventQueue::remove` ([`core.h:142`]) takes the soonest event of a task. The running H-blank event is still at the head, so removing `NDS_SCANLINE256` would take the
  wrong one. Only move the line start, and let the caller schedule the next H-blank.
- My first queue walk let a later event overwrite `stop`. I found it by reading.
- `idleEnd` refuses hidden engines with affine layers, so mkds, plat-bag and jamclown gained almost nothing until step 6 did their registers by multiplication.
- A refusal is not free. traffic_escape is refused at step 4 on nearly every line, Platinum 9.5 times a frame at step 1. **Not fixed.** Test the H-blank
  interrupt and `draw3D` before the call, and do not try again in the same frame after a refusal that cannot change within it.
- `haltLines` lies in slow memory and is cold: about 3,900 cycles a run in mkds-menu (that build had no profile). Keep it small or give it room in the fast stretch.

### 2.5 How to test

`line_quick` compares two cores, one with all quick paths off. I extended it: both CPUs halted, silent sound, random registers, random timers,
scroll-table DMAs, compared at V-blank only, since between two of them the quick core runs ahead. Result on the host: 7,809 runs over 105,243 lines, 722 comparisons, 0 differing.
Must be identical: state files, framebuffers, the engines' internal registers, `lineFields`, video counters.

### 2.6 Order

After section 1. Retrain `gpu`.

---

## 3. H-blank DMAs that write the value the register already holds

Issue: [#64] (1.9).

Kind: NOT ADDRESSED.

### 3.1 What is wrong today

`scanline256` triggers the armed H-blank channels ([`gpu.cpp:471`]). Each becomes an event of its own, then `Dma::transfer` ([`dma.cpp:130`]) moves one unit through
`Memory::read`, `Memory::write` and the I/O path. COUNTED: nsmb, nsmb-intro and nsmb-intro2 do this on all 192 visible lines, for BG1HOFS, and **the value changes on 3 to 4
lines a frame**. nsmb-boot averages 149 a frame. delve writes two scroll registers a line (384 a frame, 9 and 14 changes).

In NSMB every line on which both CPUs are halted has such a DMA, so section 2 alone cannot pass over a single one.

### 3.2 Numbers

No run of its own. NSMB's -0.687 in section 2 belongs to this part, by the count above; it comes from the build without profile and is overstated.

### 3.3 How to build it

1. **Run the DMA without an event.** In `scanline256`, instead of `trigger(2)`, remember the mask of enabled channels in H-blank mode (`(DMACNT & 0xB8000000) == 0x90000000`). After the
   H-blank flag and interrupts, if `startDelay == 0` (loose timing) and the next queued event is later than now, call `transfer(i)` for each channel in order. Otherwise
   `trigger(2, mask)` as today. The event would have run right after this one, so the order is the same.
2. **Pass over quiet ones.** In section 2, for visible lines with an armed channel, cut `end` to the number of lines whose next table values equal the register. A channel qualifies only if:
   repeat on, end interrupt off, source counting up, one unit per line, destination fixed (2) or reloading to DMADAD (3), destination a BGxHOFS / BGxVOFS register of either engine
   (offset 0x10 to 0x1F), source and destination aligned, and the table in one mapped 4 KB page (stop at its end). Compare `value & 0x1FF`; a word covers HOFS and VOFS. Anything else: no lines.
3. At the commit add `unit * count` to the channel's internal source address. Nothing else changes: count and destination reload to the same values.

### 3.4 Traps

- The replay of interrupt responses (irq_memo.h) counts events to know that nothing happened. A transfer without an event must invalidate it: I lowered `quickLines` by one.
- [`ev_switch.cpp:107`] fails (0 instead of 20): it expects the transfer to run as a `DMA9_TRANSFER1` event. The next check, that the words arrived, passes. The expectation has to change with this step.

### 3.5 How to test

The extended `line_quick` had 296 scenarios with a scroll table (half and word units, both engines, runs of equal values). Plus the NSMB scenes and delve.

### 3.6 Order

With or after section 2. Step 1 is separate and optional. Retrain `gpu`.

---

## 4. The sound HLE refuses older SDK drivers (cvdos, sm64ds)

Issue: [#80] (2.6).

Kind: NOT ADDRESSED. Nothing was built. Both games are held-out scenes: move one to games.txt or use another game of that age.

### 4.1 What is wrong today

The HLE runs in every other retail scene. In cvdos and sm64ds `sndScanDriver` ([`snd_hle.cpp:1006`]) finds the driver's loop and tables, then `sndDriverShapeOk` ([`snd_hle.cpp:1117`]) refuses,
because it wants exactly 34 commands (`cmp rX, #0x21`, 1123; 35 branches, 1128). COUNTED in the games' memory: cvdos's driver has **32** commands, sm64ds's **30**.
So the real ARM7 code plays the sound. With sound off the fast path is lost as well (read in the code, not run).

### 4.2 Numbers

- MEASURED on NSMB with the baseline binary, warm, 60 frames: HLE off 27.234, on 21.557, so the HLE saves **5.7 ms a frame** there.
- COUNTED in the base profile, only the ARM7's code and memory stubs: 2.1 ms a frame in sm64ds, 1.6 in cvdos.
- ESTIMATED gain: 2 to 5 ms a frame in such games. The upper end is NSMB's figure carried over, which is a guess.

### 4.3 How to build it

I matched every command handler with Mario Kart's by its instructions:

- **32 commands (cvdos)**: PREPARE_SEQ and START_PREPARED_SEQ do not exist. 0 and 1 are START_SEQ and STOP_SEQ; old number `n >= 2` is today's `n + 2`. 30 of the 32 match at 0.95 or better.
  PAUSE_SEQ (0.63) and READ_DRIVER_INFO (0.86) differ; the old START_SEQ handler looks like today's PREPARE_SEQ, so check that it also starts the player; CHANNEL_TIMER / VOLUME / PAN are placed by order, since two of them have the same code.
  Whole code tree: 90 of 116 functions identical to NSMB's. For scale: Mario Kart, which the HLE already covers, has 110 of 116.
- **30 commands (sm64ds)**, old to today's: 0-1 as now, 2 PAUSE_SEQ (likely), 3-8 are 6-11, 9-10 are 12-13, 11-13 are 14-16, 14 is 17, 15 is 18, 16-18 are 19-21, 19 is 22, 20 is 23, 21 is 25,
  22-24 are 26-28, 25 is 29, 26 is 33, 27-29 are 30-32. SKIP_SEQ and MASTER_PAN are missing too, and eleven handlers differ clearly (below 0.75). Do this one second, if at all.

Steps for the 32-command driver:
1. Let `sndDriverShapeOk` accept `#0x1F` with 33 branches (and the halfword table form with 32 entries, 1143) and return which variant it is.
2. Keep the variant with the addresses that are found again at every load (`SndDrvInfo`), not in the state trailer.
3. Translate the number wherever a list is read: `SndDrv::commandList` ([`snd_drv.cpp:1618`]), `listRefused` ([`snd_drv.cpp:276`]), `SndHle::book` ([`snd_hle.cpp:549`]), `scanList` ([`hle_arm7.cpp:626`]), the alarm scan and the
   `switch (cid)` (783) in `fastTrySnd` ([`hle_arm7.cpp:645`]).
4. Translate back for commands the HLE sends to the real driver: all callers of `sndInject` ([`hle_arm7.cpp:169`]), i.e. [`hle_arm7.cpp:234-245`] and 750, [`snd_hle.cpp:655`].
5. `infoCase(33)` ([`snd_hle.cpp:1355`]) and `resumeVar` 24 and 22 (1245) need the driver's own numbers: 31, 22, 20.
6. The silent HLE recognises SHARED_WORK (29, there 27) before any scan ran. Scan at the first sound list, so the variant is known.
7. Read the 26 functions that differ and give `SndDrv` a variant where the behaviour differs. I have not read them.

### 4.4 Traps

- Number 29 means INVALIDATE_BANK in the 32-command driver and INVALIDATE_WAVE in the 30-command one. `scanList` takes it for SHARED_WORK today (section 11).
- "sndhle engaged=0" in a log does not mean refused. `engaged` counts starts at SND_Init only; `why=3` is an HLE that came from the save state. `why=5` is a refusal.

### 4.5 How to test

`snd_shadow_games` with a game of that SDK: every register write equal to the real driver's. Then sound against the real driver, states across a load, and a forced handoff (`sndfail=N`).

### 4.6 Order

Independent. With it sections 1 to 3 also reach these games more often, because the ARM7 sleeps.

---

## 5. DMA moves everything word by word

Issue: [#65] (1.10).

Kind: NOT PROPERLY DONE. EXP-0038 steps 2 and 3, dropped "under the 1% noise line".

### 5.1 What is wrong today

Only GXFIFO transfers have a fast path (`gxFifoFast`, [`dma.cpp:73`]). All others loop in `Dma::transfer`, words at 143 and halfwords at 168, with a full `Memory::read` and `Memory::write` per unit.
A write to OAM also goes through `onVideoWrite` ([`memory.cpp:86`]) and `writeFallback` ([`memory.cpp:920`], OAM at 956).

COUNTED a frame: RAM to OAM 512 words in all nsmb and mkds scenes, 512 to 1,024 halfwords in homebrew; RAM to VRAM 2,206 words in speedtrap, 309 in spirits_ds, 218 in plat-bag; fill to RAM 337 words in mkds;
ARM7 RAM to WRAM 573 words in delve. Base profile: speedtrap spends 1.86 ms in this path, NSMB about 0.48.

### 5.2 Numbers

- speedtrap, one switch off, 60 frames: 34.760 to 33.034, **-1.726** (probably slightly overstated).
- NSMB, split without profile, 60 frames: 24.486 to 24.269, -0.217.
- delve gains nothing overall: most of its transfers are H-blank DMAs of one unit.

### 5.3 How to build it

New function `Dma::blockRun(channel, srcCnt, dstCnt)` in a file of its own. It returns how many units it moved; the two loops then start at that index instead of 0. So it can stop anywhere and the old
loop finishes. Call it only when the start mode is not 7 (GXFIFO) and the count is at least 4.

1. **Address control.** Source: 0 counts up, **2 and 3 both leave it fixed**, 1 counts down. Destination: 0 and 3 count up, 1 down, 2 fixed. Return 0 for a source of 1 or a destination of 1 or 2.
2. Return 0 in GBA mode or when the lockstep store log is on.
3. **Width**: 4 bytes with DMACNT bit 26, else 2. Work on both addresses rounded down to the width; that is what `read<T>` / `write<T>` do. The registers keep their low bits: only add the bytes moved.
4. **Fixed source**: DMAxFILL (0x040000E0-EF, ARM9 only) through `readDmaFill`, or one unit from a mapped page. Repeat a halfword into both halves of a word.
5. **Pieces**: at most to the end of the destination's 4 KB page and, when the source counts, of the source's. Pointers from `readMap9B` / `writeMap9B` (ARM9, without TCM) or `readMap7` / `writeMap7`. These maps
   already contain the mirrors. A null source pointer ends the run.
6. **OAM** (ARM9, region 7): offset `& 0x7FF`, at most to the end of that engine's 1 KB. Call `onVideoWrite` once, compare, and only if something differs copy and raise `oamGen[engine]` once.
7. **Everything else mapped** (main RAM, WRAM, VRAM): end the run if the page has a non-zero entry in `blkCodePages` (decoded code or a watched display list; the word loop does the checks), if the piece
   overlaps its source, or for palettes (region 5, which need their shadow). For VRAM call `onVideoWrite` once **before** the copy: it draws the due 2D lines and raises the VRAM counter. Then copy or fill.
8. Unmapped and I/O destinations have no pointer and end the run.

Timing and the end of the transfer stay as they are ([`dma.cpp:194-223`]): instant, reload on repeat, enable bit, `updateArmed`, interrupt.

### 5.4 Traps

- My first version treated source control 3 as counting up. The word loop only tests for 0 and 1, so 3 is fixed. **All 21 scenes passed with the bug in it**; I found it by reading. It needs a test of its own.
- One `onVideoWrite` per piece is enough because nothing becomes due inside a transfer. The generation counters end at other values than before, which is fine: they are only compared for change.

### 5.5 How to test

`gx_dma` has two cores and a switch to force the word loop (`fastOff`): add random transfers over all address controls including 3, both widths, odd addresses, page and OAM engine boundaries, overlaps, fills, code pages
and both CPUs, and compare RAM, VRAM, OAM, registers and the event queue. Then speedtrap, spirits_ds, plat-bag, nsmb, mkds.

### 5.6 Order

Independent, the simplest one to ship alone. Retrain `dma`.

A second version of the same idea (`Dma::runFast`) is in [`stores-capture.md`](stores-capture.md), section 5: it also does palettes and gives cvdos -1.53 ms. Build one of the two; that section says which parts to take.

---

## 6. The ARM7 reads the save chip through the slowest path

Issue: [#79] (2.5).

Kind: DONE after the audit, as 6.3 says (`JIO7_AUX`): platinum-boot 13.00 to 11.03 ms, mkds-boot 16.81 to 16.21. The tests of 6.5 are in `block_interp` and `jit_io7`; saved in Platinum, reset and
loaded again, with the family on and off: the same pictures, sound and state files.

### 6.1 What is wrong today

The JIT serves the ARM7's sound, timer, SPI, RTC, DISPSTAT and IPC registers directly, by families (`JIO7_*`, [`cpu_select.h:52-61`]). The card's backup chip, AUXSPICNT (0x040001A0) and AUXSPIDATA (0x040001A2), is in
none of them. Each access goes `stub_mem_slow`, `jit_c_mem`, `jit_g_read`, `Memory::ioRead7`. The SDK reads a save byte by byte: write a byte, poll the busy bit, read it.
COUNTED in platinum-boot, averaged over 1,199 frames: 451 reads of AUXSPICNT, 226 reads and 226 writes of AUXSPIDATA a frame.

### 6.2 Numbers

platinum-boot, one switch off, whole window: 11.980 to 9.759, **-2.221** a frame. Only frames that read or write the save gain. Saving inside a game should gain as well; I did not time that.

### 6.3 How to build it

Add family bit 128 and handle the two registers in three places in interp_glue.cpp, beside the SPI cases:
1. `jit_io7_read` ([`interp_glue.cpp:1536`]): AUXSPICNT as a halfword (`readAuxSpiCnt(1)`), AUXSPIDATA as a byte or halfword (`readAuxSpiData(1)`; the byte after it is no register).
2. `jit_io7_write` ([`interp_glue.cpp:1607`]): `writeAuxSpiCnt(1, 0xFFFF, v)` for a halfword, `writeAuxSpiData(1, (uint8_t)v)` for a byte or halfword.
3. `jit_io7_thunk` ([`interp_glue.cpp:2015`]): four small functions for the same forms, class 0 (no new budget after the call). That is right because `writeAuxSpiData` ([`cartridge.cpp:512`]) and `writeAuxSpiCnt` ([`cartridge.cpp:496`]) schedule nothing and send no interrupt.

Other widths keep the C path.

### 6.4 Traps

`jitio7` defaults to `JIO7_ALL`; raise that constant too, or nothing changes.

### 6.5 How to test

`jit_io7` passes, but it does not cover the new registers: add them. Then platinum-boot, and a save and reload in a game with the save file compared.

### 6.6 Order

Independent and small. Retrain `interp_glue`.

---

## 7. PCM channels at volume 0 are mixed in full

Issue: [#83] (2.9).

Kind: NOT ADDRESSED.

### 7.1 What is wrong today

`Spu::chanBatch` ([`spu.cpp:1672`]) reads, multiplies and adds every sample of a channel whose left and right volume are both 0. Homebrew sound libraries leave unused channels running like that. COUNTED:
all 4,594 channel-samples a frame in delve, all 4,229 in spirits_ds, 326 in speedtrap. Retail games: 0 to 3%, all ADPCM.

### 7.2 Numbers

One switch off: spirits_ds 10.993 to 10.564, **-0.429** (60 frames); delve 79.725 to 79.240, -0.484 (40 frames). In the final build delve does not gain, because other parts cost it as much.

### 7.3 How to build it

At the top of `chanBatch`, for `volL == 0 && volR == 0`, 8- or 16-bit PCM and `end != 0`, use the silent mode's arithmetic for all `k` samples:
1. `silTimer` ([`spu.cpp:856`]) gives the steps `n` and the new timer.
2. If `n < silToEnd(cur, end, kind)` (871): `cur += n << kind`, store the timer, return `k`.
3. Else if the channel loops: `cur = silAdvance(...)` (876), store the timer, return `k`.
4. Else (a one-shot ends inside the window) take the usual path, which finds the sample it ends in.

ADPCM must still be decoded, because its state matters when the volume returns. Leave it alone.

### 7.4 Traps

About half of delve's work still takes the usual path. I did not look into why; one-shot ends inside the window are my guess. If so, `silSamplesFor` gives the ending sample and `silChanEnd` the state after it.

### 7.5 How to test

`SPU=check` on delve, spirits_ds and speedtrap (0 differing in 3.1 million samples), `spu_mix`.

### 7.6 Order

Independent. Retrain `spu`.

---

## 8. Line events while the ARM9 runs (design only)

Issue: [#90] (2.16).

Kind: NOT ADDRESSED. EXP-0040 rejected it because fewer events move the slices. With the ARM7 halted there is no interleaving to move; sample deferral already relies on that.

**Today.** COUNTED, lines a frame with the ARM9 running and the ARM7 halted: nsmb-map 194, nsmb-intro 173, minecraftds 165, mkds 118, nsmb-intro2 114, nsmb 88, platinum 73 (H-blank interrupts, so not eligible).
`scanline256` alone costs 0.607 ms in mkds and 0.644 in nsmb-map, at 5.7 and 6.2 cycles an instruction: its code and data are cold every time.

**Gain.** ESTIMATED 0.6 to 1 ms in mkds and nsmb-map. Nothing was run.

**How to build it.** Like section 1, but for lines:
1. After an H-blank event with the ARM7 halted, use section 2's conditions. In addition the drawn engines must already have due lines, so that VRAM stores are guarded.
2. Queue the next pair of line events at the first line that is not quiet, and note the time of the last real one.
3. `lineSync(now)`: run section 2's step 6 for every whole line that has passed, set VCOUNT and the H-blank flag from the position inside the line (set from cycle 1,536 of 2,130), and queue the next line's events.
4. Call it before: reads of DISPSTAT and VCOUNT (`jit_tk_r_dispstat` and `jit_tk_r_vcount`, [`interp_glue.cpp:1822`]; `jit_io_read`; [`memory.cpp:1044`]), DISPSTAT writes, every 2D and 3D register write, `flushOwn` and `g2dFlushAll`
   ([`gpu_2d_g2d.cpp:542`], 553), DISPCAPCNT, POWCNT1, VRAMCNT, `writeDmaCnt` ([`dma.cpp:254`]), IE and IME writes, the ARM7's wake-up, state saves and the frame's end.
5. The two read thunks would then have to re-derive the budget (class 1), since the sync queues events.

**Traps to expect.** One missed hook is a wrong picture in one game. Loops that poll VCOUNT sync on every read and may get slower. **Test** with `line_quick`, where a script reads and writes registers between events. **Order**: last, after section 2.

---

## 9. Card data one word at a time (design only)

Issue: [#90] (2.16).

Kind: NOT ADDRESSED. It matters mostly for loading.

**Today.** The ARM9 polls ROMCTRL and reads the data register for every word. COUNTED words a frame: plat-bag 600 (about 5,400 in each of its 5 loading frames, 520 in the others), traffic_escape 424, platinum-boot 379, mkds-boot 368, nsmb-boot 304, platinum 114.
Polls are about one a word, two in traffic_escape. `CartridgeNds::readRomDataIn` ([`cartridge.cpp:847`]) takes 61 instructions a word: in plat-bag 1.62 ms of a 60 ms loading frame and 0.16 ms of an ordinary 7.2 ms one. The guest's loop, two thunks and a store come on top.

**How to build it.**
1. A short way out at the top of `readRomDataIn`: loose timing, word ready, data command (0xB7), no card DMA armed, not the block's last word, `romAddrReal >= 0x8000`. Then add 4 to `readCount`, leave the ready bit set, and return the word with one
   aligned load, or 0xFFFFFFFF past the end. ESTIMATED: it saves about 40 of the 61 instructions, so 1 ms of those 60 and 0.1 of those 7.2.
2. More: recognise the SDK's read loop and move the rest of the block in one copy, with the mechanism of EXP-0117 (jit_tpl.c, jit_tpl_arm.S). The last word must still end the block and send its interrupt, and the cycles must equal the loop's. I did not dump that loop,
   so whether the games share one form is open.

**Test**: pictures and end states of the boot scenes and plat-bag; `ev_switch`'s card part; `jit_tpl` for step 2. **Order**: independent. Retrain `cartridge`.

---

## 10. Why Platinum got slower, and what shipping needs

Issue: [#64] (1.9).

Before I padded the link order Platinum lost +0.218 (layout 0) and +0.214 (layout 1). What I know:

- The new paths are not the cost: in one binary, switched off against on, Platinum is 0.058 ms faster (60 frames, without profile).
- `Spu::runSample` shrank from 1,348 to 120 bytes, because its per-sample code is no longer hot. It sits near the head of the fast stretch, so everything behind it moved. Putting that back with pads recovered 0.07 ms.
- 0.06 ms are named costs: `haltLines` called and refused, `memo_batch_idle`, `scanline256`, `deferEvent`, `deferRun`.
- **About 0.08 ms is unexplained**, spread over functions whose instructions did not change.
- The size of Core was not it: I measured that.

To do: use the freed 1.2 KB of fast memory for something hot instead of pads, take `deferEvent` out of the stretch (it now runs about 5 to 25 times a frame), add the cheap tests of 2.4, then time all scenes at both layouts. Ship the parts one at a time.

**Profile.** Any change of control flow in `spu`, `gpu`, `dma` or `interp_glue` drops that module's profile. `tools/calib/pgo.py --export spu gpu dma interp_glue` retrained just these in about 10 minutes. It needs `build/ndz-usb` and `build/ckpt`
(a worktree that has trained a profile before has them; links are enough). Then `nopgo.txt` must be empty.

**Order**: 5 and 6 (independent, simple), 1, 2 with 3, 7, then 4. 8 and 9 are optional.

---

## 11. Bugs and tool traps

- **The bench's `audio=` hash proves nothing about the timed window.** From `measure=N` on, samples are drained but not hashed ([`headless_main.c:804`]). The three boot scenes print the same hash over 399 samples. Compare runs without `measure=`.
- **Silent HLE and old drivers** ([`hle_arm7.cpp:631`]): command 29 is taken for SHARED_WORK without checking the driver. In cvdos and sm64ds it is an invalidate command, so its address would be used as the work area. The command-tag comparison should keep
  the HLE from starting. Read in the code; not reproduced.
- **`endAt` is a byte** ([`spu.h:340`]): with `spubatch` above 256 a one-shot would end at a wrong sample. Command-line option only. Read, not reproduced.
- **A DMA with count 0 moves nothing** ([`dma.cpp:207`], 279). As I remember the hardware documentation, 0 means the maximum. I saw it once per boot in the three boot scenes, with source and destination 0 too, so nothing visible depends on it there.

## 12. Checked and fine

- Timers: 0.3 to 16 overflow events a frame, at most 8 of them stale.
- With both CPUs halted the loop jumps straight to the next event.
- Master volume was never 0 while channels played in the timed windows.
- Sound windows without capture: 3 to 4 a frame in retail games, almost no work thrown away.
- `stuck=1` in the mkds-boot log: gone 10 frames later, not a stuck note.
- A cache of decoded ADPCM loops: ESTIMATED under 0.1 ms on Platinum once the source data is checked. Not worth it.

## 13. Not done

Layout 1 for everything but Platinum. rockwrestler with the final build. A calculator run. A calculator build of the final source (the retrain linked an earlier version). The missing tests named above. Sections 4, 8 and 9 were not built.

## 14. The prototype

One source change with all six parts, not in the repository. New files: `io/spu_cap.cpp` (1), `gpu/gpu_halt.cpp` (2, 3), `memory/dma_block.cpp` (5). Headless switches: `spudefercap`, `haltlines`, `dmablock`, `spusilentch`, `jitio7=127`.
The timed build also had four retrained profiles and a link order padded by hand.

[#64]: https://github.com/jadenmcdaniels/NDSpire/issues/64
[#65]: https://github.com/jadenmcdaniels/NDSpire/issues/65
[#79]: https://github.com/jadenmcdaniels/NDSpire/issues/79
[#80]: https://github.com/jadenmcdaniels/NDSpire/issues/80
[#83]: https://github.com/jadenmcdaniels/NDSpire/issues/83
[#90]: https://github.com/jadenmcdaniels/NDSpire/issues/90
[`action_replay.cpp:95`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/action_replay.cpp#L95
[`cartridge.cpp:496`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/cartridge.cpp#L496
[`cartridge.cpp:512`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/cartridge.cpp#L512
[`cartridge.cpp:847`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/cartridge.cpp#L847
[`core.h:142`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/core.h#L142
[`cpu_select.h:52-61`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/cpu_select.h#L52-L61
[`dma.cpp:130`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/dma.cpp#L130
[`dma.cpp:194-223`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/dma.cpp#L194-L223
[`dma.cpp:207`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/dma.cpp#L207
[`dma.cpp:254`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/dma.cpp#L254
[`dma.cpp:73`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/dma.cpp#L73
[`ev_switch.cpp:107`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/tests/suites/ev_switch/ev_switch.cpp#L107
[`gpu.cpp:439`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu.cpp#L439
[`gpu.cpp:471`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu.cpp#L471
[`gpu.cpp:491`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu.cpp#L491
[`gpu.cpp:685`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu.cpp#L685
[`gpu.cpp:724`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu.cpp#L724
[`gpu.cpp:814`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu.cpp#L814
[`gpu_2d.h:110`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_2d.h#L110
[`gpu_2d_g2d.cpp:542`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_2d_g2d.cpp#L542
[`gpu_3d_renderer.h:56`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d_renderer.h#L56
[`headless_main.c:804`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/fe/headless_main.c#L804
[`hle_arm7.cpp:169`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/hle_arm7.cpp#L169
[`hle_arm7.cpp:234-245`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/hle_arm7.cpp#L234-L245
[`hle_arm7.cpp:626`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/hle_arm7.cpp#L626
[`hle_arm7.cpp:631`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/hle_arm7.cpp#L631
[`hle_arm7.cpp:645`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/hle_arm7.cpp#L645
[`interp_glue.cpp:1118`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L1118
[`interp_glue.cpp:1536`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L1536
[`interp_glue.cpp:1607`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L1607
[`interp_glue.cpp:1822`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L1822
[`interp_glue.cpp:2015`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L2015
[`interp_glue.cpp:565`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L565
[`interp_glue.cpp:966`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L966
[`interpreter.cpp:273`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/arm/interpreter.cpp#L273
[`jit.c:1200`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1200
[`jit.c:1286`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1286
[`memory.cpp:1044`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/memory.cpp#L1044
[`memory.cpp:86`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/memory.cpp#L86
[`memory.cpp:920`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/memory.cpp#L920
[`noods_core.cpp:657`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/noods_core.cpp#L657
[`save_states.cpp:89`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/save_states.cpp#L89
[`snd_drv.cpp:1618`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/snd_drv.cpp#L1618
[`snd_drv.cpp:276`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/snd_drv.cpp#L276
[`snd_hle.cpp:1006`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/snd_hle.cpp#L1006
[`snd_hle.cpp:1117`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/snd_hle.cpp#L1117
[`snd_hle.cpp:1355`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/snd_hle.cpp#L1355
[`snd_hle.cpp:549`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/snd_hle.cpp#L549
[`snd_hle.cpp:593`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/snd_hle.cpp#L593
[`snd_hle.cpp:655`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/snd_hle.cpp#L655
[`snd_hle.cpp:677`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/snd_hle.cpp#L677
[`snd_hle.cpp:873`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/snd_hle.cpp#L873
[`spu.cpp:1441`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.cpp#L1441
[`spu.cpp:1456`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.cpp#L1456
[`spu.cpp:1544`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.cpp#L1544
[`spu.cpp:1575`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.cpp#L1575
[`spu.cpp:1609`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.cpp#L1609
[`spu.cpp:1672`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.cpp#L1672
[`spu.cpp:2485`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.cpp#L2485
[`spu.cpp:2581`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.cpp#L2581
[`spu.cpp:593`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.cpp#L593
[`spu.cpp:617`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.cpp#L617
[`spu.cpp:704`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.cpp#L704
[`spu.cpp:708`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.cpp#L708
[`spu.cpp:723`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.cpp#L723
[`spu.cpp:734`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.cpp#L734
[`spu.cpp:777`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.cpp#L777
[`spu.cpp:856`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.cpp#L856
[`spu.h:116`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.h#L116
[`spu.h:119`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.h#L119
[`spu.h:136`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.h#L136
[`spu.h:139`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.h#L139
[`spu.h:303`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.h#L303
[`spu.h:310`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.h#L310
[`spu.h:340`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.h#L340
