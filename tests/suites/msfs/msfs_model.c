/* Written from scratch for NDSpire from the Microsoft FAT32 (fatgen103) and exFAT specifications: msfs on volumes made
 * here in memory (host and ARM). Regressions of the #122 review, random operations against a model, and file
 * replacements cut after every sector, also with the drive's own cache keeping any of the sectors since its last SYNC. */
#include "check.h"
#include "msfs.h"
#include "msfs_internal.h"
#include "msfs_model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- a drive in memory ---- */

typedef struct {
	uint8_t *m;
	uint32_t secs;
	unsigned reads, writes, syncs;
	int fail_read;                                  /* > 0: the fail_read-th read from now fails */
	int log;                                        /* keep every sector written, in order */
	uint32_t *llba, *lepoch, ln, lcap, epoch;
	uint8_t *ldat;
	int oob;
} ram_t;

static int ram_read(void *ctx, uint64_t lba, uint32_t n, void *buf)
{
	ram_t *d = ctx;
	d->reads++;
	if (d->fail_read > 0 && --d->fail_read == 0) return MSFS_ERR_IO;
	if (n == 0 || lba + n > d->secs) { d->oob++; return MSFS_ERR_BAD_ARG; }
	memcpy(buf, d->m + (size_t)lba * 512u, (size_t)n * 512u);
	return MSFS_OK;
}

static int ram_write(void *ctx, uint64_t lba, uint32_t n, const void *buf)
{
	ram_t *d = ctx;
	d->writes++;
	if (n == 0 || lba + n > d->secs) { d->oob++; return MSFS_ERR_BAD_ARG; }
	for (uint32_t i = 0; d->log && i < n; i++) {
		if (d->ln == d->lcap) {
			d->lcap = d->lcap ? d->lcap * 2u : 256u;
			d->llba = realloc(d->llba, d->lcap * sizeof *d->llba);
			d->lepoch = realloc(d->lepoch, d->lcap * sizeof *d->lepoch);
			d->ldat = realloc(d->ldat, (size_t)d->lcap * 512u);
		}
		d->llba[d->ln] = (uint32_t)lba + i;
		d->lepoch[d->ln] = d->epoch;
		memcpy(d->ldat + (size_t)d->ln++ * 512u, (const uint8_t *)buf + (size_t)i * 512u, 512);
	}
	memcpy(d->m + (size_t)lba * 512u, buf, (size_t)n * 512u);
	return MSFS_OK;
}

static int ram_sync(void *ctx) { ram_t *d = ctx; d->syncs++; d->epoch++; return MSFS_OK; }
static uint64_t ram_now(void *ctx) { (void)ctx; return 1798790400ull; }

static msfs_io_t ram_io(ram_t *d)
{
	msfs_io_t io = { d, 512u, d->secs, ram_read, ram_write, ram_sync, ram_now };
	return io;
}

static void ram_free(ram_t *d)
{
	free(d->m); free(d->llba); free(d->lepoch); free(d->ldat);
	memset(d, 0, sizeof *d);
}

static uint32_t rng_state;
static uint32_t rnd(void) { rng_state ^= rng_state << 13; rng_state ^= rng_state >> 17; return rng_state ^= rng_state << 5; }
static uint32_t rn(uint32_t n) { return n ? rnd() % n : 0u; }

/* ---- mkfs: a FAT12/16/32 volume, or an exFAT one (its up-case table compressed, or whole: 128 KB) ---- */

static void ram_mkfat(ram_t *d, int bits, uint32_t spc, uint32_t clusters)
{
	uint32_t rsvd = bits == 32 ? 32u : 1u, root_ents = bits == 32 ? 0u : 512u;
	uint32_t fatsz = (bits == 12 ? (clusters + 2u) * 3u / 2u + 1u : (clusters + 2u) * (uint32_t)bits / 8u);
	fatsz = (fatsz + 511u) / 512u;
	uint32_t data = rsvd + 2u * fatsz + root_ents * 32u / 512u;
	memset(d, 0, sizeof *d);
	d->secs = data + clusters * spc;
	d->m = calloc(d->secs, 512);
	CHECK(d->m != NULL);
	uint8_t *b = d->m;
	memcpy(b, "\xEB\x58\x90MSWIN4.1", 11);
	msfs_wr16(b + 11, 512); b[13] = (uint8_t)spc; msfs_wr16(b + 14, (uint16_t)rsvd); b[16] = 2;
	msfs_wr16(b + 17, (uint16_t)root_ents); b[21] = 0xF8;
	msfs_wr16(b + 24, 63); msfs_wr16(b + 26, 255); msfs_wr32(b + 32, d->secs);
	uint8_t *x = b + 36;
	if (bits == 32) {
		msfs_wr32(b + 36, fatsz); msfs_wr32(b + 44, 2); msfs_wr16(b + 48, 1); msfs_wr16(b + 50, 6);
		x = b + 64;
		uint8_t *f = b + 512;
		msfs_wr32(f, 0x41615252u); msfs_wr32(f + 484, 0x61417272u); msfs_wr32(f + 488, clusters - 1u);
		msfs_wr32(f + 492, 3); msfs_wr32(f + 508, 0xAA550000u);
	} else
		msfs_wr16(b + 22, (uint16_t)fatsz);
	x[0] = 0x80; x[2] = 0x29; msfs_wr32(x + 3, 0x12345678u);
	memcpy(x + 7, "NO NAME    ", 11); memcpy(x + 18, bits == 12 ? "FAT12   " : bits == 16 ? "FAT16   " : "FAT32   ", 8);
	b[510] = 0x55; b[511] = 0xAA;
	if (bits == 32)
		memcpy(b + 6 * 512, b, 1024);
	for (int i = 0; i < 2; i++) {
		uint8_t *t = b + (size_t)(rsvd + (uint32_t)i * fatsz) * 512u;
		if (bits == 12) memcpy(t, "\xF8\xFF\xFF", 3);
		else if (bits == 16) memcpy(t, "\xF8\xFF\xFF\xFF", 4);
		else { msfs_wr32(t, 0x0FFFFFF8u); msfs_wr32(t + 4, 0x0FFFFFFFu); msfs_wr32(t + 8, 0x0FFFFFFFu); }
	}
}

