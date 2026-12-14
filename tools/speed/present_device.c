/* Optional ARM926 runner. Use the calculator's actual static present(), including the
 * HUD, without exporting test entry points from the application. The linker discards
 * the rest of the application, including its normal fe_vblank. */
#define fe_vblank application_vblank
#include "../../src/app/app.c"
#undef fe_vblank
#include "../../src/app/rotate.h"

app_config cfg;
app_diag diag;   /* logger-off part B (diag.h): off in the model (proflog.c is not linked) */
int diag_on;
uint32_t ui_gen;
static uint16_t landscape[(SCREEN_W * SCREEN_H)] __attribute__((aligned(32)));
static uint16_t portraits[3][(SCREEN_W * SCREEN_H)] __attribute__((aligned(32)));
static const uint16_t *displayed;
static unsigned clock_mhz, render_every;
static unsigned redraws, full_turns, dirty_turns;
int present_model_drawn;   /* dec12-calib: the last present_model_frame's frame was shown (headless_main.c profclock) */

uint16_t *platform_screen(void) { return landscape; }
void platform_flip_wait(void) {}   /* (dec12-pace: fast forward only; the model never runs it) */
const char *clock_mode_hud(void)
{
    static char clock[24];
    if (clock_mhz == 396) return NULL;
    snprintf(clock, sizeof clock, "%u MHZ", clock_mhz);
    return clock;
}

static app_rect pm_history[3][2];
static int pm_counts[3];
static uint32_t pm_generations[3] = { ~0u, ~0u, ~0u };
static int pm_next;

/* platform_nspire.c's portrait path for the single-screen workload. There are at most
 * two rectangles (game, HUD). An LCD register read, CP15 drain and LCD_BASE MMIO write
 * have no local device. The actual full/rectangle kernels and history cover run here. */
void platform_present(const app_rect *dirty, int n, uint32_t gen)
{
    if (dirty && n == 0) return;
    if (!dirty || n < 1 || n > 2) abort();
    if (n == 2) redraws++;
    memcpy(pm_history[pm_next], dirty, (size_t)n * sizeof *dirty);
    pm_counts[pm_next] = n;
    uint16_t *dst = portraits[pm_next];
    if (pm_generations[pm_next] != gen) {
        rotate_frame(landscape, dst, ROTATE_FLIP_COLUMNS);
        pm_generations[pm_next] = gen;
        full_turns++;
    } else {
        app_rect all[6], cover[6];
        int k = 0;
        for (int b = 0; b < 3; b++)
            for (int i = 0; i < pm_counts[b]; i++) all[k++] = pm_history[b][i];
        k = platform_rects_cover(all, k, cover);
        for (int i = 0; i < k; i++) {
            app_rect r = cover[i];  /* both layout rectangles are within 320 x 240 */
            rotate_block(landscape + r.y * SCREEN_W + r.x, SCREEN_W, r.x, r.y, r.w, r.h, dst);
        }
        dirty_turns += k;
    }
    displayed = dst;
    pm_next = (pm_next + 1) % 3;
}

int platform_present_direct(const uint16_t *src256, app_rect r, const app_rect *extra, int n_extra, uint32_t gen)
{
    if (n_extra < 0 || n_extra > 2) return 0;
    if (pm_generations[pm_next] != gen) return 0;
    if (n_extra) redraws++;
    pm_counts[pm_next] = n_extra;
    if (n_extra) memcpy(pm_history[pm_next], extra, (size_t)n_extra * sizeof *extra);
    uint16_t *dst = portraits[pm_next];
    rotate_block(src256, 256, r.x, r.y, r.w, r.h, dst);
    dirty_turns++;
    app_rect all[6], cover[6];
    int k = 0;
    for (int b = 0; b < 3; b++)
        for (int i = 0; i < pm_counts[b]; i++) {
            app_rect q = pm_history[b][i];
            if (q.x >= r.x && q.y >= r.y && q.x + q.w <= r.x + r.w && q.y + q.h <= r.y + r.h) continue;
            all[k++] = q;
        }
    if (k) {
        k = platform_rects_cover(all, k, cover);
        for (int i = 0; i < k; i++) {
            app_rect q = cover[i];
            rotate_block(landscape + q.y * SCREEN_W + q.x, SCREEN_W, q.x, q.y, q.w, q.h, dst);
        }
        dirty_turns += k;
    }
    displayed = dst;
    pm_next = (pm_next + 1) % 3;
    return 1;
}

/* dec05 twod: platform_nspire.c's turn functions (the core writes the game's picture into the next buffer itself) */
static int turn_rect_ok(app_rect r)
{
    return r.x >= 0 && r.y >= 0 && r.w == 256 && r.h == 192 && r.x + r.w <= SCREEN_W && r.y + r.h <= SCREEN_H;
}
static uint16_t *turn_place(int b, app_rect r) { return portraits[b] + r.x * SCREEN_H + (SCREEN_H - 1 - r.y); }
static unsigned turned_presents, again_presents, turn_reads, turn_abandons;

uint16_t *platform_turn_target(app_rect r, uint32_t gen, uint32_t *pitch)
{
    if (!turn_rect_ok(r) || pm_generations[pm_next] != gen) return NULL;
    *pitch = SCREEN_H;
    return turn_place(pm_next, r);
}

