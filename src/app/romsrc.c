#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "fe_api.h"
#include "ndz.h"
#include "platform.h"
#include "rom_cache.h"
#include "romsrc.h"
#include "usbfile.h"

#define BANNER_SIZE 0x840u

static FILE *raw;              /* raw .nds */
FILE *romsrc_trace_file;       /* fe/polish1 (PC: --rom-trace FILE): "frame offset length" per read, for tools/rom_model.py */
static ndz *z;
static rom_cache *cache;
static uint32_t size;
static uint8_t header[0x200], banner[BANNER_SIZE];
static int is_open;

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t) p[3] << 24; }

static int ends_with(const char *s, const char *suffix)
{
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && !strcasecmp(s + a - b, suffix);
}

int romsrc_is_ndz_part(const char *name)
{
    /* "...ndz.<digits>" optionally followed by ".tns" */
    const char *p = strstr(name, ".ndz.");
    while (p) {
        const char *q = p + 5;
        if (isdigit((unsigned char) *q)) {
            while (isdigit((unsigned char) *q)) q++;
            if (!*q || !strcasecmp(q, ".tns")) return 1;
        }
        p = strstr(p + 1, ".ndz.");
    }
    return 0;
}

/* vfs.h's vfs_on_drive (romsrc.c is also built where vfs.c is not: tests/suites/heap_probe) */
static int on_usb(const char *path) { return path && !strncmp(path, "usb:", 4); }

static int is_ndz(const char *path)
{
    return ends_with(path, ".ndz") || ends_with(path, ".ndz.tns");
}

static int fill_ndz(void *ctx, uint32_t page, uint8_t *dst)
{
    return ndz_read_page(z, page, dst);
}

/* ---- fe/polish1 item 2: reading ahead while the game loads (the calculator's own files; not the USB drive's) ----
 * A calculator log: a page read costs ~6.6 ms a call and ~85 ms more when it does not start where the last read ended
 * (FINDINGS Part 31). When the game reads on (a miss on the page after the last missed one), up to RA_PAGES pages'
 * file bytes (an .ndz's compressed run, contiguous in the file; a raw ROM's 32 KB pages) are read in one call into
 * ra_buf (RA_BYTES), stopping at a page the cache already holds. RA_PAGES 2: tools/rom_model.py on an NSMB
 * run gives 4 pages no fewer seeks than 2 and 7% more bytes read (FINDINGS Part 31). The
 * demanded page is made at once; the others stay as file bytes (an .ndz page is inflated only when the game reaches
 * it, so the current read's return pays only the extra bytes' transfer) and are served without a file call. A miss
 * elsewhere, or the end of the run, drops them. The bytes the core gets are the file's in every case. */
#define RA_BYTES (64u * 1024u)
#define RA_PAGES 2
int romsrc_opt_ahead = 1;   /* PC tests: --no-ahead */
static uint8_t *ra_buf;
static uint32_t ra_first, ra_n, ra_at[RA_PAGES + 1], ra_win;
static int32_t ra_last = -2;
static romsrc_ahead_stats ra_st;

