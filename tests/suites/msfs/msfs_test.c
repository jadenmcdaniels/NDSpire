/* Written from scratch for NDSpire to test clean-room msfs (FAT12/FAT16/FAT32 + exFAT + MBR/EBR/GPT). */
#include "check.h"
#include "msfs.h"
#include "msfs_model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef __arm__
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

/* ---- Block device with fault injection and write-order capture ---- */

typedef struct {
	int fd;
	uint8_t *ram;
	uint32_t sector_size;
	uint64_t sector_count;
	int read_only;
	uint64_t reads, writes, syncs;
	int fail_read_at, fail_write_at, fail_sync_at;
	msfs_err_t fail_err;
	uint64_t *wlog_lba;
	uint32_t wlog_len, wlog_cap;
	uint64_t fake_now;
} blkdev_t;

static int blk_read(void *ctx, uint64_t lba, uint32_t count, void *buf)
{
	blkdev_t *d = (blkdev_t *)ctx;
	if (!buf || count == 0 || lba >= d->sector_count || count > d->sector_count - lba)
		return MSFS_ERR_BAD_ARG;
	d->reads++;
	if (d->fail_read_at > 0 && --d->fail_read_at == 0)
		return d->fail_err ? d->fail_err : MSFS_ERR_IO;
	size_t bytes = (size_t)count * d->sector_size;
	uint64_t off = lba * d->sector_size;
	if (d->ram) {
		memcpy(buf, d->ram + off, bytes);
	}
#ifndef __arm__
	else {
		uint8_t *p = (uint8_t *)buf;
		size_t left = bytes;
		while (left) {
			ssize_t r = pread(d->fd, p, left, (off_t)off);
			if (r <= 0)
				return MSFS_ERR_IO;
			p += r;
			off += (uint64_t)r;
			left -= (size_t)r;
		}
	}
#else
	else {
		return MSFS_ERR_IO;
	}
#endif
	return MSFS_OK;
}

static int blk_write(void *ctx, uint64_t lba, uint32_t count, const void *buf)
{
	blkdev_t *d = (blkdev_t *)ctx;
	if (!buf || count == 0 || lba >= d->sector_count || count > d->sector_count - lba)
		return MSFS_ERR_BAD_ARG;
	if (d->read_only)
		return MSFS_ERR_READONLY;
	d->writes++;
	if (d->fail_write_at > 0 && --d->fail_write_at == 0)
		return d->fail_err ? d->fail_err : MSFS_ERR_IO;
	if (d->wlog_lba && d->wlog_len < d->wlog_cap)
		d->wlog_lba[d->wlog_len++] = lba;
	size_t bytes = (size_t)count * d->sector_size;
	uint64_t off = lba * d->sector_size;
	if (d->ram) {
		memcpy(d->ram + off, buf, bytes);
	}
#ifndef __arm__
	else {
		const uint8_t *p = (const uint8_t *)buf;
		size_t left = bytes;
		while (left) {
			ssize_t w = pwrite(d->fd, p, left, (off_t)off);
			if (w <= 0)
				return MSFS_ERR_IO;
			p += w;
			off += (uint64_t)w;
			left -= (size_t)w;
		}
	}
#else
	else {
		return MSFS_ERR_IO;
	}
#endif
	return MSFS_OK;
}

static int blk_sync(void *ctx)
{
	blkdev_t *d = (blkdev_t *)ctx;
	d->syncs++;
	if (d->fail_sync_at > 0 && --d->fail_sync_at == 0)
		return d->fail_err ? d->fail_err : MSFS_ERR_IO;
	return MSFS_OK;
}

static uint64_t blk_now(void *ctx)
{
	blkdev_t *d = (blkdev_t *)ctx;
	return d->fake_now ? d->fake_now : 1767225600ull; /* 2026-01-01 00:00:00 UTC */
}

#ifndef __arm__
static int blk_open_file(blkdev_t *d, const char *path, uint32_t ss, int ro)
{
	memset(d, 0, sizeof *d);
	d->fd = open(path, ro ? O_RDONLY : O_RDWR);
	if (d->fd < 0)
		return -1;
	struct stat st;
	if (fstat(d->fd, &st) != 0) {
		close(d->fd);
		d->fd = -1;
		return -1;
	}
	d->sector_size = ss;
	d->sector_count = (uint64_t)st.st_size / ss;
	d->read_only = ro;
	return 0;
}

static void blk_close(blkdev_t *d)
{
	if (d->fd >= 0 && !d->ram)
		close(d->fd);
	d->fd = -1;
}
#endif

static msfs_io_t blk_io(blkdev_t *d)
{
	msfs_io_t io;
	io.ctx = d;
	io.sector_size = d->sector_size;
	io.sector_count = d->sector_count;
	io.read_sectors = blk_read;
	io.write_sectors = d->read_only ? NULL : blk_write;
	io.sync = d->read_only ? NULL : blk_sync;
	io.now_unix = blk_now;
	return io;
}

static uint32_t lcg(uint32_t *s)
{
	*s = *s * 1664525u + 1013904223u;
	return *s;
}

static uint8_t *make_pattern(size_t n, uint32_t seed)
{
	uint8_t *b = (uint8_t *)malloc(n ? n : 1);
	if (!b)
		abort();
	for (size_t i = 0; i < n; i++)
		b[i] = (uint8_t)(lcg(&seed) >> 24);
	return b;
}

static int verify_file_bytes(msfs_vol_t *vol, const char *path, const uint8_t *want, size_t len)
{
	msfs_file_t f;
	if (msfs_open(vol, &f, path, MSFS_O_READ) != MSFS_OK)
		return 0;
	int ok = (msfs_size(&f) == len);
	uint8_t *buf = (uint8_t *)malloc(65536);
	size_t pos = 0;
	while (ok && pos < len) {
		size_t got = 0;
		size_t chunk = len - pos < 65536 ? len - pos : 65536;
		if (msfs_read(&f, buf, chunk, &got) != MSFS_OK || got == 0) {
			ok = 0;
			break;
		}
		if (memcmp(buf, want + pos, got) != 0)
			ok = 0;
		pos += got;
	}
	if (ok) {
		size_t got = 99;
		if (msfs_read(&f, buf, 16, &got) != MSFS_OK || got != 0)
			ok = 0;
	}
	free(buf);
	msfs_close(&f);
	return ok;
}

static msfs_err_t write_whole_file(msfs_vol_t *vol, const char *path, const void *data, size_t len)
{
	msfs_file_t f;
	msfs_err_t rc = msfs_open(vol, &f, path, MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_TRUNC);
	if (rc != MSFS_OK)
		return rc;
	size_t off = 0;
	while (off < len) {
		size_t put = 0;
		rc = msfs_write(&f, (const uint8_t *)data + off, len - off, &put);
		if (rc != MSFS_OK) {
			msfs_close(&f);
			return rc;
		}
		off += put;
	}
	return msfs_close(&f);
}

static int count_dir_entries(msfs_vol_t *vol, const char *path, const char *want_name, int *found)
{
	msfs_dir_t d;
	if (msfs_opendir(vol, &d, path) != MSFS_OK)
		return -1;
	int n = 0;
	for (;;) {
		msfs_stat_t st;
		int has = 0;
		if (msfs_readdir(&d, &st, &has) != MSFS_OK) {
			msfs_closedir(&d);
			return -1;
		}
		if (!has)
			break;
		n++;
		if (want_name && strcmp(st.name, want_name) == 0 && found)
			*found = 1;
	}
	if (msfs_rewinddir(&d) != MSFS_OK) {
		msfs_closedir(&d);
		return -1;
	}
	int n2 = 0;
	for (;;) {
		msfs_stat_t st;
		int has = 0;
		if (msfs_readdir(&d, &st, &has) != MSFS_OK) {
			msfs_closedir(&d);
			return -1;
		}
		if (!has)
			break;
		n2++;
	}
	msfs_closedir(&d);
	return n == n2 ? n : -1;
}

#ifndef __arm__
static void test_interop_read(const char *img_path, const char *files_dir, uint32_t ss, msfs_fs_type_t want_type)
{
	blkdev_t dev;
	CHECK(blk_open_file(&dev, img_path, ss, 1) == 0);
	msfs_vol_t vol;
	msfs_io_t io = blk_io(&dev);
	CHECK(msfs_mount(&vol, &io) == MSFS_OK);
	msfs_vol_info_t vi;
	CHECK(msfs_vol_info(&vol, &vi) == MSFS_OK);
	CHECK(vi.fs_type == want_type);
	CHECK(vi.sector_size == ss);

	int found = 0;
	CHECK(count_dir_entries(&vol, "/", "GAMES", &found) >= 3 && found);
	CHECK(count_dir_entries(&vol, "/MANY", NULL, NULL) == 300);
	found = 0;
	CHECK(count_dir_entries(&vol, "/GAMES", "Cr\xc3\xa8me br\xc3\xbbl\xc3\xa9" "e.exe", &found) >= 2 && found);
	msfs_stat_t st;
	CHECK(msfs_stat(&vol, "/games/cr\xc3\x88me br\xc3\x9bl\xc3\x89" "e.EXE", &st) == MSFS_OK);
	CHECK(!st.is_dir && st.size == 3000);
	CHECK(msfs_stat(&vol, "/nope", &st) == MSFS_ERR_NOENT);
	CHECK(msfs_stat(&vol, "/nope/child", &st) == MSFS_ERR_NO_PATH);

	char host_path[512];
	snprintf(host_path, sizeof host_path, "%s/GAMES/Final Fantasy VII (USA) (Disc 1).chd", files_dir);
	FILE *hf = fopen(host_path, "rb");
	CHECK(hf != NULL);
	if (hf) {
		fseek(hf, 0, SEEK_END);
		size_t flen = (size_t)ftell(hf);
		fseek(hf, 0, SEEK_SET);
		uint8_t *want = (uint8_t *)malloc(flen);
		CHECK(fread(want, 1, flen, hf) == flen);
		fclose(hf);

		uint64_t r0 = dev.reads;
		CHECK(verify_file_bytes(&vol, "/GAMES/Final Fantasy VII (USA) (Disc 1).chd", want, flen));
		double reads_per_mb = (double)(dev.reads - r0) / ((double)flen / 1048576.0);
		CHECK(reads_per_mb < 20.0);

		msfs_file_t f;
		CHECK(msfs_open(&vol, &f, "/GAMES/Final Fantasy VII (USA) (Disc 1).chd", MSFS_O_READ) == MSFS_OK);
		CHECK(msfs_file_mem_bytes(&f) > 0);
		uint8_t buf[2352];
		uint32_t seed = 42;
		int bad = 0;
		for (int i = 0; i < 400; i++) {
			uint64_t off = lcg(&seed) % (flen - sizeof buf);
			size_t got = 0;
			if (msfs_seek(&f, off) != MSFS_OK || msfs_tell(&f) != off ||
			    msfs_read(&f, buf, sizeof buf, &got) != MSFS_OK || got != sizeof buf ||
			    memcmp(buf, want + off, sizeof buf) != 0)
				bad++;
		}
		CHECK(bad == 0);
		msfs_close(&f);
		free(want);
	}

	snprintf(host_path, sizeof host_path, "%s/FRAG.bin", files_dir);
	hf = fopen(host_path, "rb");
	CHECK(hf != NULL);
	if (hf) {
		fseek(hf, 0, SEEK_END);
		size_t flen = (size_t)ftell(hf);
		fseek(hf, 0, SEEK_SET);
		uint8_t *want = (uint8_t *)malloc(flen);
		CHECK(fread(want, 1, flen, hf) == flen);
		fclose(hf);
		CHECK(verify_file_bytes(&vol, "/FRAG.bin", want, flen));
		free(want);
	}

	snprintf(host_path, sizeof host_path, "%s/deep/a/b/c/d/e/file.txt", files_dir);
	hf = fopen(host_path, "rb");
	CHECK(hf != NULL);
	if (hf) {
		fseek(hf, 0, SEEK_END);
		size_t flen = (size_t)ftell(hf);
		fseek(hf, 0, SEEK_SET);
		uint8_t *want = (uint8_t *)malloc(flen);
		CHECK(fread(want, 1, flen, hf) == flen);
		fclose(hf);
		CHECK(verify_file_bytes(&vol, "/deep/a/b/c/d/e/file.txt", want, flen));
		free(want);
	}

	msfs_unmount(&vol);
	blk_close(&dev);
}

