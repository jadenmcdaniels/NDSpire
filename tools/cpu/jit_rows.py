#!/usr/bin/env python3
"""The CPU side of a bench run (ENGINE=core, jit=1) in the five rows of the stage-5 brief (notes/brief-jit5.md), per DS
frame: model ms, host instructions, I-cache misses, D-cache read misses. Every function of the CPU buckets (jit9, jit7,
stubs, jitc, interp) and of the io bucket lands in exactly one row; the rows sum to CPU + io.
  stream   the ARM9's instruction stream: jit9_code and the ARM9 arena's copies of the memory stubs (stub9_*) and the
           indirect-branch stubs (stub_ind_*)
  slices   the slice machinery: stub_run, stub_hit, stub_leave, stub_enter, the dispatcher (jit_step, jit_step_post,
           jit_drv_*), the peeks (jit_resume_peek, interp_jit_peek), the C event loop (interp_g_tasks ...)
  irq      the guest interrupt path: interrupt entry and the HLE return (interp_set_cpsr, interp_hle_irq,
           interp_g_finish_hle_irq, BlkGlue::interrupt, jit_irq_entered ...), the C cases (stub_fallback,
           jit_c_fallback, jit_sys), NooDS's Interpreter (sendInterrupt, unhalt, halt), the HLE BIOS, the stage-5 entry and
           return stubs
  io       the I/O path: jit_c_mem and the glue behind it, the thunks' stubs and register functions (stub_io*, jit_tk_*),
           block transfers to I/O, the interrupt registers' handlers (Interpreter::write*/read*), the io bucket
  arm7     jit7_code and the ARM7 arena's copies of its memory and indirect stubs (stub7_*, stub_ind_*, stub_mul7)
  rest     everything else of CPU + io (listed with -v): msr/mrs stubs, compiles, ...
  python3 tools/cpu/jit_rows.py [-v] RUN [RUN ...]      (RUN = build/speed-arm/runs/LABEL/SCENE)"""
import bisect, collections, os, re, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'speed'))
import speed_report as sr

ROWS = ('stream', 'slices', 'irq', 'io', 'arm7', 'rest')
SLICES = re.compile(r'^(stub_run|stub_hit|stub_leave|stub_enter|stub_ret0|stub_exit_direct|stub_inval_[cu]|jit_step|'
                    r'jit_step_post|jit_resume_peek|interp_jit_peek|interp_jit_find|jit_drv_\w+|jit_slice|jit_exit_at|'
                    r'interp_g_jit_drv|interp_g_jit_iod|interp_g_tasks|interp_g_running|jit_run_nds|jit_run_single|'
                    r'interp_run_nds_c|interp_run_single_c|jit_indirect|interp_find_slow|jit_epoch|jit_rederive|'
                    r'Interpreter::runCore\w*|__atomic_exchange_1)\b')
IRQ = re.compile(r'^(interp_set_cpsr|interp_hle_irq|interp_g_finish_hle_irq|interp_exception|interp_spsr|interp_save_bank|'
                 r'interp_load_bank|interp_g_hle_irq_vector|interp_g_irq_check|interp_g_exception_addr|interp_g_swi|'
                 r'blk_on_interrupt|BlkGlue::interrupt|BlkGlue::irq_check|jit_irq_\w+|jit_jump_\w+|jit_c_fallback|'
                 r'stub_fallback|jit_sys\w*|stub_eret|stub_hle\w*|jit_hle\w*|jit_c_hle\w*|'
                 r'Interpreter::(sendInterrupt|interrupt|unhalt|halt|exception|handleHleIrq|finishHleIrq)|HleBios::)')
IO = re.compile(r'^(jit_c_mem|jit_g_write|jit_g_read|interp_g_write|interp_g_read|stub_mem_slow|stub_slow_exit|stub_io|'
                r'stub_io_x|stub_ioblk|jit_ioblk\w*|jit_tk_\w+|jit_site_fill|jit_thunk_\w+|jit_cwthunk_try|jit_cwblk_try|'
                r'jit_c_block|stub_blk_slow|jit_leave_slow|jit_mem_access|jit_io_\w+|jit_sync_site|tlb_touch|'
                r'BlkGlue::tlb_\w+|interp_g_tlb_fill|stub_log_\w+|stub_iox\w*|jit_iox\w*|'
                r'Interpreter::(read|write)\w*)')

