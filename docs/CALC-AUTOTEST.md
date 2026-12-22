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
| `make calc-nn` | builds `build/pc/calc_nn`, for results over 1536 bytes ([below](#whole-results-the-data-channel)); not needed otherwise |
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
   itself after 5 minutes without a job or ping, on Esc, or on `tools/calc_run.sh --quit`.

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

## Results and goldens

A result looks like this:

```
autotest_begin
job_id 1797825889x866899
mhz 396
done frames=300 top=9f4a50a1 bottom=e9c59dc5 all=6ab215e5
video frames=300 capture_frames=0 capture_lines=0 late3d=0 lines2d=57600/57600 lines3d=0 partial=0
exit 0
note seconds 101 timer_mode 1 usb_off 1
autotest_end
```

The lines between `mhz` and `exit` are the runner's standard output. A job passes when there is no `status` line and
the runner's exit is 0. With a golden, the result must also equal it, apart from the `mhz`, `job_id` and `note` lines.

A golden from the PC build of the same job (the DS clock reads the same fixed date in both builds):

```
{ echo autotest_begin; build/pc/nds4nspire-headless game.nds 300; echo "exit $?"; echo autotest_end; } > golden.txt
tools/calc_run.sh job.txt golden.txt
```

**Keep a job's output under 1536 bytes, or use `CALC_NN=1`** ([below](#whole-results-the-data-channel)). Without it the result reaches the PC as the names of empty files, 24 bytes a name. Of
a longer one only the first and last lines come (with a `note truncated` line between): enough for pass or fail, not
for a golden, and the script fails that compare. So no `hash=all` over many frames. The whole result and the runner's
standard error stay on the calculator (`ndspire_autotest_result.txt.tns`, `ndspire_autotest_err.txt.tns`); fetch
them after `--quit`.

## The script

```
tools/calc_run.sh JOB [GOLDEN]     one job
tools/calc_run.sh --ping           exit 0 if the server answers
tools/calc_run.sh --quit           ask the server to quit
```

| Exit | Meaning |
|---|---|
| 0 | passed |
| 1 | failed: a `status` line, the runner's exit not 0, or the result differs from the golden |
| 2 | usage, or USB (no calculator, no `nspire-link`, the job could not be sent) |
| 3 | no result in the job's timeout + `SLACK`, or the server did not start in `START_WAIT` |

Environment: `NSPIRE_LINK`, `CALC_DIR` (default `/nds`), `START_WAIT` (600 s), `SLACK` (120 s), `NO_SEND=1` (do not
send the server program again), `CALC_USB_ID` (default `0451:e022`), `CALC_NN=1` (whole results, below).

## Status answers

When the server does not run a job it answers with a `status` line, and the script reports FAIL with it.

| Status | Cause |
|---|---|
| `bad_job` | fewer than `ROM FRAMES`, a bad `timeout=`, `timeout=` or `job_id=` inside an `args=` file, an `args=` file that cannot be read, too many arguments |
| `job_incomplete` | the job file had no `job_end` line after 10 s |
| `job_too_long` | the job file is over 2046 bytes |
| `job_file_stuck` | the server could not delete the job file, so it did not run it |
| `battery_low` | the battery reading is under the limit (3.5 V; command `lowbat N`, 0 turns the check off) |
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
| `no result after ...; the calculator does not answer` | hung without a restart. Press the reset button on the back, start the server again |
| `no server` from `--ping` right after a run | it quit after 5 minutes without the PC (it leaves `ndspire_autotest_say_idle_quit.tns`) |
| the USB link stops answering after about 60 runs of `nspire-link` (or `calc_nn`) | the server is not taking the OS's events: an old build, or an OS it does not know (the command `drain` answers `drain_refused_...`; [CALC-CHANNEL.md](CALC-CHANNEL.md#the-links-limit)). Esc on the calculator (`--quit` cannot arrive), or wait for its idle quit, then start the server again |
| `FAIL: the result is too long to come whole` | the job's output is over 1536 bytes: use `CALC_NN=1` (below), or shorten it |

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

A file `ndspire_autotest_cmd.txt.tns` with one line ending in a newline is a command; the answer is an empty file
`ndspire_autotest_say_N_....tns`, seen in a listing.

```
printf 'idle 900\n' > cmd.txt && nspire-link put -f cmd.txt /nds/ndspire_autotest_cmd.txt.tns && nspire-link ls /nds
```

`idle N` (seconds without the PC before the server quits, 0 never), `lowbat N` (mV, 0 never), `batt`, `diag`, `cal`,
`detach`, `drain` (the OS's events taken: on from the start, `drain 0` off), `count` (how many), `spin`: see `run_cmd` in `src/fe/tns_autotest.c`.

## Whole results: the data channel

With `CALC_NN=1` a result comes whole up to 64 KB, not 1536 bytes, so `hash=all` over many frames works. It is off by
default. It has run on a CX II with OS 6.4.0.74 only.

1. Build the PC tool once. It needs libnspire's source (https://github.com/Vogtinator/libnspire; no `./configure`) and
   libusb-1.0's headers (`LIBUSB_CFLAGS` and `LIBUSB_LIBS` when pkg-config does not find it):

   ```
   make calc-nn LIBNSPIRE=/path/to/libnspire
   ```

2. Run jobs as before, with `CALC_NN=1`:

   ```
   CALC_NN=1 tools/calc_run.sh job.txt
   ```

   It prints `data channel up`, and at the end `(the result came over the data channel: N bytes)`.

When the channel does not answer, the script says so in a `note:` line and uses the file names, with their limit.

| Note | What to do |
|---|---|
| `build/pc/calc_nn is missing` | step 1 |
| `the server did not answer the command nn` | the server on the calculator is an old build: `--quit`, then run the script again (it sends the new one) |
| `the server could not start the service (...)` | `nn_not_started_...`: this OS is not one the server knows. `rc-6`: an earlier run's service is still there, restart the calculator |
| `the service is started but does not answer a ping` | the server and `calc_nn` are of different versions: build both again, `--quit`, run again |

By hand, with the server waiting (one `nspire-link` or `calc_nn` at a time, and `calc_nn` only after `nn` was answered
with `on1`):

```
printf 'nn\n' > cmd.txt
nspire-link put -f cmd.txt /nds/ndspire_autotest_cmd.txt.tns
nspire-link ls /nds | grep say_                # ..._nn_start_rc1_on1: the service is started
build/pc/calc_nn ping                          # "ndspire 2"
build/pc/calc_nn status                        # state waiting seq 2 total N file N jobs 1
build/pc/calc_nn result out.txt                # the last result, whole
```

The command `nncount` answers how many connections and requests the server saw. How the channel works, the log of
runs and what is left to do are in [CALC-CHANNEL.md](CALC-CHANNEL.md). A change to it is untried code inside the OS's
link on a person's calculator: an agent asks before each run of one, and stops at the first step that does not answer.