static void page_span(uint32_t page, uint32_t *off, uint32_t *len)
{
    if (z) { ndz_page_span(z, page, off, len); return; }
    *off = page << ROMC_PAGE_SHIFT;
    *len = size - *off < ROMC_PAGE ? size - *off : ROMC_PAGE;
}
/* page from its file bytes */
static int page_from(uint32_t page, const uint8_t *src, uint32_t len, uint8_t *dst)
{
    if (z) return ndz_page_from(z, page, src, len, dst);
    memcpy(dst, src, len);
    if (len < ROMC_PAGE) memset(dst + len, 0, ROMC_PAGE - len);
    return 0;
}
static int file_bytes(uint32_t off, void *dst, uint32_t n)
{
    ra_st.calls++;
    ra_st.bytes += n;
    if (z) return ndz_read_raw(z, off, dst, n);
    return fseek(raw, (long) off, SEEK_SET) || fread(dst, 1, n, raw) != n ? -1 : 0;
}
static int fill_ahead(void *ctx, uint32_t page, uint8_t *dst)
{
    (void) ctx;
    if ((page << ROMC_PAGE_SHIFT) >= size) return -1;
    int seq = (int32_t) page == ra_last + 1;
    ra_last = (int32_t) page;
    if (ra_n && page >= ra_first && page < ra_first + ra_n) {
        uint32_t i = page - ra_first;
        ra_st.served++;
        int r = page_from(page, ra_buf + ra_at[i], ra_at[i + 1] - ra_at[i], dst);
        if (i + 1 == ra_n) ra_n = 0;   /* (the run's last: the next one reads on) */
        return r;
    }
    ra_n = 0;
    uint32_t k = 1;
    if (seq && ra_buf && romsrc_opt_ahead) { ra_win = ra_win < 2 ? 2 : ra_win * 2 > RA_PAGES ? RA_PAGES : ra_win * 2; k = ra_win; }
    else ra_win = 1;
    uint32_t off, len, o2, l2, tot, n = 1, npages = (size + ROMC_PAGE - 1) >> ROMC_PAGE_SHIFT;
    page_span(page, &off, &len);
    tot = len;
    while (n < k && page + n < npages && !rom_cache_has(cache, page + n)) {
        page_span(page + n, &o2, &l2);
        if (o2 != off + tot || tot + l2 > RA_BYTES) break;
        tot += l2;
        n++;
    }
    if (n == 1) {   /* the read as before */
        if (z) { ra_st.calls++; ra_st.bytes += len; return ndz_read_page(z, page, dst); }
        if (file_bytes(off, dst, len)) return -1;
        if (len < ROMC_PAGE) memset(dst + len, 0, ROMC_PAGE - len);
        return 0;
    }
    if (file_bytes(off, ra_buf, tot)) return -1;
    ra_st.ahead_calls++;
    ra_st.ahead_pages += n - 1;
    uint32_t at = 0;
    for (uint32_t i = 0; i < n; i++) { page_span(page + i, &o2, &l2); ra_at[i] = at; at += l2; }
    ra_at[n] = at;
    ra_first = page + 1;
    ra_n = n - 1;
    memmove(ra_at, ra_at + 1, n * sizeof ra_at[0]);   /* (ra_at[0] is now page + 1's) */
    return page_from(page, ra_buf, len, dst);
}

void romsrc_ahead_stats_get(romsrc_ahead_stats *s) { *s = ra_st; }
static void ra_reset(void)
{
    free(ra_buf);
    ra_buf = NULL;
    ra_n = ra_win = 0;
    ra_last = -2;
    memset(&ra_st, 0, sizeof ra_st);
}

static int fill_drive_raw(void *ctx, uint32_t page, uint8_t *dst);
/* ---- A game on the USB drive (new, branch fe/usbdrive; DEVNOTES "Frontend: the USB drive", the state machine).
 * The donors keep a drive game whole in memory (gpSP nspire_drive.c:2-5: "a running USB game has its complete ROM in
 * memory and no open file"); a DS game does not fit, so here the ROM page cache is filled from the drive during play.
 * Every read is usbfile_read: bounded by the library's transfer limits, inside the sound engine's bracket. A read
 * that fails in play never returns wrong bytes to the core: the game pauses inside the read (romsrc_set_lost: app.c's
 * page "THE USB DRIVE IS OUT"), the read is tried again once the same file was found again (its size and its first
 * bytes, for an .ndz the header block and the page table, as at the open: romsrc_drive_reopen), or the player leaves:
 * then the game is "dead" (romsrc_dead): every read from then on fails at once without a command, the cache reads
 * 0xFF (rom_cache: a failed fill is not kept), and app.c ends the game at the next frame keeping nothing it did after
 * the read (no save, no state). */
#define ID_MAX 0x1000u
static usbfile *uf;
static char upath[512];
static uint32_t usize, ident_n, table_hash;
static uint8_t ident[ID_MAX];
static int on_drive, playing, dead;
static int (*lost_fn)(void);
static romsrc_drive_stats ds;