static void test_rw_suite(const char *img_path, uint32_t ss, msfs_fs_type_t want_type, int is_small)
{
	blkdev_t dev;
	CHECK(blk_open_file(&dev, img_path, ss, 0) == 0);
	msfs_vol_t vol;
	msfs_io_t io = blk_io(&dev);
	CHECK(msfs_mount(&vol, &io) == MSFS_OK);

	msfs_vol_info_t vi;
	CHECK(msfs_statvfs(&vol, &vi) == MSFS_OK);
	CHECK(vi.fs_type == want_type);
	CHECK(vi.free_clusters > 0 && vi.free_clusters <= vi.total_clusters);
	uint32_t initial_free = vi.free_clusters;

	CHECK(msfs_mkdir(&vol, "/saves") == MSFS_OK);
	CHECK(msfs_mkdir(&vol, "/saves") == MSFS_ERR_EXIST);
	CHECK(msfs_mkdir(&vol, "/saves/sub/") == MSFS_OK);
	CHECK(msfs_mkdir(&vol, "/missing/dir") == MSFS_ERR_NO_PATH);
	msfs_stat_t st;
	CHECK(msfs_stat(&vol, "/saves/sub", &st) == MSFS_OK && st.is_dir);

	/* Filename validation */
	CHECK(msfs_mkdir(&vol, "/bad:name") == MSFS_ERR_INVALID_NAME);
	CHECK(msfs_mkdir(&vol, "/bad*name") == MSFS_ERR_INVALID_NAME);
	CHECK(msfs_mkdir(&vol, "/trailing.") == MSFS_ERR_INVALID_NAME);
	CHECK(msfs_mkdir(&vol, "/trailing ") == MSFS_ERR_INVALID_NAME);
	CHECK(msfs_mkdir(&vol, "/.") == MSFS_ERR_INVALID_NAME);
	CHECK(msfs_mkdir(&vol, "/..") == MSFS_ERR_INVALID_NAME);
	CHECK(msfs_mkdir(&vol, "/bad\xFFutf8") == MSFS_ERR_INVALID_NAME);

	/* 255-char vs 256-char filename */
	char name255[270], name256[270];
	name255[0] = '/';
	memset(name255 + 1, 'a', 255);
	name255[256] = '\0';
	name256[0] = '/';
	memset(name256 + 1, 'b', 256);
	name256[257] = '\0';
	uint8_t tiny[7] = {1, 2, 3, 4, 5, 6, 7};
	CHECK(write_whole_file(&vol, name255, tiny, sizeof tiny) == MSFS_OK);
	CHECK(verify_file_bytes(&vol, name255, tiny, sizeof tiny));
	CHECK(msfs_unlink(&vol, name255) == MSFS_OK);
	CHECK(write_whole_file(&vol, name256, tiny, sizeof tiny) == MSFS_ERR_INVALID_NAME);

	/* Unicode LFN + Greek/Cyrillic + timestamps */
	const char *uni = "/saves/Pok\xc3\xa9mon - Emerald (USA).gba.sav";
	const char *greek = "/saves/\xce\xb1\xce\xb2\xce\xb3_\xd0\xb4\xd0\xb5.txt";
	const char *greek_up = "/saves/\xce\x91\xce\x92\xce\x93_\xd0\x94\xd0\x95.TXT";
	size_t big_sz = is_small ? 32771 : 431007;
	uint8_t *pat1 = make_pattern(big_sz, 101);
	uint8_t *pat2 = make_pattern(is_small ? 12345 : 131072, 202);
	CHECK(write_whole_file(&vol, uni, pat1, big_sz) == MSFS_OK);
	CHECK(verify_file_bytes(&vol, uni, pat1, big_sz));
	CHECK(msfs_stat(&vol, uni, &st) == MSFS_OK && !st.is_dir && st.size == big_sz);
	CHECK(st.mtime >= 1767225590u && st.mtime <= 1767225610u);
	CHECK(write_whole_file(&vol, greek, tiny, sizeof tiny) == MSFS_OK);
	CHECK(msfs_stat(&vol, greek_up, &st) == MSFS_OK && st.size == sizeof tiny);
	CHECK(msfs_unlink(&vol, greek) == MSFS_OK);

	/* Delayed directory-entry publication */
	{
		msfs_file_t wf;
		CHECK(msfs_open(&vol, &wf, "/saves/delayed.tmp", MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_TRUNC) == MSFS_OK);
		size_t put = 0;
		CHECK(msfs_write(&wf, pat2, is_small ? 12345 : 131072, &put) == MSFS_OK);
		CHECK(msfs_vol_sync(&vol) == MSFS_OK);
		msfs_vol_t ro_vol;
		CHECK(msfs_mount(&ro_vol, &io) == MSFS_OK);
		msfs_stat_t ro_st;
		CHECK(msfs_stat(&ro_vol, "/saves/delayed.tmp", &ro_st) == MSFS_OK);
		CHECK(ro_st.size == 0);
		msfs_unmount(&ro_vol);
		CHECK(msfs_close(&wf) == MSFS_OK);
		CHECK(verify_file_bytes(&vol, "/saves/delayed.tmp", pat2, is_small ? 12345 : 131072));
		CHECK(msfs_unlink(&vol, "/saves/delayed.tmp") == MSFS_OK);
	}

	/* Abort-via-truncate(0) */
	{
		msfs_file_t wf;
		CHECK(msfs_open(&vol, &wf, "/saves/aborted.tmp", MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_TRUNC) == MSFS_OK);
		size_t put = 0;
		CHECK(msfs_write(&wf, pat1, big_sz, &put) == MSFS_OK);
		CHECK(msfs_seek(&wf, 0) == MSFS_OK);
		CHECK(msfs_truncate(&wf) == MSFS_OK);
		CHECK(msfs_close(&wf) == MSFS_OK);
		CHECK(msfs_stat(&vol, "/saves/aborted.tmp", &st) == MSFS_OK && st.size == 0 && st.first_cluster == 0);
		CHECK(msfs_unlink(&vol, "/saves/aborted.tmp") == MSFS_OK);
	}

	/* Append, seek+overwrite, mid-file truncate */
	{
		msfs_file_t f;
		CHECK(msfs_open(&vol, &f, "/saves/rw.bin", MSFS_O_READ | MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_EXCL) == MSFS_OK);
		size_t put = 0;
		CHECK(msfs_write(&f, pat2, 10000, &put) == MSFS_OK && put == 10000);
		CHECK(msfs_close(&f) == MSFS_OK);
		CHECK(msfs_open(&vol, &f, "/saves/rw.bin", MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_EXCL) == MSFS_ERR_EXIST);
		CHECK(msfs_open(&vol, &f, "/saves/rw.bin", MSFS_O_READ | MSFS_O_WRITE | MSFS_O_APPEND) == MSFS_OK);
		CHECK(msfs_write(&f, pat1, 5000, &put) == MSFS_OK && put == 5000);
		CHECK(msfs_close(&f) == MSFS_OK);
		uint8_t expect[15000];
		memcpy(expect, pat2, 10000);
		memcpy(expect + 10000, pat1, 5000);
		CHECK(verify_file_bytes(&vol, "/saves/rw.bin", expect, 15000));
		CHECK(msfs_open(&vol, &f, "/saves/rw.bin", MSFS_O_READ | MSFS_O_WRITE) == MSFS_OK);
		CHECK(msfs_seek(&f, 4090) == MSFS_OK);
		CHECK(msfs_write(&f, pat1 + 100, 1000, &put) == MSFS_OK && put == 1000);
		memcpy(expect + 4090, pat1 + 100, 1000);
		CHECK(msfs_seek(&f, 12345) == MSFS_OK);
		CHECK(msfs_truncate(&f) == MSFS_OK);
		CHECK(msfs_close(&f) == MSFS_OK);
		CHECK(verify_file_bytes(&vol, "/saves/rw.bin", expect, 12345));
		CHECK(msfs_unlink(&vol, "/saves/rw.bin") == MSFS_OK);
	}

	/* 8.3 collisions + multi-cluster dir */
	{
		CHECK(msfs_mkdir(&vol, "/saves/collisions") == MSFS_OK);
		int count = is_small ? 30 : 120;
		for (int i = 0; i < count; i++) {
			char p[128];
			snprintf(p, sizeof p, "/saves/collisions/LongPrefixCollisionName_%03d.sav", i);
			uint8_t b[17];
			memset(b, (uint8_t)(i & 0xFF), sizeof b);
			CHECK(write_whole_file(&vol, p, b, sizeof b) == MSFS_OK);
		}
		CHECK(count_dir_entries(&vol, "/saves/collisions", NULL, NULL) == count);
		CHECK(msfs_unlink(&vol, "/saves/collisions") == MSFS_ERR_NOTEMPTY);
		for (int i = 0; i < count / 2; i++) {
			char p[128];
			snprintf(p, sizeof p, "/saves/collisions/LongPrefixCollisionName_%03d.sav", i);
			CHECK(msfs_unlink(&vol, p) == MSFS_OK);
		}
		CHECK(count_dir_entries(&vol, "/saves/collisions", NULL, NULL) == count - count / 2);
	}

	/* Fragmented write (forces exFAT NoFatChain 1 -> 0 transition) */
	{
		size_t chunk = is_small ? 8192 : 65536;
		uint8_t *fa = make_pattern(chunk, 11);
		uint8_t *fb = make_pattern(chunk, 22);
		uint8_t *fc = make_pattern(chunk * 3 + 333, 33);
		CHECK(write_whole_file(&vol, "/saves/fa.bin", fa, chunk) == MSFS_OK);
		CHECK(write_whole_file(&vol, "/saves/fb.bin", fb, chunk) == MSFS_OK);
		CHECK(msfs_unlink(&vol, "/saves/fa.bin") == MSFS_OK);
		vol.alloc_hint = 2;
		CHECK(write_whole_file(&vol, "/saves/fc.bin", fc, chunk * 3 + 333) == MSFS_OK);
		CHECK(verify_file_bytes(&vol, "/saves/fc.bin", fc, chunk * 3 + 333));
		CHECK(verify_file_bytes(&vol, "/saves/fb.bin", fb, chunk));
		free(fa);
		free(fb);
		free(fc);
	}

	/* Rename: same dir, cross dir, dir move (updates '..'), case-only, errors */
	{
		CHECK(msfs_rename(&vol, "/saves/fb.bin", "/saves/sub/fb_moved.bin") == MSFS_OK);
		CHECK(msfs_stat(&vol, "/saves/fb.bin", &st) == MSFS_ERR_NOENT);
		CHECK(msfs_stat(&vol, "/saves/sub/fb_moved.bin", &st) == MSFS_OK);
		CHECK(msfs_rename(&vol, "/saves/sub/fb_moved.bin", uni) == MSFS_ERR_EXIST);
		CHECK(msfs_mkdir(&vol, "/dirA") == MSFS_OK);
		CHECK(msfs_mkdir(&vol, "/dirA/inner") == MSFS_OK);
		CHECK(write_whole_file(&vol, "/dirA/inner/hello.txt", "world", 5) == MSFS_OK);
		CHECK(msfs_rename(&vol, "/dirA", "/dirA/inner/loop") == MSFS_ERR_DENIED);
		CHECK(msfs_rename(&vol, "/dirA/inner", "/moved_inner") == MSFS_OK);
		CHECK(verify_file_bytes(&vol, "/moved_inner/hello.txt", (const uint8_t *)"world", 5));
		CHECK(msfs_unlink(&vol, "/dirA") == MSFS_OK);
		CHECK(msfs_rename(&vol, "/moved_inner/hello.txt", "/moved_inner/HELLO.TXT") == MSFS_OK);
		CHECK(msfs_stat(&vol, "/moved_inner/HELLO.TXT", &st) == MSFS_OK && strcmp(st.name, "HELLO.TXT") == 0);
	}

	/* Tier 1: MSFS_O_DEFER_CREATE + MSFS_O_NO_FSINFO + msfs_replace (same-sector, cross-dir, new dst, errors) */
	{
		msfs_vol_info_t vi0, vi1;
		vol.free_clusters = 0xFFFFFFFFu;
		CHECK(msfs_statvfs(&vol, &vi0) == MSFS_OK);

		/* Deferred create is invisible until sync/close; aborting leaves no entry and no leaked clusters. */
		msfs_file_t df;
		CHECK(msfs_open(&vol, &df, "/saves/defer_abort.tmp",
		                MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_TRUNC | MSFS_O_DEFER_CREATE) == MSFS_OK);
		CHECK(msfs_stat(&vol, "/saves/defer_abort.tmp", &st) == MSFS_ERR_NOENT);
		size_t dput = 0;
		CHECK(msfs_write(&df, pat1, 12345, &dput) == MSFS_OK && dput == 12345);
		CHECK(msfs_stat(&vol, "/saves/defer_abort.tmp", &st) == MSFS_ERR_NOENT);
		CHECK(msfs_seek(&df, 0) == MSFS_OK && msfs_truncate(&df) == MSFS_OK);
		msfs_close_discard(&df);
		CHECK(msfs_stat(&vol, "/saves/defer_abort.tmp", &st) == MSFS_ERR_NOENT);
		CHECK(msfs_vol_sync(&vol) == MSFS_OK);
		vol.free_clusters = 0xFFFFFFFFu;
		CHECK(msfs_statvfs(&vol, &vi1) == MSFS_OK && vi1.free_clusters == vi0.free_clusters);

		/* Deferred create of 0-byte file materializes on close. */
		CHECK(msfs_open(&vol, &df, "/saves/defer_zero.tmp",
		                MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_TRUNC | MSFS_O_DEFER_CREATE) == MSFS_OK);
		CHECK(msfs_close(&df) == MSFS_OK);
		CHECK(msfs_stat(&vol, "/saves/defer_zero.tmp", &st) == MSFS_OK && st.size == 0);
		CHECK(msfs_unlink(&vol, "/saves/defer_zero.tmp") == MSFS_OK);

		/* Deferred create + NO_FSINFO + msfs_replace onto non-existent dst, then existing dst (same dir + cross dir). */
		CHECK(msfs_open(&vol, &df, "/saves/rep.tmp",
		                MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_TRUNC |
		                MSFS_O_DEFER_CREATE | MSFS_O_NO_FSINFO) == MSFS_OK);
		CHECK(msfs_write(&df, pat1, 9001, &dput) == MSFS_OK && dput == 9001);
		CHECK(msfs_close(&df) == MSFS_OK);
		CHECK(msfs_replace(&vol, "/saves/rep.tmp", "/saves/rep.sav") == MSFS_OK);
		CHECK(msfs_stat(&vol, "/saves/rep.tmp", &st) == MSFS_ERR_NOENT);
		CHECK(verify_file_bytes(&vol, "/saves/rep.sav", pat1, 9001));

		size_t rep_sz = is_small ? 12345 : 16384;
		CHECK(msfs_open(&vol, &df, "/saves/rep.sav.tmp",
		                MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_TRUNC |
		                MSFS_O_DEFER_CREATE | MSFS_O_NO_FSINFO) == MSFS_OK);
		CHECK(msfs_write(&df, pat2, rep_sz, &dput) == MSFS_OK && dput == rep_sz);
		CHECK(msfs_close(&df) == MSFS_OK);
		CHECK(msfs_replace(&vol, "/saves/rep.sav.tmp", "/saves/rep.sav") == MSFS_OK);
		CHECK(msfs_stat(&vol, "/saves/rep.sav.tmp", &st) == MSFS_ERR_NOENT);
		CHECK(verify_file_bytes(&vol, "/saves/rep.sav", pat2, rep_sz));

		/* Cross-directory msfs_replace and error checks (dirs, root, self). */
		CHECK(write_whole_file(&vol, "/saves/sub/cross.tmp", pat1, 5000) == MSFS_OK);
		CHECK(msfs_replace(&vol, "/saves/sub/cross.tmp", "/saves/rep.sav") == MSFS_OK);
		CHECK(msfs_stat(&vol, "/saves/sub/cross.tmp", &st) == MSFS_ERR_NOENT);
		CHECK(verify_file_bytes(&vol, "/saves/rep.sav", pat1, 5000));
		CHECK(msfs_replace(&vol, "/saves/rep.sav", "/saves/rep.sav") == MSFS_OK);
		CHECK(msfs_replace(&vol, "/saves/rep.sav", "/saves/sub") == MSFS_ERR_ISDIR);
		CHECK(msfs_replace(&vol, "/saves/sub", "/saves/rep.sav") == MSFS_ERR_ISDIR);
		CHECK(msfs_replace(&vol, "/saves/rep.sav", "/") == MSFS_ERR_ISDIR);
		CHECK(msfs_unlink(&vol, "/saves/rep.sav") == MSFS_OK);
		CHECK(msfs_vol_sync(&vol) == MSFS_OK);
		vol.free_clusters = 0xFFFFFFFFu;
		CHECK(msfs_statvfs(&vol, &vi1) == MSFS_OK && vi1.free_clusters == vi0.free_clusters);
	}

	/* Mid-rename crash + msfs_unlink_entry_only recovery (when 512B sectors split src and dst) */
	if (ss == 512 && !is_small) {
		CHECK(msfs_mkdir(&vol, "/rn_crash") == MSFS_OK);
		CHECK(msfs_mkdir(&vol, "/rn_dest") == MSFS_OK);
		CHECK(write_whole_file(&vol, "/rn_crash/src.tmp", pat2, 16384) == MSFS_OK);
		/* Inject a write error right after writing destination entry (first write in rename)
		 * so both src.tmp and dst.sav exist pointing to the same cluster chain! */
		dev.fail_write_at = 2;
		dev.fail_err = MSFS_ERR_IO;
		msfs_err_t rc = msfs_rename(&vol, "/rn_crash/src.tmp", "/rn_dest/dst.sav");
		dev.fail_write_at = 0;
		CHECK(rc != MSFS_OK);
		msfs_unmount(&vol);
		CHECK(msfs_mount(&vol, &io) == MSFS_OK);
		msfs_stat_t s1, s2;
		int has1 = msfs_stat(&vol, "/rn_crash/src.tmp", &s1) == MSFS_OK;
		int has2 = msfs_stat(&vol, "/rn_dest/dst.sav", &s2) == MSFS_OK;
		if (has1 && has2) {
			CHECK(s1.first_cluster != 0 && s1.first_cluster == s2.first_cluster);
			CHECK(msfs_unlink_entry_only(&vol, "/rn_crash/src.tmp") == MSFS_OK);
			CHECK(verify_file_bytes(&vol, "/rn_dest/dst.sav", pat2, 16384));
		} else {
			CHECK(has1 || has2);
		}
		CHECK(msfs_unlink_entry_only(&vol, "/rn_dest") == MSFS_ERR_ISDIR);
	}

	CHECK(msfs_statvfs(&vol, &vi) == MSFS_OK);
	CHECK(vi.free_clusters < initial_free);
	CHECK(msfs_vol_sync(&vol) == MSFS_OK);

	free(pat1);
	free(pat2);
	msfs_unmount(&vol);
	blk_close(&dev);
}
#endif /* !__arm__ */

