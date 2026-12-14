#include "probe_core.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint32_t probe_elapsed(uint32_t start, uint32_t end) { return end - start; }
uint32_t probe_ticks_to_us(uint32_t t) { return (uint32_t) (((uint64_t) t * 1000000u + PROBE_TICK_HZ / 2) / PROBE_TICK_HZ); }
uint32_t probe_ticks_to_ms_x100(uint32_t t) { return (uint32_t) (((uint64_t) t * 100000u + PROBE_TICK_HZ / 2) / PROBE_TICK_HZ); }
uint32_t probe_mbps_x100(uint64_t bytes, uint32_t ticks)
{
    if (!ticks) return 0;
    uint64_t num = bytes * PROBE_TICK_HZ * 100u, den = (uint64_t) ticks * 1048576u;
    return (uint32_t) ((num + den / 2) / den);
}
const char *probe_profile(uint32_t mb) { return mb >= 12 ? "A" : mb >= 8 ? "B" : "C"; }

void probe_turn(uint16_t *dst, const uint16_t *src, uint32_t w, uint32_t h)
{
    for (uint32_t y0 = 0; y0 < h; y0 += 8) {
        uint32_t n = h - y0 < 8 ? h - y0 : 8;
        for (uint32_t x = 0; x < w; x++)
            for (uint32_t k = 0; k < n; k++) {
                uint32_t y = y0 + k;
                dst[x * h + (h - 1 - y)] = src[y * w + x];
            }
    }
}

#define MAXBLK 128
static void heap_step(const probe_platform_t *p, probe_results_t *r)
{
    uint32_t mb;
    for (mb = 64; mb >= 1; mb--) {
        void *q = p->alloc(p->user, mb << 20);
        if (q) { p->release(p->user, q); break; }
    }
    r->heap_largest_mb = mb >= 1 && mb <= 64 ? mb : 0;
    void *blk[MAXBLK];
    uint32_t n = 0;
    while (n < MAXBLK && (blk[n] = p->alloc(p->user, 1u << 20))) n++;
    r->heap_total_mb = n;
    while (n) p->release(p->user, blk[--n]);
    strcpy(r->profile, probe_profile(r->heap_largest_mb));
}

static void touch_step(const probe_platform_t *p, probe_results_t *r)
{
    uint32_t t0 = p->ticks(p->user);
    for (int i = 0; i < 1000; i++) p->touch_scan(p->user);
    uint32_t el = probe_elapsed(t0, p->ticks(p->user));
    r->touch_scan_total_us = probe_ticks_to_us(el);
    r->touch_scan_us_x10 = (uint32_t) (((uint64_t) el * 10000000u / PROBE_TICK_HZ + 500) / 1000);
    if (!p->touch_size(p->user, &r->touch_w, &r->touch_h)) r->touch_w = r->touch_h = 0;
}

static uint32_t rng_state = 0x2545F491u;
static uint32_t rng(void) { rng_state ^= rng_state << 13; rng_state ^= rng_state >> 17; rng_state ^= rng_state << 5; return rng_state; }

#define CHUNK 65536u
static void read_step(const probe_platform_t *p, probe_results_t *r)
{
    FILE *f = p->read_path ? fopen(p->read_path, "rb") : NULL;
    if (!f) return;
    uint8_t *buf = p->alloc(p->user, CHUNK);
    if (!buf) { fclose(f); return; }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint32_t limit = size > (32l << 20) ? 32u << 20 : (uint32_t) (size > 0 ? size : 0);
    uint32_t got = 0, t0 = p->ticks(p->user);
    while (got < limit) {
        size_t want = limit - got < CHUNK ? limit - got : CHUNK, n = fread(buf, 1, want, f);
        if (!n) break;
        got += (uint32_t) n;
    }
    uint32_t el = probe_elapsed(t0, p->ticks(p->user));
    r->read_bytes = got;
    r->read_mbps_x100 = probe_mbps_x100(got, el);
    r->read_done = got > 0;
    /* 100 random 32 KB reads */
    if (limit >= 32768) {
        uint32_t sum = 0, mx = 0, cnt = 0;
        for (int i = 0; i < 100; i++) {
            long off = (long) ((rng() % ((limit - 32768) / 512 + 1)) * 512u);
            fseek(f, off, SEEK_SET);
            uint32_t a = p->ticks(p->user);
            size_t n = fread(buf, 1, 32768, f);
            uint32_t e = probe_elapsed(a, p->ticks(p->user));
            if (n != 32768) break;
            sum += e; if (e > mx) mx = e; cnt++;
        }
        r->rand_reads = cnt;
        if (cnt) { r->rand_avg_ms_x100 = probe_ticks_to_ms_x100(sum / cnt); r->rand_max_ms_x100 = probe_ticks_to_ms_x100(mx); }
    }
    p->release(p->user, buf);
    fclose(f);
}

