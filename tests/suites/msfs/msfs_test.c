/* Written from scratch for NDSpire to test clean-room msfs (FAT12/FAT16/FAT32 + exFAT + MBR/EBR/GPT). */
#include "check.h"
#include "msfs.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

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
	} else {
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
	} else {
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

/* ---- Sparse in-RAM virtual block device for >4 GiB exFAT tests (zero disk usage) ---- */

typedef struct {
	uint64_t lba;
	uint8_t data[512];
} vsec_t;

typedef struct {
	vsec_t *secs;
	uint32_t count, cap;
	uint64_t sector_count;
	int read_only;
} vblk_t;

static void vblk_init(vblk_t *v, uint64_t sector_count)
{
	memset(v, 0, sizeof *v);
	v->sector_count = sector_count;
}

static void vblk_free(vblk_t *v)
{
	free(v->secs);
	memset(v, 0, sizeof *v);
}

static int vblk_read(void *ctx, uint64_t lba, uint32_t count, void *buf)
{
	vblk_t *v = (vblk_t *)ctx;
	if (!buf || count == 0 || lba >= v->sector_count || count > v->sector_count - lba)
		return MSFS_ERR_BAD_ARG;
	for (uint32_t i = 0; i < count; i++) {
		uint8_t *dst = (uint8_t *)buf + (size_t)i * 512u;
		memset(dst, 0, 512u);
		for (uint32_t j = 0; j < v->count; j++) {
			if (v->secs[j].lba == lba + i) {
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
	for (uint32_t i = 0; i < count; i++) {
		const uint8_t *src = (const uint8_t *)buf + (size_t)i * 512u;
		int found = 0;
		for (uint32_t j = 0; j < v->count; j++) {
			if (v->secs[j].lba == lba + i) {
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
			v->secs[v->count].lba = lba + i;
			memcpy(v->secs[v->count].data, src, 512u);
			v->count++;
		}
	}
	return MSFS_OK;
}

static int vblk_sync(void *ctx)
{
	(void)ctx;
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

static void test_exfat_special(const char *exfat_img)
{
	/* Part A: Corrupt entry-set skipping */
	{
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

	/* Part B & C: >4 GiB exFAT LBA write/read AND >4 GiB file size & 64-bit random seek/read
	 * on an in-RAM sparse 5 GiB virtual block device (works under capmem.sh 2 GiB file limit!). */
	{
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

	/* All-zero, corrupt BPB, and random boot sector fuzz */
	{
		uint8_t *ram = (uint8_t *)calloc(2048, 512);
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
							char p[300];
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

void suite_run(void)
{
	const char *w = NDSPIRE_BUILD_DIR "/tests/msfs_work";
	char cmd[512], p1[512], p2[512], p3[512], p4[512];

	snprintf(cmd, sizeof cmd, "tests/suites/msfs/gen_images.sh '%s'", w);
	CHECK(run_sh(cmd) == 0);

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
}