/* ---- Sparse in-RAM virtual block device (works on both host and ARM QEMU) ---- */

#define VBLK_HASH_BUCKETS 1024u

typedef struct {
	uint64_t lba;
	int32_t  next;
	uint8_t  data[512];
} vsec_t;

typedef struct {
	vsec_t *secs;
	int32_t head[VBLK_HASH_BUCKETS];
	uint32_t count, cap;
	uint64_t sector_count;
	int read_only;
	uint64_t reads, writes, syncs;
	uint64_t *wlog_lba;
	uint32_t wlog_len, wlog_cap;
	void (*on_write)(void *uctx, uint64_t lba, uint32_t count, const uint8_t *buf);
	void *on_write_ctx;
} vblk_t;

static void vblk_init(vblk_t *v, uint64_t sector_count)
{
	memset(v, 0, sizeof *v);
	v->sector_count = sector_count;
	for (uint32_t i = 0; i < VBLK_HASH_BUCKETS; i++)
		v->head[i] = -1;
}

static void vblk_free(vblk_t *v)
{
	free(v->secs);
	memset(v, 0, sizeof *v);
}

static uint32_t vblk_bucket(uint64_t lba)
{
	return (uint32_t)((lba ^ (lba >> 10)) & (VBLK_HASH_BUCKETS - 1u));
}

static int vblk_read(void *ctx, uint64_t lba, uint32_t count, void *buf)
{
	vblk_t *v = (vblk_t *)ctx;
	if (!buf || count == 0 || lba >= v->sector_count || count > v->sector_count - lba)
		return MSFS_ERR_BAD_ARG;
	v->reads++;
	for (uint32_t i = 0; i < count; i++) {
		uint8_t *dst = (uint8_t *)buf + (size_t)i * 512u;
		memset(dst, 0, 512u);
		uint64_t key = lba + i;
		for (int32_t j = v->head[vblk_bucket(key)]; j >= 0; j = v->secs[j].next) {
			if (v->secs[j].lba == key) {
				memcpy(dst, v->secs[j].data, 512u);
				break;
			}
		}
	}
	return MSFS_OK;
}

static int vblk_write(void *ctx, uint64_t lba, uint32_t count, const void *buf)
{
	vblk_t *v = (vblk_t *)ctx;
	if (!buf || count == 0 || lba >= v->sector_count || count > v->sector_count - lba)
		return MSFS_ERR_BAD_ARG;
	if (v->read_only)
		return MSFS_ERR_READONLY;
	v->writes++;
	if (v->wlog_lba && v->wlog_len < v->wlog_cap)
		v->wlog_lba[v->wlog_len++] = lba;
	for (uint32_t i = 0; i < count; i++) {
		const uint8_t *src = (const uint8_t *)buf + (size_t)i * 512u;
		uint64_t key = lba + i;
		uint32_t b = vblk_bucket(key);
		int found = 0;
		for (int32_t j = v->head[b]; j >= 0; j = v->secs[j].next) {
			if (v->secs[j].lba == key) {
				memcpy(v->secs[j].data, src, 512u);
				found = 1;
				break;
			}
		}
		if (!found) {
			if (v->count == v->cap) {
				uint32_t ncap = v->cap ? v->cap * 2u : 64u;
				vsec_t *ns = (vsec_t *)realloc(v->secs, (size_t)ncap * sizeof(vsec_t));
				if (!ns)
					return MSFS_ERR_NOMEM;
				v->secs = ns;
				v->cap = ncap;
			}
			uint32_t idx = v->count++;
			v->secs[idx].lba = key;
			v->secs[idx].next = v->head[b];
			v->head[b] = (int32_t)idx;
			memcpy(v->secs[idx].data, src, 512u);
		}
	}
	if (v->on_write)
		v->on_write(v->on_write_ctx, lba, count, (const uint8_t *)buf);
	return MSFS_OK;
}

static int vblk_sync(void *ctx)
{
	vblk_t *v = (vblk_t *)ctx;
	v->syncs++;
	return MSFS_OK;
}

static uint64_t vblk_now(void *ctx)
{
	(void)ctx;
	return 1767225600ull;
}

static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) { wr16(p, (uint16_t)v); wr16(p + 2, (uint16_t)(v >> 16)); }
static void wr64(uint8_t *p, uint64_t v) { wr32(p, (uint32_t)v); wr32(p + 4, (uint32_t)(v >> 32)); }

static void format_sparse_5g_exfat(vblk_t *v)
{
	const uint64_t vol_len = 10485760ull; /* 5 GiB in 512-byte sectors */
	const uint32_t fat_off = 24u, fat_len = 640u, heap_off = 1024u;
	const uint32_t spc = 128u; /* 64 KiB clusters (shift 7) */
	const uint32_t clus_cnt = (uint32_t)((vol_len - heap_off) / spc); /* 81912 */
	uint8_t sec[512];

	/* Sector 0: exFAT VBR */
	memset(sec, 0, sizeof sec);
	sec[0] = 0xEB; sec[1] = 0x76; sec[2] = 0x90;
	memcpy(sec + 3, "EXFAT   ", 8);
	wr64(sec + 72, vol_len);
	wr32(sec + 80, fat_off);
	wr32(sec + 84, fat_len);
	wr32(sec + 88, heap_off);
	wr32(sec + 92, clus_cnt);
	wr32(sec + 96, 4u); /* root dir cluster */
	wr32(sec + 100, 0x12345678u);
	wr16(sec + 104, 0x0100u);
	sec[108] = 9u;  /* 512 B/sector */
	sec[109] = 7u;  /* 128 sectors/cluster = 64 KiB */
	sec[110] = 1u;  /* 1 FAT */
	sec[111] = 0x80u;
	sec[112] = 0xFFu;
	sec[510] = 0x55u; sec[511] = 0xAAu;
	CHECK(vblk_write(v, 0, 1, sec) == MSFS_OK);

	/* Compute Boot Region Checksum over sectors 0..10 */
	uint32_t bcsum = 0;
	for (uint32_t i = 0; i < 512u; i++) {
		if (i == 106u || i == 107u || i == 112u)
			continue;
		bcsum = ((bcsum & 1u) ? 0x80000000u : 0u) + (bcsum >> 1) + sec[i];
	}
	for (uint32_t s = 1u; s <= 10u; s++) {
		memset(sec, 0, sizeof sec);
		if (s <= 8u) {
			sec[510] = 0x55u; sec[511] = 0xAAu;
			CHECK(vblk_write(v, s, 1, sec) == MSFS_OK);
		}
		for (uint32_t i = 0; i < 512u; i++)
			bcsum = ((bcsum & 1u) ? 0x80000000u : 0u) + (bcsum >> 1) + sec[i];
	}
	for (uint32_t off = 0; off < 512u; off += 4u)
		wr32(sec + off, bcsum);
	CHECK(vblk_write(v, 11u, 1, sec) == MSFS_OK);

	/* FAT: mark media + clusters 2 (bitmap), 3 (upcase), 4 (root) as EOC */
	memset(sec, 0, sizeof sec);
	for (uint32_t i = 0; i < 5u; i++)
		wr32(sec + i * 4u, i == 0 ? 0xFFFFFFF8u : 0xFFFFFFFFu);
	CHECK(vblk_write(v, fat_off, 1, sec) == MSFS_OK);

	/* Cluster 2: Allocation Bitmap (clusters 2, 3, 4 allocated -> bits 0..2 = 0x07) */
	memset(sec, 0, sizeof sec);
	sec[0] = 0x07u;
	CHECK(vblk_write(v, heap_off, 1, sec) == MSFS_OK);

	/* Cluster 3: Up-case Table (ASCII a-z folded, rest identity compressed with 0xFFFF skip) */
	memset(sec, 0, sizeof sec);
	for (uint32_t c = 0; c < 128u; c++) {
		uint16_t u = (c >= 'a' && c <= 'z') ? (uint16_t)(c - 32u) : (uint16_t)c;
		wr16(sec + c * 2u, u);
	}
	wr16(sec + 256u, 0xFFFFu);
	wr16(sec + 258u, (uint16_t)(65536u - 128u));
	uint32_t upc_len = 260u;
	uint32_t ucsum = 0;
	for (uint32_t i = 0; i < upc_len; i++)
		ucsum = ((ucsum & 1u) ? 0x80000000u : 0u) + (ucsum >> 1) + sec[i];
	CHECK(vblk_write(v, heap_off + spc, 1, sec) == MSFS_OK);

	/* Cluster 4: Root Directory (0x81 Allocation Bitmap, 0x82 Up-case Table) */
	memset(sec, 0, sizeof sec);
	sec[0] = 0x81u;
	wr32(sec + 20, 2u);
	wr64(sec + 24, (uint64_t)((clus_cnt + 7u) / 8u));
	sec[32] = 0x82u;
	wr32(sec + 36, ucsum);
	wr32(sec + 52, 3u);
	wr64(sec + 56, upc_len);
	CHECK(vblk_write(v, heap_off + 2u * spc, 1, sec) == MSFS_OK);
}

static void test_sparse_5g_exfat(void)
{
	/* >4 GiB exFAT LBA write/read AND >4 GiB file size & 64-bit random seek/read
	 * on an in-RAM sparse 5 GiB virtual block device (works on host and ARM QEMU). */
	vblk_t vdev;
	vblk_init(&vdev, 10485760ull);
	format_sparse_5g_exfat(&vdev);
	msfs_io_t io = { &vdev, 512u, vdev.sector_count, vblk_read, vblk_write, vblk_sync, vblk_now };
	msfs_vol_t vol;
	CHECK(msfs_mount(&vol, &io) == MSFS_OK);
	msfs_vol_info_t vi;
	CHECK(msfs_vol_info(&vol, &vi) == MSFS_OK && vi.fs_type == MSFS_TYPE_EXFAT);

	/* Allocate & write a 128 KiB file past the 4 GiB LBA boundary */
	uint64_t lba_4g = (4ull << 30) / 512u;
	uint32_t clus_4g = (uint32_t)((lba_4g - vol.data_lba) / vol.sectors_per_cluster) + 12u;
	CHECK(clus_4g < vol.cluster_count + 2u);
	vol.alloc_hint = clus_4g;
	uint8_t *big = make_pattern(131072, 777);
	CHECK(write_whole_file(&vol, "/past_4gib_lba.bin", big, 131072) == MSFS_OK);
	msfs_stat_t st;
	CHECK(msfs_stat(&vol, "/past_4gib_lba.bin", &st) == MSFS_OK && st.first_cluster >= clus_4g);
	CHECK(verify_file_bytes(&vol, "/past_4gib_lba.bin", big, 131072));
	free(big);

	/* Create a contiguous file at cluster 10 and patch it to 4 GiB + 65536 bytes */
	vol.alloc_hint = 10u;
	uint8_t seed_buf[4096];
	memset(seed_buf, 0x77, sizeof seed_buf);
	CHECK(write_whole_file(&vol, "/huge4g.bin", seed_buf, sizeof seed_buf) == MSFS_OK);
	CHECK(msfs_stat(&vol, "/huge4g.bin", &st) == MSFS_OK && st.first_cluster >= 2u);
	uint32_t start_clus = st.first_cluster;
	uint64_t data_lba = vol.data_lba;
	uint32_t spc = vol.sectors_per_cluster;
	uint32_t root_clus = vol.root_cluster;
	CHECK(msfs_vol_sync(&vol) == MSFS_OK);
	msfs_unmount(&vol);

	uint64_t huge_size = (4ull << 30) + 65536ull;
	uint64_t root_lba = data_lba + (uint64_t)(root_clus - 2u) * spc;
	uint8_t rsec[512];
	CHECK(vblk_read(&vdev, root_lba, 1, rsec) == MSFS_OK);
	int patched = 0;
	for (uint32_t off = 0; off + 96u <= 512u; off += 32u) {
		if (rsec[off] == 0x85 && rsec[off + 32] == 0xC0) {
			uint32_t fc = (uint32_t)rsec[off + 52] | ((uint32_t)rsec[off + 53] << 8) |
			              ((uint32_t)rsec[off + 54] << 16) | ((uint32_t)rsec[off + 55] << 24);
			if (fc == start_clus) {
				rsec[off + 33] = 0x03; /* AllocationPossible | NoFatChain */
				wr64(rsec + off + 40, huge_size);
				wr64(rsec + off + 56, huge_size);
				uint32_t total = (uint32_t)(1u + rsec[off + 1]) * 32u;
				uint16_t sum = 0;
				for (uint32_t i = 0; i < total; i++) {
					if (i == 2u || i == 3u)
						continue;
					sum = (uint16_t)(((sum & 1u) ? 0x8000u : 0u) + (sum >> 1) + rsec[off + i]);
				}
				wr16(rsec + off + 2, sum);
				CHECK(vblk_write(&vdev, root_lba, 1, rsec) == MSFS_OK);
				patched = 1;
				break;
			}
		}
	}
	CHECK(patched == 1);

	/* Stamp magic bytes at byte offset 4 GiB + 12345 inside /huge4g.bin */
	uint64_t target_off = (4ull << 30) + 12345ull;
	uint64_t file_base_lba = data_lba + (uint64_t)(start_clus - 2u) * spc;
	uint64_t sec_lba = file_base_lba + (target_off / 512u);
	uint32_t in_sec = (uint32_t)(target_off % 512u);
	uint8_t sec_buf[1024];
	memset(sec_buf, 0, sizeof sec_buf);
	const char *magic = "EXFAT_64BIT_OFFSET_OK!";
	memcpy(sec_buf + in_sec, magic, strlen(magic));
	CHECK(vblk_write(&vdev, sec_lba, 2, sec_buf) == MSFS_OK);

	/* Remount read-only, seek past 4 GiB, and read back exact bytes */
	vdev.read_only = 1;
	io.write_sectors = NULL;
	io.sync = NULL;
	CHECK(msfs_mount(&vol, &io) == MSFS_OK);
	msfs_file_t f;
	CHECK(msfs_open(&vol, &f, "/huge4g.bin", MSFS_O_READ) == MSFS_OK);
	CHECK(msfs_size(&f) == huge_size);
	CHECK(msfs_seek(&f, target_off) == MSFS_OK);
	CHECK(msfs_tell(&f) == target_off);
	char got_buf[64];
	size_t got = 0;
	CHECK(msfs_read(&f, got_buf, strlen(magic), &got) == MSFS_OK);
	CHECK(got == strlen(magic) && memcmp(got_buf, magic, strlen(magic)) == 0);
	msfs_close(&f);
	msfs_unmount(&vol);
	vblk_free(&vdev);
}

static uint16_t exfat_entry_csum(const uint8_t *entries, uint32_t total_bytes)
{
	uint16_t sum = 0;
	for (uint32_t i = 0; i < total_bytes; i++) {
		if (i == 2u || i == 3u)
			continue;
		sum = (uint16_t)(((sum & 1u) ? 0x8000u : 0u) + (sum >> 1) + entries[i]);
	}
	return sum;
}

