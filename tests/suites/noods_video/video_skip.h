/* Shared by the noods_video (homebrew, make test) and noods_video_games (the bench games, make test-games)
 * suites: hidden-screen skip and frameskip (fe_api.h nds_core_set_shown / nds_core_set_render) never change what
 * is emulated or what a drawn screen shows.
 *
 * For one scene (ROM, key script, start frame S, window W): a reference run draws everything for frames S..S+W-1,
 * saves a state after frame S+W-1, then draws EXTRA more frames. Each variant runs the same frames with a video
 * schedule and checks:
 *   (a) shown=top / shown=bottom: the shown screen equals the reference on every frame, the hidden one is NULL;
 *   (b) render 1-in-N (N = 2, 3, 5): every drawn frame equals the reference, skipped frames are NULL;
 *   (c) a pseudo-random per-frame schedule of mask and render: every drawn frame equals the reference (so a switch
 *       converges on the very next drawn frame);
 *   all: the state saved after frame S+W-1 is byte-identical to the reference's, and the EXTRA frames after it
 *   (everything drawn) equal the reference's.
 * A requested screen may come out NULL only when the core counted it as partial (POWCNT1 bit 15 changed mid-frame
 * while the other engine was skipped); those are counted and limited.
 * geom2 (vs_geom_too): the variants again with the geometry skip (devices.h nds_core_set_render_ahead, told the
 * schedule 8 frames ahead): the same frames must come out (the random schedule makes the core's plan wrong, so the
 * skipped geometry is built when the picture needs it); the state saved after the window is not compared byte for
 * byte (skip mode leaves stale list entries past the counts as they were), the frames after it are.
 * Starting at S > 0: the scene boots once to S with the key script and saves a state under build/tests. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "fe_api.h"
#include "devices.h"
#include "rom_flat.h"

#define VS_EXTRA 60
#define VS_MAXW 700

typedef struct { const char *name, *rom, *keys; uint32_t start, window; } vs_scene_t;

/* ---- key scripts: the headless runner's keys= syntax (src/fe/headless_main.c parse_keys) ---- */
typedef struct { uint32_t from, to, key; int touch; uint32_t x, y; } vs_range_t;
static vs_range_t vs_ranges[512];
static int vs_nranges;

static const struct { const char *n; uint32_t bit; } vs_keys[] = {
    { "a", NDS_KEY_A }, { "b", NDS_KEY_B }, { "select", NDS_KEY_SELECT }, { "start", NDS_KEY_START },
    { "right", NDS_KEY_RIGHT }, { "left", NDS_KEY_LEFT }, { "up", NDS_KEY_UP }, { "down", NDS_KEY_DOWN },
    { "r", NDS_KEY_R }, { "l", NDS_KEY_L }, { "x", NDS_KEY_X }, { "y", NDS_KEY_Y }
};

static int vs_add(vs_range_t r)
{
    if (vs_nranges == (int) (sizeof vs_ranges / sizeof *vs_ranges)) return 0;
    vs_ranges[vs_nranges++] = r;
    return 1;
}

static int vs_parse_spec(char *spec)
{
    char *save = NULL;
    for (char *item = strtok_r(spec, ",", &save); item; item = strtok_r(NULL, ",", &save)) {
        unsigned from, to, period = 0, length = 0;
        char rest[128];
        if (sscanf(item, "%u-%u:%127s", &from, &to, rest) != 3) {
            if (sscanf(item, "%u:%127s", &from, rest) != 2) return 0;
            to = from;
        }
        char *at = strchr(rest, '@');
        if (at) {
            if (sscanf(at + 1, "%u/%u", &period, &length) != 2 || !period || !length) return 0;
            *at = 0;
        }
        char *ks = NULL;
        for (char *k = strtok_r(rest, "+", &ks); k; k = strtok_r(NULL, "+", &ks)) {
            vs_range_t r = { from, to, 0, 0, 0, 0 };
            if (!strncmp(k, "touch/", 6)) {
                r.touch = 1;
                if (sscanf(k + 6, "%u/%u", &r.x, &r.y) != 2) return 0;
            } else {
                size_t i;
                for (i = 0; i < sizeof vs_keys / sizeof *vs_keys; i++)
                    if (!strcmp(k, vs_keys[i].n)) { r.key = vs_keys[i].bit; break; }
                if (i == sizeof vs_keys / sizeof *vs_keys) return 0;
            }
            if (!period) { if (!vs_add(r)) return 0; continue; }
            for (unsigned f = from; f <= to; f += period) {
                r.from = f;
                r.to = f + length - 1 < to ? f + length - 1 : to;
                if (!vs_add(r)) return 0;
            }
        }
    }
    return 1;
}