static void write_step(const probe_platform_t *p, probe_results_t *r)
{
    uint8_t *buf = p->alloc(p->user, 1u << 20);
    if (!buf || !p->scratch_path) return;
    for (uint32_t i = 0; i < (1u << 20); i++) buf[i] = (uint8_t) (i * 31 + (i >> 8));
    FILE *f = fopen(p->scratch_path, "wb");
    if (!f) { p->release(p->user, buf); return; }
    uint32_t cap = p->write_cap_mb ? p->write_cap_mb : 48, mb = 0, t0 = p->ticks(p->user), t8 = 0;
    for (; mb < cap; mb++) {
        if (fwrite(buf, 1, 1u << 20, f) != (1u << 20)) break;
        if (mb + 1 == 8) { fflush(f); t8 = probe_elapsed(t0, p->ticks(p->user)); }
    }
    int ok = fflush(f) == 0;
    uint32_t total = probe_elapsed(t0, p->ticks(p->user));
    fclose(f);
    if (!ok && mb) mb--;
    r->write_max_mb = mb;
    /* MB/s over the first 8 MB if we got that far (a whole-file write), else the whole file */
    if (t8) r->write_mbps_x100 = probe_mbps_x100(8u << 20, t8);
    else r->write_mbps_x100 = probe_mbps_x100((uint64_t) mb << 20, total);
    r->write_done = mb > 0;
    remove(p->scratch_path);
    p->release(p->user, buf);
}

static void sector_step(const probe_platform_t *p, probe_results_t *r)
{
    enum { SIZE = 65536, OFF = 512 * 3 };
    uint8_t *a = p->alloc(p->user, SIZE), *b = p->alloc(p->user, SIZE);
    if (!a || !b || !p->scratch_path) goto out;
    for (int i = 0; i < SIZE; i++) a[i] = (uint8_t) (i * 7 + 1);
    FILE *f = fopen(p->scratch_path, "wb");
    if (!f) goto out;
    fwrite(a, 1, SIZE, f);
    fclose(f);
    f = fopen(p->scratch_path, "r+b");
    if (!f) goto out;
    for (int i = 0; i < 512; i++) a[OFF + i] = (uint8_t) (0xA5 ^ i);   /* expected contents */
    fseek(f, OFF, SEEK_SET);
    size_t wn = fwrite(a + OFF, 1, 512, f);
    fclose(f);
    r->sector_done = 1;
    f = fopen(p->scratch_path, "rb");
    size_t rn = f ? fread(b, 1, SIZE, f) : 0;
    if (f) fclose(f);
    r->sector_ok = wn == 512 && rn == SIZE && !memcmp(a, b, SIZE);
    remove(p->scratch_path);
out:
    if (a) p->release(p->user, a);
    if (b) p->release(p->user, b);
}

static uint32_t turn_time(const probe_platform_t *p, uint32_t w, uint32_t h)
{
    uint16_t *s = p->alloc(p->user, w * h * 2), *d = p->alloc(p->user, w * h * 2);
    uint32_t ms = 0;
    if (s && d) {
        for (uint32_t i = 0; i < w * h; i++) s[i] = (uint16_t) (i * 2654435761u >> 16);
        probe_turn(d, s, w, h);   /* warm */
        uint32_t t0 = p->ticks(p->user);
        for (int i = 0; i < 20; i++) probe_turn(d, s, w, h);
        ms = probe_ticks_to_ms_x100(probe_elapsed(t0, p->ticks(p->user)) / 20);
    }
    if (s) p->release(p->user, s);
    if (d) p->release(p->user, d);
    return ms;
}