static uint32_t fnv(uint32_t h, const uint8_t *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

/* the page table's hash (an .ndz: 4 * (pages + 1) bytes after the header block), read in pieces; 0 when unreadable */
static int table_of(usbfile *f, uint32_t pages, uint32_t *out)
{
    static uint8_t buf[4096];
    uint32_t h = 2166136261u, n = 4 * (pages + 1), at = NDZ_TABLE_OFF;
    while (n) {
        uint32_t k = n < sizeof buf ? n : (uint32_t) sizeof buf;
        if (usbfile_read(f, at, buf, k)) return -1;
        h = fnv(h, buf, k);
        at += k;
        n -= k;
    }
    *out = h;
    return 0;
}

/* review-usbdrive 16: a raw .nds's fingerprint beyond its first 4 KB: 32 pieces of 512 bytes spread evenly over the
 * file and its last 512 (16.5 KB read at the open and at a replug); an .ndz's is its page table (table_of) */
#define SAMPLES 32
static int samples_of(usbfile *f, uint32_t size, uint32_t *out)
{
    uint8_t buf[512];
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i <= SAMPLES; i++) {
        uint32_t at = i < SAMPLES ? (uint32_t) ((uint64_t) size * i / SAMPLES) : size >= sizeof buf ? size - (uint32_t) sizeof buf : 0;
        uint32_t k = size - at < sizeof buf ? size - at : (uint32_t) sizeof buf;
        if (k && usbfile_read_small(f, at, buf, k)) return -1;
        h = fnv(h, buf, k);
    }
    *out = h;
    return 0;
}

static int drive_io(void *ctx, uint32_t off, void *dst, uint32_t n)
{
    (void) ctx;
    for (int quiet = 0;; ) {
        if (dead) return -1;
        uint32_t t0 = platform_ticks();
        ds.calls++;
        if (uf && usbfile_read(uf, off, dst, n) == 0) {
            uint32_t t = platform_ticks() - t0;
            ds.reads += playing;
            ds.bytes += playing ? n : 0;
            ds.ticks += playing ? t : 0;
            if (playing && t > ds.max_ticks) ds.max_ticks = t;
            if (playing && n > ds.max_bytes) ds.max_bytes = n;
            return 0;
        }
        ds.failed++;
        if (!playing || !lost_fn) return -1;
        /* one more try at once while the drive still answers (a medium error the library's retries did not cure); never
         * an opening in the frame (review-usbdrive 11: a replugged drive is opened by the page's OS time) */
        if (!quiet++ && uf && usbfile_drive_ready_now()) continue;
        /* the pause: 1 when the same file was found again (romsrc_drive_reopen), 0 the player leaves */
        if (!lost_fn()) {
            dead = 1;
            platform_log("drive: the game left after a failed read at %u (%u bytes)", (unsigned) off, (unsigned) n);
            return -1;
        }
        quiet = 0;
    }
}

int romsrc_drive_reopen(void)
{
    usbfile *f;
    uint8_t buf[256];
    uint32_t t = 0;
    if (!on_drive) return -1;
    if (!(f = usbfile_open(upath))) return -1;
    int same = usbfile_size(f) == usize;
    for (uint32_t at = 0; same && at < ident_n; at += sizeof buf) {
        uint32_t k = ident_n - at < sizeof buf ? ident_n - at : (uint32_t) sizeof buf;
        same = !usbfile_read(f, at, buf, k) && !memcmp(buf, ident + at, k);
    }
    if (same && z) same = !table_of(f, ndz_get_info(z)->pages, &t) && t == table_hash;
    else if (same) same = !samples_of(f, usize, &t) && t == table_hash;
    if (!same) {
        usbfile_close(f);
        platform_log("drive: %s is there again but is not the same file", upath);
        return -2;
    }
    usbfile_close(uf);
    uf = f;
    ds.reopens++;
    platform_log("drive: %s found again (size, first %u bytes and %s the same): the game goes on", upath, (unsigned) ident_n,
                 z ? "page table" : "32 pieces through it");
    return 0;
}

void romsrc_set_lost(int (*fn)(void)) { lost_fn = fn; }
void romsrc_playing(int on)
{
    playing = on;
    if (romsrc_trace_file) fprintf(romsrc_trace_file, "# playing %d\n", on);   /* (the open's own reads come before) */
}
int romsrc_dead(void) { return dead; }
int romsrc_on_drive(void) { return on_drive; }
const char *romsrc_drive_path(void) { return on_drive ? upath : ""; }
uint32_t romsrc_drive_reads(void) { return ds.calls; }
void romsrc_drive_stats_get(romsrc_drive_stats *s) { *s = ds; }

