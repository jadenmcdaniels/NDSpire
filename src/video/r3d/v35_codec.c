#ifdef V35_LIVE
/* Packed view cursor. Palette indices are stable across all
 * nodes. Each edge holds a reversible XOR in physical cursor coordinates. */
#include "v35_view.h"
#include "r3df_lcd.h"
#include <stddef.h>
#include <string.h>
typedef unsigned U;
typedef uint16_t H;
typedef uint8_t B;
enum { N = 49152, BL = 1024, LIM = 256, MAX_EDGES = 32, MAX_STAGE = 2 * N + N / BL };
typedef struct {
    B *edge;
    H parent, depth, origin;
} Node;
static Node nodes[LIM + 1];
typedef struct {
    U pal[1024];
    H tab[2048];
} Palette;
typedef struct {
    Palette lut;
    U stored;
    H image[N];
} Cursor;
static H *pixels;
static U *pal, np;
static H *tab;
static H *map;
static U epoch, exhausted;
static int last, lastmove;

/* Leases are stable during a draw. Never follow a pointer from another
 * draw before checking its generation. A zero generation denies access. */
static int current(void) {
    U e = v35_epoch();
    if (e != epoch) {
        memset(nodes, 0, sizeof nodes);
        epoch = e;
        np = exhausted = last = lastmove = 0;
        pixels = NULL;
        pal = NULL;
        tab = NULL;
    }
    return e != 0;
}
int v35_room(void) { return current() && !exhausted; }

static void rollback(U saved) {
    if (np != saved) {
        for (U i = 0; i < 2048; i++)
            if (tab[i] > saved) tab[i] = 0;
        np = saved;
    }
}

static int prepare(const uint32_t *colors, U used0, U used1) {
    U saved = np;
    for (U b = 0; b < 2; b++)
        for (U j = 512 * b; j < (b ? used1 : used0); j++) {
            U c = colors[j], h = c * 2654435769u >> 21;
            while (tab[h] && pal[tab[h] - 1] != c) h = (h + 1) & 2047;
            if (!tab[h]) {
                if (np == 1024) {
                    /* Pending entries occupy only slots empty before this admission. */
                    rollback(saved);
                    return 0;
                }
                pal[np] = c;
                tab[h] = ++np;
            }
            map[j] = (H)(tab[h] - 1);
        }
    return 1;
}

/* Two unsigned 10-bit comparisons at once per threshold. For a valid
 * token the number of thresholds passed (end0, 512, end1) is even.
 * Bits above bit 9 reject outright, so invalid input cannot hide behind
 * a cross-lane carry. Handle halfword-only alignment separately. */
static int valid(const H *p, U end0, U end1) {
    U a = (32768 - end0) * 65537u, b = (32768 - 512) * 65537u, c = (32768 - end1) * 65537u;
    U bad = 0, parity = 0;
    if ((uintptr_t)p & 3) {
        for (int j = 0; j < N; j++)
            if (p[j] >= end0 && (p[j] < 512 || p[j] >= end1)) return 0;
        return 1;
    }
    for (int j = 0; j < N; j += 2) {
        U x;
        memcpy(&x, __builtin_assume_aligned(p + j, 4), 4);
        bad |= x;
        parity |= (x + a) ^ (x + b) ^ (x + c);
    }
    return !(bad & 0xfc00fc00u) && !(parity & 0x80008000u);
}
static inline int adj(int i) { return i < 0 ? i + N : i >= N ? i - N : i; }
static int motion(const H *p, int o) {
    U fast = 0;
    /* Probe lastmove first on 64 samples (32 even pairs); short-circuit if >70% match. */
    for (int i = 1144; i < N - 1200; i += 1500) {
        int k = adj(i + o + lastmove);
        fast += pixels[k] == map[p[i]];
        fast += pixels[k + 1] == map[p[i + 1]];
    }
    if (fast >= 45) return lastmove;

    static const int shifts[9] = {0, 2, -2, 512, -512, 4, -4, 1024, -1024};
    int scores[9] = {0};
    for (int i = 1123; i < N - 1200; i += 863) {
        H m0 = map[p[i]], m1 = map[p[i + 1]];
        int base = i + o;
        for (int j = 0; j < 9; j++) {
            int k = adj(base + shifts[j]);
            scores[j] += (pixels[k] == m0) + (pixels[adj(k + 1)] == m1);
        }
    }
    int d = 0, score = -1;
    for (int j = 0; j < 9; j++)
        if (scores[j] > score) d = shifts[j], score = scores[j];
    return lastmove = d;
}
typedef struct {
    H hot[160];
} Dict;
typedef struct {
    U prior;
    B *run;
} Run;
static inline B *send(Dict *d, B *q, U gap, U x, Run *r) {
    if (!gap && x == r->prior) {
        if (r->run && *r->run < 175) {
            (*r->run)++;
            return q;
        }
        r->run = q;
        *q++ = 160;
        return q;
    }
    r->prior = x;
    r->run = 0;
    if (gap >= 16) {
        if (gap < 240) {
            *q++ = 175 + (gap >> 4);
            gap &= 15;
        } else {
            *q++ = 190;
            *q++ = gap >> 4;
            gap &= 15;
        }
    }
    if (gap < 3) {
        U k = gap ? 112 + 16 * gap + (x & 15) : x & 127;
        if (d->hot[k] == x) {
            *q++ = k;
            return q;
        }
        d->hot[k] = x;
    }
    *q++ = 192 + gap * 4 + (x >> 8);
    *q++ = x;
    return q;
}