static void turn_dma_step(const probe_platform_t *p, probe_results_t *r)
{
    r->turn320_ms_x100 = turn_time(p, 320, 240);
    r->turn256_ms_x100 = turn_time(p, 256, 192);
    if (!p->dma_copy) return;
    uint32_t n = 320 * 240 * 2;
    uint8_t *s = p->alloc(p->user, n), *d = p->alloc(p->user, n);
    if (s && d) {
        for (uint32_t i = 0; i < n; i++) s[i] = (uint8_t) (i * 13);
        memset(d, 0, n);
        if (p->dma_copy(p->user, d, s, n)) {   /* warm and verify */
            r->dma_ok = !memcmp(d, s, n);
            uint32_t t0 = p->ticks(p->user);
            int good = 1;
            for (int i = 0; i < 20 && good; i++) good = p->dma_copy(p->user, d, s, n);
            if (good) { r->dma_ms_x100 = probe_ticks_to_ms_x100(probe_elapsed(t0, p->ticks(p->user)) / 20); r->dma_done = 1; }
        }
    }
    if (s) p->release(p->user, s);
    if (d) p->release(p->user, d);
}

void probe_run(const probe_platform_t *p, probe_results_t *r)
{
    memset(r, 0, sizeof *r);
    r->mhz = p->mhz; r->cx2 = p->cx2; r->lcd = p->lcd;
    heap_step(p, r);
    touch_step(p, r);
    read_step(p, r);
    write_step(p, r);
    sector_step(p, r);
    turn_dma_step(p, r);
}

/* ---- format: "key value" lines; profile is the only string, the rest are decimal u32 ---- */
#define F(k) { #k, offsetof(probe_results_t, k) }
static const struct { const char *name; size_t off; } fields[] = {
    F(heap_largest_mb), F(heap_total_mb),
    F(touch_scan_total_us), F(touch_scan_us_x10), F(touch_w), F(touch_h),
    F(read_done), F(read_bytes), F(read_mbps_x100),
    F(rand_reads), F(rand_avg_ms_x100), F(rand_max_ms_x100),
    F(write_done), F(write_mbps_x100), F(write_max_mb),
    F(sector_done), F(sector_ok),
    F(turn320_ms_x100), F(turn256_ms_x100), F(dma_done), F(dma_ok), F(dma_ms_x100),
    F(mhz), F(cx2), F(lcd),
};
#define NFIELDS (sizeof fields / sizeof fields[0])
#define FIELD(r, i) (*(uint32_t *) ((char *) (r) + fields[i].off))

size_t probe_format(const probe_results_t *r, char *out, size_t cap)
{
    size_t len = 0;
    int n = snprintf(out, cap, "profile %s\n", r->profile);
    if (n < 0 || (size_t) n >= cap) return 0;
    len = (size_t) n;
    for (size_t i = 0; i < NFIELDS; i++) {
        n = snprintf(out + len, cap - len, "%s %u\n", fields[i].name, (unsigned) FIELD(r, i));
        if (n < 0 || (size_t) n >= cap - len) return 0;
        len += (size_t) n;
    }
    return len;
}

int probe_parse(const char *text, probe_results_t *r)
{
    memset(r, 0, sizeof *r);
    uint32_t seen = 0, seen_profile = 0;
    for (const char *s = text; *s;) {
        const char *e = strchr(s, '\n');
        if (!e) return 0;
        const char *sp = memchr(s, ' ', (size_t) (e - s));
        if (!sp || sp == s || sp + 1 >= e) return 0;
        size_t kl = (size_t) (sp - s), vl = (size_t) (e - sp - 1);
        char val[16];
        if (vl >= sizeof val) return 0;
        memcpy(val, sp + 1, vl); val[vl] = 0;
        if (kl == 7 && !memcmp(s, "profile", 7)) {
            if (seen_profile || vl > 3) return 0;
            strcpy(r->profile, val); seen_profile = 1;
        } else {
            size_t i;
            for (i = 0; i < NFIELDS; i++)
                if (kl == strlen(fields[i].name) && !memcmp(s, fields[i].name, kl)) break;
            if (i == NFIELDS || (seen >> i & 1)) return 0;
            char *end;
            unsigned long v = strtoul(val, &end, 10);
            if (val[0] < '0' || val[0] > '9' || *end || v > 0xFFFFFFFFul) return 0;
            FIELD(r, i) = (uint32_t) v;
            seen |= 1u << i;
        }
        s = e + 1;
    }
    return seen_profile && seen == (1u << NFIELDS) - 1;
}