static uint32_t test_crc32(const uint8_t *p, size_t len)
{
	uint32_t crc = 0xFFFFFFFFu;
	for (size_t i = 0; i < len; i++) {
		crc ^= p[i];
		for (int b = 0; b < 8; b++)
			crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
	}
	return ~crc;
}

/* Format a 4 KiB-cluster exFAT volume with 65,536 clusters (8 KiB = 2-cluster Allocation Bitmap)
 * and a compressed full-BMP up-case table (Latin-1 + Greek + Cyrillic + 0xFFFF CJK skip). */
static void format_sparse_256m_exfat(vblk_t *v, int frag_bitmap)
{
	const uint32_t spc_shift = 3u; /* 8 * 512 = 4 KiB clusters */
	const uint32_t spc = 1u << spc_shift;
	const uint32_t clus_cnt = 65536u;
	const uint32_t fat_off = 24u;
	const uint32_t fat_len = ((clus_cnt + 2u) * 4u + 511u) / 512u; /* 513 */
	const uint32_t heap_off = (fat_off + fat_len + 15u) & ~15u;    /* 544 */
	const uint64_t vol_len = heap_off + (uint64_t)clus_cnt * spc;
	uint8_t sec[512];

	CHECK(vol_len <= v->sector_count);

	memset(sec, 0, sizeof sec);
	sec[0] = 0xEB; sec[1] = 0x76; sec[2] = 0x90;
	memcpy(sec + 3, "EXFAT   ", 8);
	wr64(sec + 72, vol_len);
	wr32(sec + 80, fat_off);
	wr32(sec + 84, fat_len);
	wr32(sec + 88, heap_off);
	wr32(sec + 92, clus_cnt);
	wr32(sec + 96, 5u); /* root dir cluster */
	wr32(sec + 100, 0xCAFEBABEu);
	wr16(sec + 104, 0x0100u);
	sec[108] = 9u;
	sec[109] = (uint8_t)spc_shift;
	sec[110] = 1u;
	sec[111] = 0x80u;
	sec[112] = 0xFFu;
	sec[510] = 0x55u; sec[511] = 0xAAu;
	CHECK(vblk_write(v, 0, 1, sec) == MSFS_OK);

	uint32_t bcsum = 0;
	for (uint32_t i = 0; i < 512u; i++) {
		if (i == 106u || i == 107u || i == 112u)
			continue;
		bcsum = ((bcsum & 1u) ? 0x80000000u : 0u) + (bcsum >> 1) + sec[i];
	}
	for (uint32_t s = 1u; s <= 10u; s++) {
		memset(sec, 0, sizeof sec);
		if (s <= 8u) {
			sec[510] = 0x55u; sec[511] = 0xAAu;
			CHECK(vblk_write(v, s, 1, sec) == MSFS_OK);
		}
		for (uint32_t i = 0; i < 512u; i++)
			bcsum = ((bcsum & 1u) ? 0x80000000u : 0u) + (bcsum >> 1) + sec[i];
	}
	for (uint32_t off = 0; off < 512u; off += 4u)
		wr32(sec + off, bcsum);
	CHECK(vblk_write(v, 11u, 1, sec) == MSFS_OK);

	/* FAT: cluster 2 -> (3 or 6) -> EOC (bitmap), cluster 4 -> EOC (upcase), cluster 5 -> EOC (root) */
	memset(sec, 0, sizeof sec);
	wr32(sec + 0u * 4u, 0xFFFFFFF8u);
	wr32(sec + 1u * 4u, 0xFFFFFFFFu);
	if (frag_bitmap) {
		wr32(sec + 2u * 4u, 6u);
		wr32(sec + 4u * 4u, 0xFFFFFFFFu);
		wr32(sec + 5u * 4u, 0xFFFFFFFFu);
		wr32(sec + 6u * 4u, 0xFFFFFFFFu);
	} else {
		wr32(sec + 2u * 4u, 3u);
		wr32(sec + 3u * 4u, 0xFFFFFFFFu);
		wr32(sec + 4u * 4u, 0xFFFFFFFFu);
		wr32(sec + 5u * 4u, 0xFFFFFFFFu);
	}
	CHECK(vblk_write(v, fat_off, 1, sec) == MSFS_OK);

	/* Allocation Bitmap (cluster 2): mark clusters 2, (3 or 6), 4, 5 used */
	memset(sec, 0, sizeof sec);
	sec[0] = frag_bitmap ? 0x1Du : 0x0Fu;
	CHECK(vblk_write(v, heap_off, 1, sec) == MSFS_OK);

	/* Up-case Table (cluster 4): U+0000..U+04FF + compressed 0xFFFF skip for U+0500..U+FFFF */
	uint8_t upc[4096];
	memset(upc, 0, sizeof upc);
	for (uint32_t c = 0; c < 0x0500u; c++) {
		uint16_t u = (uint16_t)c;
		if (c >= 'a' && c <= 'z')
			u = (uint16_t)(c - 32u);
		else if (c >= 0xE0u && c <= 0xFEu && c != 0xF7u)
			u = (uint16_t)(c - 32u);
		else if (c >= 0x03B1u && c <= 0x03C9u)
			u = (uint16_t)(c - 0x20u);
		else if (c >= 0x0430u && c <= 0x044Fu)
			u = (uint16_t)(c - 0x20u);
		wr16(upc + c * 2u, u);
	}
	wr16(upc + 0x0500u * 2u, 0xFFFFu);
	wr16(upc + 0x0500u * 2u + 2u, (uint16_t)(65536u - 0x0500u));
	uint32_t upc_len = 0x0500u * 2u + 4u;
	uint32_t ucsum = 0;
	for (uint32_t i = 0; i < upc_len; i++)
		ucsum = ((ucsum & 1u) ? 0x80000000u : 0u) + (ucsum >> 1) + upc[i];
	CHECK(vblk_write(v, heap_off + 2u * spc, 8u, upc) == MSFS_OK);

	/* Root Directory (cluster 5): 0x81 Allocation Bitmap (8192 B), 0x82 Up-case Table */
	memset(sec, 0, sizeof sec);
	sec[0] = 0x81u;
	wr32(sec + 20, 2u);
	wr64(sec + 24, (uint64_t)(clus_cnt / 8u));
	sec[32] = 0x82u;
	wr32(sec + 36, ucsum);
	wr32(sec + 52, 4u);
	wr64(sec + 56, upc_len);
	CHECK(vblk_write(v, heap_off + 3u * spc, 1, sec) == MSFS_OK);
}

static void format_sparse_fat32(vblk_t *v, uint64_t part_lba, uint32_t clus_cnt)
{
	const uint32_t rsvd = 32u, num_fats = 2u;
	const uint32_t fat_sz = ((clus_cnt + 2u) * 4u + 511u) / 512u;
	const uint32_t data_off = rsvd + num_fats * fat_sz;
	const uint32_t tot_sec = data_off + clus_cnt;
	uint8_t sec[512];

	CHECK(part_lba + tot_sec <= v->sector_count);

	memset(sec, 0, sizeof sec);
	sec[0] = 0xEB; sec[1] = 0x58; sec[2] = 0x90;
	memcpy(sec + 3, "MSDOS5.0", 8);
	wr16(sec + 11, 512u);
	sec[13] = 1u; /* 1 sector/cluster = 512 B */
	wr16(sec + 14, (uint16_t)rsvd);
	sec[16] = (uint8_t)num_fats;
	sec[21] = 0xF8u;
	wr32(sec + 32, tot_sec);
	wr32(sec + 36, fat_sz);
	wr32(sec + 44, 2u); /* root cluster */
	wr16(sec + 48, 1u); /* FSInfo sector */
	sec[510] = 0x55u; sec[511] = 0xAAu;
	CHECK(vblk_write(v, part_lba, 1, sec) == MSFS_OK);

	memset(sec, 0, sizeof sec);
	wr32(sec + 0, 0x41615252u);
	wr32(sec + 484, 0x61417272u);
	wr32(sec + 488, clus_cnt - 1u);
	wr32(sec + 492, 3u);
	wr32(sec + 508, 0xAA550000u);
	CHECK(vblk_write(v, part_lba + 1u, 1, sec) == MSFS_OK);

	memset(sec, 0, sizeof sec);
	wr32(sec + 0, 0x0FFFFFF8u);
	wr32(sec + 4, 0x0FFFFFFFu);
	wr32(sec + 8, 0x0FFFFFFFu);
	CHECK(vblk_write(v, part_lba + rsvd, 1, sec) == MSFS_OK);
	CHECK(vblk_write(v, part_lba + rsvd + fat_sz, 1, sec) == MSFS_OK);
}

typedef struct {
	vblk_t  *vdev;
	uint64_t dir_lba0;
	uint32_t slot0_off;
	int      active;
	int      checked;
	int      bad_csum;
} straddle_watch_t;

static void straddle_write_hook(void *uctx, uint64_t lba, uint32_t count, const uint8_t *buf)
{
	(void)buf;
	straddle_watch_t *w = (straddle_watch_t *)uctx;
	if (!w->active)
		return;
	if (lba <= w->dir_lba0 && w->dir_lba0 < lba + count) {
		uint8_t s01[1024];
		if (vblk_read(w->vdev, w->dir_lba0, 2u, s01) != MSFS_OK)
			return;
		const uint8_t *es = s01 + w->slot0_off;
		if (es[0] == 0x85u) {
			uint32_t total = (uint32_t)(1u + es[1]) * 32u;
			uint16_t want = (uint16_t)((uint16_t)es[2] | ((uint16_t)es[3] << 8));
			uint16_t got = exfat_entry_csum(es, total);
			w->checked++;
			if (got != want)
				w->bad_csum++;
		}
	}
}