static __attribute__((noinline)) B *encode_span_scalar(Dict *d, const H *src, H *dst, B *q, int start, int n, Run *r,
                                                       U *prevp, int *invalid) {
    U prev = *prevp;
    for (int j = 0; j < n; j++) {
        U v = map[src[j]], x = v ^ dst[j];
        if (x) {
            if (v >= 1024) {
                *invalid = 1;
                continue;
            }
            dst[j] = (H)v;
            U pos = (U)(start + j);
            q = send(d, q, pos - prev, x, r);
            prev = pos + 1;
        }
    }
    *prevp = prev;
    return q;
}

/* Fused diff + send: scan two pixels at a time, skip unchanged runs without
 * touching map[] or tmp[], and emit changed XOR tokens directly to q. */
static __attribute__((noinline)) B *encode_span(Dict *d, const H *src, H *dst, B *q, int start, int n, Run *r, U *prevp,
                                                int *invalid) {
#ifdef __arm__
    if (!(((uintptr_t)src | (uintptr_t)dst) & 3) && !(n & 1)) {
        U end_pos = (U)(start + n);
        U prev = *prevp, prior = r->prior;
        B *run = r->run;
        U mask = 0x7feu;
        U last_t0 = ~0u, last_a = 0;
        const H *m = map;
        while (n > 0) {
            U t0, t1, x;
            asm volatile("1:\n\t"
                         "ldr %[t0],[%[src]],#4\n\t"
                         "ldr %[x],[%[dst]],#4\n\t"
                         "cmp %[t0],%[lt]\n\t"
                         "beq 2f\n\t"
                         "5:\n\t"
                         "and %[la],%[mask],%[t0],lsr #15\n\t"
                         "and %[t1],%[mask],%[t0],lsl #1\n\t"
                         "ldrh %[la],[%[m],%[la]]\n\t"
                         "ldrh %[t1],[%[m],%[t1]]\n\t"
                         "mov %[lt],%[t0]\n\t"
                         "orr %[la],%[t1],%[la],lsl #16\n\t"
                         "eors %[x],%[la],%[x]\n\t"
                         "bne 3f\n\t"
                         "subs %[n],%[n],#2\n\t"
                         "bne 1b\n\t"
                         "b 4f\n\t"
                         "2:\n\t"
                         "eors %[x],%[la],%[x]\n\t"
                         "bne 3f\n\t"
                         "subs %[n],%[n],#2\n\t"
                         "beq 4f\n\t"
                         "ldr %[t0],[%[src]],#4\n\t"
                         "ldr %[x],[%[dst]],#4\n\t"
                         "cmp %[t0],%[lt]\n\t"
                         "beq 2b\n\t"
                         "b 5b\n\t"
                         "3:\n\t"
                         "4:\n\t"
                         : [src] "+&r"(src), [dst] "+&r"(dst), [n] "+&r"(n), [lt] "+&r"(last_t0), [la] "+&r"(last_a),
                           [x] "=&r"(x), [t0] "=&r"(t0), [t1] "=&r"(t1)
                         : [m] "r"(m), [mask] "r"(mask)
                         : "cc", "memory");
            if (!x) break;
            if (x & 0x04000400u) {
                *invalid = 1;
                last_t0 = ~0u;
            } else {
                memcpy(__builtin_assume_aligned(dst - 2, 4), &last_a, 4);
                U pos = end_pos - (U)n;
                U lo = x & 1023u, hi = x >> 16;
                U val = lo ? lo : hi;
                if (!lo) {
                    pos++;
                    hi = 0;
                }
                for (;;) {
                    U gap = pos - prev;
                    prev = pos + 1;
                    if (!gap && val == prior) {
                        if (run && *run < 175) {
                            (*run)++;
                        } else {
                            run = q;
                            *q++ = 160;
                        }
                    } else {
                        prior = val;
                        run = NULL;
                        if (gap >= 16) {
                            if (gap < 240) {
                                *q++ = (B)(175 + (gap >> 4));
                            } else {
                                *q++ = 190;
                                *q++ = (B)(gap >> 4);
                            }
                            gap &= 15;
                        }
                        if (gap < 3) {
                            U k = gap ? 112 + 16 * gap + (val & 15) : val & 127;
                            if (d->hot[k] == val) {
                                *q++ = (B)k;
                                goto next_pix;
                            }
                            d->hot[k] = (H)val;
                        }
                        *q++ = (B)(192 + gap * 4 + (val >> 8));
                        *q++ = (B)val;
                    }
                next_pix:
                    if (!hi) break;
                    val = hi;
                    hi = 0;
                    pos++;
                }
            }
            n -= 2;
        }
        *prevp = prev;
        r->prior = prior;
        r->run = run;
        return q;
    }
#endif
    return encode_span_scalar(d, src, dst, q, start, n, r, prevp, invalid);
}
static __attribute__((noinline)) B *encode(const H *src, int o, B *q, int *invalid) {
    Dict d = {0};
    int j = adj(-o);
    for (int z = 0; z < N; z += BL) {
        Run r = {0};
        U prev = 0;
        int cut = N - j < BL ? N - j : BL;
        q = encode_span(&d, src + j, pixels + z, q, 0, cut, &r, &prev, invalid);
        if (cut < BL) q = encode_span(&d, src, pixels + z + cut, q, cut, BL - cut, &r, &prev, invalid);
        j = adj(j + BL);
        *q++ = 191;
    }
    return q;
}
static inline B *patch(Dict *d, B *q, H *dst) {
    U x = 0;
    for (;;) {
        U k = *q++, gap;
        if (k < 128) {
            *dst++ ^= x = d->hot[k];
            continue;
        }
        if (k < 160) {
            dst += (k >> 4) - 7;
            *dst++ ^= x = d->hot[k];
            continue;
        }
        if (k < 176) {
            U n = k - 159;
            do {
                *dst++ ^= x;
            } while (--n);
            continue;
        }
        if (k < 192) {
            if (k == 191) return q;
            dst += (k == 190 ? *q++ : k - 175) << 4;
            continue;
        }
        gap = (k - 192) >> 2;
        x = ((k & 3) << 8) | *q++;
        if (gap < 3) d->hot[gap ? 112 + 16 * gap + (x & 15) : x & 127] = x;
        dst += gap;
        *dst++ ^= x;
    }
}
static __attribute__((noinline)) void copy16(H *outp, H *inp, int n) {
#ifdef __arm__
    if (!((uintptr_t)outp & 3))
        asm volatile("cmp %0,#16\n"
                     "blo 2f\n"
                     "1: ldmia %1!,{r3-r10}\n"
                     "sub %0,%0,#16\n"
                     "stmia %2!,{r3-r10}\n"
                     "cmp %0,#16\n"
                     "bhs 1b\n"
                     "2:"
                     : "+r"(n), "+r"(inp), "+r"(outp)::"r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "cc",
                       "memory");
#endif
    if (n) memcpy(outp, inp, 2 * n);
}
typedef struct {
    Dict d;
    B *q;
} Edge;
/* One token costs at most two bytes, a two-byte prefix advances
 * at least 16 skipped pixels, and every block ends in one marker.
 * The renderer has finished scanning before we borrow its ring. */
