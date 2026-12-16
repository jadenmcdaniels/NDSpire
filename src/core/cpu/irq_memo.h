/* dec05 memo: an exact fast path that replays a repeating interrupt response of the halted ARM9 instead of executing
 * it (DEVNOTES "Interrupt response replay"). Slice mode with the JIT only (the block cache's invalidation hooks and the
 * slice drivers are the JIT's); never under lockstep.
 *
 * The separate running HBlank proof and its key are in irq_running.h. Below, an idle response is what the ARM9 does from an interrupt taken while it is halted (the HLE BIOS's entry, Interpreter::
 * interrupt) until it halts again through CP15's wait for interrupt, with the ARM7 halted all the while. A record holds
 * what one such response read before writing it (the key), and what it left behind (the effect):
 *   key     the ARM9's registers of every mode, CPSR, the SPSRs, the pc it was halted in front of; IME, IE, IF and the
 *           divider's and the square root unit's registers (the only I/O a recorded response may touch); the address of
 *           the HLE vector; every byte of memory it loaded before storing to it, with the value loaded
 *   effect  every byte of memory it stored to, with the last value; the registers and I/O registers above as they
 *           were at the end; the time it took; the instructions it ran (statistics)
 * and it is valid while no decoded ARM9 block has been invalidated or flushed (nds_memo_gen) and the map epoch has not
 * moved (interp_ctx_t.epoch: no map update the block cache checks its blocks after): the code it ran is the code the
 * machine would run.
 *
 * At an interrupt taken from halt (the ARM9_INTERRUPT event, wrapped while the path is on) a record whose key matches
 * the machine, whose loads and stores all land on pages the JIT's inline path may touch directly (TLB entry fast for the
 * direction, or the DTCM window; stores only in main RAM and the DTCM; the host words are kept with the record while
 * the window and the pages' map entries stay the same words), and inside whose time no event is queued but
 * ones that neither read nor write anything the response does (the end-of-line event on an ordinary line without a
 * V-count interrupt, the SPU's event in a silent mode) is applied: the stores, the registers, the I/O registers, the
 * ARM9's time; the ARM9 stays halted and no UPDATE_RUN event is made (the two the real response makes cancel).
 * Otherwise, unless backing off, the response is executed for real and recorded: the same instructions, through the
 * interpreter one at a time (the JIT's slice functions hand over, jit.c jit_memo_slice), every access reported to
 * memo_access; the recording is given up at anything outside the rules (memo_step, memo_access, memo_stepped).
 * A recording only observes: it cannot change what the machine does.
 *
 * In a row (the token). Some records leave a machine that matches them again but for IF: the registers end as they
 * began, IME, IE, the divider and the root are untouched, and every word loaded holds after the stores the value
 * loaded (asked once per record, on the machine, right after its first application: memo_self). After such a record
 * was applied, the next interrupt taken from halt needs no key compare and no stores if nothing can have changed
 * what the record reads, and that is counted, not assumed: every dispatcher counts the events it runs, the SPU's
 * sample event apart (interp_cpu_t.memo_ev: jit_stubs.S .Ltasks, interp_glue.cpp run_tasks, which also serves
 * Interpreter::runCoreNone now), and Gpu::quickLines counts the scanline events that took their quick paths, which
 * store to no guest memory and run no CPU. If since the last application the two counts moved by the same amount
 * plus this interrupt's own event, neither CPU's time moved, the ARM7 is halted, the SPU is in a silent mode (its
 * event then stores nothing) and IME, IE and IF are the record's, the machine is the one the record left with its
 * request made again: the application is IF and the ARM9's time. Anything else that runs in between (a DMA, a timer,
 * a V-blank or frame-end line, the UPDATE_RUN of a CPU woken, an interrupt's event) is counted and ends the row; so
 * does a return to the frontend (BlkGlue::memo_run_enter). The events inside the record's time are checked as for
 * any replay. The self-check verifies the claim itself: at every interrupt the token would take, the full key is
 * compared and the stores are checked to change nothing, then the response runs for real as for every match. */
#ifndef NDS4_IRQ_MEMO_H
#define NDS4_IRQ_MEMO_H
#include "interp.h"
#ifdef __cplusplus
extern "C" {
#endif
/* 0 = off; 1 = on (the default; headless memo=N); 2 = self-check (PC builds): nothing is replayed; where a record
 * would be, the response runs for real under a second recording, and the two records, the memory, the registers, the
 * I/O registers and the time the record's application leaves are compared with what the real response left: any
 * difference, or a response that breaks a rule its record's match promised, aborts the program with a report.
 * Read when a core attaches (blk_attach). */
extern int nds_memo;
extern int nds_memo_x;   /* dec12-harvest: memox bit 0 idle batching, bit 1 running IRQ replay, bit 2 idle ranges across SPU refills */
extern uint32_t nds_memo_batched;   /* dec12-harvest: lines batched by memo_batch_idle (tests) */
/* self-check: every Nth check also compares all of main RAM and the DTCM before and after (0 = never) */
extern uint32_t nds_memo_full;
/* the hand-over test (headless memocut=N, with memo=1): every recording is given up at the first instruction that
 * starts more than N - 1 + (7 k mod 53) cycles into its response (k counts the recordings), and nothing backs off:
 * the rest of the response is the slice functions' again from the middle of whatever it was doing. The run must be
 * the run with the path off. 0 = off. */
extern uint32_t nds_memo_cut;
/* bumped whenever a decoded ARM9 block is invalidated or the ARM9's block cache is flushed (jit.c jit_on_invalidate /
 * jit_on_flush; a state load flushes): every record made before is dead */
extern uint32_t nds_memo_gen;
static inline void memo_code_changed(void) { if (!++nds_memo_gen) nds_memo_gen = 1; }
/* jit.c jit_memo_slice, around every instruction of a recorded response: memo_step 0 = the recording was given up
 * (st->memo_rec is clear, the instruction has not run) */
int  memo_step(interp_cpu_t *st);
void memo_stepped(interp_cpu_t *st);
/* jit.c: no lockstep shadow and no heat count on this CPU's JIT; the recording mode on / off (st->memo_rec, the
 * assembler driver's slice function, the dispatcher's pending work dropped) */
int  jit_memo_ok(const interp_cpu_t *st);
void jit_memo_mode(interp_cpu_t *st, int on);
/* the counters ("jit: memo" line; tests): [0] interrupts taken from halt seen, [1] replays, [2] records made,
 * [3] recordings given up, [4] self-checks passed, [5..] see irq_memo_glue.h MemoStat */
uint32_t memo_stat(int k);
void memo_stats_print(void);
#ifdef __cplusplus
}
#endif
#endif
