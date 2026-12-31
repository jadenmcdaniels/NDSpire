#ifndef FAKE_H
#define FAKE_H
#include <stdint.h>
#define FAKE_BACKUP 512
extern char fake_files_dir[512], fake_program[512];
extern uint32_t fake_ticks;
extern uint32_t fake_geom_skipped, fake_geom_replays;   /* geom2: nds_core_geom_stats */
extern uint8_t fake_backup[FAKE_BACKUP];
extern int fake_dirty;
extern int fake_flush_fp_fails;
extern int fake_load_error;
extern int fake_state_resets_backup;
extern uint8_t fake_state_backup[FAKE_BACKUP];
extern char fake_osd_last[128];
extern int fake_osd_count;
extern uint32_t fake_audio_left, fake_audio_pos, fake_state_value;
extern int fake_audio_hz;
/* the core's JIT calls (fe_api.h) for jitmode.c: the self-test's mask and how often it ran, nds_jit_info's numbers
 * (on = 0: no JIT core open), the fatal text, the log hook; app_settings_now's writes */
#include "fe_api.h"
extern uint32_t fake_jit_mask, fake_jit_tests, fake_jit_heap;
extern nds_jit_info_t fake_jit_info;
extern char fake_jit_fatal[160];
extern nds_log_fn fake_log_hook;
extern int fake_settings_writes, fake_settings_fail, fake_settings_busy, fake_settings_now_fail, fake_jit_marker_at_test, fake_jit_cpu_at_test;
/* M7: the core's SRAM mover (src/core/sram/sram.h) for srammode.c: sram_boot's answer, a refusal, a page found changed,
 * the mapping on, how often it started / aborted; the start writes the marker through the hook as the real one does */
extern int fake_sram_boot_ret, fake_sram_refuse, fake_sram_changed, fake_sram_on, fake_sram_starts, fake_sram_aborts;
extern int fake_sram_l2_refuse, fake_sram_l3, fake_sram_l3_refuse;   /* M7 level 2: the fake mover's sram_level says 1 with the switch at 2 */
#endif