typedef union {
    struct {
        H map[1024];
        union {
            Palette init;
            B delta[MAX_STAGE];
        };
    };
    Edge work[MAX_EDGES];
} Stage;

__attribute__((weak)) void v35_ensure_decoded(const void *polys) { (void)polys; }
__attribute__((weak)) unsigned v35_deferred_pre(const void *polys) {
    (void)polys;
    return 0;
}

#ifdef __arm__
#define V35_EXT __attribute__((noinline, section(".palext")))
#else
#define V35_EXT __attribute__((noinline))
#endif
V35_EXT unsigned v35_owner_of(unsigned id) {
    return current() && id <= LIM && !nodes[id].depth && nodes[id].parent ? nodes[id].parent : id;
}
V35_EXT void v35_alias(unsigned id, unsigned of) {
    if (current() && id && id <= LIM && of <= LIM && (!of || nodes[of].depth) && !nodes[id].depth)
        nodes[id].parent = (H)of;
}
V35_EXT unsigned v35_stored_count(void) {
    if (!current() || !pixels) return 0;
    return ((const Cursor *)(const void *)((const B *)pixels - offsetof(Cursor, image)))->stored;
}
/* Unused nodes[0] holds cold picture-store throttling state (zero extra .bss):
 * parent = lastViewId, depth = coldStores | (viewWarm << 8),
 * origin = coldPause | (coldBudget << 8); budget 0 means initial 52. */