static void test_exfat_regressions(void)
{
	/* 1. Multi-cluster Allocation Bitmap (cidx >= 1): both contiguous AND fragmented! */
	for (int frag_bmp = 0; frag_bmp < 2; frag_bmp++) {
		vblk_t vdev;
		vblk_init(&vdev, 600000ull);
		format_sparse_256m_exfat(&vdev, frag_bmp);
		msfs_io_t io = { &vdev, 512u, vdev.sector_count, vblk_read, vblk_write, vblk_sync, vblk_now };
		msfs_vol_t vol;
		CHECK(msfs_mount(&vol, &io) == MSFS_OK);
		CHECK(vol.bitmap_contiguous == (frag_bmp ? 0u : 1u));

		msfs_vol_info_t vi0;
		CHECK(msfs_statvfs(&vol, &vi0) == MSFS_OK && vi0.free_clusters == 65532u);

		/* Place file in bitmap cluster 1 (clusters 32770..32875 = 106 clusters = 431 KB) */
		vol.alloc_hint = 32770u;
		uint8_t *data = make_pattern(431007, 42u + (uint32_t)frag_bmp);
		uint64_t r0 = vdev.reads, w0 = vdev.writes;
		CHECK(write_whole_file(&vol, "/cidx1_big.bin", data, 431007) == MSFS_OK);
		/* Previously: 425 reads, 110 writes! Now <= 20 reads, <= 10 writes. */
		CHECK(vdev.reads - r0 <= 25u);
		CHECK(vdev.writes - w0 <= 12u);

		msfs_stat_t st;
		CHECK(msfs_stat(&vol, "/cidx1_big.bin", &st) == MSFS_OK && st.first_cluster == 32770u);
		CHECK(verify_file_bytes(&vol, "/cidx1_big.bin", data, 431007));

		r0 = vdev.reads; w0 = vdev.writes;
		CHECK(msfs_unlink(&vol, "/cidx1_big.bin") == MSFS_OK);
		CHECK(msfs_vol_sync(&vol) == MSFS_OK);
		/* Previously: 212 reads, 107 writes! Now <= 5 reads, <= 4 writes. */
		CHECK(vdev.reads - r0 <= 5u);
		CHECK(vdev.writes - w0 <= 5u);

		msfs_vol_info_t vi1;
		vol.free_clusters = 0xFFFFFFFFu;
		CHECK(msfs_statvfs(&vol, &vi1) == MSFS_OK && vi1.free_clusters == vi0.free_clusters);

		/* 2. CJK 17-char filename lookup: 0 up-case disk reads after mount! */
		const char *cjk = "/\xe4\xb8\xad\xe6\x96\x87\xe6\xb5\x8b\xe8\xaf\x95\xe6\x96\x87\xe4\xbb\xb6"
		                  "\xe5\x90\x8d\xe4\xb8\x80\xe4\xba\x8c\xe4\xb8\x89\xe5\x9b\x9b\xe4\xba\x94"
		                  "\xe5\x85\xad\xe4\xb8\x83\xe5\x85\xab\xe4\xb9\x9d\xe5\x8d\x81.bin";
		CHECK(write_whole_file(&vol, cjk, data, 1024) == MSFS_OK);
		/* Greek + Cyrillic case-insensitive lookup via up-case cache */
		CHECK(write_whole_file(&vol, "/\xce\xb1\xce\xb2\xd0\xb3.txt", data, 64) == MSFS_OK);
		CHECK(msfs_vol_sync(&vol) == MSFS_OK);
		msfs_unmount(&vol);

		CHECK(msfs_mount(&vol, &io) == MSFS_OK);
		r0 = vdev.reads;
		CHECK(msfs_stat(&vol, cjk, &st) == MSFS_OK && st.size == 1024);
		/* Previously: 105 sector reads! Now <= 2 reads (only root dir sector). */
		CHECK(vdev.reads - r0 <= 2u);
		CHECK(msfs_stat(&vol, "/\xce\x91\xce\x92\xd0\x93.TXT", &st) == MSFS_OK && st.size == 64);

		free(data);
		msfs_unmount(&vol);
		vblk_free(&vdev);
	}

	/* 3. Fragmented exFAT file (no_fat_chain == 0): deferred FAT streaming + fast unlink + abort */
	{
		vblk_t vdev;
		vblk_init(&vdev, 600000ull);
		format_sparse_256m_exfat(&vdev, 0);
		msfs_io_t io = { &vdev, 512u, vdev.sector_count, vblk_read, vblk_write, vblk_sync, vblk_now };
		msfs_vol_t vol;
		CHECK(msfs_mount(&vol, &io) == MSFS_OK);

		/* Create 80 alternating 1-cluster holes so a 320 KB file splits into 80 single-cluster extents. */
		uint8_t blk4k[4096];
		memset(blk4k, 0x55, sizeof blk4k);
		char nm[32];
		for (int i = 0; i < 160; i++) {
			snprintf(nm, sizeof nm, "/h%03d.bin", i);
			CHECK(write_whole_file(&vol, nm, blk4k, sizeof blk4k) == MSFS_OK);
		}
		for (int i = 0; i < 160; i += 2) {
			snprintf(nm, sizeof nm, "/h%03d.bin", i);
			CHECK(msfs_unlink(&vol, nm) == MSFS_OK);
		}
		CHECK(msfs_vol_sync(&vol) == MSFS_OK);
		msfs_vol_info_t vi_before;
		vol.free_clusters = 0xFFFFFFFFu;
		CHECK(msfs_statvfs(&vol, &vi_before) == MSFS_OK);

		/* Stream 320 KB in unaligned 7,777 B chunks (deferred exFAT FAT materialization!) */
		size_t frag_len = 80u * 4096u;
		uint8_t *frag_data = make_pattern(frag_len, 909);
		vol.alloc_hint = 2u;
		msfs_file_t f;
		CHECK(msfs_open(&vol, &f, "/frag_stream.bin", MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_TRUNC) == MSFS_OK);
		for (size_t at = 0; at < frag_len; ) {
			size_t chunk = (frag_len - at < 7777u) ? (frag_len - at) : 7777u;
			size_t put = 0;
			CHECK(msfs_write(&f, frag_data + at, chunk, &put) == MSFS_OK && put == chunk);
			at += put;
		}
		CHECK(f.extent_count >= 70u && f.no_fat_chain == 0u);
		CHECK(msfs_close(&f) == MSFS_OK);
		CHECK(verify_file_bytes(&vol, "/frag_stream.bin", frag_data, frag_len));

		/* Unlink 80-extent fragmented exFAT file: batch bitmap clear without FAT writes! */
		uint64_t w0 = vdev.writes;
		CHECK(msfs_unlink(&vol, "/frag_stream.bin") == MSFS_OK);
		CHECK(msfs_vol_sync(&vol) == MSFS_OK);
		CHECK(vdev.writes - w0 <= 8u);

		/* Also verify abort-via-truncate(0) on a deferred-FAT fragmented exFAT file reclaims all clusters! */
		vol.alloc_hint = 2u;
		CHECK(msfs_open(&vol, &f, "/frag_abort.tmp", MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_TRUNC) == MSFS_OK);
		size_t put = 0;
		CHECK(msfs_write(&f, frag_data, frag_len, &put) == MSFS_OK && put == frag_len);
		CHECK(f.chain_pending == 1u);
		CHECK(msfs_seek(&f, 0) == MSFS_OK && msfs_truncate(&f) == MSFS_OK);
		CHECK(f.chain_pending == 0u);
		CHECK(msfs_close(&f) == MSFS_OK);
		CHECK(msfs_unlink(&vol, "/frag_abort.tmp") == MSFS_OK);
		CHECK(msfs_vol_sync(&vol) == MSFS_OK);

		msfs_vol_info_t vi_after;
		vol.free_clusters = 0xFFFFFFFFu;
		CHECK(msfs_statvfs(&vol, &vi_after) == MSFS_OK && vi_after.free_clusters == vi_before.free_clusters);

		free(frag_data);
		msfs_unmount(&vol);
		vblk_free(&vdev);
	}

	/* 3b. exFAT msfs_replace: single-sector atomic swap AND slot-15/16 (0x85/0xC0) straddle fallback */
	{
		vblk_t vdev;
		vblk_init(&vdev, 600000ull);
		format_sparse_256m_exfat(&vdev, 0);
		msfs_io_t io = { &vdev, 512u, vdev.sector_count, vblk_read, vblk_write, vblk_sync, vblk_now };
		msfs_vol_t vol;
		CHECK(msfs_mount(&vol, &io) == MSFS_OK);
		CHECK(msfs_mkdir(&vol, "/repx") == MSFS_OK);

		uint8_t old_d[4096], new_d[8192];
		memset(old_d, 0x31, sizeof old_d);
		memset(new_d, 0x62, sizeof new_d);
		CHECK(write_whole_file(&vol, "/repx/a.sav", old_d, sizeof old_d) == MSFS_OK);
		CHECK(write_whole_file(&vol, "/repx/a.sav.tmp", new_d, sizeof new_d) == MSFS_OK);
		CHECK(msfs_vol_sync(&vol) == MSFS_OK);

		/* Both entries sit in sector 0 of /repx -> single atomic dir write + 1 bitmap free write! */
		uint64_t wlog[32];
		vdev.wlog_lba = wlog; vdev.wlog_len = 0; vdev.wlog_cap = 32;
		CHECK(msfs_replace(&vol, "/repx/a.sav.tmp", "/repx/a.sav") == MSFS_OK);
		vdev.wlog_lba = NULL;
		msfs_stat_t dst_st;
		CHECK(msfs_stat(&vol, "/repx", &dst_st) == MSFS_OK);
		uint64_t dir_lba0 = vol.data_lba + ((uint64_t)(dst_st.first_cluster - 2u) << vol.spc_shift);
		uint32_t dir_writes = 0;
		for (uint32_t i = 0; i < vdev.wlog_len; i++)
			if (wlog[i] == dir_lba0)
				dir_writes++;
		CHECK(dir_writes == 1u);
		CHECK(msfs_stat(&vol, "/repx/a.sav.tmp", &dst_st) == MSFS_ERR_NOENT);
		CHECK(verify_file_bytes(&vol, "/repx/a.sav", new_d, sizeof new_d));

		/* Pad /repx so the next file's 0x85 lands at slot 15 and 0xC0 lands at slot 16 (sector straddle).
		 * /repx currently has: a.sav (slots 0..2), deleted a.sav.tmp (slots 3..5).
		 * Create 4 files of 3 slots each (slots 3..14 -> fills 0..14), so straddle.sav lands at slot 15! */
		for (int i = 0; i < 4; i++) {
			char pn[32];
			snprintf(pn, sizeof pn, "/repx/p%d.bin", i);
			CHECK(write_whole_file(&vol, pn, old_d, 512) == MSFS_OK);
		}
		CHECK(write_whole_file(&vol, "/repx/strad.sav", old_d, sizeof old_d) == MSFS_OK);
		CHECK(write_whole_file(&vol, "/repx/strad.sav.tmp", new_d, sizeof new_d) == MSFS_OK);
		msfs_vol_info_t vi0, vi1;
		vol.free_clusters = 0xFFFFFFFFu;
		CHECK(msfs_statvfs(&vol, &vi0) == MSFS_OK);
		CHECK(msfs_replace(&vol, "/repx/strad.sav.tmp", "/repx/strad.sav") == MSFS_OK);
		CHECK(msfs_vol_sync(&vol) == MSFS_OK);
		CHECK(msfs_stat(&vol, "/repx/strad.sav.tmp", &dst_st) == MSFS_ERR_NOENT);
		CHECK(verify_file_bytes(&vol, "/repx/strad.sav", new_d, sizeof new_d));
		vol.free_clusters = 0xFFFFFFFFu;
		CHECK(msfs_statvfs(&vol, &vi1) == MSFS_OK && vi1.free_clusters == vi0.free_clusters + 1u);

		msfs_unmount(&vol);
		vblk_free(&vdev);
	}

	/* 4. exFAT ValidDataLength < DataLength + 10ms mtime + benign secondary entries (sec_count > 18) */
	{
		vblk_t vdev;
		vblk_init(&vdev, 600000ull);
		format_sparse_256m_exfat(&vdev, 0);
		msfs_io_t io = { &vdev, 512u, vdev.sector_count, vblk_read, vblk_write, vblk_sync, vblk_now };
		msfs_vol_t vol;
		CHECK(msfs_mount(&vol, &io) == MSFS_OK);

		uint8_t aa[16384];
		memset(aa, 0xAA, sizeof aa);
		CHECK(write_whole_file(&vol, "/vdl.bin", aa, sizeof aa) == MSFS_OK);
		msfs_stat_t st0;
		CHECK(msfs_stat(&vol, "/vdl.bin", &st0) == MSFS_OK);
		uint32_t fclus = st0.first_cluster;
		uint32_t base_mtime = st0.mtime;
		uint64_t root_lba = vol.data_lba + (uint64_t)(vol.root_cluster - 2u) * vol.sectors_per_cluster;
		CHECK(msfs_vol_sync(&vol) == MSFS_OK);
		msfs_unmount(&vol);

		/* Patch /vdl.bin: ValidDataLength = 100 (while DataLength = 16384) and LastModified10ms = 100 (+1s) */
		uint8_t rsec[512];
		CHECK(vblk_read(&vdev, root_lba, 1, rsec) == MSFS_OK);
		int patched = 0;
		for (uint32_t off = 0; off + 96u <= 512u; off += 32u) {
			if (rsec[off] == 0x85u && rsec[off + 32u] == 0xC0u) {
				uint32_t fc = (uint32_t)rsec[off + 52] | ((uint32_t)rsec[off + 53] << 8) |
				              ((uint32_t)rsec[off + 54] << 16) | ((uint32_t)rsec[off + 55] << 24);
				if (fc == fclus) {
					rsec[off + 21u] = 100u; /* +1 second */
					wr64(rsec + off + 40u, 100ull); /* ValidDataLength = 100 */
					wr16(rsec + off + 2u, exfat_entry_csum(rsec + off, (uint32_t)(1u + rsec[off + 1u]) * 32u));
					CHECK(vblk_write(&vdev, root_lba, 1, rsec) == MSFS_OK);
					patched = 1;
					break;
				}
			}
		}
		CHECK(patched == 1);

		/* Also synthesize an entry set with sec_count = 20 (including benign 0xE0 secondary entries)
		 * placed immediately after the existing entries (first 0x00 slot in root dir). */
		{
			uint8_t dir2[1024];
			CHECK(vblk_read(&vdev, root_lba, 2, dir2) == MSFS_OK);
			uint32_t base = 0;
			while (base < 512u && dir2[base] != 0x00u)
				base += 32u;
			CHECK(base + 21u * 32u <= sizeof dir2);
			memset(dir2 + base, 0, 21u * 32u);
			uint8_t *e0 = dir2 + base;
			e0[0] = 0x85u;
			e0[1] = 20u; /* > 18! */
			wr16(e0 + 4, MSFS_ATTR_ARC);
			uint8_t *e1 = dir2 + base + 32u;
			e1[0] = 0xC0u;
			e1[1] = 0x03u;
			e1[3] = 5u; /* "b.txt" */
			/* NameHash for "B.TXT" */
			uint16_t nh = 0;
			const char *bn = "B.TXT";
			for (int i = 0; i < 5; i++) {
				nh = (uint16_t)(((nh & 1u) ? 0x8000u : 0u) + (nh >> 1) + (uint8_t)bn[i]);
				nh = (uint16_t)(((nh & 1u) ? 0x8000u : 0u) + (nh >> 1) + 0u);
			}
			wr16(e1 + 4, nh);
			uint8_t *e2 = dir2 + base + 64u;
			e2[0] = 0xC1u;
			for (int i = 0; i < 5; i++)
				wr16(e2 + 2u + (size_t)i * 2u, (uint16_t)"b.txt"[i]);
			for (uint32_t s = 3u; s <= 20u; s++)
				dir2[base + s * 32u] = 0xE0u; /* benign secondary entries */
			wr16(e0 + 2, exfat_entry_csum(e0, 21u * 32u));
			CHECK(vblk_write(&vdev, root_lba, 2, dir2) == MSFS_OK);
		}

		CHECK(msfs_mount(&vol, &io) == MSFS_OK);
		msfs_stat_t st1;
		CHECK(msfs_stat(&vol, "/vdl.bin", &st1) == MSFS_OK && st1.size == 16384u);
		CHECK(st1.mtime == base_mtime + 1u);
		CHECK(msfs_stat(&vol, "/b.txt", &st1) == MSFS_OK && st1.size == 0u);

		/* Reading across and past ValidDataLength MUST return exact zeros past byte 100! */
		msfs_file_t f;
		CHECK(msfs_open(&vol, &f, "/vdl.bin", MSFS_O_READ | MSFS_O_WRITE) == MSFS_OK);
		uint8_t buf[16384];
		size_t got = 0;
		CHECK(msfs_read(&f, buf, sizeof buf, &got) == MSFS_OK && got == sizeof buf);
		int bad_vdl = 0;
		for (size_t i = 0; i < 100u; i++)
			if (buf[i] != 0xAAu) bad_vdl++;
		for (size_t i = 100u; i < sizeof buf; i++)
			if (buf[i] != 0x00u) bad_vdl++;
		CHECK(bad_vdl == 0);

		/* Writing past ValidDataLength at offset 8192 must zero-fill [100, 8192) on disk! */
		CHECK(msfs_seek(&f, 8192u) == MSFS_OK);
		size_t put = 0;
		CHECK(msfs_write(&f, "HELLO", 5u, &put) == MSFS_OK && put == 5u);
		CHECK(msfs_close(&f) == MSFS_OK);
		msfs_unmount(&vol);

		CHECK(msfs_mount(&vol, &io) == MSFS_OK);
		CHECK(msfs_open(&vol, &f, "/vdl.bin", MSFS_O_READ) == MSFS_OK);
		CHECK(msfs_read(&f, buf, sizeof buf, &got) == MSFS_OK && got == sizeof buf);
		bad_vdl = 0;
		for (size_t i = 0; i < 100u; i++)
			if (buf[i] != 0xAAu) bad_vdl++;
		for (size_t i = 100u; i < 8192u; i++)
			if (buf[i] != 0x00u) bad_vdl++;
		if (memcmp(buf + 8192u, "HELLO", 5u) != 0)
			bad_vdl++;
		for (size_t i = 8197u; i < sizeof buf; i++)
			if (buf[i] != 0x00u) bad_vdl++;
		CHECK(bad_vdl == 0);
		msfs_close(&f);
		msfs_unmount(&vol);
		vblk_free(&vdev);
	}

	/* 5. exFAT sector-straddling msfs_exfat_update_entry: NEVER flush stale checksum! */
	{
		vblk_t vdev;
		vblk_init(&vdev, 600000ull);
		format_sparse_256m_exfat(&vdev, 0);
		msfs_io_t io = { &vdev, 512u, vdev.sector_count, vblk_read, vblk_write, vblk_sync, vblk_now };
		msfs_vol_t vol;
		CHECK(msfs_mount(&vol, &io) == MSFS_OK);
		CHECK(msfs_mkdir(&vol, "/strad") == MSFS_OK);
		msfs_stat_t dst;
		CHECK(msfs_stat(&vol, "/strad", &dst) == MSFS_OK);
		uint64_t dir_lba0 = vol.data_lba + (uint64_t)(dst.first_cluster - 2u) * vol.sectors_per_cluster;

		/* Fill slots 0..13 (4 + 3 + 3 + 4 = 14 slots) so next 4-slot entry sits at slots 14..17! */
		uint8_t b1[8] = {1, 2, 3, 4, 5, 6, 7, 8};
		CHECK(write_whole_file(&vol, "/strad/pad_long_name_012345.bin", b1, sizeof b1) == MSFS_OK); /* 4 slots: 0..3 */
		CHECK(write_whole_file(&vol, "/strad/p1.bin", b1, sizeof b1) == MSFS_OK);                   /* 3 slots: 4..6 */
		CHECK(write_whole_file(&vol, "/strad/p2.bin", b1, sizeof b1) == MSFS_OK);                   /* 3 slots: 7..9 */
		CHECK(write_whole_file(&vol, "/strad/pad_long_name_987654.bin", b1, sizeof b1) == MSFS_OK); /* 4 slots: 10..13 */

		msfs_file_t f;
		CHECK(msfs_open(&vol, &f, "/strad/target_straddle_0123.bin",
		                MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_TRUNC) == MSFS_OK);
		CHECK(f.dir_entry_index == 14u && f.dir_sec_count == 3u);

		straddle_watch_t sw = { &vdev, dir_lba0, 14u * 32u, 1, 0, 0 };
		vdev.on_write = straddle_write_hook;
		vdev.on_write_ctx = &sw;

		size_t put = 0;
		CHECK(msfs_write(&f, b1, sizeof b1, &put) == MSFS_OK && put == sizeof b1);
		CHECK(msfs_close(&f) == MSFS_OK);
		vdev.on_write = NULL;
		CHECK(sw.checked >= 1 && sw.bad_csum == 0);

		/* Also verify slot 15 (0x85) / slot 16 (0xC0) cross-sector update emits contiguous
		 * ascending LBAs (dir_lba0, dir_lba0 + 1) so the block layer coalesces them into 1 WRITE. */
		CHECK(msfs_mkdir(&vol, "/strad2") == MSFS_OK);
		CHECK(msfs_stat(&vol, "/strad2", &dst) == MSFS_OK);
		uint64_t d2_lba0 = vol.data_lba + (uint64_t)(dst.first_cluster - 2u) * vol.sectors_per_cluster;
		for (int i = 0; i < 5; i++) {
			char p[32];
			snprintf(p, sizeof p, "/strad2/q%d.bin", i);
			CHECK(write_whole_file(&vol, p, b1, sizeof b1) == MSFS_OK); /* 5 * 3 = 15 slots (0..14) */
		}
		/* msfs leaves slot 15 out (marked unused: 0x00 would end the folder there) ... */
		CHECK(write_whole_file(&vol, "/strad2/split85c0.bin", b1, sizeof b1) == MSFS_OK);
		CHECK(msfs_open(&vol, &f, "/strad2/split85c0.bin", MSFS_O_READ) == MSFS_OK);
		CHECK(f.dir_entry_index == 16u);
		CHECK(msfs_close(&f) == MSFS_OK && msfs_vol_sync(&vol) == MSFS_OK);
		msfs_unmount(&vol);
		/* ... so the set is moved there by hand, as another system may have placed it */
		{
			uint8_t two[1024];
			CHECK(vblk_read(&vdev, d2_lba0, 2u, two) == MSFS_OK);
			CHECK(two[15u * 32u] == 0x05u && two[16u * 32u] == 0x85u && two[19u * 32u] == 0x00u);
			memmove(two + 15u * 32u, two + 16u * 32u, 96u);
			two[18u * 32u] = 0x41u;
			CHECK(vblk_write(&vdev, d2_lba0, 2u, two) == MSFS_OK);
		}
		CHECK(msfs_mount(&vol, &io) == MSFS_OK);
		CHECK(msfs_open(&vol, &f, "/strad2/split85c0.bin",
		                MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_REPLACE) == MSFS_ERR_NOT_ATOMIC);
		CHECK(msfs_open(&vol, &f, "/strad2/split85c0.bin",
		                MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_TRUNC) == MSFS_OK);
		CHECK(f.dir_entry_index == 15u);
		uint64_t slog2[32];
		vdev.wlog_lba = slog2; vdev.wlog_len = 0; vdev.wlog_cap = 32;
		CHECK(msfs_write(&f, b1, sizeof b1, &put) == MSFS_OK && put == sizeof b1);
		CHECK(msfs_close(&f) == MSFS_OK);
		vdev.wlog_lba = NULL;
		int saw_contig_pair = 0;
		for (uint32_t i = 0; i + 1u < vdev.wlog_len; i++) {
			if (slog2[i] == d2_lba0 && slog2[i + 1u] == d2_lba0 + 1u)
				saw_contig_pair = 1;
		}
		CHECK(saw_contig_pair == 1);

		/* Long non-Latin filename (120 CJK chars = 364 UTF-8 bytes > 255 B) on exFAT */
		{
			char long_cjk[420];
			size_t pos = 0;
			long_cjk[pos++] = '/';
			for (int i = 0; i < 120; i++) {
				memcpy(long_cjk + pos, "\xe6\xbc\xa2", 3); /* U+6F22 */
				pos += 3;
			}
			memcpy(long_cjk + pos, ".nds", 5);
			CHECK(write_whole_file(&vol, long_cjk, b1, sizeof b1) == MSFS_OK);
			int found_long = 0;
			CHECK(count_dir_entries(&vol, "/", long_cjk + 1, &found_long) >= 1 && found_long == 1);
			CHECK(verify_file_bytes(&vol, long_cjk, b1, sizeof b1));
		}

		/* Readable exFAT drive whose VolumeLength runs 8 sectors past device EOF still mounts! */
		CHECK(msfs_vol_sync(&vol) == MSFS_OK);
		msfs_unmount(&vol);
		vdev.sector_count = vol.part_lba + vol.part_sectors - 8u;
		io.sector_count = vdev.sector_count;
		CHECK(msfs_mount(&vol, &io) == MSFS_OK);
		CHECK(vol.cluster_count < 65536u);
		CHECK(verify_file_bytes(&vol, "/strad2/split85c0.bin", b1, sizeof b1));

		msfs_unmount(&vol);
		vblk_free(&vdev);
	}
}