static int open_drive(const char *path, uint32_t cache_kb)
{
    snprintf(upath, sizeof upath, "%s", path);
    if (!(uf = usbfile_open(path))) return -1;
    on_drive = 1;
    usize = usbfile_size(uf);
    if (is_ndz(path)) {
        if (!(z = ndz_open((ndz_io){ drive_io, NULL }))) return -2;
        const ndz_info *in = ndz_get_info(z);
        /* one file on the drive (tools/ndz.py --split 0): a split one's parts are not looked for there */
        if (in->part_size) { platform_log("drive: %s is a split .ndz", path); return -4; }
        size = in->rom_size;
        memcpy(header, in->cart_header, 0x200);
        memcpy(banner, in->banner, BANNER_SIZE);
        ident_n = NDZ_TABLE_OFF;
        if (table_of(uf, in->pages, &table_hash)) return -1;
        cache = rom_cache_new(size, cache_kb << 10, fill_ndz, NULL);
    } else {
        uint8_t ban[BANNER_SIZE];
        size = usize;
        if (size < 0x200 || usbfile_read(uf, 0, header, 0x200)) return size < 0x200 ? -2 : -1;
        memset(ban, 0, sizeof ban);
        uint32_t bo = le32(header + 0x68);
        if (bo && bo + BANNER_SIZE <= size && usbfile_read(uf, bo, ban, BANNER_SIZE)) memset(ban, 0, sizeof ban);
        memcpy(banner, ban, BANNER_SIZE);
        ident_n = size < ID_MAX ? size : ID_MAX;
        if (samples_of(uf, size, &table_hash)) return -1;
        cache = rom_cache_new(size, cache_kb << 10, fill_drive_raw, NULL);
    }
    if (usbfile_read(uf, 0, ident, ident_n)) return -1;
    return 0;
}

static int fill_drive_raw(void *ctx, uint32_t page, uint8_t *dst)
{
    uint32_t off = page << ROMC_PAGE_SHIFT, n = ROMC_PAGE;
    if (off >= size) return -1;
    if (n > size - off) n = size - off;
    if (drive_io(ctx, off, dst, n)) return -1;
    if (n < ROMC_PAGE) memset(dst + n, 0, ROMC_PAGE - n);
    return 0;
}

/* the game list's look at a game on the drive: its header and banner (an .ndz: its header block, NDZ_TABLE_OFF
 * bytes; a raw .nds: 0x200 and the banner at header 0x68), one file open */
static int peek_drive(const char *path, uint8_t hdr[0x200], uint8_t ban[0x840])
{
    usbfile *f = usbfile_open_look(path);
    int r = -1;
    if (!f) return -1;
    if (is_ndz(path)) {
        static uint8_t h[NDZ_TABLE_OFF];
        if (!usbfile_read(f, 0, h, sizeof h)) {
            r = memcmp(h, "NDZ1", 4) || le32(h + 12) != NDZ_PAGE || le32(h + 28) ? -2 : 0;   /* (split: not listed) */
            if (!r) { memcpy(hdr, h + NDZ_HDR_FIXED, 0x200); memcpy(ban, h + NDZ_HDR_FIXED + NDZ_CART_HDR, BANNER_SIZE); }
        }
    } else if (usbfile_size(f) >= 0x200 && !usbfile_read(f, 0, hdr, 0x200)) {
        uint32_t bo = le32(hdr + 0x68);
        memset(ban, 0, BANNER_SIZE);
        if (bo && bo + BANNER_SIZE <= usbfile_size(f) && usbfile_read(f, bo, ban, BANNER_SIZE)) memset(ban, 0, BANNER_SIZE);
        r = 0;
    }
    usbfile_close(f);
    return r;
}

