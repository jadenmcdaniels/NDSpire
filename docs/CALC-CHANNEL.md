# Calculator autotest: the data channel (work in progress)

A working document for the change in pull request #29 and what is built on it: getting a job's result from the
calculator to the PC as data, in place of file names. It is for whoever picks the work up next, person or agent, and
for whoever reviews it. Using the autotest as it is today is in [CALC-AUTOTEST.md](CALC-AUTOTEST.md).

Keep this page current: when a run on a calculator answers one of the open questions, write the answer into
[The log](#the-log) and change the text that depended on it.

**State (2026-12-20):** both sides build. Nothing has run on a calculator. Every statement below about what the OS
does with a program's service is a guess until the log says otherwise.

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
| **A. A service in the OS's link** (this pull request) | the server registers a numbered service with the OS; the PC connects to it through the same link `nspire-link` uses | no hardware, the OS keeps the USB controller, small code | depends on OS calls nobody here has used from a program; may stall as downloads do |
| B. The server as its own USB device | the server takes the controller (a FOTG210, dual role) from the OS and answers the PC itself | no hardware, no dependence on the OS's link | device-side driver to write; the controller must go back to the OS cleanly; a port reset in testing lost the calculator until the cable was pulled |
| C. The calculator as host of a bridge | the calculator hosts a small device, the PC hosts another, the two wired together (two USB-serial adapters back to back, or one microcontroller board) | host mode is what the tree's USB drivers already do (sound, mass storage) | hardware on the desk; the one port is taken, so jobs must travel the same way |

A PC cannot be the calculator's peripheral: its ports are host-only (xHCI; `/sys/class/udc` empty on the build
machine). That is why B and C have the shapes they have.