/* keys: a "keys=..." string, or "@FILE" holding keys= words */
static int vs_load_keys(const char *keys)
{
    vs_nranges = 0;
    if (!keys) return 1;
    char buf[8192];
    if (keys[0] == '@') {
        FILE *f = fopen(keys + 1, "rb");
        if (!f) return 0;
        size_t n = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        buf[n] = 0;
    } else {
        snprintf(buf, sizeof buf, "%s", keys);
    }
    char *save = NULL;
    for (char *w = strtok_r(buf, " \t\r\n", &save); w; w = strtok_r(NULL, " \t\r\n", &save))
        if (!strncmp(w, "keys=", 5) && !vs_parse_spec(w + 5)) return 0;
    return 1;
}

static void vs_latch(uint32_t n)
{
    uint32_t keys = 0, tx = 0, ty = 0;
    int touch = 0;
    for (int i = 0; i < vs_nranges; i++) {
        const vs_range_t *r = &vs_ranges[i];
        if (n < r->from || n > r->to) continue;
        if (r->touch) { touch = 1; tx = r->x; ty = r->y; }
        else keys |= r->key;
    }
    nds_core_set_keys(keys);
    nds_core_touch(tx, ty, touch);
}

/* ---- video schedules ---- */
enum { VS_REF, VS_TOP, VS_BOTTOM, VS_R2, VS_R3, VS_R5, VS_RANDOM, VS_NVARIANTS };
static const char *const vs_variant_names[VS_NVARIANTS] = { "ref", "top", "bottom", "render2", "render3", "render5", "random" };

/* bit 0/1: screens shown; bit 2: render. Frames after the window draw everything. */
static uint32_t vs_schedule(int variant, uint32_t f, uint32_t start, uint32_t end)
{
    if (f >= end) return 7;
    uint32_t i = f - start;
    switch (variant) {
    case VS_TOP: return 4 | NDS_SHOW_TOP;
    case VS_BOTTOM: return 4 | NDS_SHOW_BOTTOM;
    case VS_R2: return 3 | (i % 2 == 0 ? 4 : 0);
    case VS_R3: return 3 | (i % 3 == 0 ? 4 : 0);
    case VS_R5: return 3 | (i % 5 == 0 ? 4 : 0);
    case VS_RANDOM: {
        uint32_t h = (f * 2654435761u) >> 24;
        static const uint8_t pick[8] = { 7, 5, 6, 3, 7, 4 | 1, 4 | 2, 0 }; /* both, top, bottom, off, ... */
        return pick[h & 7];
    }
    }
    return 7;
}

static void vs_apply(uint32_t s)
{
    nds_core_set_shown(s & 3);
    nds_core_set_render((s & 4) != 0);
}

static int vs_geom, vs_geom_too; /* geom2: this run with the geometry skip; vs_scene runs the variants with it too */

/* ---- the run ---- */
static struct {
    int variant;
    uint32_t start, end, save_at;
    const char *save_path;
    int save_rc;
    uint32_t hash[VS_MAXW + VS_EXTRA][2];
    uint8_t present[VS_MAXW + VS_EXTRA][2];
} vs;