static int read_raw_header(FILE *f, uint8_t *hdr, uint8_t *ban, uint32_t *fsize)
{
    if (fseek(f, 0, SEEK_END)) return -1;
    long s = ftell(f);
    if (s < 0x200 || fseek(f, 0, SEEK_SET) || fread(hdr, 1, 0x200, f) != 0x200) return -2;
    *fsize = (uint32_t) s;
    memset(ban, 0, BANNER_SIZE);
    uint32_t bo = le32(hdr + 0x68);
    if (bo && bo + BANNER_SIZE <= (uint32_t) s && !fseek(f, (long) bo, SEEK_SET)) {
        if (fread(ban, 1, BANNER_SIZE, f) != BANNER_SIZE) memset(ban, 0, BANNER_SIZE);
    }
    return 0;
}

int romsrc_peek(const char *path, uint8_t hdr[0x200], uint8_t ban[0x840])
{
    if (on_usb(path)) return peek_drive(path, hdr, ban);
    if (is_ndz(path)) {
        /* src/rom/ndz.c's opener: Game.ndz.N.tns parts, one file open at a time, every part checked */
        ndz *t = ndz_open_file(path);
        if (!t) return -2;
        const ndz_info *in = ndz_get_info(t);
        memcpy(hdr, in->cart_header, 0x200);
        memcpy(ban, in->banner, BANNER_SIZE);
        ndz_close_file(t);
        return 0;
    }
    FILE *f = fopen(path, "rb");
    uint32_t s;
    if (!f) return -1;
    int r = read_raw_header(f, hdr, ban, &s);
    fclose(f);
    return r;
}

int romsrc_open(const char *path, uint32_t cache_kb)
{
    romsrc_close();
    if (on_usb(path)) {
        int r = open_drive(path, cache_kb);
        if (!r && !cache) r = -3;
        if (r) { romsrc_close(); return r; }
        is_open = 1;
        return 0;
    }
    if (is_ndz(path)) {
        if (!(z = ndz_open_file(path))) return -2;
        const ndz_info *in = ndz_get_info(z);
        size = in->rom_size;
        memcpy(header, in->cart_header, 0x200);
        memcpy(banner, in->banner, BANNER_SIZE);
        cache = rom_cache_new(size, cache_kb << 10, fill_ahead, NULL);
    } else {
        if (!(raw = fopen(path, "rb"))) return -1;
        int r = read_raw_header(raw, header, banner, &size);
        if (r) { fclose(raw); raw = NULL; return r; }
        cache = rom_cache_new(size, cache_kb << 10, fill_ahead, NULL);
    }
    ra_buf = cache && romsrc_opt_ahead ? malloc(RA_BYTES) : NULL;   /* (none: every read as before) */
    if (!cache) { romsrc_close(); return -3; }
    is_open = 1;
    return 0;
}

void romsrc_close(void)
{
    if (ra_st.calls)
        platform_log("rom reads: %u file calls, %u KB; read ahead %u calls, %u pages, %u of them used", (unsigned) ra_st.calls,
                     (unsigned) (ra_st.bytes >> 10), (unsigned) ra_st.ahead_calls, (unsigned) ra_st.ahead_pages, (unsigned) ra_st.served);
    ra_reset();
    if (cache) rom_cache_free(cache);
    cache = NULL;
    if (z) { if (on_drive) ndz_close(z); else ndz_close_file(z); }
    z = NULL;
    if (uf) usbfile_close(uf);
    uf = NULL;
    on_drive = dead = playing = 0;
    if (raw) fclose(raw);
    raw = NULL;
    size = 0;
    is_open = 0;
}

const uint8_t *romsrc_header(void) { return is_open ? header : NULL; }
const uint8_t *romsrc_banner(void) { return is_open ? banner : NULL; }

uint32_t rom_size(void) { return size; }
uint32_t romsrc_cache_bytes(void) { return cache ? rom_cache_pages(cache) << ROMC_PAGE_SHIFT : 0; }
uint32_t romsrc_cache_shrink(uint32_t kb) { if (cache) rom_cache_shrink(cache, kb << 10); return romsrc_cache_bytes(); }

int32_t rom_read(uint32_t off, void *dst, uint32_t len)
{
    if (romsrc_trace_file) fprintf(romsrc_trace_file, "%u %u %u\n", (unsigned) nds_core_frame_count(), (unsigned) off, (unsigned) len);
    if (!cache) return -1;
    if (off >= size) return 0;
    if (len > size - off) len = size - off;
    return rom_cache_read(cache, off, dst, len);
}