A was chosen first because it is the cheapest to try and to throw away. B and C stay open if A fails.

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
int16_t  TI_NN_Disconnect(nn_ch_t ch);
int16_t  TI_NN_Connect(nn_nh_t nh, uint32_t service_id, nn_ch_t *ch);
```

Ndless's name tables for OS 6.4.0.74, CX II (`ndless/src/tools/MakeSyscalls/idc/OS_ncascx2-6.4.0.74.idc` and the CAS
one) have `TI_NN_Read`, `TI_NN_Write`, `TI_NN_Connect`, `TI_NN_Disconnect`, the node enumeration calls,
`TI_NN_SS_StartService` and `TI_NN_SS_StopService`. `mkSyscalls.php` renames the last two to `TI_NN_StartService` and
`TI_NN_StopService`. They do not have `TI_NN_RegisterNotifyCallback` or `TI_NN_GetConnMaxPktSize` (there is a
`TI_NN_GetNodeMaxPktSize`).

**A warning from those tables.** The non-CAS 6.4.0.74 table gives the name `TI_NN_SS_StartService` to two addresses:
0x100bb24c, next to `TI_NN_Connect` and `TI_NN_Disconnect`, and 0x100cdc84, next to `TI_NN_SS_StopService`
(0x100cd990). The CAS table does the same. Which one a program's `TI_NN_StartService` reaches has not been checked,
and "SS" may stand for the sync (file) service, not for "start a service of any number". If the call reaches the
wrong function, the experiment's first step fails or does something else. This is the first thing to settle; see
[Open questions](#open-questions).

## Way A: what was built

| File | What |
|---|---|
| `src/fe/tns_autotest.c`, "EXPERIMENT (cmd nn)" | the service: `nn_start`, `nn_serve` (the callback), `nn_end`, `nn_take_result`; commands `nn` and `nncount` |
| `tools/calc_nn.c` | the PC tool: `calc_nn ping`, `calc_nn result [FILE]` |
| `mk/tns.mk`, `calc-nn` | builds `build/pc/calc_nn` against libnspire's source (`LIBNSPIRE=DIR`; `LIBUSB_CFLAGS`, `LIBUSB_LIBS` when pkg-config has no libusb-1.0) |
| `docs/CALC-AUTOTEST.md`, last section | the steps of a run |

**The service** is number 0x4E44 ("ND"). It is off until the PC sends the command `nn`; jobs and the file-name result
do not change. One request, one answer:

| Request | Answer |
|---|---|
| `'P'` | the 7 bytes `ndspire` |
| `'R'`, offset (4 bytes, big-endian) | total length (4 bytes, big-endian), then up to 240 bytes of the last result from that offset |
| anything else | none; the server counts it (`bad`) and disconnects |

The PC asks from offset 0 and goes on until it has `total` bytes. An answer with no bytes after the length ends the
read as a failure (it would not end otherwise). 240 keeps an answer inside one small packet; a CX II packet takes
1440, so this can grow once the channel works.

**How the server is written, and why:**

- The callback (`nn_serve`) is the server's code run by the OS when a PC connects, in whichever of the OS's tasks
  handles the link, while the server's own task sleeps in the OS. So it touches no file and no C library state: it
  copies from `nn_result`, a buffer the main task fills when a result is published (`nn_take_result`), and counts.
  Its buffers are static, because the size of the calling task's stack is not known.
- The main task sets `nn_result_len` to 0, fills the buffer, then sets the length. A request that arrives in between
  gets a total of 0 or the old total with new bytes; the PC tool does not guard against that yet.
- The callback's read waits 2 s at most, then the callback disconnects and returns. So one connection serves requests
  that follow each other closely, and a PC that goes away frees the OS's task in 2 s.
- At the exit (`nn_end`, from `at_exit`) the server stops the service and waits up to 4 s for a callback that is
  inside its read. After the exit the program's code is unloaded: the OS must hold no pointer into it.
- `nncount` answers `N_nn_onA_connsB_reqsC_badD_inE_lenF`: service on, connections, requests, bad requests, inside
  the callback now, bytes of result held.

## Open questions

In the order a first run answers them. Each has a row in the log.

1. **Does `TI_NN_StartService` reach a function that starts a service of any number?** Seen as: the `nn` command's
   answer, `N_nn_start_rcX_onY`. `rc0` is taken to mean done; that is itself a guess. If the calculator hangs or
   restarts at this step, look at the two addresses (above) in a disassembly before trying again.
2. **Can a PC reach a program's service?** `calc_nn ping` prints `ndspire`, and `nncount` shows one connection.
   If the ping gets no answer and `nncount` shows no connection, the OS did not route it: the calls may be for
   calculator to calculator only, or the CX II's stream service may refuse numbers it does not know.
3. **Does it stall as downloads do?** `calc_nn result` after a job, timed. Then `nspire-link ls` to see that the
   file link still answers.
4. **Do the returns mean what the code takes them to mean?** `TI_NN_Read` and `TI_NN_Write` returning 0 for done,
   and `TI_NN_Read`'s last argument being where the received length goes. A ping that connects but gets no answer
   points here: `nncount` then shows a connection and no request.
5. **In which task does the callback run, and may it run while a job does?** During a job the OS gets no time and
   the calculator is off the bus, so it should not. Not shown yet.
6. **Does stopping the service work?** After Esc: the calculator returns to its file browser, and a `calc_nn ping`
   then fails cleanly instead of reaching freed code.

## A first run

Needs a person at the calculator. The steps are in [CALC-AUTOTEST.md](CALC-AUTOTEST.md#experiment-a-data-channel-in-place-of-file-names).
Before it: save anything on the calculator that matters, and know where the reset button on the back is. Stop at the
first step that does not answer as expected, and write down what happened, including what the calculator's screen
showed.

## The log

One row a run. Add rows; do not rewrite old ones.

| Date | Build (commit) | Step | What happened | Which question it answers |
|---|---|---|---|---|
| | | | | |

## If way A works: what to build next

In this order; each step can be a pull request of its own.

1. **The result over the channel.** `tools/calc_run.sh` reads the result with `calc_nn result` when the service is
   on, and falls back to the file names. The server turns the service on at start. The 1536-byte cap and the
   `note truncated` path stay for the fallback only.
2. **Tie the result to the job.** The answer carries the `job_id` and a sequence number in its header, so the PC
   knows the bytes are of one result and whose (today's file names do this with `oSEQ` and the `job_id` line). This
   also closes the fill race described above.
3. **A status request.** `'S'` answers the server's state (waiting, the last job's id and exit), so the PC need not
   ping with a file.
4. **Jobs the same way.** `'J'` plus the job's text replaces the job file, its `job_end` line and the wait for a
   half-arrived file. The command file goes the same way.
5. **Bigger answers.** Up to the packet's size (1440 on a CX II), then the runner's standard error and `dump=`
   pictures on request.
6. **Take the file names out**, once the channel has run for a while without the fallback being used.
7. `calc_nn` into `nspire-link`, or the other way round: one tool, one connection at a time.

What does not change with any of this: during a job the calculator is off the bus, so the PC still learns of a job's
end by the calculator coming back.

## If way A fails

Write the failing step into the log first. Then:

- **Fails at question 1 or 2** (the OS will not start or route the service): the OS's link is not open to programs
  on this OS version. Go to B or C.
- **Fails at question 3** (it stalls): the stall is in the main task being held, not in the file service. Before
  giving up on A, try the server's `drain` command (it takes the OS's events once a second) with the service on.
- **B, in short:** the server already detaches and attaches the controller (`usb_detach`, the FOTG210's soft
  disconnect at 0xB0000114). A device of its own needs the controller's endpoint set-up, the standard requests of
  enumeration, one bulk pipe each way, and the OS's state put back at the exit. Test the hand-back first, alone.
- **C, in short:** a host driver for the bridge device, written as the tree's sound and mass-storage host drivers
  are (`src/app/dev`, `third_party/nspire-usbms`), and a PC tool that reads a serial port.

## For a reviewer

What to look at in the experiment as it stands:

- **The callback's context.** `nn_serve` must not call anything that is not safe from another of the OS's tasks:
  no `printf`, no file call, no `malloc`, no screen drawing. It reads `nn_result` and `nn_result_len` and writes the
  `volatile` counters.
- **Bounds.** `at` comes from the PC: the copy is `nn_result + at` for `k` bytes, where `k` is 0 when `at` is not
  under the total, and the total is never over the buffer's size.
- **Lifetime.** Every exit goes through `at_exit`, which calls `nn_end`. A watchdog restart needs no stop. Check a
  new exit path for the same.
- **Off by default.** Nothing of the service runs unless `nn` was sent. A change that turns it on at start belongs
  to step 1 above and needs a calculator run in its description.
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