static void ram_mkexfat(ram_t *d, uint32_t spc_shift, uint32_t clusters, int whole)
{
	uint32_t cs = 512u << spc_shift, fat_off = 24u, fat_len = ((clusters + 2u) * 4u + 511u) / 512u;
	uint32_t heap = (fat_off + fat_len + 63u) & ~63u;
	memset(d, 0, sizeof *d);
	d->secs = heap + (clusters << spc_shift);
	d->m = calloc(d->secs, 512);
	uint8_t *up = malloc(131072);
	CHECK(d->m != NULL && up != NULL);
	uint32_t ucsum = 0, ulen = 0;
	for (uint32_t c = 0; c < 65536u; ) {
		uint32_t same_n = 0;
		while (!whole && c + same_n < 65536u && msfs_fat_upcase((uint16_t)(c + same_n)) == c + same_n)
			same_n++;
		if (same_n > 2u) {                       /* 0xFFFF and how many stay themselves */
			if (same_n > 0xFFFFu) same_n = 0xFFFFu;
			msfs_wr16(up + ulen, 0xFFFFu);
			msfs_wr16(up + ulen + 2u, (uint16_t)same_n);
			ulen += 4u;
			c += same_n;
		} else {
			msfs_wr16(up + ulen, msfs_fat_upcase((uint16_t)c++));
			ulen += 2u;
		}
	}
	for (uint32_t i = 0; i < ulen; i++)
		ucsum = msfs_exfat_csum32_byte(ucsum, up[i]);
	uint32_t bmp_len = (clusters + 7u) / 8u, nb = (bmp_len + cs - 1u) / cs, nu = (ulen + cs - 1u) / cs;
	uint32_t upc = 2u + nb, root = upc + nu, used = nb + nu + 1u;
	uint8_t *b = d->m;
	memcpy(b, "\xEB\x76\x90" "EXFAT   ", 11);
	msfs_wr64(b + 72, d->secs); msfs_wr32(b + 80, fat_off); msfs_wr32(b + 84, fat_len); msfs_wr32(b + 88, heap);
	msfs_wr32(b + 92, clusters); msfs_wr32(b + 96, root); msfs_wr32(b + 100, 0x12345678u); msfs_wr16(b + 104, 0x100);
	b[108] = 9; b[109] = (uint8_t)spc_shift; b[110] = 1; b[111] = 0x80; b[112] = 0xFF;
	for (uint32_t s = 0; s <= 8u; s++) { b[s * 512u + 510u] = 0x55; b[s * 512u + 511u] = 0xAA; }
	uint32_t bc = 0;
	for (uint32_t i = 0; i < 11u * 512u; i++)
		if (i != 106u && i != 107u && i != 112u)
			bc = msfs_exfat_csum32_byte(bc, b[i]);
	for (uint32_t i = 0; i < 512u; i += 4u)
		msfs_wr32(b + 11u * 512u + i, bc);
	memcpy(b + 12u * 512u, b, 12u * 512u);
	uint8_t *f = b + fat_off * 512u, *h = b + (size_t)heap * 512u;
	msfs_wr32(f, 0xFFFFFFF8u); msfs_wr32(f + 4, 0xFFFFFFFFu);
	for (uint32_t c = 2u; c < 2u + used; c++)
		msfs_wr32(f + c * 4u, (c + 1u == upc || c + 1u == root || c == root) ? 0xFFFFFFFFu : c + 1u);
	for (uint32_t i = 0; i < used; i++)
		h[i >> 3] |= (uint8_t)(1u << (i & 7u));
	memcpy(h + (size_t)nb * cs, up, ulen);
	uint8_t *r = h + (size_t)(nb + nu) * cs;
	r[0] = 0x81; msfs_wr32(r + 20, 2); msfs_wr64(r + 24, bmp_len);
	r[32] = 0x82; msfs_wr32(r + 36, ucsum); msfs_wr32(r + 52, upc); msfs_wr64(r + 56, ulen);
	free(up);
}

typedef struct { const char *name; int bits; uint32_t spc, clusters; } geom_t;   /* bits 0: exFAT, spc its shift */
static const geom_t geoms[] = {
	{ "fat12", 12, 1, 2400 }, { "fat16", 16, 1, 5200 },
#ifndef __arm__                                        /* (33 MB: more than the emulated heap) */
	{ "fat32", 32, 1, 65600 },
#endif
	{ "exfat512", 0, 0, 4000 }, { "exfat1k", 0, 1, 2400 }, { "exfat4k", 0, 3, 700 }, { "exfat32k", 0, 6, 90 },
};
#define NGEOM (sizeof geoms / sizeof *geoms)

static void ram_make(ram_t *d, const geom_t *g)
{
	if (g->bits) ram_mkfat(d, g->bits, g->spc, g->clusters);
	else ram_mkexfat(d, g->spc, g->clusters, 0);
}

/* On the host each image also goes to the system's fsck (check_fsck.sh, model_*.img). */
static void ram_save(const ram_t *d, const char *name)
{
#ifndef __arm__
	char p[300];
	snprintf(p, sizeof p, NDSPIRE_BUILD_DIR "/tests/msfs_work/model_%s.img", name);
	FILE *f = fopen(p, "wb");
	CHECK(f != NULL);
	if (f) {
		CHECK(fwrite(d->m, 512, d->secs, f) == d->secs);
		fclose(f);
	}
#else
	(void)d; (void)name;
#endif
}

/* ---- small helpers over msfs ---- */

static msfs_err_t put_file(msfs_vol_t *v, const char *path, unsigned extra, const uint8_t *data, size_t n)
{
	msfs_file_t f;
	size_t put = 0;
	msfs_err_t rc = msfs_open(v, &f, path, MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_TRUNC | extra);
	if (rc != MSFS_OK) return rc;
	rc = msfs_write(&f, data, n, &put);
	msfs_err_t rc2 = msfs_close(&f);
	return rc != MSFS_OK ? rc : rc2;
}

static int file_is(msfs_vol_t *v, const char *path, const uint8_t *want, size_t n)
{
	static unsigned turn;
	msfs_file_t f;
	size_t got = 0;
	if (msfs_open(v, &f, path, MSFS_O_READ | (++turn & 1u ? MSFS_O_LAZY : 0u)) != MSFS_OK) return 0;
	uint8_t *b = malloc(n + 1u);
	int ok = msfs_size(&f) == n;
	if (ok && n > 700u && (turn & 2u)) {              /* (from the middle first: the map built out of order) */
		size_t at = n / 2u, k = n - at < 600u ? n - at : 600u;
		ok = msfs_seek(&f, at) == MSFS_OK && msfs_read(&f, b, k, &got) == MSFS_OK && got == k &&
		     !memcmp(b, want + at, k) && msfs_seek(&f, 0) == MSFS_OK;
	}
	ok = ok && msfs_read(&f, b, n, &got) == MSFS_OK && got == n && !memcmp(b, want, n);
	free(b);
	msfs_close(&f);
	return ok;
}

static int dir_count(msfs_vol_t *v, const char *path, const char *name)
{
	msfs_dir_t d;
	msfs_stat_t st;
	int has = 0, n = 0;
	if (msfs_opendir(v, &d, path) != MSFS_OK) return -1;
	while (msfs_readdir(&d, &st, &has) == MSFS_OK && has)
		n += !name || !strcmp(st.name, name);
	msfs_closedir(&d);
	return n;
}

/* ---- regressions found reviewing #122 ---- */

/* An up-case table of three clusters or more: the FAT window the chain walk left in win_buf was taken for the FAT
 * after the next piece of the table had been read over it, and the volume was "not formatted". */
static void test_upcase_chain(void)
{
	static const uint32_t shifts[] = { 0, 1, 2, 3, 6 };
	for (unsigned i = 0; i < 2u * sizeof shifts / sizeof *shifts; i++) {
		ram_t d;
		ram_mkexfat(&d, shifts[i / 2u], 128u * 1024u / (512u << shifts[i / 2u]) + 50u, (int)(i & 1u));
		msfs_io_t io = ram_io(&d);
		msfs_vol_t v;
		CHECK(msfs_mount(&v, &io) == MSFS_OK);
		CHECK(v.upcase_contiguous == 1u);
		CHECK(put_file(&v, "/\xC3\x84\xD0\xB6.sav", 0, (const uint8_t *)"abc", 3) == MSFS_OK);   /* "Äж", read back as "äЖ" */
		CHECK(file_is(&v, "/\xC3\xA4\xD0\x96.SAV", (const uint8_t *)"abc", 3));
		msfs_unmount(&v);
		CHECK(d.oob == 0);
		ram_free(&d);
	}
}