static void present_rest(app_rect r, const app_rect *extra, int n_extra)
{
    uint16_t *dst = portraits[pm_next];
    pm_counts[pm_next] = n_extra;
    if (n_extra) memcpy(pm_history[pm_next], extra, (size_t)n_extra * sizeof *extra);
    app_rect all[6], cover[6];
    int k = 0;
    for (int b = 0; b < 3; b++)
        for (int i = 0; i < pm_counts[b]; i++) {
            app_rect q = pm_history[b][i];
            if (q.x >= r.x && q.y >= r.y && q.x + q.w <= r.x + r.w && q.y + q.h <= r.y + r.h) continue;
            all[k++] = q;
        }
    if (k) {
        k = platform_rects_cover(all, k, cover);
        for (int i = 0; i < k; i++) {
            app_rect q = cover[i];
            rotate_block(landscape + q.y * SCREEN_W + q.x, SCREEN_W, q.x, q.y, q.w, q.h, dst);
        }
        dirty_turns += k;
    }
    displayed = dst;
    pm_next = (pm_next + 1) % 3;
}

int platform_present_turned(const uint16_t *p, app_rect r, const app_rect *extra, int n_extra, uint32_t gen)
{
    if (!turn_rect_ok(r) || n_extra < 0 || n_extra > 2 || pm_generations[pm_next] != gen) return 0;
    if (p != turn_place(pm_next, r)) return 0;
    if (n_extra) redraws++;
    turned_presents++;
    present_rest(r, extra, n_extra);
    return 1;
}

const uint16_t *platform_present_again(const uint16_t *p, app_rect r, const app_rect *extra, int n_extra, uint32_t gen)
{
    if (!turn_rect_ok(r) || n_extra < 0 || n_extra > 2 || pm_generations[pm_next] != gen) return NULL;
    uint16_t *d = turn_place(pm_next, r);
    if (p == d) return NULL;
    for (int x = 0; x < 256; x++) memcpy(d + x * SCREEN_H - 191, p + x * SCREEN_H - 191, 192 * sizeof(uint16_t));
    if (n_extra) redraws++;
    again_presents++;
    present_rest(r, extra, n_extra);
    return d;
}

void platform_turn_read(const uint16_t *p, uint16_t *pic256)
{
    for (int y = 0; y < 192; y++)
        for (int x = 0; x < 256; x++) pic256[y * 256 + x] = p[x * SCREEN_H - y];
    turn_reads++;
}

void platform_turn_abandon(void) { pm_generations[pm_next] = ~0u; turn_abandons++; }

/* The plugin reads (frame, MHz) and writes (ticks, observed) in stamp, then verifies
 * the actual delivered game region against the core source outside emulated time. */
__attribute__((noinline, noclone)) void present_model_sample(uint32_t *stamp, const uint16_t *source,
                                                           const uint16_t *portrait)
{
    __asm__ volatile ("" : : "r"(stamp), "r"(source), "r"(portrait) : "memory");
}

/* Reaching the physical pacer's deadline advances simulated wall time in the observer. */
__attribute__((noinline, noclone)) void present_model_wait(uint32_t target, unsigned mhz)
{
    __asm__ volatile ("" : : "r"(target), "r"(mhz) : "memory");
}

void present_model_init(unsigned mhz, unsigned every)
{
    clock_mhz = mhz;
    render_every = every;
    cfg.hud = 1;
    layout_dirty = 1;
    shown_mask = layout_shown_mask(&view);   /* (the runner's shown=top: the single layout's screen) */
    pacer_init(&pacer, (int)every);
}

void present_model_frame(const nds_frame_t *f)
{
    int requested = render_every ? f->frame_no % render_every == 0 : render_next;
    /* dec05 twod: fe_vblank's turn (app.c): the picture may be in the next portrait buffer already */
    int turned = turn_at && nds_core_turned ? nds_core_turned(turn_si) : 0;
    if (turn_at && !turned && !f->rgb565[turn_si]) platform_turn_abandon();
    const uint16_t *source = requested ? f->rgb565[0] : NULL;
    if (source || (requested && turned)) present(source, requested ? turned : 0);
    present_model_drawn = source || (requested && turned);
    turn_at = NULL;
    uint32_t stamp[] = {f->frame_no, clock_mhz, 0, 0, (unsigned)requested, (unsigned)pacer.n};
    /* (a turned picture has no 256 x 192 source: the observer takes the shown one back from the portrait buffer) */
    present_model_sample(stamp, source, (source || (requested && turned)) ? displayed : NULL);
    if (!stamp[3]) {
        fprintf(stderr, "lcd=device needs the ARM926 plugin's presentmark hook\n");
        exit(2);
    }
    uint32_t target = pacer_frame(&pacer, source != NULL, stamp[2]);
    if ((int32_t)(target - stamp[2]) > 0) {
        int was = prof_switch(PB_PACE);   /* dec12-calib: the pacer's wait in its bucket, as app.c's */
        present_model_wait(target, clock_mhz);
        prof_switch(was);
    }
    if (!render_every) render_next = pacer_draw_next(&pacer) || layout_dirty;
    else render_next = (f->frame_no + 1) % render_every == 0;   /* dec12-calib: as app.c's (a turn target only for a
                                                                  * frame to be drawn; it stayed 1, so with render=N
                                                                  * every frame had one and the drawn ones lost it) */
    turn_next();   /* dec05 twod: as fe_vblank's end */
}

void present_model_latch_auto(int geometry_ahead)
{
    nds_core_set_render(render_next);
    if (geometry_ahead) nds_core_set_render_ahead(pacer_draw_ahead(&pacer, render_next));
}

void present_model_report(void)
{
    printf("device_hud divisor=%u mhz=%u redraws=%u full_turns=%u dirty_rects=%u\n",
           render_every, clock_mhz, redraws, full_turns, dirty_turns);
    printf("device_turn turned=%u again=%u reads=%u abandons=%u\n", turned_presents, again_presents, turn_reads,
           turn_abandons);
}