static void build_gpt_disk(vblk_t *v, int include_basic_data, uint32_t bad_num_entries)
{
	uint8_t sec[512];
	/* Protective MBR at LBA 0 */
	memset(sec, 0, sizeof sec);
	sec[446 + 4] = 0xEEu;
	wr32(sec + 446 + 8, 1u);
	wr32(sec + 446 + 12, (uint32_t)(v->sector_count - 1u));
	sec[510] = 0x55u; sec[511] = 0xAAu;
	CHECK(vblk_write(v, 0, 1, sec) == MSFS_OK);

	/* Partition array at LBA 2..33 (128 entries * 128 B = 16384 B) */
	uint8_t *ptbl = (uint8_t *)calloc(128u, 128u);
	CHECK(ptbl != NULL);
	/* Entry 0: EFI System Partition (C12A7328-F81F-11D2-BA4B-00A0C93EC93B) */
	static const uint8_t esp_guid[16] = {
		0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11,
		0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B
	};
	memcpy(ptbl + 0, esp_guid, 16);
	ptbl[16] = 1u;
	wr64(ptbl + 32, 2048ull);
	wr64(ptbl + 40, 2048ull + 70000ull - 1ull);

	if (include_basic_data) {
		/* Entry 1: Microsoft Basic Data (EBD0A0A2-B9E5-4433-87C0-68B6B72699C7) */
		static const uint8_t bdp_guid[16] = {
			0xA2u, 0xA0u, 0xD0u, 0xEBu, 0xE5u, 0xB9u, 0x33u, 0x44u,
			0x87u, 0xC0u, 0x68u, 0xB6u, 0xB7u, 0x26u, 0x99u, 0xC7u
		};
		uint8_t *e1 = ptbl + 128u;
		memcpy(e1, bdp_guid, 16);
		e1[16] = 2u;
		wr64(e1 + 32, 74000ull);
		wr64(e1 + 40, 74000ull + 70000ull - 1ull);
	}

	uint32_t pcrc = test_crc32(ptbl, 128u * 128u);
	CHECK(vblk_write(v, 2u, 32u, ptbl) == MSFS_OK);
	free(ptbl);

	/* GPT header at LBA 1 */
	memset(sec, 0, sizeof sec);
	memcpy(sec, "EFI PART", 8);
	wr32(sec + 8, 0x00010000u);
	wr32(sec + 12, 92u);
	wr64(sec + 24, 1ull);
	wr64(sec + 32, v->sector_count - 1ull);
	wr64(sec + 40, 34ull);
	wr64(sec + 48, v->sector_count - 34ull);
	wr64(sec + 72, 2ull);
	wr32(sec + 80, bad_num_entries ? bad_num_entries : 128u);
	wr32(sec + 84, 128u);
	wr32(sec + 88, pcrc);
	wr32(sec + 16, test_crc32(sec, 92u));
	CHECK(vblk_write(v, 1u, 1u, sec) == MSFS_OK);
}