/* Letters Windows keeps apart are two files here as well: the second save must not land in the first. */
static void test_fold_apart(void)
{
	static const char *const a[] = { "/k\xC4\xB1z.sav", "/\xC5\xBFtate.sav" }, *const b[] = { "/kiz.sav", "/state.sav" };
	for (unsigned g = 0; g < NGEOM; g++) {
		ram_t d;
		ram_make(&d, &geoms[g]);
		msfs_io_t io = ram_io(&d);
		msfs_vol_t v;
		CHECK(msfs_mount(&v, &io) == MSFS_OK);
		for (int i = 0; i < 2; i++) {
			CHECK(put_file(&v, a[i], 0, (const uint8_t *)"first", 5) == MSFS_OK);
			CHECK(put_file(&v, b[i], 0, (const uint8_t *)"2nd", 3) == MSFS_OK);
			CHECK(file_is(&v, a[i], (const uint8_t *)"first", 5));
			CHECK(file_is(&v, b[i], (const uint8_t *)"2nd", 3));
		}
		CHECK(dir_count(&v, "/", NULL) == 4);
		/* the folds that are in the table still find one file */
		CHECK(put_file(&v, "/\xC3\xA9t\xC3\xA9 \xD0\xB6.sav", 0, (const uint8_t *)"one", 3) == MSFS_OK);
		CHECK(file_is(&v, "/\xC3\x89T\xC3\x89 \xD0\x96.SAV", (const uint8_t *)"one", 3));
		msfs_unmount(&v);
		ram_free(&d);
	}
	CHECK(msfs_fat_upcase(0x0131) == 0x0131 && msfs_fat_upcase(0x017F) == 0x017F && msfs_fat_upcase('i') == 'I');
}

/* Every code unit against the up-case table mkfs.exfat wrote (host: a volume of check's image folder). */
void model_check_upcase_table(const uint8_t *img)
{
	uint32_t heap = msfs_rd32(img + 88), root = msfs_rd32(img + 96), cs = 512u << img[109], folds = 0, bad = 0;
	const uint8_t *r = img + (size_t)heap * 512u + (size_t)(root - 2u) * cs;
	static uint16_t up[65536];
	for (uint32_t c = 0; c < 65536u; c++) up[c] = (uint16_t)c;
	for (int i = 0; i < 16; i++, r += 32) {
		if (r[0] != 0x82) continue;
		const uint8_t *t = img + (size_t)heap * 512u + (size_t)(msfs_rd32(r + 20) - 2u) * cs;
		uint32_t n = msfs_rd32(r + 24) / 2u, cp = 0;
		for (uint32_t k = 0; k < n && cp < 65536u; k++) {
			uint16_t w = msfs_rd16(t + k * 2u);
			if (w == 0xFFFFu && k + 1u < n) cp += msfs_rd16(t + ++k * 2u);
			else up[cp++] = w;
		}
	}
	for (uint32_t c = 0; c < 65536u; c++) {
		folds += up[c] != c;
		bad += msfs_fat_upcase((uint16_t)c) != up[c];
	}
	CHECK(folds > 800u);
	CHECK_EQ_U32(bad, 0);
}

/* A folder entry of length 0, as some systems leave one, put into the root by hand. */
static void plant_empty_dir(ram_t *d, const char *name)
{
	uint32_t heap = msfs_rd32(d->m + 88), root = msfs_rd32(d->m + 96), cs = 512u << d->m[109];
	uint8_t *e = d->m + (size_t)heap * 512u + (size_t)(root - 2u) * cs;
	while (e[0]) e += 32;
	uint32_t n = (uint32_t)strlen(name);
	uint16_t h = 0, c = 0;
	CHECK(n <= 15u);
	e[0] = 0x85; e[1] = 2; msfs_wr16(e + 4, MSFS_ATTR_DIR);
	for (int o = 8; o < 20; o += 4) msfs_wr32(e + o, 0x5C210000u);
	e[32] = 0xC0; e[33] = 1; e[35] = (uint8_t)n; e[64] = 0xC1;
	for (uint32_t i = 0; i < n; i++) {
		uint16_t u = msfs_fat_upcase((uint8_t)name[i]);
		msfs_wr16(e + 66 + i * 2u, (uint8_t)name[i]);
		h = msfs_exfat_csum16_byte(msfs_exfat_csum16_byte(h, (uint8_t)u), (uint8_t)(u >> 8));
	}
	msfs_wr16(e + 36, h);
	for (uint32_t i = 0; i < 96u; i++)
		if (i != 2u && i != 3u) c = msfs_exfat_csum16_byte(c, e[i]);
	msfs_wr16(e + 2, c);
}

static void test_empty_dir(void)
{
	static uint8_t data[9000];
	for (unsigned i = 0; i < sizeof data; i++) data[i] = (uint8_t)(i * 7u + 3u);
	for (unsigned g = 0; g < NGEOM; g++) {
		if (geoms[g].bits) continue;
		ram_t d;
		ram_make(&d, &geoms[g]);
		plant_empty_dir(&d, "GAMES"); plant_empty_dir(&d, "Gone"); plant_empty_dir(&d, "Two"); plant_empty_dir(&d, "Into");
		msfs_io_t io = ram_io(&d);
		msfs_vol_t v;
		msfs_stat_t st;
		CHECK(msfs_mount(&v, &io) == MSFS_OK);
		CHECK(msfs_stat(&v, "/games", &st) == MSFS_OK && st.is_dir && st.size == 0);
		CHECK(dir_count(&v, "/", "GAMES") == 1 && dir_count(&v, "/GAMES", NULL) == 0);
		CHECK(msfs_mkdir(&v, "/GAMES") == MSFS_ERR_EXIST);
		CHECK(msfs_stat(&v, "/GAMES/x.nds", &st) == MSFS_ERR_NOENT);
		CHECK(msfs_rename(&v, "/GAMES", "/GAMES/in") == MSFS_ERR_DENIED);      /* never into itself */
		CHECK(dir_count(&v, "/", NULL) == 4);
		/* its first entry gives it its first cluster; then past one cluster */
		char p[64];
		unsigned many = (512u << geoms[g].spc) / 96u + 3u;
		if (many > 60u) many = 60u;
		for (unsigned i = 0; i < many; i++) {
			snprintf(p, sizeof p, "/GAMES/file%02u.bin", i);
			CHECK(put_file(&v, p, i & 1u ? MSFS_O_DEFER_CREATE : 0u, data, 100u + i) == MSFS_OK);
		}
		CHECK(dir_count(&v, "/GAMES", NULL) == (int)many && dir_count(&v, "/", NULL) == 4);
		/* two files opened while the folder had no cluster, both made afterwards */
		msfs_file_t a, b;
		size_t put;
		CHECK(msfs_open(&v, &a, "/Two/a.bin", MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_DEFER_CREATE) == MSFS_OK);
		CHECK(msfs_open(&v, &b, "/Two/b.bin", MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_DEFER_CREATE) == MSFS_OK);
		CHECK(msfs_write(&a, data, 5000, &put) == MSFS_OK && msfs_write(&b, data + 9, 6000, &put) == MSFS_OK);
		CHECK(msfs_close(&a) == MSFS_OK && msfs_close(&b) == MSFS_OK);
		CHECK(file_is(&v, "/Two/a.bin", data, 5000) && file_is(&v, "/Two/b.bin", data + 9, 6000));
		CHECK(dir_count(&v, "/Two", NULL) == 2);
		CHECK(msfs_rename(&v, "/Two/a.bin", "/Into/moved.bin") == MSFS_OK && file_is(&v, "/Into/moved.bin", data, 5000));
		CHECK(msfs_unlink(&v, "/Gone") == MSFS_OK && dir_count(&v, "/", NULL) == 3);
		CHECK(msfs_vol_sync(&v) == MSFS_OK);
		msfs_unmount(&v);
		CHECK(d.oob == 0);
		snprintf(p, sizeof p, "emptydir_%s", geoms[g].name);
		ram_save(&d, p);
		ram_free(&d);
	}
}

/* Opening in a folder that is not there: nothing but the sector buffer may be freed (built with
 * -Werror=jump-misses-init as well: no path may reach the exit past an initialiser). */
