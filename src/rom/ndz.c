#include "ndz.h"
#include "inflate.h"
#include "../prof/prof.h"   /* fe/prof1: the inflate bucket */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct ndz {
    ndz_io io;
    ndz_info info;
    uint8_t *head;       /* NDZ_TABLE_OFF bytes: fixed fields, cart header, banner */
    uint32_t *offs;      /* pages + 1 */
    uint32_t hsize;
    uint8_t *packed;     /* scratch for one compressed page */
    void *file;          /* ndz_open_file state */
};

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

uint32_t rom_crc32(const void *data, uint32_t n)
{
    static uint32_t tab[256];
    const uint8_t *p = data;
    uint32_t c = 0xFFFFFFFFu, i, k;
    if (!tab[1]) {
        for (i = 0; i < 256; i++) {
            uint32_t v = i;
            for (k = 0; k < 8; k++) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            tab[i] = v;
        }
    }
    for (i = 0; i < n; i++) c = tab[(c ^ p[i]) & 255] ^ (c >> 8);
    return ~c;
}

void ndz_close(ndz *z)
{
    if (!z) return;
    free(z->head); free(z->offs); free(z->packed); free(z);
}

ndz *ndz_open(ndz_io io)
{
    ndz *z = calloc(1, sizeof *z);
    uint8_t *h;
    uint32_t i, pages, n;
    ndz_info *f;
    if (!z) return NULL;
    z->io = io;
    z->head = malloc(NDZ_TABLE_OFF);
    if (!z->head || io.read(io.ctx, 0, z->head, NDZ_TABLE_OFF)) goto fail;
    h = z->head; f = &z->info;
    if (memcmp(h, "NDZ1", 4) || le32(h + 12) != NDZ_PAGE) goto fail;
    z->hsize = le32(h + 4);
    f->rom_size = n = le32(h + 8);
    f->pages = pages = le32(h + 16);
    if (!n || pages != (n + NDZ_PAGE - 1) / NDZ_PAGE || z->hsize != NDZ_TABLE_OFF + 4 * (pages + 1)) goto fail;
    f->crc32 = le32(h + 20); f->part_size = le32(h + 28);
    memcpy(f->game_code, h + 32, 4);
    f->save_type = h[36]; f->save_log2 = h[37]; f->chip_id = le32(h + 40) & 0xFFFFFF;
    f->orig_size = le32(h + 44);
    f->cart_header = h + NDZ_HDR_FIXED; f->banner = h + NDZ_HDR_FIXED + NDZ_CART_HDR;
    z->offs = malloc(4 * (pages + 1));
    z->packed = malloc(NDZ_PAGE);
    if (!z->offs || !z->packed || io.read(io.ctx, NDZ_TABLE_OFF, z->offs, 4 * (pages + 1))) goto fail;
    for (i = 0; i <= pages; i++) { /* little endian host: ARM and x86 */
        z->offs[i] = le32((const uint8_t *)&z->offs[i]);
        if (z->offs[i] < z->hsize || (i && (z->offs[i] <= z->offs[i - 1] || z->offs[i] - z->offs[i - 1] > NDZ_PAGE))) goto fail;
    }
    return z;
fail:
    ndz_close(z);
    return NULL;
}

const ndz_info *ndz_get_info(const ndz *z) { return &z->info; }

int ndz_read_page(ndz *z, uint32_t page, uint8_t *dst)
{
    uint32_t len;
    if (page >= z->info.pages) goto fail;
    len = z->offs[page + 1] - z->offs[page];
    if (len == NDZ_PAGE) {
        if (z->io.read(z->io.ctx, z->offs[page], dst, NDZ_PAGE)) goto fail;
        return 0;
    }
    if (z->io.read(z->io.ctx, z->offs[page], z->packed, len)) goto fail;
    {
        PROF_SCOPE(PB_INFLATE);
        prof_count(PC_NDZ_PAGES, 1);
        if (rom_inflate(z->packed, len, dst, NDZ_PAGE)) goto fail;
    }
    return 0;
fail:
    memset(dst, 0xFF, NDZ_PAGE);
    return -1;
}

int ndz_page_span(const ndz *z, uint32_t page, uint32_t *off, uint32_t *len)
{
    if (page >= z->info.pages) return -1;
    *off = z->offs[page];
    *len = z->offs[page + 1] - z->offs[page];
    return 0;
}

int ndz_read_raw(ndz *z, uint32_t off, void *dst, uint32_t n) { return z->io.read(z->io.ctx, off, dst, n); }

int ndz_page_from(ndz *z, uint32_t page, const uint8_t *src, uint32_t len, uint8_t *dst)
{
    if (page >= z->info.pages || len != z->offs[page + 1] - z->offs[page]) goto fail;
    if (len == NDZ_PAGE) { memcpy(dst, src, NDZ_PAGE); return 0; }
    {
        PROF_SCOPE(PB_INFLATE);
        prof_count(PC_NDZ_PAGES, 1);
        if (rom_inflate(src, len, dst, NDZ_PAGE)) goto fail;
    }
    return 0;
fail:
    memset(dst, 0xFF, NDZ_PAGE);
    return -1;
}