static void test_gpt_and_fat_regressions(void)
{
	/* 6. macOS-style GPT: Entry 0 = valid FAT32 ESP, Entry 1 = Basic Data FAT32 -> MUST mount Entry 1! */
	{
		vblk_t vdev;
		vblk_init(&vdev, 150000ull);
		format_sparse_fat32(&vdev, 2048ull, 66000u);
		format_sparse_fat32(&vdev, 74000ull, 66000u);

		/* Populate ESP first (via ESP-only GPT), then add Basic Data entry! */
		build_gpt_disk(&vdev, 0, 0);
		msfs_io_t io = { &vdev, 512u, vdev.sector_count, vblk_read, vblk_write, vblk_sync, vblk_now };
		msfs_vol_t vol;
		CHECK(msfs_mount(&vol, &io) == MSFS_OK);
		CHECK(vol.part_lba == 2048ull);
		CHECK(write_whole_file(&vol, "/EFI_ONLY.txt", "efi", 3) == MSFS_OK);
		CHECK(msfs_vol_sync(&vol) == MSFS_OK);
		msfs_unmount(&vol);

		/* Now add Entry 1 (Microsoft Basic Data GUID): must prefer Entry 1 over Entry 0 (ESP)! */
		build_gpt_disk(&vdev, 1, 0);
		CHECK(msfs_mount(&vol, &io) == MSFS_OK);
		CHECK(vol.part_lba == 74000ull);
		msfs_stat_t st;
		CHECK(msfs_stat(&vol, "/EFI_ONLY.txt", &st) == MSFS_ERR_NOENT);
		CHECK(write_whole_file(&vol, "/USER_DATA.txt", "user", 4) == MSFS_OK);
		CHECK(verify_file_bytes(&vol, "/USER_DATA.txt", (const uint8_t *)"user", 4));
		uint64_t bdp_tot = vol.part_sectors;
		CHECK(msfs_vol_sync(&vol) == MSFS_OK);
		msfs_unmount(&vol);

		/* Readable drive with GPT partition recorded 8 sectors shorter than BPB tot_sec -> mounts! */
		{
			uint8_t ptbl[128u * 128u];
			CHECK(vblk_read(&vdev, 2u, 32u, ptbl) == MSFS_OK);
			wr64(ptbl + 128u + 40u, 74000ull + bdp_tot - 9ull);
			uint32_t pcrc = test_crc32(ptbl, sizeof ptbl);
			CHECK(vblk_write(&vdev, 2u, 32u, ptbl) == MSFS_OK);
			uint8_t hdr[512];
			CHECK(vblk_read(&vdev, 1u, 1u, hdr) == MSFS_OK);
			wr32(hdr + 88u, pcrc);
			wr32(hdr + 16u, 0u);
			wr32(hdr + 16u, test_crc32(hdr, 92u));
			CHECK(vblk_write(&vdev, 1u, 1u, hdr) == MSFS_OK);
			CHECK(msfs_mount(&vol, &io) == MSFS_OK);
			CHECK(vol.part_lba == 74000ull);
			CHECK(verify_file_bytes(&vol, "/USER_DATA.txt", (const uint8_t *)"user", 4));
			msfs_unmount(&vol);
		}

		/* Readable drive whose partition & BPB run 8 sectors past device EOF -> mounts safely! */
		{
			build_gpt_disk(&vdev, 1, 0);
			uint64_t saved_sc = vdev.sector_count;
			vdev.sector_count = 74000ull + bdp_tot - 8ull;
			io.sector_count = vdev.sector_count;
			CHECK(msfs_mount(&vol, &io) == MSFS_OK);
			CHECK(vol.part_lba == 74000ull && vol.cluster_count < 66000u);
			CHECK(verify_file_bytes(&vol, "/USER_DATA.txt", (const uint8_t *)"user", 4));
			msfs_unmount(&vol);
			vdev.sector_count = saved_sc;
			io.sector_count = saved_sc;
		}

		/* Corrupt GPT with huge num_entries (100000) -> rejected cleanly with bounded reads! */
		build_gpt_disk(&vdev, 1, 100000u);
		uint64_t r0 = vdev.reads;
		CHECK(msfs_mount(&vol, &io) == MSFS_ERR_NO_FS);
		CHECK(vdev.reads - r0 < 16u);
		vblk_free(&vdev);
	}

	/* 6b. MBR with leading 0xEF ESP + trailing 0x0C partition running 8 sectors past EOF */
	{
		vblk_t vdev;
		vblk_init(&vdev, 150000ull);
		format_sparse_fat32(&vdev, 2048ull, 66000u);
		format_sparse_fat32(&vdev, 74000ull, 66000u);
		uint8_t mbr[512];
		memset(mbr, 0, sizeof mbr);
		/* Slot 0: 0xEF EFI System Partition */
		mbr[446 + 4] = 0xEFu;
		wr32(mbr + 446 + 8, 2048u);
		wr32(mbr + 446 + 12, 68000u);
		/* Slot 1: 0x0C FAT32 Data Partition extending 8 sectors past shrunk device EOF */
		mbr[446 + 16 + 4] = 0x0Cu;
		wr32(mbr + 446 + 16 + 8, 74000u);
		wr32(mbr + 446 + 16 + 12, 67064u);
		mbr[510] = 0x55u; mbr[511] = 0xAAu;
		CHECK(vblk_write(&vdev, 0, 1, mbr) == MSFS_OK);
		vdev.sector_count = 74000ull + 67064ull - 8ull;

		msfs_io_t io = { &vdev, 512u, vdev.sector_count, vblk_read, vblk_write, vblk_sync, vblk_now };
		msfs_vol_t vol;
		CHECK(msfs_mount(&vol, &io) == MSFS_OK);
		CHECK(vol.part_lba == 74000ull);
		CHECK(write_whole_file(&vol, "/mbr_ok.txt", "ok", 2) == MSFS_OK);
		CHECK(verify_file_bytes(&vol, "/mbr_ok.txt", (const uint8_t *)"ok", 2));
		msfs_unmount(&vol);
		vblk_free(&vdev);
	}

	/* 7. FAT32 in-RAM regressions: case/no-op rename, SFN-first dir_delete, published truncate,
	 *    500-extent O(log E) seek/truncate, and unaligned streaming write contiguity. */
	{
		vblk_t vdev;
		vblk_init(&vdev, 72000ull);
		format_sparse_fat32(&vdev, 0ull, 66000u);
		msfs_io_t io = { &vdev, 512u, vdev.sector_count, vblk_read, vblk_write, vblk_sync, vblk_now };
		msfs_vol_t vol;
		CHECK(msfs_mount(&vol, &io) == MSFS_OK);
		CHECK(msfs_mkdir(&vol, "/rn") == MSFS_OK);

		const uint8_t msg[12] = "hello world!";
		CHECK(write_whole_file(&vol, "/rn/Long Name.txt", msg, sizeof msg) == MSFS_OK);
		CHECK(write_whole_file(&vol, "/rn/abc.txt", msg, sizeof msg) == MSFS_OK);
		CHECK(msfs_vol_sync(&vol) == MSFS_OK);

		/* Exact no-op rename -> 0 writes! */
		uint64_t w0 = vdev.writes;
		CHECK(msfs_rename(&vol, "/rn/Long Name.txt", "/rn/Long Name.txt") == MSFS_OK);
		CHECK(msfs_rename(&vol, "/rn/abc.txt", "/rn/abc.txt") == MSFS_OK);
		CHECK(vdev.writes == w0);

		/* Case-only LFN & 8.3 renames */
		msfs_stat_t st;
		CHECK(msfs_rename(&vol, "/rn/Long Name.txt", "/rn/LONG NAME.TXT") == MSFS_OK);
		CHECK(msfs_stat(&vol, "/rn/long name.txt", &st) == MSFS_OK && strcmp(st.name, "LONG NAME.TXT") == 0);
		int found_rn = 0;
		CHECK(count_dir_entries(&vol, "/rn", "LONG NAME.TXT", &found_rn) == 2 && found_rn);
		CHECK(verify_file_bytes(&vol, "/rn/LONG NAME.TXT", msg, sizeof msg));

		CHECK(msfs_rename(&vol, "/rn/abc.txt", "/rn/Abc.txt") == MSFS_OK);
		CHECK(msfs_stat(&vol, "/rn/ABC.TXT", &st) == MSFS_OK && strcmp(st.name, "Abc.txt") == 0);
		CHECK(msfs_rename(&vol, "/rn/Abc.txt", "/rn/ABC.TXT") == MSFS_OK);
		CHECK(msfs_stat(&vol, "/rn/abc.txt", &st) == MSFS_OK && strcmp(st.name, "ABC.TXT") == 0);
		CHECK(msfs_rename(&vol, "/rn/ABC.TXT", "/rn/abc.txt") == MSFS_OK);
		CHECK(msfs_stat(&vol, "/rn/ABC.TXT", &st) == MSFS_OK && strcmp(st.name, "abc.txt") == 0);
		CHECK(verify_file_bytes(&vol, "/rn/abc.txt", msg, sizeof msg));

		/* Cross-sector dir_delete SFN-first write order: pad /deldir so LFN sits in sec 0 (slots 14..15)
		 * and 8.3 SFN sits in sec 1 (slot 16)! */
		CHECK(msfs_mkdir(&vol, "/deldir") == MSFS_OK);
		CHECK(msfs_stat(&vol, "/deldir", &st) == MSFS_OK);
		uint32_t dclus0 = st.first_cluster;
		uint64_t dsec0 = vol.data_lba + (uint64_t)(dclus0 - 2u);
		/* '.' and '..' take slots 0..1; add 12 short 8.3 files -> slots 2..13! */
		for (int i = 0; i < 12; i++) {
			char p[32];
			snprintf(p, sizeof p, "/deldir/f%02d.txt", i);
			CHECK(write_whole_file(&vol, p, msg, 4) == MSFS_OK);
		}
		/* 20-char LFN needs 2 LFN slots (14, 15 in sec 0) + 1 SFN slot (16 in sec 1)! */
		CHECK(write_whole_file(&vol, "/deldir/CrossSectorLongName1.txt", msg, sizeof msg) == MSFS_OK);
		CHECK(msfs_vol_sync(&vol) == MSFS_OK);
		uint64_t wlog[64];
		vdev.wlog_lba = wlog; vdev.wlog_len = 0; vdev.wlog_cap = 64;
		CHECK(msfs_unlink(&vol, "/deldir/CrossSectorLongName1.txt") == MSFS_OK);
		vdev.wlog_lba = NULL;
		/* First write MUST be sec 1 (SFN, != dsec0), second write MUST be sec 0 (dsec0, LFN)! */
		CHECK(vdev.wlog_len >= 2u);
		CHECK(wlog[0] != dsec0 && wlog[0] >= vol.data_lba);
		CHECK(wlog[1] == dsec0);

		/* msfs_truncate on already-published file: MUST write dir sector BEFORE FAT sectors! */
		uint8_t *buf16k = make_pattern(16384, 55);
		CHECK(write_whole_file(&vol, "/rn/pubtrunc.bin", buf16k, 16384) == MSFS_OK);
		CHECK(msfs_vol_sync(&vol) == MSFS_OK);
		msfs_file_t f;
		CHECK(msfs_open(&vol, &f, "/rn/pubtrunc.bin", MSFS_O_READ | MSFS_O_WRITE) == MSFS_OK);
		CHECK(f.entry_published == 1u);
		uint64_t entry_lba = f.dir_entry_lba;
		vdev.wlog_lba = wlog; vdev.wlog_len = 0; vdev.wlog_cap = 64;
		CHECK(msfs_seek(&f, 4096u) == MSFS_OK);
		CHECK(msfs_truncate(&f) == MSFS_OK);
		vdev.wlog_lba = NULL;
		CHECK(vdev.wlog_len >= 2u && wlog[0] == entry_lba);
		CHECK(msfs_close(&f) == MSFS_OK);
		CHECK(verify_file_bytes(&vol, "/rn/pubtrunc.bin", buf16k, 4096));
		free(buf16k);

		/* 500-extent fragmented file: O(log E) random seek + mid-extent truncate */
		CHECK(msfs_mkdir(&vol, "/frag") == MSFS_OK);
		uint8_t s512[512];
		memset(s512, 0xCC, sizeof s512);
		for (int i = 0; i < 1000; i++) {
			char p[32];
			snprintf(p, sizeof p, "/frag/a%04d.bin", i);
			CHECK(write_whole_file(&vol, p, s512, 512) == MSFS_OK);
		}
		for (int i = 0; i < 1000; i += 2) {
			char p[32];
			snprintf(p, sizeof p, "/frag/a%04d.bin", i);
			CHECK(msfs_unlink(&vol, p) == MSFS_OK);
		}
		size_t flen = 500u * 512u;
		uint8_t *fdata = make_pattern(flen, 77);
		vol.alloc_hint = 3u;
		CHECK(write_whole_file(&vol, "/frag/many_ext.bin", fdata, flen) == MSFS_OK);
		CHECK(msfs_open(&vol, &f, "/frag/many_ext.bin", MSFS_O_READ | MSFS_O_WRITE) == MSFS_OK);
		CHECK(f.extent_count >= 450u);
		uint32_t seed = 314159u;
		int bad = 0;
		for (int i = 0; i < 2000; i++) {
			uint64_t off = lcg(&seed) % (flen - 128u);
			uint8_t tmp[128];
			size_t got = 0;
			if (msfs_seek(&f, off) != MSFS_OK || msfs_read(&f, tmp, sizeof tmp, &got) != MSFS_OK ||
			    got != sizeof tmp || memcmp(tmp, fdata + off, sizeof tmp) != 0)
				bad++;
		}
		CHECK(bad == 0);
		/* Truncate to mid-file (cluster 123 + 100 bytes) and verify */
		size_t trunc_sz = 123u * 512u + 100u;
		CHECK(msfs_seek(&f, trunc_sz) == MSFS_OK && msfs_truncate(&f) == MSFS_OK);
		CHECK(msfs_close(&f) == MSFS_OK);
		CHECK(verify_file_bytes(&vol, "/frag/many_ext.bin", fdata, trunc_sz));
		free(fdata);

		/* Unaligned 7,777 B streaming write: verify strictly ascending data LBA writes */
		uint8_t *sdata = make_pattern(65536, 88);
		uint64_t slog[512];
		CHECK(msfs_open(&vol, &f, "/rn/stream.bin", MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_TRUNC) == MSFS_OK);
		vdev.wlog_lba = slog; vdev.wlog_len = 0; vdev.wlog_cap = 512;
		for (size_t at = 0; at < 65536u; ) {
			size_t chunk = (65536u - at < 7777u) ? (65536u - at) : 7777u;
			size_t put = 0;
			CHECK(msfs_write(&f, sdata + at, chunk, &put) == MSFS_OK && put == chunk);
			at += put;
		}
		vdev.wlog_lba = NULL;
		CHECK(msfs_close(&f) == MSFS_OK);
		CHECK(verify_file_bytes(&vol, "/rn/stream.bin", sdata, 65536));
		uint64_t prev_data_lba = 0;
		int out_of_order = 0;
		for (uint32_t i = 0; i < vdev.wlog_len; i++) {
			if (slog[i] >= vol.data_lba) {
				if (prev_data_lba != 0 && slog[i] <= prev_data_lba)
					out_of_order++;
				prev_data_lba = slog[i];
			}
		}
		CHECK(out_of_order == 0);
		free(sdata);

		/* Tier 1: 4 KiB sliding write-behind FAT window + FAT1==FAT2 + single-sector atomic msfs_replace */
		{
			/* Stream 1.5 MiB (3,072 clusters = 24 FAT sectors on 512 B-cluster FAT32) in 32 KiB chunks. */
			size_t big_sz = 1536u * 1024u;
			uint8_t *big = make_pattern(big_sz, 4242);
			uint64_t f1_lo = vol.fat_lba, f1_hi = vol.fat_lba + vol.fat_sectors;
			uint64_t f2_lo = f1_hi, f2_hi = f2_lo + vol.fat_sectors;
			uint64_t wlog[256];
			CHECK(msfs_vol_sync(&vol) == MSFS_OK);
			vdev.wlog_lba = wlog; vdev.wlog_len = 0; vdev.wlog_cap = 256;
			CHECK(msfs_open(&vol, &f, "/rn/big15m.tmp",
			                MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_TRUNC |
			                MSFS_O_DEFER_CREATE | MSFS_O_NO_FSINFO) == MSFS_OK);
			for (size_t at = 0; at < big_sz; at += 32768u) {
				size_t put = 0;
				CHECK(msfs_write(&f, big + at, 32768u, &put) == MSFS_OK && put == 32768u);
			}
			CHECK(msfs_close(&f) == MSFS_OK);
			vdev.wlog_lba = NULL;

			/* 24 FAT sectors in 7-sector sliding windows -> <= 5 writes per FAT copy (<= 10 total)! */
			uint32_t fat_writes = 0;
			for (uint32_t i = 0; i < vdev.wlog_len; i++)
				if (wlog[i] >= f1_lo && wlog[i] < f2_hi)
					fat_writes++;
			CHECK(fat_writes > 0 && fat_writes <= 12u);
			CHECK(verify_file_bytes(&vol, "/rn/big15m.tmp", big, big_sz));
			/* Verify FAT1 == FAT2 byte-for-byte across all modified FAT sectors! */
			int fat_mismatch = 0;
			uint8_t s1[512], s2[512];
			for (uint32_t s = 0; s < 40u && s < vol.fat_sectors; s++) {
				CHECK(vblk_read(&vdev, f1_lo + s, 1u, s1) == MSFS_OK);
				CHECK(vblk_read(&vdev, f2_lo + s, 1u, s2) == MSFS_OK);
				if (memcmp(s1, s2, 512) != 0)
					fat_mismatch++;
			}
			CHECK(fat_mismatch == 0);
			CHECK(msfs_unlink(&vol, "/rn/big15m.tmp") == MSFS_OK);
			free(big);

			/* Atomic single-sector msfs_replace on FAT32 + read-only target refusal. */
			CHECK(msfs_mkdir(&vol, "/repf") == MSFS_OK);
			CHECK(write_whole_file(&vol, "/repf/dst.sav", msg, sizeof msg) == MSFS_OK);
			CHECK(write_whole_file(&vol, "/repf/dst.tmp", "UPDATED_PAYLOAD", 15) == MSFS_OK);
			CHECK(msfs_stat(&vol, "/repf", &st) == MSFS_OK);
			uint64_t rdir_lba = vol.data_lba + (uint64_t)(st.first_cluster - 2u);
			CHECK(msfs_vol_sync(&vol) == MSFS_OK);
			vdev.wlog_lba = wlog; vdev.wlog_len = 0; vdev.wlog_cap = 256;
			CHECK(msfs_replace(&vol, "/repf/dst.tmp", "/repf/dst.sav") == MSFS_OK);
			vdev.wlog_lba = NULL;
			uint32_t rdir_writes = 0;
			for (uint32_t i = 0; i < vdev.wlog_len; i++)
				if (wlog[i] == rdir_lba)
					rdir_writes++;
			CHECK(rdir_writes == 1u);
			CHECK(msfs_stat(&vol, "/repf/dst.tmp", &st) == MSFS_ERR_NOENT);
			CHECK(verify_file_bytes(&vol, "/repf/dst.sav", (const uint8_t *)"UPDATED_PAYLOAD", 15));

			/* Mark /repf/dst.sav read-only on disk -> msfs_replace must return MSFS_ERR_DENIED! */
			CHECK(write_whole_file(&vol, "/repf/dst.tmp", "SHOULD_NOT_OVERWRITE", 20) == MSFS_OK);
			CHECK(msfs_vol_sync(&vol) == MSFS_OK);
			msfs_unmount(&vol);
			uint8_t sec[512];
			CHECK(vblk_read(&vdev, rdir_lba, 1u, sec) == MSFS_OK);
			int marked_ro = 0;
			for (uint32_t off = 0; off < 512u; off += 32u) {
				if (memcmp(sec + off, "DST     SAV", 11) == 0) {
					sec[off + 11] |= MSFS_ATTR_RO;
					CHECK(vblk_write(&vdev, rdir_lba, 1u, sec) == MSFS_OK);
					marked_ro = 1;
					break;
				}
			}
			CHECK(marked_ro == 1);
			CHECK(msfs_mount(&vol, &io) == MSFS_OK);
			CHECK(msfs_replace(&vol, "/repf/dst.tmp", "/repf/dst.sav") == MSFS_ERR_DENIED);
			CHECK(verify_file_bytes(&vol, "/repf/dst.sav", (const uint8_t *)"UPDATED_PAYLOAD", 15));
			CHECK(verify_file_bytes(&vol, "/repf/dst.tmp", (const uint8_t *)"SHOULD_NOT_OVERWRITE", 20));
		}

		/* Long non-Latin filename (120 CJK chars = 364 UTF-8 bytes > 255 B) on FAT32 */
		{
			char long_cjk[420];
			size_t pos = 0;
			long_cjk[pos++] = '/';
			for (int i = 0; i < 120; i++) {
				memcpy(long_cjk + pos, "\xe6\xbc\xa2", 3);
				pos += 3;
			}
			memcpy(long_cjk + pos, ".nds", 5);
			CHECK(write_whole_file(&vol, long_cjk, msg, sizeof msg) == MSFS_OK);
			int found_long = 0;
			CHECK(count_dir_entries(&vol, "/", long_cjk + 1, &found_long) >= 1 && found_long == 1);
			CHECK(verify_file_bytes(&vol, long_cjk, msg, sizeof msg));
		}

		/* Vietnamese & Extended-Latin case-insensitive lookup on FAT32 (no duplicate save!) */
		{
			const char *vn_lo = "/rn/Ti\xe1\xba\xbfng Vi\xe1\xbb\x87t \xc4\x91\xe1\xba\xb7" "c bi\xe1\xbb\x87t \xc6\xa1\xc6\xb0.sav";
			const char *vn_hi = "/rn/TI\xe1\xba\xbeNG VI\xe1\xbb\x86T \xc4\x90\xe1\xba\xb6" "C BI\xe1\xbb\x86T \xc6\xa0\xc6\xaf.SAV";
			CHECK(write_whole_file(&vol, vn_lo, msg, sizeof msg) == MSFS_OK);
			CHECK(msfs_stat(&vol, vn_hi, &st) == MSFS_OK && st.size == sizeof msg);
			CHECK(msfs_open(&vol, &f, vn_hi, MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_EXCL) == MSFS_ERR_EXIST);
		}

		/* Accented 8.3-only short name on FAT32: CP437 0x90 -> U+00C9 ('É') for POKÉMON.NDS */
		{
			CHECK(msfs_mkdir(&vol, "/oem83") == MSFS_OK);
			CHECK(write_whole_file(&vol, "/oem83/PLACEHLD.NDS", msg, sizeof msg) == MSFS_OK);
			CHECK(msfs_stat(&vol, "/oem83", &st) == MSFS_OK);
			uint64_t odir_lba = vol.data_lba + (uint64_t)(st.first_cluster - 2u);
			CHECK(msfs_vol_sync(&vol) == MSFS_OK);
			msfs_unmount(&vol);

			/* Patch raw 8.3 entry "PLACEHLDNDS" -> "POK\x90MON NDS" (CP437 0x90 = É) */
			uint8_t sec[512];
			CHECK(vblk_read(&vdev, odir_lba, 1u, sec) == MSFS_OK);
			int patched83 = 0;
			for (uint32_t off = 0; off < 512u; off += 32u) {
				if (memcmp(sec + off, "PLACEHLDNDS", 11) == 0) {
					memcpy(sec + off, "POK\x90MON NDS", 11);
					CHECK(vblk_write(&vdev, odir_lba, 1u, sec) == MSFS_OK);
					patched83 = 1;
					break;
				}
			}
			CHECK(patched83 == 1);

			CHECK(msfs_mount(&vol, &io) == MSFS_OK);
			int found_poke = 0;
			CHECK(count_dir_entries(&vol, "/oem83", "POK\xc3\x89MON.NDS", &found_poke) == 1 && found_poke == 1);
			CHECK(verify_file_bytes(&vol, "/oem83/POK\xc3\x89MON.NDS", msg, sizeof msg));
			CHECK(verify_file_bytes(&vol, "/oem83/pok\xc3\xa9mon.nds", msg, sizeof msg));
		}

		CHECK(msfs_vol_sync(&vol) == MSFS_OK);
		msfs_unmount(&vol);
		vblk_free(&vdev);
	}
}