static uint32_t vs_fnv(const uint32_t *p)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < NDS_SCREEN_W * NDS_SCREEN_H; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

int fe_vblank(const nds_frame_t *f)
{
    uint32_t n = f->frame_no;
    if (n >= vs.start && n < vs.end + VS_EXTRA) {
        uint32_t i = n - vs.start;
        for (int s = 0; s < 2; s++) {
            vs.present[i][s] = f->fb[s] != NULL;
            vs.hash[i][s] = f->fb[s] ? vs_fnv(f->fb[s]) : 0;
        }
    }
    if (vs.save_path && n == vs.save_at) vs.save_rc = nds_core_state_save(vs.save_path);
    vs_latch(n + 1);
    vs_apply(vs_schedule(vs.variant, n + 1, vs.start, vs.end));
    if (vs_geom) {
        uint32_t m = 0;
        for (uint32_t k = 0; k < 8; k++) m |= (uint32_t) ((vs_schedule(vs.variant, n + 2 + k, vs.start, vs.end) & 4) != 0) << k;
        nds_core_set_render_ahead(m);
    }
    return 0;
}

static long vs_read_file(const char *path, unsigned char **out)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    *out = malloc((size_t) n + 1);
    if (!*out || fread(*out, 1, (size_t) n, f) != (size_t) n) n = -1;
    fclose(f);
    return n;
}

static uint32_t vs_geom_skipped, vs_geom_replays;
/* Run one variant from the scene start; returns 0 when the core opened and ran. */
static int vs_run(const vs_scene_t *sc, const char *boot_state, int variant, const char *end_state)
{
    nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
    memset(vs.present, 0, sizeof vs.present);
    vs.variant = variant;
    vs.start = sc->start;
    vs.end = sc->start + sc->window;
    vs.save_at = vs.end - 1;
    vs.save_path = end_state;
    vs.save_rc = 1;
    if (nds_core_open(&opt)) return -1;
    if (boot_state && nds_core_state_load(boot_state)) { nds_core_close(); return -1; }
    if (nds_core_frame_count() != sc->start) { nds_core_close(); return -1; }
    vs_latch(sc->start);
    vs_apply(vs_schedule(variant, sc->start, vs.start, vs.end));
    if (vs_geom) {
        uint32_t m = 0;
        for (uint32_t k = 0; k < 8; k++) m |= (uint32_t) ((vs_schedule(variant, sc->start + 1 + k, vs.start, vs.end) & 4) != 0) << k;
        nds_core_set_render_ahead(m);
    }
    uint32_t done = nds_core_run(vs.end + VS_EXTRA);
    if (vs_geom) {
        noods_geom_stats_t g;
        noods_geom_stats(&g);
        vs_geom_skipped += g.skipped_swaps;
        vs_geom_replays += g.replays_in + g.replays_out;
    }
    nds_core_close();
    nds_core_set_shown(NDS_SHOW_BOTH);
    nds_core_set_render(1);
    nds_core_set_render_ahead(NDS_RENDER_AHEAD_OFF);
    return done == vs.end + VS_EXTRA && vs.save_rc == 0 ? 0 : -1;
}