/* ---- stdio backend ----
 * A split file's parts are opened one at a time, on demand (review-fe-hw 8: Ndless has 17 file slots; keeping
 * every part open used them all for a big game). Part k of "Game.ndz.tns" is "Game.ndz.k.tns" (the calculator's
 * names: only .tns files transfer), of any other path "path.k" (tools/ndz.py's). At open every part the stream
 * needs must be there with its full size (the last one at least to the stream's end), or the open fails: a missing
 * part no longer leaves its pages reading 0xFF in the middle of a game. */
#define NDZ_MAX_PARTS 4096
typedef struct { char path[1024]; FILE *f; int cur, n; uint32_t part; } fileset;

static void part_name(const fileset *fs, int k, char *out, size_t size, int tns)
{
    size_t n = strlen(fs->path);
    if (!k) snprintf(out, size, "%s", fs->path);
    else if (tns) snprintf(out, size, "%.*s.%d.tns", (int)(n - 4), fs->path, k);
    else snprintf(out, size, "%s.%d", fs->path, k);
}

static int ends_tns(const char *p)
{
    size_t n = strlen(p);
    return n > 4 && (!strcmp(p + n - 4, ".tns") || !strcmp(p + n - 4, ".TNS"));
}

static FILE *part_open(const fileset *fs, int k)
{
    char name[1100];
    FILE *f = NULL;
    if (k && ends_tns(fs->path)) {
        part_name(fs, k, name, sizeof name, 1);
        f = fopen(name, "rb");
    }
    if (!f) {
        part_name(fs, k, name, sizeof name, 0);
        f = fopen(name, "rb");
    }
    return f;
}

static int file_read(void *ctx, uint32_t off, void *dst, uint32_t n)
{
    fileset *fs = ctx;
    uint8_t *d = dst;
    while (n) {
        uint32_t k = fs->part ? off / fs->part : 0, o = fs->part ? off % fs->part : off, c;
        if ((int)k >= fs->n) return -1;
        if ((int)k != fs->cur) {
            if (fs->f) fclose(fs->f);
            fs->f = part_open(fs, (int)k);
            fs->cur = fs->f ? (int)k : -1;
            if (!fs->f) return -1;
        }
        c = fs->part && n > fs->part - o ? fs->part - o : n;
        if (fseek(fs->f, (long)o, SEEK_SET) || fread(d, 1, c, fs->f) != c) return -1;
        d += c; off += c; n -= c;
    }
    return 0;
}

static long file_size(FILE *f)
{
    long s;
    if (fseek(f, 0, SEEK_END)) return -1;
    s = ftell(f);
    fseek(f, 0, SEEK_SET);
    return s;
}

ndz *ndz_open_file(const char *path)
{
    fileset *fs = calloc(1, sizeof *fs);
    ndz *z = NULL;
    uint8_t h[NDZ_HDR_FIXED];
    uint32_t end;
    int k, need;
    if (!fs || strlen(path) >= sizeof fs->path) goto fail;
    snprintf(fs->path, sizeof fs->path, "%s", path);
    fs->f = fopen(path, "rb");
    if (!fs->f) goto fail;
    fs->cur = 0;
    if (fread(h, 1, sizeof h, fs->f) != sizeof h || memcmp(h, "NDZ1", 4)) goto fail;
    fs->part = le32(h + 28);
    fs->n = NDZ_MAX_PARTS;                 /* the header and the table are read through file_read */
    if (fs->part && fs->part < NDZ_TABLE_OFF) goto fail;
    if (!fs->part) fs->n = 1;
    z = ndz_open((ndz_io){file_read, fs});
    if (!z) goto fail;
    /* the parts the stream needs: every one but the last exactly part bytes, the last up to the stream's end */
    end = z->offs[z->info.pages];
    if (fs->part) {
        need = (int)((end + fs->part - 1) / fs->part);
        if (need > NDZ_MAX_PARTS) goto fail;
        for (k = 0; k < need; k++) {
            FILE *f = k == fs->cur ? fs->f : part_open(fs, k);
            long sz = f ? file_size(f) : -1;
            uint32_t want = k + 1 < need ? fs->part : end - (uint32_t)k * fs->part;
            if (f && f != fs->f) fclose(f);
            if (sz < 0 || (k + 1 < need ? (uint32_t)sz != want : (uint32_t)sz < want)) goto fail;
        }
        fs->n = need;
    } else {
        long sz = file_size(fs->f);
        if (sz < 0 || (uint32_t)sz < end) goto fail;
    }
    z->file = fs;
    return z;
fail:
    if (z) ndz_close(z);
    if (fs && fs->f) fclose(fs->f);
    free(fs);
    return NULL;
}

void ndz_close_file(ndz *z)
{
    fileset *fs;
    if (!z) return;
    fs = z->file;
    if (fs && fs->f) fclose(fs->f);
    free(fs);
    ndz_close(z);
}