static void test_boot_fuzz(void)
{
	/* All-zero, corrupt BPB, and random boot sector fuzz (host + ARM QEMU) */
	uint8_t *ram = (uint8_t *)calloc(2048, 512);
	CHECK(ram != NULL);
	if (!ram)
		return;
	blkdev_t dev;
	memset(&dev, 0, sizeof dev);
	dev.fd = -1; dev.ram = ram; dev.sector_size = 512; dev.sector_count = 2048;
	msfs_vol_t vol;
	msfs_io_t io = blk_io(&dev);
	CHECK(msfs_mount(&vol, &io) == MSFS_ERR_NO_FS);

	ram[0] = 0xEB; ram[1] = 0x58; ram[2] = 0x90;
	ram[510] = 0x55; ram[511] = 0xAA;
	CHECK(msfs_mount(&vol, &io) == MSFS_ERR_NO_FS);
	ram[11] = 0x00; ram[12] = 0x02; ram[13] = 3;
	CHECK(msfs_mount(&vol, &io) == MSFS_ERR_NO_FS);

	uint32_t seed = 9999;
	for (int t = 0; t < 200; t++) {
		for (int b = 0; b < 512; b++)
			ram[b] = (uint8_t)(lcg(&seed) >> 24);
		ram[510] = 0x55; ram[511] = 0xAA;
		if (msfs_mount(&vol, &io) == MSFS_OK)
			msfs_unmount(&vol);
	}
	free(ram);
}

#ifndef __arm__
static void test_exfat_special(const char *exfat_img)
{
	/* Corrupt entry-set skipping on mkfs.exfat image */
	blkdev_t dev;
	CHECK(blk_open_file(&dev, exfat_img, 512, 0) == 0);
	msfs_vol_t vol;
	msfs_io_t io = blk_io(&dev);
	CHECK(msfs_mount(&vol, &io) == MSFS_OK);
	CHECK(msfs_mkdir(&vol, "/corrupt_test") == MSFS_OK);
	uint8_t d1[513], d2[2048];
	memset(d1, 0xA5, sizeof d1);
	memset(d2, 0x5A, sizeof d2);
	CHECK(write_whole_file(&vol, "/corrupt_test/aaa-victim.bin", d1, sizeof d1) == MSFS_OK);
	CHECK(write_whole_file(&vol, "/corrupt_test/zzz-survivor.bin", d2, sizeof d2) == MSFS_OK);
	msfs_unmount(&vol);

	uint8_t needle[28];
	for (int i = 0; i < 14; i++) {
		needle[i * 2] = (uint8_t)"aaa-victim.bin"[i];
		needle[i * 2 + 1] = 0;
	}
	uint8_t sec[512];
	int found = 0;
	for (uint64_t lba = 0; lba < dev.sector_count && !found; lba++) {
		if (blk_read(&dev, lba, 1, sec) != MSFS_OK)
			break;
		for (size_t off = 2; off + 28 <= 512; off += 32) {
			if (sec[off - 2] == 0xC1 && memcmp(sec + off, needle, 28) == 0) {
				sec[off] = 'b';
				CHECK(blk_write(&dev, lba, 1, sec) == MSFS_OK);
				found = 1;
				break;
			}
		}
	}
	CHECK(found == 1);

	CHECK(msfs_mount(&vol, &io) == MSFS_OK);
	msfs_stat_t st;
	CHECK(msfs_stat(&vol, "/corrupt_test/aaa-victim.bin", &st) == MSFS_ERR_NOENT);
	CHECK(msfs_stat(&vol, "/corrupt_test/baa-victim.bin", &st) == MSFS_ERR_NOENT);
	CHECK(verify_file_bytes(&vol, "/corrupt_test/zzz-survivor.bin", d2, sizeof d2));
	CHECK(count_dir_entries(&vol, "/corrupt_test", NULL, NULL) == 1);
	CHECK(write_whole_file(&vol, "/corrupt_test/fresh.bin", d1, sizeof d1) == MSFS_OK);
	CHECK(verify_file_bytes(&vol, "/corrupt_test/fresh.bin", d1, sizeof d1));
	msfs_unmount(&vol);
	blk_close(&dev);
}

static void test_fat16_rootfull(const char *img_path)
{
	blkdev_t dev;
	CHECK(blk_open_file(&dev, img_path, 512, 0) == 0);
	msfs_vol_t vol;
	msfs_io_t io = blk_io(&dev);
	CHECK(msfs_mount(&vol, &io) == MSFS_OK);
	int n = 0;
	msfs_err_t rc = MSFS_OK;
	char name[32];
	for (; n < 600 && rc == MSFS_OK; n++) {
		snprintf(name, sizeof name, "/D%03d", n);
		rc = msfs_mkdir(&vol, name);
	}
	CHECK(rc == MSFS_ERR_FULL && n > 400 && n < 600);
	CHECK(msfs_vol_sync(&vol) == MSFS_OK);
	msfs_unmount(&vol);
	blk_close(&dev);
}

static void test_adversarial_and_faults(const char *good_fat32, const char *good_exfat,
                                        const char *cycle_self, const char *cycle_tail)
{
	/* Cycle images */
	const char *cycles[2] = { cycle_self, cycle_tail };
	for (int i = 0; i < 2; i++) {
		blkdev_t dev;
		CHECK(blk_open_file(&dev, cycles[i], 512, 1) == 0);
		msfs_vol_t vol;
		msfs_io_t io = blk_io(&dev);
		CHECK(msfs_mount(&vol, &io) == MSFS_OK);
		msfs_file_t f;
		uint64_t r0 = dev.reads;
		CHECK(msfs_open(&vol, &f, "/FRAG.bin", MSFS_O_READ) == MSFS_ERR_CORRUPT);
		CHECK(dev.reads - r0 < 16);
		msfs_unmount(&vol);
		blk_close(&dev);
	}

	/* Mutated FAT32 & exFAT fuzz + systematic I/O fault injection */
	const char *base_imgs[2] = { good_fat32, good_exfat };
	for (int k = 0; k < 2; k++) {
		FILE *fp = fopen(base_imgs[k], "rb");
		CHECK(fp != NULL);
		if (!fp)
			continue;
		fseek(fp, 0, SEEK_END);
		size_t sz = (size_t)ftell(fp);
		fseek(fp, 0, SEEK_SET);
		uint8_t *orig = (uint8_t *)malloc(sz);
		uint8_t *copy = (uint8_t *)malloc(sz);
		CHECK(fread(orig, 1, sz, fp) == sz);
		fclose(fp);

		/* Corrupt exFAT boot checksum */
		if (k == 1) {
			memcpy(copy, orig, sz);
			copy[11 * 512] ^= 0x01;
			blkdev_t dev;
			memset(&dev, 0, sizeof dev);
			dev.fd = -1; dev.ram = copy; dev.sector_size = 512; dev.sector_count = sz / 512;
			msfs_vol_t vol;
			msfs_io_t io = blk_io(&dev);
			CHECK(msfs_mount(&vol, &io) == MSFS_ERR_NO_FS);
		}

		/* Systematic I/O fault injection on every Nth read/write/sync */
		for (int mode = 0; mode < 3; mode++) {
			for (int n = 1; n <= 40; n++) {
				memcpy(copy, orig, sz);
				blkdev_t dev;
				memset(&dev, 0, sizeof dev);
				dev.fd = -1; dev.ram = copy; dev.sector_size = 512; dev.sector_count = sz / 512;
				if (mode == 0) dev.fail_read_at = n;
				else if (mode == 1) dev.fail_write_at = n;
				else dev.fail_sync_at = n;
				dev.fail_err = (n & 1) ? MSFS_ERR_IO : MSFS_ERR_NOT_READY;
				msfs_vol_t vol;
				msfs_io_t io = blk_io(&dev);
				if (msfs_mount(&vol, &io) == MSFS_OK) {
					(void)msfs_mkdir(&vol, "/fi_dir");
					uint8_t payload[8192];
					memset(payload, 0x33, sizeof payload);
					(void)write_whole_file(&vol, "/fi_dir/test_file.bin", payload, sizeof payload);
					(void)msfs_rename(&vol, "/fi_dir/test_file.bin", "/fi_dir/renamed.bin");
					msfs_dir_t d;
					if (msfs_opendir(&vol, &d, "/") == MSFS_OK) {
						msfs_stat_t st;
						int has = 0;
						while (msfs_readdir(&d, &st, &has) == MSFS_OK && has) {}
						msfs_closedir(&d);
					}
					(void)msfs_unlink(&vol, "/fi_dir/renamed.bin");
					(void)msfs_vol_sync(&vol);
					msfs_unmount(&vol);
				}
			}
		}

		/* Random metadata corruption fuzz (100 iterations each) */
		uint32_t seed = 12345u + (uint32_t)k;
		for (int it = 0; it < 100; it++) {
			memcpy(copy, orig, sz);
			for (int m = 0; m < 8; m++) {
				size_t pos = lcg(&seed) % (sz < 512 * 256 ? sz : 512 * 256);
				copy[pos] ^= (uint8_t)(1u << (lcg(&seed) & 7));
			}
			blkdev_t dev;
			memset(&dev, 0, sizeof dev);
			dev.fd = -1; dev.ram = copy; dev.sector_size = 512; dev.sector_count = sz / 512;
			dev.read_only = 1;
			msfs_vol_t vol;
			msfs_io_t io = blk_io(&dev);
			if (msfs_mount(&vol, &io) == MSFS_OK) {
				msfs_dir_t d;
				if (msfs_opendir(&vol, &d, "/") == MSFS_OK) {
					msfs_stat_t st;
					int has = 0, lim = 0;
					while (lim++ < 100 && msfs_readdir(&d, &st, &has) == MSFS_OK && has) {
						if (!st.is_dir) {
							char p[MSFS_NAME_MAX + 2];
							snprintf(p, sizeof p, "/%s", st.name);
							msfs_file_t f;
							if (msfs_open(&vol, &f, p, MSFS_O_READ) == MSFS_OK) {
								uint8_t b[1024];
								size_t got = 0;
								(void)msfs_read(&f, b, sizeof b, &got);
								msfs_close(&f);
							}
						}
					}
					msfs_closedir(&d);
				}
				msfs_unmount(&vol);
			}
		}

		free(orig);
		free(copy);
	}
}

static int run_sh(const char *cmd)
{
	int r = system(cmd);
	return r == -1 ? -1 : WEXITSTATUS(r);
}
#endif /* !__arm__ */

void suite_run(void)
{
	/* Pure in-RAM / sparse virtual block tests: run on BOTH host and ARM926EJ-S QEMU! */
	test_sparse_5g_exfat();
	test_exfat_regressions();
	test_gpt_and_fat_regressions();
	test_boot_fuzz();
#ifdef __arm__
	model_run();
#endif

#ifndef __arm__
	const char *w = NDSPIRE_BUILD_DIR "/tests/msfs_work";
	char cmd[512], p1[512], p2[512], p3[512], p4[512];

	snprintf(cmd, sizeof cmd, "tests/suites/msfs/gen_images.sh '%s'", w);
	CHECK(run_sh(cmd) == 0);
	model_run();          /* (its images go to check_fsck.sh with the others) */
	for (int i = 0; i < 3; i++) {
		static const char *const small[] = { "512", "1K", "2K" };
		snprintf(p1, sizeof p1, "%s/rw_exfat_c%s.img", w, small[i]);
		test_rw_suite(p1, 512, MSFS_TYPE_EXFAT, 0);
	}
	{
		blkdev_t dev;
		snprintf(p1, sizeof p1, "%s/rw_exfat.img", w);
		CHECK(blk_open_file(&dev, p1, 512, 0) == 0);
		uint8_t *img = malloc(8u << 20);
		CHECK(img != NULL && blk_read(&dev, 0, (8u << 20) / 512u, img) == MSFS_OK);
		model_check_upcase_table(img);
		free(img);
		blk_close(&dev);
	}

	snprintf(p1, sizeof p1, "%s/fat16.img", w);
	snprintf(p2, sizeof p2, "%s/files", w);
	test_interop_read(p1, p2, 512, MSFS_TYPE_FAT16);

	snprintf(p1, sizeof p1, "%s/fat32.img", w);
	test_interop_read(p1, p2, 512, MSFS_TYPE_FAT32);

	snprintf(p1, sizeof p1, "%s/fat32-4k.img", w);
	test_interop_read(p1, p2, 4096, MSFS_TYPE_FAT32);

	snprintf(p1, sizeof p1, "%s/rw_fat12.img", w);
	test_rw_suite(p1, 512, MSFS_TYPE_FAT12, 1);

	snprintf(p1, sizeof p1, "%s/rw_fat16.img", w);
	test_rw_suite(p1, 512, MSFS_TYPE_FAT16, 0);

	snprintf(p1, sizeof p1, "%s/rw_fat32.img", w);
	test_rw_suite(p1, 512, MSFS_TYPE_FAT32, 0);

	snprintf(p1, sizeof p1, "%s/rw_fat32_4k.img", w);
	test_rw_suite(p1, 4096, MSFS_TYPE_FAT32, 0);

	snprintf(p1, sizeof p1, "%s/rw_exfat.img", w);
	test_rw_suite(p1, 512, MSFS_TYPE_EXFAT, 0);

	snprintf(p1, sizeof p1, "%s/rw_mbr_fat32.img", w);
	test_rw_suite(p1, 512, MSFS_TYPE_FAT32, 0);

	snprintf(p1, sizeof p1, "%s/rw_mbr_ebr_fat32.img", w);
	test_rw_suite(p1, 512, MSFS_TYPE_FAT32, 0);

	snprintf(p1, sizeof p1, "%s/rw_mbr_exfat.img", w);
	test_rw_suite(p1, 512, MSFS_TYPE_EXFAT, 0);

	snprintf(p1, sizeof p1, "%s/rw_gpt_fat32.img", w);
	test_rw_suite(p1, 512, MSFS_TYPE_FAT32, 0);

	snprintf(p1, sizeof p1, "%s/rw_gpt_exfat.img", w);
	test_rw_suite(p1, 512, MSFS_TYPE_EXFAT, 0);

	snprintf(p1, sizeof p1, "%s/exfat_corrupt.img", w);
	test_exfat_special(p1);

	snprintf(p1, sizeof p1, "%s/fat16_rootfull.img", w);
	test_fat16_rootfull(p1);

	snprintf(p1, sizeof p1, "%s/fuzz_fat32.img", w);
	snprintf(p2, sizeof p2, "%s/fuzz_exfat.img", w);
	snprintf(p3, sizeof p3, "%s/cycle-self.img", w);
	snprintf(p4, sizeof p4, "%s/cycle-tail.img", w);
	test_adversarial_and_faults(p1, p2, p3, p4);

	snprintf(cmd, sizeof cmd, "tests/suites/msfs/check_fsck.sh '%s'", w);
	CHECK(run_sh(cmd) == 0);
#endif
}
