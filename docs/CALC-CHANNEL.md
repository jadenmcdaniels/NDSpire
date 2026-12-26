# Calculator autotest: the data channel (work in progress)

A working document for the change in pull request #29 and what is built on it: getting a job's result from the
calculator to the PC as data, in place of file names. It is for whoever picks the work up next, person or agent, and
for whoever reviews it. Using the autotest as it is today is in [CALC-AUTOTEST.md](CALC-AUTOTEST.md).

Keep this page current: when a run on a calculator answers one of the open questions, write the answer into
[The log](#the-log) and change the text that depended on it.

**State (2026-12-21, after the first runs on a calculator):** way A works. On a CX II with OS 6.4.0.74 the OS starts
the service, a PC reaches it, and a job and its result went over it, by hand and through `CALC_NN=1
tools/calc_run.sh` ([The log](#the-log)). What stood in the way of making it the default, the calculator's link standing
still after some 60 PC sessions since the server's start, was the OS's event queue filling up; the server now empties it
([The link's limit](#the-links-limit)).

## The problem

While the autotest server runs, the PC talks to the calculator's OS, not to the server: `nspire-link` uses the OS's
own link to list a folder and send and delete files. Three facts from the first tests of the server (the comments in
`src/fe/tns_autotest.c` have the dates):

- Listings, uploads and deletes work while the server waits in the OS's sleep.
- A download never finishes while a program has the OS's main task, and every upload after a hung download fails
  until the program quits.
- During a job the OS gets no time at all, so the server takes the calculator off the bus for the job's length.

So the only way out for data today is a file's name. A result goes out as empty files whose names carry its bytes in
hex, 24 bytes a name, 64 names: 1536 bytes. Each name costs the PC one delete over USB afterwards, and the link has
stopped answering after some tens of file operations. That is enough for a pass or fail line and three hashes. It is
not enough for `hash=all` over many frames, profile output, or a picture.

## Three ways to a real channel

| Way | What it is | For | Against |
|---|---|---|---|
| **A. A service in the OS's link** (this pull request) | the server registers a numbered service with the OS; the PC connects to it through the same link `nspire-link` uses | no hardware, the OS keeps the USB controller, small code | nobody has seen a PC reach a program's service on this OS; may stall as downloads do |
| B. The server as its own USB device | the server takes the controller (a FOTG210, dual role) from the OS and answers the PC itself | no hardware, no dependence on the OS's link | device-side driver to write; the controller must go back to the OS cleanly; a port reset in testing lost the calculator until the cable was pulled |
| C. The calculator as host of a bridge | the calculator hosts a small device, the PC hosts another, the two wired together (two USB-serial adapters back to back, or one microcontroller board) | host mode is what the tree's USB drivers already do (sound, mass storage) | hardware on the desk; the one port is taken, so jobs must travel the same way |

A PC cannot be the calculator's peripheral: its ports are host-only (xHCI; `/sys/class/udc` empty on the build
machine). That is why B and C have the shapes they have.

A was chosen first because it is the cheapest to try and to throw away, and gpSP's link already runs such a
service on this calculator. B and C stay open if A fails.

## Way A: what is known

**The link.** The OS's link (TI calls it NavNet) is a set of services, each with a 16-bit number, that the other end
connects to. The numbers Ndless lists (`ndless-sdk/NavNet/include/navnet.h`): 0x4060 files, 0x4021 screenshot,
0x4020 device information, 0x4002 echo, 0x5000 extended echo, and others in 0x40xx.

**On the wire.** A CX II does not speak the old link directly. Its USB traffic is a newer framing (libnspire's
`cx2.cpp` calls the messages NNSE) with its own small services; one of them, the stream service (4), carries the old
link's packets. libnspire sends every old-style packet that way when the handle is a CX II, so on the PC a service
number is used the same on both kinds of calculator. Data in one packet: 1440 bytes on a CX II, 254 on the older ones
(`packet_max_datasize`).

**On the PC.** libnspire's layers, lowest first: `usb.c`, `cx2.cpp` or `packet.c`, `data.c` (`data_write`,
`data_read`), `service.c` (`service_connect(handle, sid)` only records the number; `service_disconnect` sends a
packet to 0x40DE), then `services/*.c` (files, screenshot, device information). `service.h` and `data.h` are not in
the installed header, so a tool that uses them is compiled against libnspire's source. `nspire-link` is a front end
to the top layer.

**On the calculator.** Ndless names these OS calls for a program (`ndless-sdk/include/syscall-decls.h`):

```
int16_t  TI_NN_StartService(uint32_t service_id, void *data, void (*cb)(nn_ch_t ch, void *data));
int16_t  TI_NN_StopService(uint32_t service_id);
uint16_t TI_NN_Read(nn_ch_t ch, uint32_t timeout_ms, void *buf, uint32_t buf_size, uint32_t recv_size_ptr);
int16_t  TI_NN_Write(nn_ch_t ch, void *buf, uint32_t data_size);
```

**What the OS does with them.** Three sources, named with each fact:

- *gpSP*: gpSP's link between two calculators (`~/nspire/build/gpsp-sweep-ui/nspire_link_usb.c`, its header comment
  and its logs in `~/nspire/build/calc-logs`, 2026-11) runs a service, 0x5047, on this CX II (OS 6.4.0.74) and on a
  CX CAS. It was written after ND Screen Mirror (GigaZelensky/Nspire-ScreenMirror-Ndless), which keeps a service up
  on a CX II's OS 6.2 for a PC.
- *the OS's code*: a CX CAS's OS 4.5.0.1180 as captured from the calculator
  (`~/nspire/build/calc-logs/20261213-cx-oscapture`), disassembled at the addresses of Ndless's table for it. Not
  this calculator's OS: the same functions, by the table's layout and by gpSP's check of the read's entry on both.
- *Ndless*: its name tables and `mkSyscalls.php`.

| Fact | Source |
|---|---|
| The calls answer **1 for done** and a negative number for an error, never 0 for done: `StartService(0x5047) 1`, `StopService 1` in every log; the read and the write go through one function that turns the link's codes into 1 or an error | gpSP's logs (CX II and CX CAS); the OS's code |
| A read whose wait ends with nothing is done, with no bytes | the OS's code; gpSP |
| `TI_NN_StartService` takes numbers 0x4000 to 0x7FFF; a number in use answers -6; no callback, 0xFEF7 | the OS's code |
| The two addresses Ndless's 6.4.0.74 tables give the name `TI_NN_SS_StartService` are one function: the first is a single branch to the second. `mkSyscalls.php` keeps the last, the function itself | the OS's code; Ndless |
| The callback runs in a task of the OS's own, from the connection's **first data** on (not from the connect), and only while the program's task sleeps in the OS | gpSP (two calculators, 2026-11-06 and -11) |
| When the callback returns, the OS takes the channel down itself | the OS's code |
| Ndless's syscall gateway keeps the caller's return in one shared place: two tasks inside syscalls that wait can each return into the other's code. The callback must call the read and the write at their OS addresses, not as syscalls | ND Screen Mirror's notes, as gpSP has them (Ndless `resources/ints.c`) |
| `TI_NN_Read`'s entry makes any wait of 1 to 61,999 ms 62 s, then jumps to the channel's read, which takes short waits. On this CX II the entry is at 0x100baf2c and its target 0x100cc484 | the OS's code; gpSP's logs |
| `TI_NN_StopService` deletes the service's channels and waits, with no end, for a callback still on one. With no callback running it took 9 to 23 ms | gpSP's notes and logs |
| A write that the other side does not take waits about a minute (40 ms when it is taken) | ND Screen Mirror's notes, as gpSP has them |

Ndless's tables for OS 6.4.0.74 do not have `TI_NN_RegisterNotifyCallback` or `TI_NN_GetConnMaxPktSize` (there is a
`TI_NN_GetNodeMaxPktSize`); neither is used here.

**What the first version of this change had wrong**, by these facts (all put right; see the next section): it took
0 for done (so a started service counted as off and was never stopped, and every request was dropped after the
read), it called the read and the write through the gateway from the callback, it took a 2 s read for 2 s, and it
stopped the service without waiting for the callback.

## Way A: what was built

| File | What |
|---|---|
| `src/fe/nn_proto.h`, `nn_proto.c` | the protocol: a request and its answer, from memory only. The calculator's callback and the unit test run the same code |
| `src/fe/tns_autotest.c`, "DATA CHANNEL" | the service: `nn_resolve`, `nn_serve` (the callback), `nn_start`, `nn_quiet`, `nn_end`, `nn_take_result`; `run_job_nn`; commands `nn` and `nncount` |
| `tools/calc_nn.c` | the PC tool: `calc_nn ping`, `status`, `result [FILE] [SEQ]`, `job FILE` |
| `tools/calc_run.sh` | the job and its result over the channel, with the job file and the file names as the way back |
| `tests/suites/nn_proto` | the protocol's unit test (PC and arm-qemu) |
| `mk/tns.mk`, `calc-nn` | builds `build/pc/calc_nn` against libnspire's source (`LIBNSPIRE=DIR`; `LIBUSB_CFLAGS`, `LIBUSB_LIBS` when pkg-config has no libusb-1.0) |
| `docs/CALC-AUTOTEST.md`, last section | the steps of a run |

**The service** is number 0x4E44 ("ND"). The server starts it with itself (the command `nn` says
whether it is up, and tries again if not); with it on, the job file and
the file-name result work as before. One request, one answer, each one link packet; numbers big-endian
(`src/fe/nn_proto.h` is the reference):

| Request | Answer |
|---|---|
| `'P'` | `'P'`, `ndspire`, the protocol's version (3) |
| `'S'` | `'S'`, state (0 waiting, 1 running), seq, total, file, jobs: the result held is number `seq` (0: none) and `total` bytes; `file` is the result file's length (more than `total` when it is over 64 KB); `jobs` run since the start |
| `'R'`, seq, at, want | `'R'`, seq, total, at, then up to `want` bytes (1400 at most) of result `seq` from `at`. seq 0 asks for whichever is held. `'B'` when the result is being changed or is not `seq` any more |
| `'J'`, at, total, bytes | `'J'`, bytes held: a piece of a job's text (2046 bytes at most, pieces in order, `at` 0 starts one). When all are there the server runs it as a job from the file. `'B'` while an earlier one is not taken yet |
| `'D'`, seq | `'D'`: the PC has result `seq` whole, and the server deletes the file names it made of it. `'B'` when `seq` is not the one held |
| `'C'`, text | `'C'`, n: a command (63 characters at most) for the server, `quit` among them; `n` is its number. `'B'` while an earlier one is not taken yet |
| `'A'`, n | `'A'`, n, text: the answer to command `n`. `'B'` while there is none, or when `n` is not the last one |
| anything else | `'E'` and a code (unknown, cut short, out of range, out of order) |

A request is under 255 bytes, so it fits the small packet of every calculator. The PC says how many bytes of a
result it wants in one answer: `calc_nn` asks for 240 (`CALC_NN_CHUNK` changes it), which keeps an answer inside one
small packet until bigger ones have been seen to work.

**How the server is written, and why** (each point is one of the facts above):

- **No syscall in the callback.** `nn_serve` calls the channel's read and the OS's write at their addresses, asked
  of Ndless once before the service starts (`nn_resolve`), and `nn_proto_request`, which only reads and writes
  memory. The built program was checked for it: the callback's only calls are those three and `memcpy`.
- **Short reads, or no service.** The service starts only where `TI_NN_Read`'s entry is the known 62 s wrapper; the
  callback then reads 100 ms at a time at the wrapper's target, so it sees the main task's "leave" within that.
  Elsewhere `nn` answers `nn_not_started_read_not_the_wrapper` and nothing is started.
- **1 is done.** The service counts as on when `TI_NN_StartService` answers more than 0; a read or write under 0
  ends the connection (`nncount` shows the last such number).
- **One connection is served at a time, the newest.** A new connection makes the older one's callback leave at its
  next look (within 100 ms, or after the answer it is writing), as gpSP's does: the PC's tools connect one after
  another. (Seen since: a callback's read answers -257 when the PC disconnects, so it leaves by itself.) The callbacks' buffers
  are static (their stack is the OS's, of unknown size), two pairs for the moment both run; a third connection in
  that moment returns at once (`nncount`'s `x`).
- **A connection ends** when the PC has asked nothing for 3 s, on an error, or when the main task asks. The
  callback returns; the OS takes the channel down.
- **Before a job** the main task asks the callbacks to leave and waits for them in OS sleeps (`nn_quiet`: 5 s, or
  70 s if one is inside a write), because a job gives the OS no time and takes the calculator off the bus. The wait
  comes before the job's clock starts. If one does not leave, the job is not run: `status link_busy`.
- **A late answer is seen.** An `'R'` answer says which piece it is (`at`), and `calc_nn` ends with an error when it is
  not the one it asked for, before it says the PC has the result. (Version 1 did not say; a late answer made a wrong
  result that looked whole, on the PC with a stand-in. Not seen on a calculator.)
- **A job sent both ways runs once.** `tools/calc_run.sh` sends a job as a file when the service did not say it took
  it; the answer may have been lost with the job taken. The file copy of a job that ran over the channel is dropped,
  once: whole, by its `job_id`, or cut off by the calculator leaving the bus. Any other job sent again runs again. A job
  that was refused (`link_busy`, `battery_low`, `no_result_file`) did not run and may be sent again; when its copy is
  there as a file already, `link_busy` is not said and the copy is run.
- **A job that came over the channel makes no file names** (`from_nn`). A PC that then finds the channel dead sends the
  command `names` as a file: the result held goes out as names (once, however often it is asked), and every
  later one of that run. The script asks again until the file is delivered, then waits 20 s at least (`NAMES_T`).
- **The files are looked at every 4 s**, not twice a second, while the service is on.
- **The file names go when the PC has the result** (`names_drop`, on the request `'D'`, which `calc_nn result` sends
  in the same connection). Left to the PC, a result of 1536 bytes or more costs 65 sessions of `nspire-link rm`
  before the next job ([The link's limit](#the-links-limit)). They stay when the PC did not
  say so, and when the result was made before the service was on.
- **A result over 64 KB** is held as the file names hold one over 1536 bytes: its first whole lines, a
  `note truncated N of M bytes left out` line, and its last whole lines (4 KB of them, with `exit N`).
- **At the exit** (`nn_end`, from `at_exit`): the same wait, two more OS sleeps, then `TI_NN_StopService`. After
  the exit the program's code is unloaded: the OS must hold no pointer into it. When the OS does not answer 1 to
  the stop (tried four times), or a callback did not leave (the stop is then not asked: it would wait with no end),
  Ndless is told to leave the program in memory (`nl_set_resident`), so the pointer
  stays good; restart the calculator then. Not seen: every stop that was looked at answered 1.
- **The result is guarded as a sequence lock.** The main task makes `seq` odd, fills the buffer, sets the length and
  makes `seq` the next even number. A read that finds `seq` odd, or changed after its copy, is answered `'B'`, and
  the PC reads again from the start. The first `seq` of a server's run comes from the clock, so a server started again
  does not repeat the last one's. A result has one `seq` for all its pieces, so the PC never mixes two.
- **A job's text** belongs to the callback until its last piece is there, then to the main task until it has taken
  it; the main task looks twice a second, as for the job file.
- A request counts as the PC being there (the idle quit's clock starts again).
- `nncount` answers `N_nn_onA_cB_qC_bD_yE_xF_tG_rcH_sI`: service on, connections, requests, bad requests, busy
  answers, connections turned away, a callback running now, the last error of a read or write, the result's seq.

**What was tested without a calculator:** the protocol (`make test SUITE=nn_proto`: every request, the bounds, a
result changed under a read, 200,000 random requests); `calc_nn` against the same protocol code through a stand-in
for libnspire (results of 0, 1 and 50,001 bytes in pieces of 1, 240 and 1400, a result changed in the middle, jobs
up to the longest); `tools/calc_run.sh` against a stand-in server (no channel asked for, the channel, a server that
cannot start the service, the tool missing, and after the job: no calculator for the tool, a service that hangs,
a status that answers with a read that fails; each of the last three ends with the result read from the file
names); the cutting of a long result, as its function compiled alone on the PC. None of it says anything about the
OS's side.

**How `tools/calc_run.sh` falls back**: `calc_nn` missing or `CALC_NN=0`, and only the file names are used. Else a look at the service is a status and, when it names a new
result, that result's read. Two looks in a row that the service leaves unanswered (`NN_FAILS`; a short call may
take 20 s, `NN_T`, a result's read 180 s, `NN_RT`), or ten that find no calculator to connect to, and the script
reads the file names from then on. The calculator leaving the bus for the job starts both counts again, and the
first look waits for that (5 s at most). The time a result's read takes is not counted against the job's wait, and the
script does not give up before it has looked at the file names.

## Open questions

In the order a first run answers them. Each has a row in the log.

1. **Does the OS start the service?** *Yes (2026-12-21): `rc1_on1` at each of five starts.* Seen as: the `nn` command's answer, `N_nn_start_rc1_on1`. Expected: gpSP's
   0x5047 starts on this calculator. `rc-6`: a service of that number is there already (a run that did not stop
   its own: restart the calculator before going on).
2. **Can a PC reach a program's service on this OS?** *Yes (2026-12-21): the ping answered in 0.3 s.* `calc_nn ping` prints `ndspire 1`, and `nncount` shows one
   connection. This is the question nothing here answers yet: ND Screen Mirror does it on OS 6.2, gpSP only between
   calculators. If the ping gets no answer and `nncount` shows no connection, the OS did not route it.
3. **Does it stall as downloads do?** *No (2026-12-21): a 300-byte result in 0.3 s, the same bytes as the file
   names gave, and the file link answered after it. (The link's limit below looks like another thing: the
   autotest had it before there was a service.)* `calc_nn result` after a job, timed. Then `nspire-link ls` to see that the
   file link still answers.
4. **Do connections one after another work?** *Yes (2026-12-21): 57 one after another with some 0.3 s between
   their starts, none turned away, and never two callbacks at once: each had left by itself (its read answers -257
   when the PC disconnects) before the next came. So the code for two at once has not run on a calculator.*
   `calc_nn ping` and at once `calc_nn status`: both answer. `nncount`
   then shows two connections and none turned away. (Whether the first callback had left by itself when the PC
   disconnected, or was made to by the second: the time between the two says.)
5. **Does the service come back after a job?** *Yes (2026-12-21): the same service answered after the calculator
   came back, with the new result's seq, twice.* A job takes the calculator off the bus and puts it back. `calc_nn
   status` after it: the same service, with the new result's seq. If not, the server must stop and start the
   service round a job.
6. **Do answers over 254 bytes arrive?** *Yes (2026-12-21): a result of 4870 bytes in answers of up to 1413, the same
   bytes as in 240-byte pieces.* `CALC_NN_CHUNK=1400 build/pc/calc_nn result`, compared with the 240-byte
   read of the same result.
7. **Does stopping the service work?** *Yes (2026-12-21): `TI_NN_StopService` answered 1 with no callback left each time
   it was looked at, the server could be started again, and a ping after the quit was not answered while the file link
   was.* After Esc: the calculator returns to its file browser, and a `calc_nn ping`
   then fails cleanly instead of reaching freed code.

Answered since the first version (see the table of facts): which function `TI_NN_StartService` reaches, what the
returns mean, and in which task the callback runs.

## A first run

Needs a person at the calculator. The steps are in [CALC-AUTOTEST.md](CALC-AUTOTEST.md#whole-results-the-data-channel).
Before it: save anything on the calculator that matters, and know where the reset button on the back is. Stop at the
first step that does not answer as expected, and write down what happened, including what the calculator's screen
showed.

## The log

One row a run. Add rows; do not rewrite old ones.

All rows: a CX II (not CAS), OS 6.4.0.74, `rockwrestler.nds`, a PC with Linux. Builds, all made before the
commit that added these rows: **A** is its server without the diagnostics (1,019,642 bytes); **B** is A with the
callbacks' counters written as file names at the exit (`nn_note`, 1,020,106 bytes); **C** is B with the command
`nnheal` (1,020,770 bytes). The commit's own server differs from C in one line, which keeps one such note a run
instead of three, and has not run on a calculator. A "session" below is one run of `nspire-link` or `calc_nn`.

| Date | Build | Step | What happened | Which question it answers |
|---|---|---|---|---|
| 2026-12-21 | A | two plain jobs (300 frames, `timeout=180`), service off | both `exit 0` with the same hashes (`all=6ab215e5`). The second: result 153 s after the job was sent, the job's clock 145 s. The first: result after 377 s with the job's clock at 188 s, so the script (300 s) had given up; see problem 2 | none: the build runs jobs as before with the service off |
| 2026-12-21 | A | command `nn` | `1_nn_start_rc1_on1` | 1: yes |
| 2026-12-21 | A | `calc_nn ping` | `ndspire 1` in 0.3 s | 2: yes |
| 2026-12-21 | A | `calc_nn status`, `calc_nn result`, then `nspire-link ls` | `state waiting seq 2 total 300 file 300 jobs 2`; the result in 0.3 s, the same bytes as the file names gave; the listing answered | 3: no stall |
| 2026-12-21 | A | `CALC_NN_CHUNK=1400 calc_nn result` | one answer of 309 bytes, the same bytes | 6: yes for 309 bytes |
| 2026-12-21 | A | command `nncount` | `c4_q5_b0_y0_x0_t0_rc-257`: four connections, none turned away, no callback left running; a read answers -257 when the PC disconnects | 4 |
| 2026-12-21 | A | `CALC_NN=1 tools/calc_run.sh` (300 frames) | `calc_nn job` got no answer in 20 s, the job did not run, and nothing answered (service or files) until the server's idle quit 5 minutes later. The script said `could not send the job` | the link's limit (not seen as that until later) |
| 2026-12-21 | A, started again | `calc_nn pad N`, N from 1 to 75 | each answered (`E`, unknown request): a request's length is not it | |
| 2026-12-21 | A | `calc_nn job` by hand (68 bytes, 60 frames), the bus watched | answered in 0.3 s; off the bus 1.8 s later; back after 34 s; `status`: `seq 4 ... jobs 1`; the result (296 bytes) read over the channel | 5: yes |
| 2026-12-21 | A | `CALC_NN=1 tools/calc_run.sh` (60 frames) | PASS in 36 s: `data channel up`, the job over the channel, `(the result came over the data channel: 297 bytes)` | the whole path works |
| 2026-12-21 | A | `calc_nn status` and `calc_nn pad 70` in turn, no pause | 13 answered, the 14th did not; nothing answered until the idle quit 4 min 45 s later | the link's limit |
| 2026-12-21 | B, fresh start | the same, after 6 sessions of files | 57 answered, the 58th did not. At the quit: `i57_o57_x0_c57_q57_d0_t0_at00_w0_rc-257_wrc1`, `st1`: 57 callbacks came and left, none turned away, none still in a read or write, the last write taken; the 58th connection never reached the callback | the link's limit; 4; 7 |
| 2026-12-21 | B, fresh start | the same, `calc_nn` with a connection number of its own each run (libnspire starts every run at 0x8000), after some 10 sessions of files | 51 answered, the 52nd did not; `i51_o51_x0` | the number is not it (the change was taken out again) |
| 2026-12-21 | C, fresh start | the same with `CALC_NN_TRACE=1` and `nnheal 20`, after 8 sessions of files | 53 answered; the 54th stood in `[init]`: libnspire's handshake with the calculator, before any connection. Nothing answered in the 5.5 minutes after (the idle quit was at 900 s). Whether the heal ran was not read: its note is a file name on the calculator, `..._nnq_h1_...` | the link's limit: it is under the services, and stopping the service did not visibly free it |
| 2026-12-21 | C (the row above, read later) | the notes it left | `nnq_h1_i53_o53...`, and at the quit `i53_o53`, `st1`: the heal ran, the OS stopped the service and started it again, and no connection came after | the link's limit: not the service |
| 2026-12-21 | D: the review's fixes, `drain` with `get_event` | command `drain`, then pings | 154 sessions, all answered; the command `count` was taken only minutes later (`events1344_calls1344`: never a call without an event). The person then found the calculator frozen and reset it | the link's limit: the events |
| 2026-12-21 | E: D with `get_internal_event` | the same | 152 sessions, all answered; `drain_on_1042bf54`, `count_events1246_calls1307`, answered at once | the link's limit |
| 2026-12-21 | E, same start | `CALC_NN=1 tools/calc_run.sh`, 60 frames | PASS in 46 s, 298 bytes, `all=cfa36105` as in the run of A | |
| 2026-12-21 | E, same start | the same, 120 frames with `hash=all` | PASS in 70 s, 4870 bytes whole over the channel; its 65 file names were deleted by the server (17 left at a first look, 0 at the next) | the request `'D'` |
| 2026-12-21 | F: E with the draining on from the start | 150 pings, `drain 0`, then pings | all 150 answered (`count_events1262_calls1345`); with it off the 62nd was not | the link's limit: shown |
| 2026-12-21 | G: F with the second review's fixes (protocol 2) | `CALC_NN=1 tools/calc_run.sh`, 120 frames with `hash=all` | PASS in 72 s, 4870 bytes, the frames' hashes as in the run of E; no file name of it left | |
| 2026-12-21 | G, same start | `CALC_NN_CHUNK=1400 calc_nn result` | the same 4870 bytes | 6: yes, up to 1413 bytes |
| 2026-12-21 | G, same start | one job file with a fixed `job_id`, sent twice by `nspire-link put` | ran both times (`jobs 2`, `jobs 3`) | |
| 2026-12-21 | G, same start | `--quit`, then `calc_nn ping`, then a listing | `i10_o10`, `st1`; the ping was not answered (5 s), the listing was | 7: yes |
| 2026-12-21 | PR 31's | 120 frames with `hash=all`, nothing set | PASS in 81 s, 4870 bytes over the channel, the frames' hashes as before | the channel as the default |
| 2026-12-21 | PR 31's, same start | the same with `CALC_NN=0` | the result came (1512 bytes, cut as expected); while the PC deleted its 65 file names the calculator froze | problem 7 |
| 2026-12-21 | protocol 3 (no files), with a marker of the server's step on its screen | started by hand while the script waited | seen by the two seconds off the bus; nothing had been sent to the calculator meanwhile | the wait without files |
| 2026-12-21 | the same start | 120 frames with `hash=all`, 5 pings, `--cmd count`, `--quit` | PASS in 65 s, 4870 bytes, the frames' hashes as before; all answered (`count_events119_calls138`); no job, ping, command, answer or result-name file on the calculator; after the quit no ping was answered and a listing was | the whole path without files |
| 2026-12-25 | `geom-w12` (`ef24777+0dd4e663`), loop restart | `CALC_NN_TRACE=1 calc_nn ping`, then file commands `settings`, `count`, `nncount`, `mem` | `calc_nn ping` reached `[init done 0][write done 0][read]` then timed out after 15 s while `CALC_NN=0` worked; `settings` answered `i300_l15_b-1_n0_d1` (`drain` on), `count` `events250_calls374`, `nncount` `nn_on1_c0` (service started, zero callbacks delivered), `mem` `largest7808_free20608_own3_in4` | distinguishes a `[read]` routing stall (`nn_on1_c0`, link and `drain` alive) from the event-queue `[init]` stall |
| 2026-12-26 | EXP-0116's (`ee3cd78`), started by `_NDSpire_loop` | ping, then the file commands `nncount`, `drain`, `count`, `mem` | as the row above: `[read]` times out, `nn_on1_c0`, files work. `drain` was on and taking events (5,322); saying it again changed nothing. `mem` `largest4544`, `4352` after a server restart, `4032` later. After the person reset the calculator: the channel answered at once, `largest18432` | a reset clears the routing stall and the memory in pieces; `drain` and a server restart do not |

Testing stopped there at the person's word. The calculator was left with build C in `/nds` and the server running
(it quits after 900 s without the PC, or at Esc).

## The link's limit

**Found and fixed (2026-12-21).** The calculator's link stood still after some 60 PC sessions (runs of `nspire-link` or
`calc_nn`) since the server's start, and answered again once the server had quit. The OS sends its main task events, some
8 for each session (1262 in about 154). The server has the main task and took none, so their queue filled. The server now
takes them and drops them once a second while it waits (`drain` in `src/fe/tns_autotest.c`).

What shows it: one start of the server, 150 pings answered with the draining on; then the command `drain 0`, and the 62nd
ping after it was not answered. 8 events for each of some 62 sessions is about 500, so the queue likely holds 512: worked
out from these numbers, not read in the OS.

- **How it takes them.** Ndless's `get_event` waits when there is no event: with it the link lived, but the server came
  back to its own loop only after every 64 events, and took no command or job until then. In a CX CAS's OS 4.5.0
  `get_event` is `get_internal_event(1, event)`; with 0 it returns at once when there is none. That function is no
  syscall, so its address comes from Ndless's tables and is used only when the code of `get_event` leads to the same one.
- **Where it works.** OS 6.4.0.74 on the three CX II kinds is in the table; it has run on the CX II (not CAS, not T). On
  another OS the command `drain` answers `drain_refused_...`, and the limit is there as before.
- **Not it:** a request's length, the job request, a callback that stayed, the PC's connection number, the service (it
  was stopped and started again by `nnheal` with the link standing still, and nothing changed).
- Not known: what the events are, and whether the OS misses any of them after the server quits. Nothing was seen.

## Problems seen in the first runs

1. **The link's limit**, above. Fixed.
   Note that `calc_nn` prints the same timeout message (`The link's limit`) for any 15 s timeout, so use
   `CALC_NN_TRACE=1 build/pc/calc_nn ping` to separate the two cases:
   - Stuck in `[init]` (and `nspire-link` also hangs): the OS event queue filled (`drain` off/refused).
   - Passes `[init done 0][write done 0]` and hangs in `[read]` while `CALC_NN=0` works and `nncount` shows `nn_on1_c0`:
     `drain` and the file link are healthy, but NavNet did not route service `0x4E44` to the callback. Use `CALC_NN=0`
     (results under 1536 bytes) or reboot the calculator to reset NavNet state.
2. **A job that started three minutes late.** The first plain job's clock started 189 s after the script had
   printed `server up` and sent the job; the person at the calculator had started the server late. Likeliest: the
   script took the server for up before it was (a ping file that a listing did not show), and the job file waited.
   Not proven, and not looked for in `tools/calc_run.sh`.
3. **When the link stands still, the script has no way back.** The file names need the same link. It ends with
   `could not send the job` (which now names the fault) or, after the job, with `no result`.
4. **`calc_nn` had no time limit of its own**, and in the handshake libnspire waits up to 10 times 60 s. Fixed: it
   gives up after 15 s (`CALC_NN_WAIT`) and says so. The disconnect at the end has a limit too (5 s), which does not
   change the exit code: the work was done. `nspire-link` was run under `timeout` throughout.
5. **An upload that hung once.** The first `nspire-link put` of a build, a minute after an idle quit, hung for 2
   minutes and was ended; the same command went through in 5 s a minute later. Not explained.
6. **The server left a file name at its exit** (`ndspire_autotest_nnq_...`, the callbacks' counters). Taken out with the
   other diagnostics made for the link's limit: `nn_note`, `nnheal`, `calc_nn pad` and `many`. The log names them.
7. **The calculator froze (2026-12-21), cause not known.** The server of PR 31, waiting after a 120-frame job run with
   `CALC_NN=0`, while the PC deleted the result's 65 file names one by one: it stopped after some 17, with WAITING on
   the screen and nothing moving, and had to be reset. The 46 names left were deleted in 18 s with no server running.
   Suspects: the server's looks at its files while the OS's link deletes some, and `drain`. The change to no files
   takes away the first in normal use; it does not explain the freeze.
8. **An upload over the program's file hung** two times of two (2026-12-21, no server running), and the same upload under
   a new name took 5 s; the old file was then deleted and the new one renamed. Not explained; a `put` had been killed
   on its way some minutes before.
9. **Not run on a calculator yet:** the fallback to the file names in the middle of a job (`names`), a job sent both ways (the copy dropped), `link_busy`, a result over 64 KB,
   two callbacks at once, a service that is not stopped at the exit (`nl_set_resident`).

## If way A works: what to build next

Built already, to be proven by the runs above: the result over the channel with the file names as the way back, the
result tied to its job (`seq`, and the `job_id` line as before), the status request, jobs over the channel, and
answers up to 1400 bytes on request.

Left, in this order; each step can be a pull request of its own:

0. **The link's limit**: done ([above](#the-links-limit)).
1. **On at start, and the default**: done. The server starts the service by itself, and `tools/calc_run.sh` uses it when
   `calc_nn` is built.
2. **Commands the same way.** A request in place of the command file, its answer in place of the `say_` name.
3. **Bigger answers by default**, once question 6 is answered, then the runner's standard error and `dump=`
   pictures on request.
4. **Take the file names out**, once the channel has run for a while without the way back being used. Until then
   every result still makes its names; the server deletes them when the PC says it has the result.
5. `calc_nn` into `nspire-link`, or the other way round: one tool, one connection at a time.

What does not change with any of this: during a job the calculator is off the bus, so the PC still learns of a job's
end by the calculator coming back. And a ROM still goes to the calculator as a file: the OS's own upload works
while the server waits.

## If way A fails

Write the failing step into the log first. Then:

- **Fails at question 1 or 2** (the OS will not start or route the service): the OS's link is not open to a PC
  for a program's service on this OS version. Go to B or C.
- **Fails at question 3** (it stalls): see first that the server takes the OS's events (command `drain`: `drain_on`).
- **Fails at question 5** (gone after a job): stop the service before the job and start it after, and try again.
- **B, in short:** the server already detaches and attaches the controller (`usb_detach`, the FOTG210's soft
  disconnect at 0xB0000114). A device of its own needs the controller's endpoint set-up, the standard requests of
  enumeration, one bulk pipe each way, and the OS's state put back at the exit. Test the hand-back first, alone.
- **C, in short:** a host driver for the bridge device, written as the tree's sound and mass-storage host drivers
  are (`src/app/dev`, `third_party/nspire-usbms`), and a PC tool that reads a serial port.

## For a reviewer

What to look at:

- **The callback's context.** `nn_serve` and everything it calls (`nn_proto.c`) must make no syscall and call
  nothing that is not safe from another of the OS's tasks: no `printf`, no file call, no `malloc`, no screen
  drawing, no `TI_NN_*` by name. Check the built program after a change: `arm-none-eabi-objdump -d
  build/tns/autotest.elf --disassemble=nn_serve` (and `=nn_proto_request`) must show no call but the two through
  pointers, `nn_proto_request` and `memcpy`.
- **Bounds.** Every number in a request comes from the PC. `nn_proto.c` checks each against the buffers' sizes;
  the unit test sends random requests with guard bytes round the answer.
- **Returns.** 1 is done, under 0 is an error. A new call into the OS's link must not test for 0.
- **Lifetime.** Every exit goes through `at_exit`, which calls `nn_end`. A watchdog restart needs no stop. Check a
  new exit path for the same.
- **On from the start.** The service runs in every server, so a change to it needs a calculator run in its description.
- **The PC tool** uses libnspire's inner layers, which may change with its version.
- **Claims.** A description that says the channel "works" must name the log row that shows it. PC builds and PC
  tests show nothing about the calculator's side.

## For an agent

- Read [CALC-AUTOTEST.md](CALC-AUTOTEST.md#rules-for-agents) first; its rules hold here.
- This code runs inside the OS's link on a person's calculator. Ask before each run on the calculator, say what the
  run sends, and stop at the first step that does not answer.
- Do not turn guesses into statements. This page marks what is known and what is not; keep the marks until the log
  has the run.
- After a run, add the log row and update the open question it answers, in the same change as any code it led to.
- One connection at a time: never `calc_nn` while `nspire-link` or `tools/calc_run.sh` runs.