V35_EXT void v35_cold_reset(void) {
    if (current()) nodes[0] = (Node){0};
}
V35_EXT void v35_cold_warm(void) {
    if (current()) nodes[0].depth |= 256u;
}
V35_EXT void v35_cold_note(unsigned rawId, int seen) {
    if (!current() || (nodes[0].depth & 256u)) return;
    if (seen && nodes[0].parent && nodes[0].parent != rawId) nodes[0].depth |= 256u;
    nodes[0].parent = (H)rawId;
}
V35_EXT int v35_cold_allow(void) {
    if (!current() || (nodes[0].depth & 256u)) return 1;
    unsigned stores = nodes[0].depth & 255u;
    unsigned pause = nodes[0].origin & 255u;
    unsigned budget = nodes[0].origin >> 8;
    if (!budget) budget = 52u;
    if (stores >= budget) {
        pause = 40u;
        budget = budget + 128u > 255u ? 255u : budget + 128u;
    }
    if (pause) {
        --pause;
        nodes[0].origin = (H)(pause | (budget << 8));
        return 0;
    }
    nodes[0].origin = (H)(budget << 8);
    return 1;
}
V35_EXT void v35_cold_stored(void) {
    if (!current() || (nodes[0].depth & 256u)) return;
    unsigned stores = nodes[0].depth & 255u;
    if (stores < 255u) nodes[0].depth = (H)((nodes[0].depth & ~255u) | (stores + 1u));
}
__attribute__((weak)) unsigned v35_same(unsigned id, const void *polys, unsigned bg) {
    (void)id, (void)polys, (void)bg;
    return 0;
}
int v35_cached(unsigned id) {
    id = v35_owner_of(id);
    return current() && id && id <= LIM && nodes[id].depth;
}

/* Reserve the edge and raster record together so an out-of-space miss
 * consumes nothing. Publish only after the entire edge has been stored.
 * The caller fills the reserved record before returning to the renderer. */
void *v35_store_packed(unsigned id, const uint16_t *p, const uint32_t *saved, unsigned used0, unsigned used1,
                       unsigned bytes) {
    if (!v35_room() || !id || id > LIM || nodes[id].depth || !p || !saved || used0 > 512 || used1 < 512 ||
        used1 > 1024 || bytes > 8192)
        return NULL;
    Stage *s = v35_stage(sizeof *s);
    if (!s || (!last && !valid(p, used0, used1))) return NULL;
    /* The packed raster guarantees ten-bit indices for motion and diff.
     * Mark both unused ranges with bit 10. Since the cursor only contains
     * ten-bit values, a marker always enters diff's changed-pair path. */
    for (U j = used0; j < 512; j++) s->map[j] = 1024;
    for (U j = used1; j < 1024; j++) s->map[j] = 1024;
    map = s->map;
    if (!last) {
        memset(&s->init, 0, sizeof s->init);
        pal = s->init.pal;
        tab = s->init.tab;
    }
    U before = np;
    if (!prepare(saved, used0, used1)) return NULL;
    Node *v = nodes + id;
    B *record;
    if (!last) {
        Cursor *c = v35_take(sizeof *c + bytes);
        if (!c) {
            exhausted = 1;
            np = 0;
            pal = NULL;
            tab = NULL;
            return NULL;
        }
        c->lut = s->init;
        c->stored = 0;
        pal = c->lut.pal;
        tab = c->lut.tab;
        pixels = c->image;
        for (int j = 0; j < N; j++) pixels[j] = map[p[j]];
        record = (B *)(c + 1);
    } else {
        int o = nodes[last].origin;
        int prior = lastmove;
        int origin = adj(o + motion(p, o));
        int invalid = 0;
        U size = (U)(encode(p, origin, s->delta, &invalid) - s->delta);
        record = invalid ? NULL : v35_take(bytes + size);
        if (!record) {
            /* The tentative encoding moved the only cursor. Reapply the
             * reversible edge and discard tentative palette additions. */
            Dict d = {0};
            B *q = s->delta;
            for (int i = 0; i < N; i += BL) q = patch(&d, q, pixels + i);
            rollback(before);
            lastmove = prior;
            if (!invalid) exhausted = 1;
            return NULL;
        }
        v->edge = record + bytes;
        memcpy(v->edge, s->delta, size);
        v->origin = origin;
    }
    v->parent = last;
    v->depth = nodes[last].depth + 1;
    last = id;
    ((Cursor *)(void *)((B *)pixels - offsetof(Cursor, image)))->stored++;
    return record;
}