def rows_of(run):
    sr.use_engine(run)
    rws, per_pc = sr.read_model(os.path.join(run, 'model.out'))
    frames = len(rws['frames'])
    syms = sr.read_symbols(os.path.join(run, 'symbols.txt'))
    addrs = [a for a, _ in syms]
    arena7 = None
    for l in open(os.path.join(run, 'run.txt'), errors='replace'):
        m = re.match(r'jit: ARM7 blocks .* arena ([0-9a-f]+) bytes (\d+)', l)
        if m: arena7 = (int(m.group(1), 16), int(m.group(1), 16) + int(m.group(2)))
    def fn(pc):
        i = bisect.bisect_right(addrs, pc) - 1
        return syms[i][1] if i >= 0 else '?'
    def row(pc, f):
        b = sr.part(f) if not re.match(r'^(stub9_|stub7_)', f) else 'stubs'
        if b not in ('jit9', 'jit7', 'stubs', 'jitc', 'interp', 'io'): return None
        in7 = arena7 and arena7[0] <= pc < arena7[1]
        if f == 'jit9_code' or (not in7 and re.match(r'^(stub9_|stub_ind_)', f)): return 'stream'
        if f == 'jit7_code' or (in7 and re.match(r'^(stub7_|stub_ind_|stub_mul7)', f)): return 'arm7'
        if SLICES.match(f): return 'slices'
        if IRQ.match(f): return 'irq'
        if IO.match(f) or b == 'io': return 'io'
        return 'rest'
    tot = collections.defaultdict(lambda: [0, 0, 0, 0])   # insns, cycles, I-misses, D-misses
    per_f = collections.defaultdict(lambda: [0, 0, 0, 0])
    cache = {}
    def rf(pc):
        if pc not in cache:
            f = fn(pc); cache[pc] = (row(pc, f), f)
        return cache[pc]
    for pc, n, c in per_pc:
        r, f = rf(pc)
        if not r: continue
        tot[r][0] += n; tot[r][1] += c; per_f[r, f][0] += n; per_f[r, f][1] += c
    mp = os.path.join(run, 'model.out.misses')
    if os.path.exists(mp):
        for l in open(mp):
            p = l.split()
            if len(p) < 3 or p[0] == 'pc': continue
            r, f = rf(int(p[0], 16))
            if not r: continue
            tot[r][2] += int(p[1]); tot[r][3] += int(p[2]); per_f[r, f][2] += int(p[1]); per_f[r, f][3] += int(p[2])
    return frames, tot, per_f

verbose = '-v' in sys.argv
runs = [a for a in sys.argv[1:] if a != '-v']
print('| run | ' + ' | '.join(ROWS) + ' | CPU + io |')
print('|---|' + '---|' * (len(ROWS) + 1))
for run in runs:
    frames, tot, per_f = rows_of(run)
    k = sr.MHZ * 1000 * frames
    cells = ['%.1f (%dK / %dK)' % (tot[r][1] / k, tot[r][2] / frames / 1000, tot[r][3] / frames / 1000) for r in ROWS]
    print('| %s | %s | %.1f |' % (run.rstrip('/').split('/runs/')[-1], ' | '.join(cells), sum(tot[r][1] for r in ROWS) / k))
    if verbose:
        for r in ROWS:
            fs = sorted((f for (rr, f) in per_f if rr == r), key=lambda f: -per_f[r, f][1])
            print('  %s: %.2f ms, %.0f insns' % (r, tot[r][1] / k, tot[r][0] / frames))
            for f in fs[:int(os.environ.get('TOP', '14'))]:
                v = per_f[r, f]
                print('    %8.2f ms %9.0f insns %7.0f I %7.0f D  %s' % (v[1] / k, v[0] / frames, v[2] / frames, v[3] / frames, f[:70]))