static void test_open_missing_folder(void)
{
	ram_t d;
	ram_make(&d, &geoms[1]);
	msfs_io_t io = ram_io(&d);
	msfs_vol_t v;
	CHECK(msfs_mount(&v, &io) == MSFS_OK);
	for (int i = 0; i < 4; i++) {
		static const unsigned fl[] = { MSFS_O_READ, MSFS_O_READ | MSFS_O_WRITE, MSFS_O_WRITE | MSFS_O_CREATE,
		                               MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_DEFER_CREATE };
		msfs_file_t f;
		volatile uint8_t dirt[2048];
		for (unsigned k = 0; k < sizeof dirt; k++) dirt[k] = 0x41;
		CHECK(msfs_open(&v, &f, "/nodir/x.nds", fl[i]) == MSFS_ERR_NO_PATH);
		CHECK(msfs_open(&v, &f, "/", fl[i]) == MSFS_ERR_ISDIR);
	}
	msfs_unmount(&v);
	ram_free(&d);
}

/* ---- random operations against a model ---- */

#define NE 24
typedef struct { int used, isdir; char path[200]; uint8_t *d; uint32_t n; } ent_t;
static ent_t E[NE];

static const char *const stems[] = { "save.sav.tns", "A", "Pok\xC3\xA9mon (France).nds", "\xE3\x83\x9D\xE3\x82\xB1.nds", "LONGNA~1",
	"a long file name that needs several entries on the drive.st", "x.tmp", "FILE.TXT", "mixed.Case", "thirteen chars" };