void *v35_store_record(unsigned id, const uint16_t *p, const uint32_t *saved, unsigned used0, unsigned used1,
                       unsigned bytes) {
    if (!p || used0 > 512 || used1 < 512 || used1 > 1024 || !valid(p, used0, used1)) return NULL;
    return v35_store_packed(id, p, saved, used0, used1, bytes);
}

int v35_fetch(unsigned id, uint16_t *dst, uint32_t *colors, unsigned *ncolors) {
    id = v35_owner_of(id);
    if (!v35_cached(id) || !dst || !colors || !ncolors) return 0;
    Stage *s = v35_stage(sizeof *s);
    if (!s) return 0;
    Edge *work = s->work;
    int a = last, b = id;
    /* W1.3 (r3df_lcd.h): four rows (BL = 1024 halfwords = 2 KB = 1 D-cache way) go out as soon as the block is
     * whole, using the 2 KB halfword LUT in scanRows SRAM while the block is hot in the data cache. Only the last
     * one may wrap in the cursor (then emitted from dst after the loop). */
    const int lcd = r3df_lcd_begin();
    if (lcd) r3df_lcd_palette(pal, np);
#ifdef __arm__
    extern int r3df_use_asm;
    uint16_t *const lat = r3df_lcd.at;
    const int ldx = r3df_lcd.dx, ldy = r3df_lcd.dy;
    const uint16_t *const llut = r3df_lcd.lut;
#endif
    /* Every parent predates the child, and all nodes share the root.
  * At most LIM-1 edges. Apply longer paths in bounded batches, with
  * just the final batch copying the cursor into the visible output. */
    do {
        int n = 0;
        while (a != b && n < MAX_EDGES) {
            int r;
            if (nodes[a].depth >= nodes[b].depth)
                r = a, a = nodes[a].parent;
            else
                r = b, b = nodes[b].parent;
            work[n].q = nodes[r].edge;
            memset(&work[n++].d, 0, sizeof(Dict));
        }
        int j = adj(-nodes[id].origin);
        for (int i = 0; i < N; i += BL) {
            for (int t = 0; t < n; t++) work[t].q = patch(&work[t].d, work[t].q, pixels + i);
            if (a == b) {
                if (j + BL <= N)
                    copy16(dst + j, pixels + i, BL);
                else {
                    copy16(dst + j, pixels + i, N - j);
                    copy16(dst, pixels + i + N - j, BL + j - N);
                }
                if (lcd) {
                    int back = j & (BL - 1), g = j - back;   /* the block that ends in this one */
                    if (!back || i >= BL) {
                        const uint16_t *src = pixels + i - back;
                        int y = g >> 8;
#ifdef __arm__
                        if (r3df_use_asm) {
                            if (ldy > 0 && !((uintptr_t)src & 3)) r3df_lcd_tokens_flat_arm(src, (uint32_t *)(void *)(lat + y * ldy), llut);
                            else if (ldy <= 0) r3df_lcd_tokens_arm(src, (uint32_t *)(void *)(lat - (y + 3)), ldx * 2, llut);
                            else r3df_lcd_tokens(src, y);
                        } else
#endif
                        r3df_lcd_tokens(src, y);
                    }
                }
                j = adj(j + BL);
            }
        }
        if (a == b && lcd && (j & (BL - 1))) {
            int g = j & ~(BL - 1);
            r3df_lcd_tokens(dst + g, g >> 8);
        }
    } while (a != b);
    last = id;
    memcpy(colors, pal, 4 * np);
    *ncolors = np;
    return 1;
}
#endif
