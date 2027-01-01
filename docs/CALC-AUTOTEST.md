# Calculator autotest

Runs the headless runner (`src/fe/headless_main.c`, the same source as the PC and arm-qemu builds) on a real
TI-Nspire CX II and checks its output from the PC, over the USB cable. One start by hand on the calculator; after that
jobs need no one.

This page is for people and for coding agents. The section [Rules for agents](#rules-for-agents) says what an agent
may do alone and where it must ask a person.

| Part | What it is |
|---|---|
| `make tns-autotest` | builds `build/tns/_NDSpire_autotest.tns`, the server that runs on the calculator |
| `tools/calc_run.sh` | PC side: sends the server and a job, waits, reads the result, compares with a golden |
| `make calc-nn` | builds `build/pc/calc_nn`, for results over 1536 bytes ([below](#whole-results-the-data-channel)); the script uses it when it is there |
| `src/fe/tns_autotest.c` | the server; its header comment lists every file it reads and writes |

## What you need

- A TI-Nspire CX II with Ndless, on USB, with a folder for the test files (default `/nds`).
- `nspire-link` (set `NSPIRE_LINK` if it is not at `~/nspire/build/tools/nspire-link`) and `lsusb` (usbutils).
- The Ndless SDK and arm-none-eabi GCC on `PATH` for `make tns-autotest` (README, Build).
- For a golden: the PC runner, `make` then `build/pc/nds4nspire-headless`.

## A first run

1. Put the ROM in the calculator folder. The OS adds `.tns` to every name:

   ```
   nspire-link put game.nds /nds/game.nds.tns
   ```

2. Write a job file on the PC. **Name the ROM as it is on the calculator, with `.tns`**:

   ```
   game.nds.tns 300 timeout=180
   ```

3. Build the server and run the job, from the repository's top folder (the script uses `build/` from there):

   ```
   make tns-autotest
   tools/calc_run.sh job.txt
   ```

4. The first time, the script sends the server and prints `Start _NDSpire_autotest on the calculator`. **A person
   opens the folder on the calculator and starts `_NDSpire_autotest`** (10 minutes to do it, `START_WAIT`). The screen
   shows WAITING, then RUNNING with the frame count.

5. The script prints the result and `PASS` or `FAIL`. Send more jobs the same way; the server stays up. It quits by
   itself after 5 minutes without a word from the PC if the battery is low or falling ([below](#charging)), on Esc, or on `tools/calc_run.sh --quit`.

While a job runs the calculator is off the USB bus. That is how it should be: nothing can be sent until the result is
ready.

## Job files

A job is the runner's command line as text: `ROM FRAMES key=value ...`, split by white space, over as many lines as
you like. A line that starts with `#` is a comment.

- The keys are the runner's own (`src/fe/headless_main.c`'s list): `keys=`, `dump=`, `hash=all`, `loadstate=`,
  `savestate=N:FILE`, `args=FILE`, and so on.
- Relative paths (the ROM, `args=`, `out=`, `loadstate=`, `savestate=N:`, `wav=`, `cpustats=`, `jitmap=`, `evlog=`)
  are taken from the calculator folder, also inside an `args=` file. Files the job reads must already be there, with
  `.tns` on their names.
- `timeout=SECONDS` (1 or more, default 600) is the time the job may take. Past it the watchdog restarts the
  calculator. It goes in the job file itself, not in an `args=` file.
- The job may be 2046 bytes at most, with the two lines the script adds (`job_id=...` first, `job_end` last). Someone
  who puts a job file on the calculator by hand must end it with a `job_end` line.

## Charging

The calculator charges from the PC's port while the server waits, and its screen says `CHARGING` or `NOT CHARGING` and about
how full it is. When the server leaves the USB bus and comes back (at its start, and round a job) the OS turns the charger
off and leaves it off. So 5 seconds after it is back the server turns it on again, as the OS does for a cable put in by hand:
only if it was charging before, and once (after a `clock=396` job, once the PC has asked something: the cable is in then).
A server that quits before that does it first, so quitting can take some 7 seconds. If it fails the screen asks for the
cable to be pulled and put back.

Left alone, the server stays while the charger is on. Under 15% (also after `lowbat 0`, which is for jobs only), or with the
charger off and 10 points below its highest since the PC's last word, it quits after the 5 minutes, and the calculator can sleep.
Where it does not take the OS's events (`drain` answers `refused`, or after `drain 0`) it quits after 30 minutes even while
it charges: the USB link may have jammed, and only the quit frees it.

The screen takes much of what the port gives. While the server waits it dims a minute after the last key or job and goes
dark after 5; any key lights it again (that press does nothing else). **+** and **-** set the brightness in 20 steps, and 0
is off at once: any other key then shows the screen for 10 seconds. `--cmd bright N` does the same from the PC.
While a `clock=` job waits for its clock the screen stays lit, at 0 too.

## Results and goldens

A result looks like this:

```
autotest_begin
job_id 1797825889x866899
mhz 288
note build e02632b
done frames=300 top=9f4a50a1 bottom=e9c59dc5 all=6ab215e5
video frames=300 capture_frames=0 capture_lines=0 late3d=0 lines2d=57600/57600 lines3d=0 partial=0
exit 0
note seconds 101 timer_mode 1 usb_off 1
autotest_end
```

The lines between `mhz` and `exit` are the runner's standard output. A job passes when there is no `status` line and
the runner's exit is 0. With a golden, the result must also equal it, apart from the `mhz`, `job_id` and `note` lines.

`mhz` is 288 with the cable in and 396 on battery. `note build` is the program's commit (with changes: `+` and a digest of
them). The script refuses a server, or a result, of another build than `build/tns/_NDSpire_autotest.build`
(`ANY_BUILD=1` takes it), and a result that was cut (`ALLOW_CUT=1` takes its exit code alone).

Every job starts with the core's switches as they were at the server's start, whatever the job before it set.

A golden from the PC build of the same job (the DS clock reads the same fixed date in both builds):

```
{ echo autotest_begin; build/pc/nds4nspire-headless game.nds 300; echo "exit $?"; echo autotest_end; } > golden.txt
tools/calc_run.sh job.txt golden.txt
```

**Build `calc_nn`, or keep a job's output under 1536 bytes** ([below](#whole-results-the-data-channel)). Without it the result reaches the PC as the names of empty files, 24 bytes a name. Of
a longer one only the first and last lines come (with a `note truncated` line between): enough for pass or fail, not
for a golden, and the script fails that compare. So no `hash=all` over many frames. The whole result and the runner's
standard error stay on the calculator (`ndspire_autotest_result.txt.tns`, `ndspire_autotest_err.txt.tns`); fetch
them after `--quit`.

## The script

```
tools/calc_run.sh JOB [GOLDEN]     one job
tools/calc_run.sh --ping           exit 0 if the server answers
tools/calc_run.sh --update         send the build here and restart the server (needs _NDSpire_loop and data channel)
tools/calc_run.sh --quit           ask the server to quit
tools/calc_run.sh --cmd TEXT...    a command for the server, its answer printed (needs data channel)
```

When `build/pc/calc_nn` is present, `--ping`, `--update` and `--cmd` use the data channel only. If the channel does not
answer (even though the server is up), `--ping` prints `no server` and `--update` says to start `_NDSpire_loop`. Use
`CALC_NN=0 tools/calc_run.sh --ping` to check over files; see [When something goes wrong](#when-something-goes-wrong).

| Exit | Meaning |
|---|---|
| 0 | passed |
| 1 | failed: a `status` line, the runner's exit not 0, or the result differs from the golden |
| 2 | usage, or USB (no calculator, no `nspire-link`, the job could not be sent) |
| 3 | no result in the job's timeout + `SLACK`, or the server did not start in `START_WAIT` |

Environment: `NSPIRE_LINK`, `CALC_DIR` (default `/nds`), `START_WAIT` (600 s), `SLACK` (120 s), `NO_SEND=1` (do not
send the server program again), `CALC_USB_ID` (default `0451:e022`), `CALC_NN=0` (do not use the data channel, below),
`PING_EVERY` (30 s: the pings over the data channel while waiting for the start; 0 none),
`FILE_PING_EVERY` (120 s: the same by a file, when the data channel is not used; 0 none),
`BATT_WAIT` (14400 s: how long a job refused with `battery_low` is sent again while the calculator charges; 0: it fails at
once), `BATT_EVERY` (240 s between two sendings).

## A new build without a hand on the calculator

Start `_NDSpire_loop` (from the same folder) instead of `_NDSpire_autotest`: it starts the server, and starts it again when
the PC says so. `tools/calc_run.sh --update` then sends the program built here and has the server start again as it. Esc,
`--quit` and being left alone (`--cmd idle SECONDS`) end both.

When the data channel is not answering, `--update` cannot send `restart` over it. Update by files instead, one
`nspire-link` at a time. This too needs a server that `_NDSpire_loop` started.

1. Send the program. **Go on only if this prints `sent`**: after an upload that failed or hung, the file there may be
   incomplete, and a `restart` would end the working server with nothing to start in its place. Try again instead.

   ```
   timeout 90 nspire-link put -f build/tns/_NDSpire_autotest.tns /nds/_NDSpire_autotest.tns && echo sent
   ```

2. List the answers. An earlier server's stay in the folder: delete each one shown (`nspire-link rm /nds/NAME`), so that
   what comes next is new.

   ```
   timeout 40 nspire-link ls /nds | grep _say_
   ```

3. Send `restart` and list the answers again. (`put` may say `size on the calculator doesn't match`: the server took the
   file before the check, which is fine.)

   ```
   printf 'restart\n' > /tmp/cmd.txt; timeout 40 nspire-link put -f /tmp/cmd.txt /nds/ndspire_autotest_cmd.txt.tns
   sleep 15; timeout 40 nspire-link ls /nds | grep _say_
   ```

   `ndspire_autotest_say_N_restart_now.tns` (N is a number): it restarts. `..._N_restart_needs_the_loop.tns`: the old
   build is still running; quit it and start `_NDSpire_loop` on the calculator.

4. Ask for the build. `CALC_NN=0 tools/calc_run.sh --ping` is not enough: the old server answers it too.

   ```
   printf 'build\n' > /tmp/cmd.txt; timeout 40 nspire-link put -f /tmp/cmd.txt /nds/ndspire_autotest_cmd.txt.tns
   sleep 8; timeout 40 nspire-link ls /nds | grep _build_; cat build/tns/_NDSpire_autotest.build
   ```

   The update worked when the name's part after `_build_` (without `.tns`) is what the last line prints. With no
   `_build_` name, send it once more: a server that is just starting deletes a command it finds.

## The memory's costs

The job `memprobe 1` (add `clock=set396`) runs no game: it times single kinds of memory access (`src/fe/autotest_probe.c`),
in hundredths of a CPU cycle. `tools/calib/memprobe.sh` runs the same machine code under the speed model.

## The on-chip SRAM's level 3 check

In a server made with `SRAM_PROBE=1`, the job `sram3probe 1` checks the 13 pages of the SRAM's level 3 ([PROBE.md](PROBE.md), section 3).
Run it with `tools/sram_probe/calc_sram3.sh`, not `calc_run.sh`: it needs the PC's USB traffic while it runs. `sram3probe 0 from=N` gives 1000
bytes of its log from byte N on. A build made with `SRAM_L3=MASK` has `-l3.MASK` in its name; its jobs ask for level 3 with `sram=5`.

## The JIT's self-test

The job `jitselftest 20` runs no game: it does 20 times what the program does once at its start before it trusts the JIT
(`src/core/jit/jit.c` `jit_selftest_mask`: code written on the heap, rewritten line by line and after a whole-cache flush, is
the code that runs). `mask=00000000` and `exit 0` are a pass; the bits are `JST_*` in `src/core/jit/jit.h`. Only a calculator
proves anything here: qemu keeps its own copies of code right. Run it after a change to `src/core/jit/jit_cache.c`.

## Timed jobs

`profclock=0|1|2` with `measure=N` times the frames after N, in CPU cycles: 0 the frame's true time, 1 the logger's
buckets as in the speed test, 2 as during a game. `profframes=1` adds a line for every frame. No `hash=` with it.

**A true speed needs the battery.** With the cable in the calculator runs at 288 MHz, on battery at 396. Cycles carry
over from one to the other for what follows the CPU's clock (the CPU, the memory); timers, file reads and the LCD do
not. So a cabled job is good for comparing two builds, and a frame rate comes from a job with:

- `clock=396`: the server waits until the calculator runs at 396 MHz. After 5 s its screen asks you to unplug the cable.
  When it says so, plug it back in and the script gets the result (kept 30 minutes). Esc gives up: `status clock_wait`.
- `clock=set396`: the cable stays in and the server switches to 396 MHz itself, as the OS does it, with the
  memory timing the OS has at 396 (`src/fe/autotest_clock.c`), and back after the job. Cutting only the USB data lines
  does not do: the calculator stayed at 288 MHz for 5 minutes. A switch that goes wrong can freeze the calculator (its
  reset button); the next start of the server then answers `previous_run_did_not_end` with `AT THE CLOCK SWITCH`. Its
  times are the battery's: the same Platinum job took 27.92 ms a frame this way, 27.94 and 28.05 on battery.
- `profruns=0,1,0`: the job run once with each `profclock=`, from the same state, into one result: one unplugging. The
  timeout is for all of them together.

```
platinum.ndz.tns 19360 measure=19060 loadstate=platinum.state.tns args=platinum.keys.tns
rom=stream r3d=fast shown=top render=1 slices=1 jit=1 geomskip=1 audio=1 sndhle=3 out565=1 sram=2
cache=2M clock=396 profruns=0,1,0 timeout=600
```

These jobs fail by themselves (a `status` line, exit 4) when the clock changed on the way or cannot be measured. Any job
with `sram=1|2` fails when the on-chip memory was refused; the `note sram:` line says what it got.

The times are the core's: no picture is put on the LCD, and the server's screen stands still while frames are timed.

**The model's side** is the same runner on the speed model, so both print the same lines:

```
make arm-autotest plugin pc
ENGINE=core NDS_BENCH_PREBUILT=1 CORE_ARMBIN=build/arm-autotest/nds4nspire.elf TIMINGS=$(cat tools/calib/measured_timings.txt) \
  tools/speed/calc_speed.sh LABEL ROM 19360 19060 $(grep -v '^#' tools/speed/shipped.txt) \
  args=tools/speed/games/platinum.keys state=19049 profclock=1
tools/calib/step2.py build/calc_run/result.txt build/speed-arm/runs/LABEL
```

The ROM of any job may be a packed `.ndz.tns` (split ones too). It is read as the program reads a game, through the
page cache (`cache=`, 4 MB unless given).

## Status answers

When the server does not run a job it answers with a `status` line, and the script reports FAIL with it.

| Status | Cause |
|---|---|
| `bad_job` | fewer than `ROM FRAMES`, a bad `timeout=`, `timeout=` or `job_id=` inside an `args=` file, an `args=` file that cannot be read, too many arguments |
| `job_incomplete` | the job file had no `job_end` line after 10 s |
| `job_too_long` | the job file is over 2046 bytes |
| `job_file_stuck` | the server could not delete the job file, so it did not run it |
| `battery_low` | the battery is under the limit (about 15%; command `lowbat N`, 0 turns the check off). `calc_run.sh` waits and sends the job again (`BATT_WAIT`) |
| `clock_set REASON` | `clock=set396`: the switch was refused or did not reach 396 MHz; the calculator is at its own speed again |
| `clock_wait` | `clock=`: the calculator did not come to that clock in 5 minutes, or Esc was pressed |
| `clock_changed` | a timed job: the CPU's clock was not the same all the way. The times are no good |
| `no_clock` | a timed job: the clock is neither 288 nor 396 MHz, or there is no timer to read |
| `sram_off`, `sram_level2_refused`, `sram_level2_partial`, `sram_level3_refused`, `sram_no_level3` (a build without `SRAM_L3`) | the job asked for on-chip memory (`sram=`) and did not get it, or not all of it (the `note sram` line says how much was left out: the heap put a page in a megabyte the OS keeps; its times are not those of the full mapping). After a job with it that did not end, the server refuses it until it is started again (`note sram refused`) |
| `core_open_failed` | `nds_core_open` could not allocate `Core` (about 9.3 MB in one contiguous block on 32-bit ARM, beside the ROM `cache=`). The status line prints the largest free block beside the ROM cache. Over the data channel (`by_nn=1`), `calc_run.sh` restarts the server once and retries (`MEM_AGAIN=0` disables it); under `CALC_NN=0` it does not auto-restart. If `mem` still reports `largest` below ~9,500 KB right after a restart even with `own` tiny and plenty of total `free` KB, the OS heap itself is fragmented: close open OS documents or reboot the calculator |
| `no_memory_dlcache`, `no_memory_geomskip` | timed jobs: the heap had no room for the 3D engine's display-list cache (443 KB) or the geometry skip's recordings (456 KB). The pictures are the same and the frames slower. Over the data channel (`by_nn=1`), the script starts the server again and sends the job once more (`MEM_AGAIN=0`: it does not); when that fails too, give the ROM cache less (`cache=2M`; the default is 4 MB) |
| `link_busy` | data channel only: a connection to the server's service did not end in time, so the job was not run. Send it again (the same `job_id` is taken) |
| `no_result_file` | the result file could not be written on the calculator |
| `previous_run_did_not_end` | said at the server's start: the job before hung or crashed and the calculator restarted |
| `abort` | the runner called `abort()`; the server has quit |
| `no_os_sleep` | the server did not find the OS's sleep; it cannot wait for jobs on this OS version |

## When something goes wrong

| What you see | What it means, what to do |
|---|---|
| `exit 3` in the result within a few seconds | the runner could not start the job. Most often the ROM's name: it must be as on the calculator, with `.tns`. The reason is in `ndspire_autotest_err.txt.tns` |
| `could not send the job: the calculator is not on USB` | the cable, or a job is still running (the calculator is off the bus until it ends) |
| `the server did not start in 600s` | nobody started `_NDSpire_autotest` on the calculator |
| `the calculator answers but the server is gone` | the job hung and the watchdog restarted the calculator. Start the server again; its first result names the job |
| `no result after ..., but the server is up` | the job's result did not reach the PC. `--quit`, then fetch `ndspire_autotest_result.txt.tns` |
| `no result after ...; the calculator does not answer` | hung without a restart. Press the reset button on the back, start the server again |
| `no server` from `--ping` right after a run | either it quit (idle with battery low/falling, leaving `ndspire_autotest_say_idle_quit.tns`), or the data channel is not answering while the server is still up. Check `lsusb -d 0451:e022`, then `CALC_NN=0 tools/calc_run.sh --ping`. If file mode says `server up`, trace the channel with `CALC_NN_TRACE=1 build/pc/calc_nn ping` ([below](#whole-results-the-data-channel)) |
| the USB link stops answering after about 60 runs of `nspire-link` (or `calc_nn`) | the server is not taking the OS's events: an old build, or an OS it does not know (the command `drain` answers `drain_refused_...`, or `settings` shows `d0`; [CALC-CHANNEL.md](CALC-CHANNEL.md#the-links-limit)). Esc on the calculator (`--quit` cannot arrive), or wait for its idle quit (5 minutes, 30 while it charges), then start the server again |
| `CALC_NN_TRACE=1 build/pc/calc_nn ping` passes `[init done 0][write done 0]` and times out in `[read]` | the OS link and `drain` are alive (`CALC_NN=0` and `nspire-link` still work), but the OS did not route service `0x4E44` to the callback (`nncount` shows `nn_on1_c0`). Use `CALC_NN=0` (keeping output under 1536 bytes) or reboot the calculator to reset NavNet service state |
| `FAIL: the result is too long to come whole` | the job's output is over 1536 bytes: build `calc_nn` (below), or shorten it |

## Rules for agents

An agent can do all of the PC side alone: build, write jobs and goldens, run `tools/calc_run.sh`, read results. These
are the limits.

- **Starting the server needs a person.** When the script prints `Start _NDSpire_autotest on the calculator`, ask the
  person to do it and wait. Run the script in the background so the wait does not block; it exits by itself.
- **One `nspire-link` at a time.** A second one finds no device. Do not list the folder or ping while
  `tools/calc_run.sh` is running.
- **Never download from the calculator while the server runs** (`nspire-link get`): the transfer hangs, and every
  upload after it, until the server quits. Read results only through the script. Send `--quit` first if a file is
  needed.
- **Never reset the USB port or the hub** when the calculator is off the bus. It is off for the length of a job, and
  a port reset then loses it until the cable is pulled.
- **Do not kill the script during a job** if it can be helped. The job goes on, and its result then lies in the folder
  as file names with nothing reading it. The next run drops it.
- **A watchdog restart, a reset, and replacing files in the calculator folder are the person's to decide.** The
  script itself replaces `_NDSpire_autotest.tns` in `CALC_DIR` when no server answers (`NO_SEND=1` stops that); say so
  before the first run.
- **Report what ran.** A PC test of the script or the parser is not a calculator run. Say which jobs reached the
  calculator and what each answered.

## Commands for testing the server itself

```
tools/calc_run.sh --cmd 'idle 900'
```

The answer is printed (`1_idle_900`). Commands: `idle N` (seconds without the PC before the server quits, 0 never),
`lowbat N` (percent, 0 never; both change nothing without a number), `batt`, `diag`, `cal`, `detach`, `drain` (the OS's events taken: on from the start,
`drain 0` off), `settings` (what `idle`, `lowbat`, `bright`, `names` and `drain` are now; `calc_run.sh` sets them again when
it restarts the server for its memory, `--update` does not), `count` (how many), `names` (results as file names too), `spin`: see `cmd_run` in
`src/fe/tns_autotest.c`. `detach` over the channel answers `N_detach_starts` before it leaves the bus (the connection
ends with it); how it went is on the calculator's screen.

Memory: `mem` answers `N_mem_largestA_freeB_ownC_inD` — the largest contiguous free block in KB (`A`), total free memory
in 64 KB pieces (`B`), and what the server itself holds (`C` KB in `D` blocks). The OS keeps what a program does not free
until the calculator is restarted, so the server notes its blocks and frees what is left at its end (`src/fe/heap_track.c`).
Opening a game requires `Core` (~9.3 MB contiguous on 32-bit ARM) plus the ROM `cache=`: if `largest` stays below ~9.5 MB
right after a `restart` while `own` is a few KB, the OS heap itself is fragmented and needs a calculator reboot (or open OS
documents closed).

The battery and the charger (seen on one CX II, OS 6.4.0.74): `batt` answers the level, `charging` or `not`, and the eight
channels of the calculator's ADC, raw, in hex. Channel 1 follows the battery. The level is "about": its scale is two looks
at the OS's own percentage. `charge` answers the charger's bits as the OS has them (`on`, `off`) and how often the server
put them back; `batlog N` eight of channel 1's last 256 readings, one a second, from the Nth on (`1` in front: off the bus).

Without `calc_nn` a command is a file `ndspire_autotest_cmd.txt.tns` with one line ending in a newline, and its answer an
empty file `ndspire_autotest_say_N_....tns`, seen in a listing. While the data channel service is enabled (`nn_on=1`), the
server checks files only every **4 seconds**, and each new command deletes the previous `say_` answer file — so when sending
multiple file commands, wait at least 5 seconds and list `/nds` after each one before sending the next.

## Whole results: the data channel

With `build/pc/calc_nn` built, a result comes whole up to 64 KB, not 1536 bytes, so `hash=all` over many frames works.
It has run on a CX II with OS 6.4.0.74 only.

1. Build the PC tool once. It needs libnspire's source (https://github.com/Vogtinator/libnspire; no `./configure`) and
   libusb-1.0's headers (`LIBUSB_CFLAGS` and `LIBUSB_LIBS` when pkg-config does not find it; if a static `libusb-1.0.a`
   reports undefined `udev_*` symbols, link against the shared library e.g. `LIBUSB_LIBS=/lib/x86_64-linux-gnu/libusb-1.0.so.0`
   or add `-ludev`):

   ```
   make calc-nn LIBNSPIRE=/path/to/libnspire
   ```

2. Run jobs as before. The script finds the tool, prints `data channel up`, and at the end
   `(the result came over the data channel: N bytes)`.

**With it no file goes to or from the calculator but the program itself.** The job, its result, the pings, the commands
and the quit all go over the channel, so the calculator shows no "document received" or "deleted" boxes. While the script
waits for you to start the server it sends no file: the server goes off USB for two seconds when it starts, and the
script watches for that on the PC's side. It also pings over the channel every 30 s (`PING_EVERY`), for a server that was
up all along. If the calculator comes back to the bus and the channel stays silent, the script asks once by a file: a
server without the channel takes it, and the run goes on with files (a `note:` line says so).

`CALC_NN=0` in front of the command does everything by files, with their 1536-byte limit. It is the way for a server whose
OS has no data channel. When the channel stops answering during a job, the script says so in a `note:` line and asks the
server for the file names, again until the request arrives.

| Message | What to do |
|---|---|
| `results over 1536 bytes come whole with build/pc/calc_nn` | step 1 |
| `the server did not start in ...` and the calculator says WAITING | the server was up before the script, without the channel: `--cmd` cannot reach it either. Run with `CALC_NN=0` |
| `the server speaks version N, this tool M` | the server and `calc_nn` are of different versions: build both again, quit it with Esc, run again |

By hand, with the server waiting (one `nspire-link` or `calc_nn` at a time):

```
build/pc/calc_nn ping                          # "ndspire 3"
build/pc/calc_nn status                        # state waiting seq S total N file N jobs 1
build/pc/calc_nn result out.txt                # the last result, whole
```

The command `nn` answers whether the service is up (`..._nn_start_rc1_on1`), and `nncount` how many connections and
requests the server saw. How the channel works, the log of runs and what is left to do are in
[CALC-CHANNEL.md](CALC-CHANNEL.md). A change to it is untried code inside the OS's link on a person's calculator: an
agent asks before each run of one, and stops at the first step that does not answer.