/* One scene, every variant. Returns the number of NULL-but-requested (partial) screens seen. */
static uint32_t vs_scene(const vs_scene_t *sc)
{
    static uint32_t ref[VS_MAXW + VS_EXTRA][2];
    char boot[256], refst[256], st[256];
    const char *boot_state = NULL;
    uint32_t partial_total = 0;

    CHECK(sc->window + VS_EXTRA <= VS_MAXW + VS_EXTRA);
    CHECK(vs_load_keys(sc->keys));
    if (rom_flat_open(sc->rom)) { CHECK(!"rom_flat_open"); return 0; }

    if (sc->start > 0) {
        /* boot once to the window with the key script, everything drawn */
        nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
        snprintf(boot, sizeof boot, "build/tests/vs_%s_boot.bin", sc->name);
        vs.variant = VS_REF;
        vs.start = vs.end = 0xFFFFFFF0u;
        vs.save_at = sc->start - 1;
        vs.save_path = boot;
        vs.save_rc = 1;
        CHECK(nds_core_open(&opt) == 0);
        vs_latch(0);
        CHECK_EQ_U32(nds_core_run(sc->start), sc->start);
        nds_core_close();
        CHECK_EQ_U32(vs.save_rc, 0);
        boot_state = boot;
    }

    snprintf(refst, sizeof refst, "build/tests/vs_%s_ref.bin", sc->name);
    CHECK(vs_run(sc, boot_state, VS_REF, refst) == 0);
    int moving = 0;
    for (uint32_t i = 0; i < sc->window + VS_EXTRA; i++) {
        CHECK(vs.present[i][0] && vs.present[i][1]);
        ref[i][0] = vs.hash[i][0];
        ref[i][1] = vs.hash[i][1];
        if (i && (ref[i][0] != ref[i - 1][0] || ref[i][1] != ref[i - 1][1])) moving++;
    }
    if (moving < 3) fprintf(stderr, "%s: only %d picture changes\n", sc->name, moving);
    CHECK(moving >= 3); /* the pictures change, so the comparison means something */
    unsigned char *refbytes = NULL;
    long refn = vs_read_file(refst, &refbytes);
    CHECK(refn > 0);

    for (int vv = VS_TOP; vv < 2 * VS_NVARIANTS - 1; vv++) {
        int v = vv < VS_NVARIANTS ? vv : vv - VS_NVARIANTS + 1;
        vs_geom = vv >= VS_NVARIANTS;
        if (vs_geom && !vs_geom_too) break;
        noods_video_stats_t before, after;
        snprintf(st, sizeof st, "build/tests/vs_%s_%s%s.bin", sc->name, vs_variant_names[v], vs_geom ? "_geom" : "");
        CHECK(vs_run(sc, boot_state, v, st) == 0);
        uint32_t wrong = 0, missing = 0, extra = 0, drawn = 0, skipped = 0;
        for (uint32_t i = 0; i < sc->window + VS_EXTRA; i++) {
            uint32_t want = vs_schedule(v, sc->start + i, vs.start, vs.end);
            for (int s = 0; s < 2; s++) {
                int asked = (want & 4) && (want & (1u << s));
                if (vs.present[i][s]) {
                    drawn++;
                    if (vs.hash[i][s] != ref[i][s]) {
                        if (wrong < 4)
                            fprintf(stderr, "%s %s%s: frame %u screen %d differs\n", sc->name, vs_variant_names[v],
                                    vs_geom ? " (geometry skip)" : "", (unsigned) (sc->start + i), s);
                        wrong++;
                    }
                    if (!asked) extra++;
                } else {
                    if (asked) missing++;
                    else skipped++;
                }
            }
        }
        (void) before; (void) after;
        CHECK_EQ_U32(wrong, 0);
        CHECK_EQ_U32(extra, 0);   /* a screen not asked for is never handed out */
        CHECK(skipped > 0);       /* something was skipped */
        CHECK(drawn > 0);
        CHECK(missing <= 3);      /* partial frames only (POWCNT1 bit 15 changed mid-frame) */
        partial_total += missing;
        if (missing)
            fprintf(stderr, "%s %s: %u requested screens NULL (partial frames)\n", sc->name, vs_variant_names[v],
                    (unsigned) missing);
        unsigned char *b = NULL;
        long n = vs_read_file(st, &b);
        CHECK(n == refn);
        if (n == refn && n > 0 && !vs_geom) CHECK(!memcmp(b, refbytes, (size_t) n));
        free(b);
    }
    vs_geom = 0;
    free(refbytes);
    rom_flat_close();
    return partial_total;
}