static int low(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int same(const char *a, const char *b) { while (*a && low(*a) == low(*b)) a++, b++; return !*a && !*b; }
static int under(const char *p, const char *dir)
{
	while (*dir && low(*p) == low(*dir)) p++, dir++;
	return !*dir && *p == '/';
}
static int find(const char *p) { for (int i = 0; i < NE; i++) if (E[i].used && same(E[i].path, p)) return i; return -1; }
static int room(void) { for (int i = 0; i < NE; i++) if (!E[i].used) return i; return -1; }
static int pick(int isdir)
{
	int r = -1;
	uint32_t n = 0;
	for (int i = 0; i < NE; i++) if (E[i].used && E[i].isdir == isdir && rn(++n) == 0) r = i;
	return r;
}
static void new_path(char *o)
{
	int d = rn(3) ? pick(1) : -1;
	if (d >= 0 && strlen(E[d].path) > 90) d = -1;
	snprintf(o, 200, "%s/%s%u", d >= 0 ? E[d].path : "", stems[rn(10)], (unsigned)rn(40));
}
static void drop(int i) { free(E[i].d); memset(&E[i], 0, sizeof E[i]); }

static int verify_all(msfs_vol_t *v)
{
	int bad = 0, want = 0, seen = 0;
	for (int i = 0; i < NE; i++) {
		if (!E[i].used) continue;
		want++;
		if (E[i].isdir) {
			int n = dir_count(v, E[i].path, NULL);
			bad += n < 0;
			seen += n;
		} else
			bad += !file_is(v, E[i].path, E[i].d, E[i].n);
	}
	seen += dir_count(v, "/", NULL);
	for (int i = 0; i < NE; i++) {                    /* (each folder listed, then its names looked for: the index) */
		char p[200];
		msfs_stat_t st;
		if (!E[i].used || rn(2)) continue;
		strcpy(p, E[i].path);
		char *name = strrchr(p, '/');
		*name = 0;
		(void)dir_count(v, *p ? p : "/", NULL);
		*name = '/';
		for (char *q = name; *q; q++) if (*q >= 'a' && *q <= 'z' && rn(2)) *q = (char)(*q - 32);
		bad += msfs_stat(v, p, &st) != MSFS_OK || st.is_dir != E[i].isdir || (!st.is_dir && st.size != E[i].n) ||
		       strcmp(st.name, strrchr(E[i].path, '/') + 1);
		*name = 0;
		strcat(p, "/not there at all");
		bad += msfs_stat(v, p, &st) != MSFS_ERR_NOENT;
	}
	return bad + (seen != want);
}

typedef struct { msfs_file_t f; uint8_t *d; uint32_t n, cap; char path[200]; int i, open, full; unsigned fl; } wr_t;

static int wr_open(msfs_vol_t *v, wr_t *w, int avoid)
{
	memset(w, 0, sizeof *w);
	int i = rn(3) ? pick(0) : -1;
	if (i >= 0) strcpy(w->path, E[i].path);
	else {
		new_path(w->path);
		i = find(w->path);
		if (i >= 0 && E[i].isdir) return 0;
	}
	if (i >= 0 && i == avoid) return 0;
	int fresh = i < 0;
	if (fresh && (i = room()) < 0) return 0;
	if (fresh && i == avoid) return 0;
	w->fl = MSFS_O_READ | MSFS_O_WRITE | MSFS_O_CREATE | (rn(3) ? 0u : MSFS_O_TRUNC) | (rn(2) ? MSFS_O_DEFER_CREATE : 0u) |
	        (rn(5) ? 0u : MSFS_O_APPEND) | (rn(4) ? 0u : MSFS_O_NO_FSINFO) | (rn(3) ? 0u : MSFS_O_REPLACE);
	msfs_err_t rc = msfs_open(v, &w->f, w->path, w->fl);
	if (rc == MSFS_ERR_FULL && fresh) return 0;
	CHECK(rc == MSFS_OK);
	if (rc != MSFS_OK) return 0;
	w->cap = 400000u;
	w->d = malloc(w->cap);
	if (!fresh && !(w->fl & (MSFS_O_TRUNC | MSFS_O_REPLACE))) memcpy(w->d, E[i].d, w->n = E[i].n);
	if (fresh) { E[i].used = 1; E[i].isdir = 0; strcpy(E[i].path, w->path); E[i].d = NULL; E[i].n = 0xFFFFFFFFu; }   /* (held) */
	w->i = i;
	w->open = 1;
	return 1;
}

static int wr_step(wr_t *w)
{
	static uint8_t buf[70000], back[9000];
	size_t g = 0;
	int bad = 0;
	uint32_t o = rn(10);
	if (w->full) return 0;
	if (o < 7) {
		uint32_t n = rn(3) ? 1u + rn(3000) : 1u + rn(sizeof buf);
		if (!rn(4)) n = (1u + rn(20)) * 512u;
		if (!(w->fl & MSFS_O_APPEND) && !rn(3)) bad += msfs_seek(&w->f, rn(w->n + 1u)) != MSFS_OK;
		uint32_t at = (w->fl & MSFS_O_APPEND) ? w->n : (uint32_t)msfs_tell(&w->f);
		if (at + n > w->cap) return bad;
		for (uint32_t k = 0; k < n; k++) buf[k] = (uint8_t)(k * 13u + rng_state);
		msfs_err_t rc = msfs_write(&w->f, buf, n, &g);
		bad += rc != MSFS_OK && rc != MSFS_ERR_FULL;
		bad += rc == MSFS_OK && g != n;
		w->full = rc != MSFS_OK;
		memcpy(w->d + at, buf, g);
		if (at + g > w->n) w->n = at + (uint32_t)g;
	} else if (o == 7) {
		uint32_t at = rn(w->n + 1u);
		bad += msfs_seek(&w->f, at) != MSFS_OK || msfs_truncate(&w->f) != MSFS_OK;
		w->n = at;
	} else if (o == 8 && w->n) {
		uint32_t at = rn(w->n), n = 1u + rn(sizeof back);
		if (n > w->n - at) n = w->n - at;
		bad += msfs_seek(&w->f, at) != MSFS_OK || msfs_read(&w->f, back, n, &g) != MSFS_OK || g != n ||
		       memcmp(back, w->d + at, n) != 0;
	} else if (o == 9) {
		msfs_err_t rc = msfs_file_sync(&w->f);
		if (rc == MSFS_ERR_FULL) w->full = 1;
		else bad += rc != MSFS_OK;
	}
	return bad;
}

static int wr_close(msfs_vol_t *v, wr_t *w)
{
	int held = E[w->i].n == 0xFFFFFFFFu, bad = 0;
	if (!rn(8) && w->f.defer_create) {     /* given up before its entry was made: as if never opened */
		bad += msfs_seek(&w->f, 0) != MSFS_OK || msfs_truncate(&w->f) != MSFS_OK;
		msfs_close_discard(&w->f);
		free(w->d);
		if (held) drop(w->i);
		return bad;
	}
	msfs_err_t rc = msfs_close(&w->f);
	if (rc == MSFS_ERR_FULL && held) { drop(w->i); free(w->d); return 0; }    /* (no room for its folder entry) */
	bad += rc != MSFS_OK;
	free(E[w->i].d);
	E[w->i].d = w->d;
	E[w->i].n = w->n;
	(void)v;
	return bad;
}

static int one_op(ram_t *d, msfs_vol_t *v)
{
	char p[200];
	uint32_t o = rn(100);
	msfs_err_t rc;
	if (o < 50) {                          /* one file written, or two by turns */
		wr_t a, b;
		int bad = 0, two;
		if (!wr_open(v, &a, -1)) return 0;
		two = !rn(3) && wr_open(v, &b, a.i);
		for (uint32_t k = 2u + rn(6); k; k--) {
			bad += wr_step(&a);
			if (two) bad += wr_step(&b);
			if (!rn(6)) {                  /* something else of the folder's meanwhile */
				new_path(p);
				int s = room();
				if (find(p) < 0 && s >= 0 && (rc = msfs_mkdir(v, p)) != MSFS_ERR_FULL) {
					bad += rc != MSFS_OK;
					E[s].used = E[s].isdir = 1;
					strcpy(E[s].path, p);
				}
			}
		}
		bad += wr_close(v, &a);
		if (two) bad += wr_close(v, &b);
		return bad;
	}
	if (o < 65) {
		int i = pick(0);
		if (i < 0) return 0;
		rc = msfs_unlink(v, E[i].path);
		drop(i);
		return rc != MSFS_OK;
	}
	if (o < 73) {
		new_path(p);
		int i = find(p), s = room();
		if (s < 0) return 0;
		rc = msfs_mkdir(v, p);
		if (i >= 0) return rc != MSFS_ERR_EXIST;
		if (rc == MSFS_ERR_FULL) return 0;
		E[s].used = E[s].isdir = 1;
		strcpy(E[s].path, p);
		return rc != MSFS_OK;
	}
	if (o < 77) {
		int i = pick(1), kids = 0;
		if (i < 0) return 0;
		for (int j = 0; j < NE; j++) kids += E[j].used && under(E[j].path, E[i].path);
		rc = msfs_unlink(v, E[i].path);
		if (kids) return rc != MSFS_ERR_NOTEMPTY;
		drop(i);
		return rc != MSFS_OK;
	}
	if (o < 88) {
		int isdir = !rn(4), i = pick(isdir);
		if (i < 0) return 0;
		if (!rn(6)) {
			strcpy(p, E[i].path);
			for (char *q = strrchr(p, '/') + 1; *q; q++) if (*q >= 'a' && *q <= 'z' && rn(2)) *q = (char)(*q - 32);
		} else
			new_path(p);
		if (isdir && under(p, E[i].path)) return msfs_rename(v, E[i].path, p) == MSFS_OK;
		for (int k = 0; isdir && k < NE; k++)
			if (E[k].used && under(E[k].path, E[i].path) && strlen(p) + strlen(E[k].path) > 195) return 0;
		int j = find(p);
		rc = msfs_rename(v, E[i].path, p);
		if (j >= 0 && j != i) return rc != MSFS_ERR_EXIST;
		if (rc == MSFS_ERR_FULL) return 0;
		size_t ol = strlen(E[i].path);
		for (int k = 0; isdir && k < NE; k++)
			if (E[k].used && k != i && under(E[k].path, E[i].path)) {
				char t[420];
				snprintf(t, sizeof t, "%s%s", p, E[k].path + ol);
				strcpy(E[k].path, t);
			}
		strcpy(E[i].path, p);
		return rc != MSFS_OK;
	}
	if (o < 96) {
		int i = pick(0), j = pick(0);
		if (i < 0 || i == j) return 0;
		rc = msfs_replace(v, E[i].path, E[j].path);
		free(E[j].d);
		E[j].d = E[i].d;
		E[j].n = E[i].n;
		memset(&E[i], 0, sizeof E[i]);
		return rc != MSFS_OK;
	}
	msfs_io_t io = ram_io(d);
	rc = msfs_vol_sync(v);
	msfs_unmount(v);
	return rc != MSFS_OK || msfs_mount(v, &io) != MSFS_OK;
}

static void test_model(void)
{
#ifdef __arm__
	const unsigned rounds = 1, ops = 60;
#else
	const unsigned rounds = 12, ops = 220;
#endif
	unsigned total = 0;
	for (unsigned g = 0; g < NGEOM; g++) {
		for (unsigned r = 0; r < rounds; r++) {
			ram_t d;
			msfs_vol_t v;
			int bad = 0;
			unsigned k;
			ram_make(&d, &geoms[g]);
			rng_state = 2463534242u + r * 977u + g * 65537u;
			msfs_io_t io = ram_io(&d);
			CHECK(msfs_mount(&v, &io) == MSFS_OK);
			for (k = 0; k < ops && !bad; k++) {
				bad = one_op(&d, &v);
				if (k % 20u == 19u) bad += verify_all(&v);
			}
			if (bad) printf("  model: %s round %u: wrong after operation %u\n", geoms[g].name, r, k);
			CHECK_EQ_U32((uint32_t)bad, 0);
			total += k;
			msfs_vol_info_t was, now;
			CHECK(msfs_vol_sync(&v) == MSFS_OK);
			CHECK(msfs_statvfs(&v, &was) == MSFS_OK);
			v.free_clusters = 0xFFFFFFFFu;                 /* counted again: the running count was right */
			CHECK(msfs_statvfs(&v, &now) == MSFS_OK && was.free_clusters == now.free_clusters);
			msfs_unmount(&v);
			CHECK(msfs_mount(&v, &io) == MSFS_OK && verify_all(&v) == 0);
			msfs_unmount(&v);
			CHECK(d.oob == 0);
			if (r < 3u) {
				char n[64];
				snprintf(n, sizeof n, "%s_%u", geoms[g].name, r);
				ram_save(&d, n);
			}
			for (int i = 0; i < NE; i++) drop(i);
			ram_free(&d);
		}
	}
	printf("  model: %u random operations on %u volumes\n", total, (unsigned)(NGEOM * rounds));
}

/* ---- a file replaced (MSFS_O_REPLACE), the power cut after every sector ----
 * Once as written up to there, and with the sectors since the drive's last SYNC kept or lost at random, as its own cache
 * may: in both the name is the old file or the new one, whole, before anything is repaired; the other files are as they
 * were; and the volume takes the same writes again. */
static void test_replace_cuts(void)
{
#ifdef __arm__
	const unsigned scenarios = 2, shuffles = 1;
#else
	const unsigned scenarios = 24, shuffles = 4;
#endif
	static const char *const names[] = { "/SAVE.SAV", "/save game with a long name.sav.tns", "/d/save.sav.tns", "/d/Pok\xC3\xA9mon Platine (France).st0.tns" };
	unsigned cuts = 0, olds = 0, news = 0, bad = 0, made = 0;
	static uint8_t pad[3000], old[9000], new_[40000];
	for (unsigned g = 0; g < NGEOM; g++) {
		ram_t clean;
		ram_make(&clean, &geoms[g]);
		size_t vol_bytes = (size_t)clean.secs * 512u;
		uint8_t *snap = malloc(vol_bytes);
		CHECK(snap != NULL);
		for (unsigned sc = 0; snap && sc < scenarios; sc++) {
			ram_t d = clean;
			msfs_vol_t v;
			char p[80];
			d.m = malloc(vol_bytes);
			CHECK(d.m != NULL);
			if (!d.m) break;
			memcpy(d.m, clean.m, vol_bytes);
			rng_state = 88675123u + sc * 7919u + g * 104729u;
			for (unsigned i = 0; i < sizeof pad; i++) pad[i] = (uint8_t)rnd();
			for (unsigned i = 0; i < sizeof old; i++) old[i] = (uint8_t)rnd();
			for (unsigned i = 0; i < sizeof new_; i++) new_[i] = (uint8_t)rnd();
			const char *name = names[sc & 3u];
			msfs_io_t io = ram_io(&d);
			CHECK(msfs_mount(&v, &io) == MSFS_OK);
			CHECK(msfs_mkdir(&v, "/d") == MSFS_OK);
			unsigned pads = rn(18), had = rn(5) != 0;
			uint32_t on = 1u + rn(sizeof old), nn = rn(6) ? 1u + rn(rn(2) ? sizeof new_ : 2000u) : 0u;
			for (unsigned i = 0; i < pads; i++) {      /* (the entry anywhere in a sector; holes between the clusters) */
				snprintf(p, sizeof p, "%s/pad%02u%s", sc & 2u ? "/d" : "", i, i & 1u ? " with a long name.bin" : "");
				CHECK(put_file(&v, p, 0, pad, rn(sizeof pad)) == MSFS_OK);
			}
			if (had) CHECK(put_file(&v, name, 0, old, on) == MSFS_OK);
			CHECK(put_file(&v, "/other.bin", 0, pad, sizeof pad) == MSFS_OK);
			for (unsigned i = 0; i < pads; i += 3u) {
				snprintf(p, sizeof p, "%s/pad%02u%s", sc & 2u ? "/d" : "", i, i & 1u ? " with a long name.bin" : "");
				CHECK(msfs_unlink(&v, p) == MSFS_OK);
			}
			CHECK(msfs_vol_sync(&v) == MSFS_OK);
			memcpy(snap, d.m, vol_bytes);
			d.log = 1;
			d.epoch = d.ln = 0;
			CHECK(put_file(&v, name, MSFS_O_REPLACE, new_, nn) == MSFS_OK);
			CHECK(msfs_vol_sync(&v) == MSFS_OK);
			d.log = 0;
			msfs_unmount(&v);
			for (uint32_t k = 0; k <= d.ln; k++) {
				for (unsigned s = 0; s <= shuffles; s++) {
					/* all of the epochs synced before sector k; of its own, in order or any of them */
					uint32_t open_epoch = k ? d.lepoch[k - 1u] : 0u;
					memcpy(d.m, snap, vol_bytes);
					for (uint32_t i = 0; i < k; i++)
						if (d.lepoch[i] < open_epoch || s == 0 || rn(2))
							memcpy(d.m + (size_t)d.llba[i] * 512u, d.ldat + (size_t)i * 512u, 512);
					cuts++;
					int ok = msfs_mount(&v, &io) == MSFS_OK;
					msfs_stat_t st;
					int is_new = ok && file_is(&v, name, new_, nn);
					int is_old = ok && !is_new && (had ? file_is(&v, name, old, on) : msfs_stat(&v, name, &st) == MSFS_ERR_NOENT);
					olds += is_old;
					news += is_new;
					ok = ok && is_old + is_new == 1 && file_is(&v, "/other.bin", pad, sizeof pad);
					if (k == d.ln && s == 0) ok = ok && is_new;
					/* written again, twice: clusters freed under a name would show */
					ok = ok && put_file(&v, name, MSFS_O_REPLACE, old, on) == MSFS_OK && file_is(&v, name, old, on) &&
					     put_file(&v, name, MSFS_O_REPLACE, new_, nn) == MSFS_OK && file_is(&v, name, new_, nn) &&
					     file_is(&v, "/other.bin", pad, sizeof pad);
					msfs_unmount(&v);
					if (!ok && bad++ < 5u)
						printf("  cut: %s scenario %u, sector %u of %u, shuffle %u: old %d new %d (had %u, %u -> %u bytes, %u pads)\n",
						       geoms[g].name, sc, (unsigned)k, (unsigned)d.ln, s, is_old, is_new, had, (unsigned)on, (unsigned)nn, pads);
				}
			}
			made++;
			CHECK(d.oob == 0);
			ram_free(&d);
		}
		free(snap);
		ram_free(&clean);
	}
	printf("  replace: %u files, %u cuts: the old one %u times, the new one %u, anything else %u\n", made, cuts, olds, news, bad);
	CHECK_EQ_U32(bad, 0);
	CHECK(olds > 0 && news > 0);
}

/* The one place of a file's 0x85 entry in an exFAT image, its name 15 letters or fewer; 0: none */
static size_t find_set(const ram_t *d, const char *name)
{
	size_t n = strlen(name), end = (size_t)d->secs * 512u;
	for (size_t o = (size_t)msfs_rd32(d->m + 88) * 512u; o + 96u <= end; o += 32u) {
		const uint8_t *e = d->m + o;
		size_t i = 0;
		if (e[0] != 0x85 || e[1] != 2 || e[32] != 0xC0 || e[35] != n || e[64] != 0xC1) continue;
		while (i < n && msfs_rd16(e + 66 + i * 2u) == (uint8_t)name[i]) i++;
		if (i == n) return o;
	}
	return 0;
}

/* A file renamed, or put in another's place (also one whose entry another system made across two sectors), cut after every
 * sector and with any of the sectors since the last SYNC lost: a whole file stays under one of the two names. */
static void test_rename_cuts(void)
{
#ifdef __arm__
	const unsigned scenarios = 2, shuffles = 2;
#else
	const unsigned scenarios = 14, shuffles = 8;
#endif
	static uint8_t pad[2000], one[5000], two[7000];
	unsigned cuts = 0, bad = 0, across = 0;
	for (unsigned i = 0; i < sizeof pad; i++) pad[i] = (uint8_t)(i * 3u);
	for (unsigned i = 0; i < sizeof one; i++) one[i] = (uint8_t)(i * 5u + 1u);
	for (unsigned i = 0; i < sizeof two; i++) two[i] = (uint8_t)(i * 11u + 2u);
	for (unsigned g = 0; g < NGEOM; g++) {
		for (unsigned sc = 0; sc < scenarios * 2u; sc++) {
			ram_t d;
			msfs_vol_t v;
			char p[64];
			int over = sc & 1u;               /* 0: renamed; 1: in the place of an old file */
			ram_make(&d, &geoms[g]);
			size_t vol_bytes = (size_t)d.secs * 512u;
			uint8_t *snap = malloc(vol_bytes);
			msfs_io_t io = ram_io(&d);
			rng_state = 521288629u + sc * 7919u + g * 104729u;
			CHECK(snap && msfs_mount(&v, &io) == MSFS_OK && msfs_mkdir(&v, "/d") == MSFS_OK);
			if (over) CHECK(put_file(&v, "/d/game.sav", 0, one, sizeof one) == MSFS_OK);
			for (unsigned i = 0; i < sc / 2u + 3u; i++) {
				snprintf(p, sizeof p, "/d/other %02u%s", i, i & 1u ? " with a long name" : "");
				CHECK(put_file(&v, p, 0, pad, 1u + rn(sizeof pad)) == MSFS_OK);
			}
			CHECK(put_file(&v, "/d/game.sav.tmp", 0, two, sizeof two) == MSFS_OK && msfs_vol_sync(&v) == MSFS_OK);
			msfs_unmount(&v);
			if (over && !geoms[g].bits) {
				/* the old file's set moved to start in its sector's last slot, those it lands on marked unused */
				size_t from = find_set(&d, "game.sav"), to = (from & ~(size_t)511u) + 480u;
				uint8_t set[96];
				int room_there = from && geoms[g].spc > 0;
				for (size_t o = to; room_there && o < to + 96u; o += 32u) {
					/* (sets in the way: other files of no interest, deleted whole) */
					size_t s = o;
					while (d.m[s] >= 0xC0u) s -= 32u;
					if (d.m[s] == 0x85u && s != from) {
						uint32_t n = d.m[s + 1];
						if (find_set(&d, "game.sav.tmp") == s) room_there = 0;
						for (uint32_t k = 0; room_there && k <= n; k++) d.m[s + k * 32u] &= 0x7Fu;
					}
				}
				if (room_there) {
					memcpy(set, d.m + from, 96);
					for (int k = 0; k < 3; k++) d.m[from + (size_t)k * 32u] &= 0x7Fu;
					for (size_t o = from; o < to; o += 32u) if (!d.m[o]) d.m[o] = 0x05;
					memcpy(d.m + to, set, 96);
					across++;
				}
			}
			memcpy(snap, d.m, vol_bytes);
			CHECK(msfs_mount(&v, &io) == MSFS_OK);
			d.log = 1;
			d.epoch = d.ln = 0;
			CHECK((over ? msfs_replace(&v, "/d/game.sav.tmp", "/d/game.sav") : msfs_rename(&v, "/d/game.sav.tmp", "/d/game.sav")) == MSFS_OK);
			CHECK(msfs_vol_sync(&v) == MSFS_OK && file_is(&v, "/d/game.sav", two, sizeof two));
			d.log = 0;
			msfs_unmount(&v);
			for (uint32_t k = 0; k <= d.ln; k++) {
				for (unsigned s = 0; s <= shuffles; s++) {
					uint32_t open_epoch = k ? d.lepoch[k - 1u] : 0u;
					memcpy(d.m, snap, vol_bytes);
					for (uint32_t i = 0; i < k; i++)
						if (d.lepoch[i] < open_epoch || s == 0 || rn(2))
							memcpy(d.m + (size_t)d.llba[i] * 512u, d.ldat + (size_t)i * 512u, 512);
					cuts++;
					int ok = msfs_mount(&v, &io) == MSFS_OK &&
					         (file_is(&v, "/d/game.sav", two, sizeof two) || file_is(&v, "/d/game.sav.tmp", two, sizeof two));
					msfs_unmount(&v);
					if (!ok && bad++ < 5u)
						printf("  rename: %s scenario %u, sector %u of %u, shuffle %u: under neither name\n", geoms[g].name, sc, (unsigned)k, (unsigned)d.ln, s);
				}
			}
			free(snap);
			ram_free(&d);
		}
	}
	printf("  rename: %u cuts, %u of entries across two sectors, the file gone %u times\n", cuts, across, bad);
	CHECK_EQ_U32(bad, 0);
#ifndef __arm__
	CHECK(across > 0);                               /* (the few volumes of the ARM run have none) */
#endif
}

/* The same replacement on a drive without one free cluster, in a folder without room for an entry more: refused, and the
 * old file is still there. (It was deleted before room for the new entry was looked for.) */
static void test_replace_when_full(void)
{
	static uint8_t one[700], two[900], fill_[4096];
	memset(one, 1, sizeof one); memset(two, 2, sizeof two);
	ram_t d;
	msfs_vol_t v;
	msfs_file_t f;
	msfs_stat_t st;
	char p[40];
	size_t put;
	ram_mkexfat(&d, 1u, 400u, 0);                    /* 1 KB clusters: 32 slots, 16 to a sector */
	msfs_io_t io = ram_io(&d);
	CHECK(msfs_mount(&v, &io) == MSFS_OK && msfs_mkdir(&v, "/d") == MSFS_OK);
	for (int i = 0; i < 5; i++) {                    /* slots 0 to 14 */
		snprintf(p, sizeof p, "/d/a%d", i);
		CHECK(put_file(&v, p, 0, NULL, 0) == MSFS_OK);
	}
	CHECK(put_file(&v, "/d/game.sav", 0, one, sizeof one) == MSFS_OK && msfs_vol_sync(&v) == MSFS_OK);
	msfs_unmount(&v);
	size_t at = find_set(&d, "game.sav");
	CHECK(at != 0 && (at & 511u) == 0 && d.m[at - 32u] == 0x05);
	memmove(d.m + at - 32u, d.m + at, 96);           /* slots 15 to 17, as another system may place them */
	memset(d.m + at + 64u, 0, 32);
	CHECK(msfs_mount(&v, &io) == MSFS_OK);
	for (int i = 0; i < 4; i++) {                    /* slots 18 to 29 */
		snprintf(p, sizeof p, "/d/b%d", i);
		CHECK(put_file(&v, p, 0, NULL, 0) == MSFS_OK);
	}
	CHECK(put_file(&v, "/new.tmp", 0, two, sizeof two) == MSFS_OK);
	CHECK(msfs_open(&v, &f, "/fill", MSFS_O_WRITE | MSFS_O_CREATE) == MSFS_OK);
	while (msfs_write(&f, fill_, sizeof fill_, &put) == MSFS_OK) ;
	CHECK(msfs_close(&f) == MSFS_OK);
	CHECK(msfs_open(&v, &f, "/d/game.sav", MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_REPLACE) == MSFS_ERR_NOT_ATOMIC);
	CHECK(msfs_replace(&v, "/new.tmp", "/d/game.sav") == MSFS_ERR_FULL);
	CHECK(file_is(&v, "/d/game.sav", one, sizeof one) && file_is(&v, "/new.tmp", two, sizeof two));
	CHECK(msfs_unlink(&v, "/fill") == MSFS_OK);      /* with room it goes */
	CHECK(msfs_replace(&v, "/new.tmp", "/d/game.sav") == MSFS_OK);
	CHECK(file_is(&v, "/d/game.sav", two, sizeof two) && msfs_stat(&v, "/new.tmp", &st) == MSFS_ERR_NOENT);
	CHECK(dir_count(&v, "/d", NULL) == 10 && msfs_vol_sync(&v) == MSFS_OK);
	msfs_unmount(&v);
	ram_save(&d, "full_exfat");
	ram_free(&d);
}

/* A read through MSFS_O_LAZY that the drive fails at any point, tried again on the same handle: the right bytes. (The part
 * of the chain followed before the failure was kept, and added once more by the next try.) */
static void test_lazy_read_again(void)
{
	static uint8_t a[90000], b[90000];
	for (unsigned i = 0; i < sizeof a; i++) a[i] = (uint8_t)(i * 2654435761u >> 24);
	for (unsigned g = 0; g < NGEOM; g++) {
		ram_t d;
		msfs_vol_t v;
		msfs_file_t f;
		size_t n;
		ram_make(&d, &geoms[g]);
		msfs_io_t io = ram_io(&d);
		CHECK(msfs_mount(&v, &io) == MSFS_OK);
		/* in six pieces across the volume, so that its chain takes several reads of the FAT */
		CHECK(msfs_open(&v, &f, "/a", MSFS_O_WRITE | MSFS_O_CREATE) == MSFS_OK);
		for (uint32_t at = 0, i = 0; at < sizeof a; at += 15000u, i++) {
			char p[16];
			v.alloc_hint = 20u + i * (v.cluster_count / 7u);
			CHECK(msfs_write(&f, a + at, 15000, &n) == MSFS_OK && msfs_file_sync(&f) == MSFS_OK);
			snprintf(p, sizeof p, "/h%u", (unsigned)i);       /* (the cluster after the piece taken) */
			v.alloc_hint = f.last_cluster + 1u;
			CHECK(put_file(&v, p, 0, a, 1) == MSFS_OK);
		}
		CHECK((f.extent_count >= 4u || v.cluster_size > 4096u) && msfs_close(&f) == MSFS_OK);
		for (int k = 1; k < 12; k++) {
			CHECK(msfs_open(&v, &f, "/a", MSFS_O_READ | MSFS_O_LAZY) == MSFS_OK);
			d.fail_read = k;
			msfs_err_t rc = msfs_read(&f, b, sizeof b, &n);
			d.fail_read = 0;
			memset(b, 0, sizeof b);
			CHECK(rc == MSFS_OK || rc == MSFS_ERR_IO);
			CHECK(msfs_seek(&f, 0) == MSFS_OK && msfs_read(&f, b, sizeof b, &n) == MSFS_OK && n == sizeof b && !memcmp(a, b, sizeof b));
			msfs_close(&f);
		}
		msfs_unmount(&v);
		ram_free(&d);
	}
}

/* A file streamed in small pieces writes its data and nothing else until it is closed, and an abort leaves the FAT as it
 * was (FAT12/16/32); the chain comes out in one piece per FAT copy. */
static void test_chain_at_close(void)
{
	static uint8_t b[32768];
	memset(b, 0x5C, sizeof b);
	for (unsigned g = 0; g < NGEOM; g++) {
		ram_t d;
		msfs_vol_t v;
		msfs_file_t f;
		msfs_vol_info_t was, now;
		size_t put;
		if (!geoms[g].bits) continue;
		ram_make(&d, &geoms[g]);
		msfs_io_t io = ram_io(&d);
		CHECK(msfs_mount(&v, &io) == MSFS_OK && msfs_statvfs(&v, &was) == MSFS_OK);
		uint32_t fat_bytes = v.fat_sectors * 512u * 2u;
		uint8_t *fat = malloc(fat_bytes);
		memcpy(fat, d.m + (size_t)v.fat_lba * 512u, fat_bytes);
		CHECK(msfs_open(&v, &f, "/stream.bin", MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_REPLACE) == MSFS_OK);
		for (int i = 0; i < 20; i++) CHECK(msfs_write(&f, b, sizeof b, &put) == MSFS_OK);
		CHECK_EQ_U32(d.writes, 20);
		CHECK(!memcmp(fat, d.m + (size_t)v.fat_lba * 512u, fat_bytes));
		CHECK(msfs_statvfs(&v, &now) == MSFS_OK && now.free_clusters == was.free_clusters - 1280u);
		CHECK(msfs_seek(&f, 0) == MSFS_OK && msfs_truncate(&f) == MSFS_OK);
		msfs_close_discard(&f);
		CHECK_EQ_U32(d.writes, 20);                              /* given up: not one write more */
		CHECK(msfs_statvfs(&v, &now) == MSFS_OK && now.free_clusters == was.free_clusters);
		/* another file made meanwhile: each gets clusters of its own */
		CHECK(msfs_open(&v, &f, "/stream.bin", MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_REPLACE) == MSFS_OK);
		CHECK(msfs_write(&f, b, sizeof b, &put) == MSFS_OK);
		CHECK(put_file(&v, "/between.bin", 0, b + 1, 5000) == MSFS_OK && msfs_mkdir(&v, "/dir") == MSFS_OK);
		CHECK(msfs_write(&f, b, sizeof b, &put) == MSFS_OK && msfs_close(&f) == MSFS_OK);
		CHECK(file_is(&v, "/between.bin", b + 1, 5000) && dir_count(&v, "/", NULL) == 3);
		msfs_stat_t st;
		CHECK(msfs_stat(&v, "/stream.bin", &st) == MSFS_OK && st.size == 2u * sizeof b);
		free(fat);
		msfs_unmount(&v);
		ram_free(&d);
	}
}

/* A file streamed past the volume's last cluster and on from its first, until nothing is free: it never gets a cluster
 * twice, its own included (the FAT shows those as free until its chain is written). */
static void test_stream_round(void)
{
	static uint8_t b[24000];
	for (unsigned g = 0; g < NGEOM; g++) {
		for (unsigned k = 0; k < 3u; k++) {
			ram_t d;
			msfs_vol_t v;
			msfs_file_t f;
			msfs_vol_info_t vi;
			uint32_t total = 0, x, bad = 0;
			size_t n = 0;
			ram_make(&d, &geoms[g]);
			msfs_io_t io = ram_io(&d);
			CHECK(msfs_mount(&v, &io) == MSFS_OK);
			for (unsigned i = 0; i < 12u; i++) {                /* (holes for it to fall into) */
				char p[16];
				snprintf(p, sizeof p, "/h%02u", i);
				CHECK(put_file(&v, p, 0, b, 3000u + i) == MSFS_OK);
			}
			for (unsigned i = 0; i < 12u; i += 2u) {
				char p[16];
				snprintf(p, sizeof p, "/h%02u", i);
				CHECK(msfs_unlink(&v, p) == MSFS_OK);
			}
			v.free_clusters = 0xFFFFFFFFu;
			CHECK(msfs_statvfs(&v, &vi) == MSFS_OK);
			uint32_t room_bytes = vi.free_clusters * vi.cluster_size;
			/* the last turn stops short of full; the others fill it, from near the end or from the middle */
			uint32_t stop = k == 2u ? room_bytes - 5u * vi.cluster_size / 2u : 0xFFFFFFFFu;
			v.alloc_hint = k == 1u ? vi.total_clusters / 2u : vi.total_clusters - 20u;
			CHECK(msfs_open(&v, &f, "/all.bin", MSFS_O_WRITE | MSFS_O_CREATE | (k ? MSFS_O_REPLACE : MSFS_O_DEFER_CREATE)) == MSFS_OK);
			msfs_err_t rc = MSFS_OK;
			while (rc == MSFS_OK && total < stop) {
				uint32_t want = stop - total < sizeof b ? stop - total : (uint32_t)sizeof b;
				for (uint32_t i = 0; i < want; i++) b[i] = (uint8_t)((total + i) * 2654435761u >> 24);
				rc = msfs_write(&f, b, want, &n);
				total += (uint32_t)n;
			}
			CHECK(rc == (k == 2u ? MSFS_OK : MSFS_ERR_FULL));
			CHECK_EQ_U32(total, k == 2u ? stop : room_bytes);
			CHECK(msfs_close(&f) == MSFS_OK);
			CHECK(msfs_vol_sync(&v) == MSFS_OK);
			msfs_unmount(&v);
			CHECK(msfs_mount(&v, &io) == MSFS_OK && msfs_open(&v, &f, "/all.bin", MSFS_O_READ) == MSFS_OK);
			CHECK_EQ_U32((uint32_t)msfs_size(&f), total);
			for (x = 0; x < total; x += (uint32_t)n) {
				if (msfs_read(&f, b, sizeof b, &n) != MSFS_OK || n == 0) { bad++; break; }
				for (uint32_t i = 0; i < n; i++) bad += b[i] != (uint8_t)((x + i) * 2654435761u >> 24);
			}
			CHECK_EQ_U32(bad, 0);
			msfs_close(&f);
			v.free_clusters = 0xFFFFFFFFu;
			CHECK(msfs_statvfs(&v, &vi) == MSFS_OK && vi.free_clusters == (k == 2u ? 2u : 0u));
			msfs_unmount(&v);
			CHECK(d.oob == 0);
			char nm[32];
			snprintf(nm, sizeof nm, "round_%s_%u", geoms[g].name, k);
			if (geoms[g].bits != 32) ram_save(&d, nm);
			ram_free(&d);
		}
	}
}

void model_run(void)
{
	test_upcase_chain();
	test_fold_apart();
	test_empty_dir();
	test_open_missing_folder();
	test_chain_at_close();
	test_stream_round();
	test_replace_cuts();
	test_rename_cuts();
	test_replace_when_full();
	test_lazy_read_again();
	test_model();
}
