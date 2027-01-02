/* nspire-usbms: drive state, a small read cache, a run of blocks waiting to
 * be written, clean-room msfs glue and the file API of usbms.h. The USB side
 * comes from usbms_platform.h. */
#include "usbms.h"
#include "usbms_platform.h"
#include "msfs/msfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Small reads (FAT and directory sectors, the ends of unaligned file reads)
 * go through CACHE_SLOTS aligned windows, least recently used out; reads of a
 * whole window or more go straight into the caller's buffer. Each USB command
 * costs about a millisecond or more, so reading 64 KB (one READ(10)) instead of 512 bytes is
 * nearly free and saves the next dozens of commands. */
#define CACHE_BYTES (64u * 1024u)
/* 2026-11-18: 4 still. Fewer cost a save: a save walks the path's folders,
 * the FAT and the folder it lists after, more windows than 3. With 3, gpSP's
 * drive_tests (FAT32, 512-byte clusters) took 81 commands for a state's save
 * instead of 63 and 19 instead of 8 to read 3 states' headers (FAT16: 22
 * instead of 16, 9 instead of 5); usbms_test's costs (bench), with 2: each
 * 70 KB state saved over 5 commands and 320 KB of reads more on FAT16/FAT32.
 * (A ROM's reads go around the cache: the same with any.) The cache is held
 * only while a drive is open (mem_take).
 * What a slot holds decides how long it stays. The blocks of folders and the
 * FAT (meta) are wanted again by the next call, a file's are mostly not: a
 * list of games that looks into each file (its header here, its banner there)
 * went round all four slots and read the folder and the FAT again for every
 * game. So the slots of files go first, until a folder's or the FAT's was not
 * asked for during META_KEEP misses (a game that only reads its ROM has all
 * four again after that many). */
#define CACHE_SLOTS 4
#define META_KEEP 16u

struct slot { uint32_t base, blocks, age, miss; int valid, meta; uint8_t *buf; };

static struct {
	int started, state, mounted;
	uint32_t attach_seen;   /* attach generation we last opened */
	uint32_t epoch;         /* bumps on every mount; older handles are dead */
	msc_dev_t dev;
	msfs_vol_t fs;
	struct slot cache[CACHE_SLOTS];
	uint32_t clock, hits, misses;
	char status[96];
	/* Writing. Blocks that follow each other wait here and go out as one
	 * WRITE(10) of up to CACHE_BYTES, in the exact order msfs wrote them
	 * (the drive gets every block in that order, as without this). Sent
	 * before any block that does not follow them, before a read of them,
	 * and at every sync (each writing call of usbms.h ends in one):
	 * nothing stays here once a call returns. */
	uint8_t *wbuf;
	uint32_t wlba, wblocks;
	int unsynced;           /* something went to the drive since its last SYNCHRONIZE CACHE */
	int werr;               /* the first MSC_* error of a write since the writing call began */
	int last_error;         /* usbms_error() */
	size_t handle_bytes;    /* the open files' and folders' memory (usbms_mem_held) */
	time_t wbuf_used;       /* when a writing call last ended (the write buffer's idle time: usbms_tick) */
	time_t index_used;      /* when a folder was last read or a file opened (usbms_tick: the folder index) */
	int unsure;             /* usbms_commit_unsure() */
	uint32_t unbuffered;    /* writes that went out unbuffered: no memory for the write buffer */
	int no_memory;          /* the drive in could not be opened: not enough memory (usbms_no_memory) */
	int small_read;         /* usbms_read_small: read exact requested sectors on miss */
} g;

/* safe: usbms_create_safe's, for path, which follows the struct; by_tmp: through "<path>.tmp" */
struct usbms_file { msfs_file_t fil; uint32_t epoch; int writing, failed, safe, by_tmp; size_t bytes; char path[]; };
struct usbms_dir { msfs_dir_t dir; uint32_t epoch; };

static const char *const PLUG_IN = "Plug in the USB drive (if it's in, unplug it and plug it back in)";

static void set_status(const char *s) { snprintf(g.status, sizeof g.status, "%s", s); }

static void cache_clear(void)
{
	for (int i = 0; i < CACHE_SLOTS; i++)
		g.cache[i].valid = 0;
}

/* ---- memory (2026-11-18) ----
 * Nothing at usbms_start: the read cache and the transport's memory are
 * taken when a drive is attached (mem_take, from usbms_poll) and given back
 * when it is gone or can't be used (mem_give_back): 0 bytes while no drive is
 * in (on the calculator, the transport's slots: a few words, and memory the
 * OS may still write into, kept for good). The write buffer is taken at a
 * write and kept through a burst of writing calls (a save is several): given
 * back by usbms_tick once none came for USBMS_WBUF_IDLE_S seconds, by
 * usbms_trim, and when the drive is unmounted; never while blocks wait in it. */
#define USBMS_WBUF_IDLE_S 3
/* (msfs's index of the folder listed last, 8 bytes a name: while a list is looked through) */
#define USBMS_INDEX_IDLE_S 10

static void wb_release(void)
{
	if (g.wblocks)
		return;
	free(g.wbuf);
	g.wbuf = NULL;
}

void usbms_tick(void)
{
	time_t now;
	int index = msfs_vol_mem_bytes(&g.fs) != 0;
	if ((!g.wbuf || g.wblocks) && !index)
		return;
	now = time(NULL);
	if (now - g.wbuf_used >= USBMS_WBUF_IDLE_S || now < g.wbuf_used)
		wb_release();
	if (index && (now - g.index_used >= USBMS_INDEX_IDLE_S || now < g.index_used))
		msfs_vol_trim(&g.fs);
}

void usbms_trim(void)
{
	wb_release();
	msfs_vol_trim(&g.fs);
}

static void mem_give_back(void)
{
	msfs_vol_trim(&g.fs);
	for (int i = 0; i < CACHE_SLOTS; i++) {
		free(g.cache[i].buf);
		g.cache[i].buf = NULL;
		g.cache[i].valid = 0;
	}
	wb_release();
	usbms_platform_mem_give_back();
}

/* 0, or -1 with nothing kept: not enough memory for the drive */
static int mem_take(void)
{
	if (usbms_platform_mem_take() != 0)
		return -1;
	for (int i = 0; i < CACHE_SLOTS; i++) {
		if (!g.cache[i].buf && !(g.cache[i].buf = malloc(CACHE_BYTES))) {
			mem_give_back();
			return -1;
		}
		g.cache[i].valid = 0;
	}
	return 0;
}

size_t usbms_mem_held(void)
{
	size_t n = g.handle_bytes + usbms_platform_mem_held();
	for (int i = 0; i < CACHE_SLOTS; i++)
		if (g.cache[i].buf)
			n += CACHE_BYTES;
	return n + (g.wbuf ? CACHE_BYTES : 0) + msfs_vol_mem_bytes(&g.fs);
}

/* The blocks waiting to be written, written. */
static int wb_flush(void)
{
	if (!g.wblocks)
		return MSC_OK;
	uint32_t n = g.wblocks;
	g.wblocks = 0;
	g.unsynced = 1;
	int r = msc_write(&g.dev, g.wlba, n, g.wbuf);
	if (r != MSC_OK && !g.werr)
		g.werr = r;
	return r;
}

/* Before the drive is read: what waits for these blocks goes out first. */
static int wb_before_read(uint32_t lba, uint32_t count)
{
	if (g.wblocks && lba < g.wlba + g.wblocks && g.wlba < lba + count)
		return wb_flush();
	return MSC_OK;
}

/* Blocks msfs writes: the read cache holds them as written. */
static void cache_written(uint32_t lba, uint32_t count, const uint8_t *data)
{
	uint32_t bs = g.dev.block_size;
	for (int i = 0; i < CACHE_SLOTS; i++) {
		struct slot *c = &g.cache[i];
		if (!c->valid || lba >= c->base + c->blocks || c->base >= lba + count)
			continue;
		uint32_t from = lba > c->base ? lba : c->base;
		uint32_t to = lba + count < c->base + c->blocks ? lba + count : c->base + c->blocks;
		memcpy(c->buf + (from - c->base) * bs, data + (from - lba) * bs, (to - from) * bs);
	}
}

static int cached_write(uint32_t lba, uint32_t count, const uint8_t *data)
{
	msc_dev_t *d = &g.dev;
	uint32_t bs = d->block_size, per = CACHE_BYTES / bs;
	if (!g.attach_seen || usbms_platform_attached() != g.attach_seen)
		return MSC_GONE;
	if (g.werr)
		return g.werr;         /* a write failed: nothing more until the drive is read again (remount) */
	cache_written(lba, count, data);
	/* Only blocks that follow the ones waiting join them. A block that waits and is written again
	 * (such as a folder's sector) flushes the waiting run first so writes reach the drive in exact
	 * order. Contiguous runs larger than CACHE_BYTES fill and flush wbuf, send whole CACHE_BYTES
	 * chunks directly from data, and hold any trailing remainder in wbuf for the next write. */
	if (g.wblocks && lba != g.wlba + g.wblocks) {
		int r = wb_flush();
		if (r != MSC_OK)
			return r;
	}
	if (!g.wbuf && (g.wblocks || (count % per) != 0) && !(g.wbuf = malloc(CACHE_BYTES)))
		g.unbuffered++;            /* (counted for the program's log: usbms_info) */
	/* (no memory for it: each write goes out by itself, slower, the same bytes) */
	if (!g.wbuf) {
		g.unsynced = 1;
		int r = msc_write(d, lba, count, data);
		if (r != MSC_OK && !g.werr)
			g.werr = r;
		return r;
	}
	if (g.wblocks) {
		uint32_t room = per - g.wblocks;
		uint32_t take = count < room ? count : room;
		memcpy(g.wbuf + g.wblocks * bs, data, take * bs);
		g.wblocks += take;
		lba += take;
		data += take * bs;
		count -= take;
		if (g.wblocks == per) {
			int r = wb_flush();
			if (r != MSC_OK)
				return r;
		}
		if (!count)
			return MSC_OK;
	}
	if (count >= per) {
		uint32_t whole = count - (count % per);
		g.unsynced = 1;
		int r = msc_write(d, lba, whole, data);
		if (r != MSC_OK) {
			if (!g.werr)
				g.werr = r;
			return r;
		}
		lba += whole;
		data += whole * bs;
		count -= whole;
	}
	if (count) {
		memcpy(g.wbuf, data, count * bs);
		g.wlba = lba;
		g.wblocks = count;
	}
	return MSC_OK;
}

/* The slot a miss reads into: an empty one; else the least recently used, a folder's or the FAT's only when it was
 * not asked for lately or when all of them are such. */
static struct slot *slot_to_fill(void)
{
	struct slot *old = NULL, *oldest = &g.cache[0];
	for (int i = 0; i < CACHE_SLOTS; i++) {
		struct slot *c = &g.cache[i];
		if (!c->valid)
			return c;
		if (c->age < oldest->age)
			oldest = c;
		if ((!c->meta || g.misses - c->miss > META_KEEP) && (!old || c->age < old->age))
			old = c;
	}
	return old ? old : oldest;
}

static int cached_read(uint32_t lba, uint32_t count, uint8_t *out)
{
	msc_dev_t *d = &g.dev;
	if (!out || !count || !d->blocks || lba >= d->blocks || count > d->blocks - lba)
		return MSC_EIO;
	if (!g.attach_seen || usbms_platform_attached() != g.attach_seen)
		return MSC_GONE;
	uint32_t per = CACHE_BYTES / d->block_size;
	if (count < per && !g.cache[0].buf)
		return MSC_EIO;           /* (never: a drive is mounted with its cache) */
	if (count >= per) {
		int w = wb_before_read(lba, count);
		return w != MSC_OK ? w : msc_read(d, lba, count, out);
	}
	uint32_t run = g.fs.data_run;             /* (the file's blocks the whole read wants from lba on) */
	int meta = run == 0;
	int small = !meta && (g.fs.data_lazy || g.small_read);
	if (run < count)
		run = count;
	while (count) {
		struct slot *s = NULL;
		for (int i = 0; i < CACHE_SLOTS && !s; i++)
			if (g.cache[i].valid && lba - g.cache[i].base < g.cache[i].blocks)
				s = &g.cache[i];
		if (s)
			g.hits++;
		else {
			g.misses++;
			s = slot_to_fill();
			s->valid = s->meta = 0;
			/* An aligned window; or from lba on, when what is read would take two of them (a 32 KB page of a
			 * ROM whose clusters do not start on a window's edge, a compressed one that starts anywhere):
			 * one command instead of two. Lazy header/banner peeks use a 4 KB window and explicit small
			 * probes read only the requested sectors, avoiding 64 KB read amplification. */
			uint32_t win = per;
			if (small) {
				uint32_t minw = g.small_read ? 1u : (4096u / d->block_size);
				if (!minw)
					minw = 1u;
				win = run < minw ? minw : run;
				if (win > per)
					win = per;
			}
			s->base = lba - lba % win;
			if (run > s->base + win - lba)
				s->base = lba;
			s->blocks = d->blocks - s->base < win ? d->blocks - s->base : win;
			int r = wb_before_read(s->base, s->blocks);
			if (r == MSC_OK)
				r = msc_read(d, s->base, s->blocks, s->buf);
			if (r != MSC_OK)
				return r;
			s->valid = 1;
		}
		s->age = ++g.clock;
		s->miss = g.misses;
		s->meta |= meta;
		uint32_t n = s->base + s->blocks - lba;
		if (n > count)
			n = count;
		memcpy(out, s->buf + (lba - s->base) * d->block_size, n * d->block_size);
		out += n * d->block_size;
		lba += n;
		count -= n;
		run -= n;
	}
	return MSC_OK;
}

/* ---- msfs block device interface (one drive) ---- */

static int dev_ready(void)
{
	return g.dev.blocks && g.attach_seen && usbms_platform_attached() == g.attach_seen;
}

static int blk_read_sectors(void *ctx, uint64_t lba, uint32_t count, void *buf)
{
	(void)ctx;
	if (!dev_ready())
		return MSFS_ERR_NOT_READY;
	if (!buf || !count || lba > 0xffffffffu || lba >= g.dev.blocks ||
	    count > g.dev.blocks - (uint32_t)lba)
		return MSFS_ERR_BAD_ARG;
	int r = cached_read((uint32_t)lba, count, (uint8_t *)buf);
	if (r == MSC_OK)
		return MSFS_OK;
	return r == MSC_GONE ? MSFS_ERR_NOT_READY : MSFS_ERR_IO;
}

static int blk_write_sectors(void *ctx, uint64_t lba, uint32_t count, const void *buf)
{
	(void)ctx;
	if (!dev_ready())
		return MSFS_ERR_NOT_READY;
	if (!buf || !count || lba > 0xffffffffu || lba >= g.dev.blocks ||
	    count > g.dev.blocks - (uint32_t)lba)
		return MSFS_ERR_BAD_ARG;
	if (g.dev.write_protected)
		return MSFS_ERR_READONLY;
	int r = cached_write((uint32_t)lba, count, (const uint8_t *)buf);
	if (r == MSC_OK)
		return MSFS_OK;
	if (r == MSC_PROTECTED)
		return MSFS_ERR_READONLY;
	return r == MSC_GONE ? MSFS_ERR_NOT_READY : MSFS_ERR_IO;
}

static int blk_sync(void *ctx)
{
	(void)ctx;
	if (!dev_ready())
		return MSFS_ERR_NOT_READY;
	int r = g.werr ? g.werr : wb_flush();
	if (r == MSC_OK && g.unsynced) {
		r = msc_sync(&g.dev);
		if (r == MSC_OK)
			g.unsynced = 0;
		else if (!g.werr)
			g.werr = r;
	}
	if (r == MSC_OK)
		return MSFS_OK;
	if (r == MSC_PROTECTED)
		return MSFS_ERR_READONLY;
	return r == MSC_GONE ? MSFS_ERR_NOT_READY : MSFS_ERR_IO;
}

static uint64_t blk_now_unix(void *ctx)
{
	(void)ctx;
	time_t now = time(NULL);
	return now > 0 ? (uint64_t)now : 0u;
}

static msfs_err_t mount_fs(void)
{
	msfs_io_t io;
	io.ctx = NULL;
	io.sector_size = g.dev.block_size;
	io.sector_count = g.dev.blocks;
	io.read_sectors = blk_read_sectors;
	io.write_sectors = blk_write_sectors;
	io.sync = blk_sync;
	io.now_unix = blk_now_unix;
	return msfs_mount(&g.fs, &io);
}

/* ---- drive state ---- */

static int attached(void)
{
	return g.attach_seen && usbms_platform_attached() == g.attach_seen;
}

static void unmount(void)
{
	if (g.mounted)
		msfs_unmount(&g.fs);
	g.mounted = 0;
	g.dev.blocks = 0;
	g.wblocks = 0;
	g.unsynced = g.werr = 0;
	cache_clear();
	wb_release();
}

int usbms_start(void)
{
	if (g.started)
		return 0;
	g.wblocks = 0;                /* (no memory yet: mem_take, when a drive is attached) */
	if (usbms_platform_start() != 0) {
		set_status("USB driver could not be installed");
		return -1;
	}
	g.started = 1;
	g.state = USBMS_NONE;
	g.attach_seen = 0;
	set_status(PLUG_IN);
	return 0;
}

void usbms_stop(void)
{
	if (!g.started)
		return;
	/* (a replaced file's clusters, freed after the last SYNC: the drive may be unplugged next) */
	if (g.mounted && g.unsynced && !g.werr && !g.wblocks && attached() && !usbms_platform_stalled())
		(void)msc_sync(&g.dev);
	unmount();
	g.epoch++;
	usbms_platform_stop();
	mem_give_back();
	g.started = 0;
	g.state = USBMS_NONE;
}

static const char *fs_error(msfs_err_t rc)
{
	switch (rc) {
	case MSFS_ERR_NO_FS: return "Format the USB drive as exFAT or FAT32 to use it";
	case MSFS_ERR_IO: case MSFS_ERR_NOT_READY: return "Can't read the USB drive";
	default: return "Can't open the USB drive's files";
	}
}

int usbms_poll(void)
{
	if (!g.started)
		return USBMS_NONE;
	uint32_t a = usbms_platform_attached();
	if (a == 0) {
		if (g.attach_seen) {
			unmount();
			g.epoch++;
			set_status(g.state == USBMS_READY ? "USB drive removed" : PLUG_IN);
			g.attach_seen = 0;
		}
		mem_give_back();              /* (each poll: the transport's comes free once its detach is done) */
		g.no_memory = 0;
		g.state = USBMS_NONE;
		return g.state;
	}
	if (a == g.attach_seen)
		return g.state;

	unmount();                    /* a newly attached drive */
	g.epoch++;
	g.attach_seen = a;
	g.no_memory = 0;
	if (mem_take() != 0) {
		/* (usbms_retry or a replug tries again) */
		g.dev.blocks = 0;
		g.state = USBMS_ERROR;
		g.no_memory = 1;
		set_status("Not enough memory for the USB drive");
		return g.state;
	}
	int r = msc_init(&g.dev, usbms_platform_transport());
	if (r != MSC_OK) {
		mem_give_back();
		g.dev.blocks = 0;
		g.state = r == MSC_GONE ? USBMS_NONE : USBMS_ERROR;
		set_status(r == MSC_GONE ? PLUG_IN : msc_strerror(r));
		return g.state;
	}
	cache_clear();
	msfs_err_t rc = mount_fs();
	if (rc != MSFS_OK) {
		mem_give_back();
		g.dev.blocks = 0;
		g.state = USBMS_ERROR;
		set_status(fs_error(rc));
		return g.state;
	}
	g.mounted = 1;
	g.state = USBMS_READY;
	uint64_t mb = (uint64_t)g.dev.blocks * g.dev.block_size / 1000000u;
	char size[24];
	if (mb >= 1000)
		snprintf(size, sizeof size, "%u.%u GB", (unsigned)(mb / 1000), (unsigned)(mb % 1000 / 100));
	else
		snprintf(size, sizeof size, "%u MB", (unsigned)mb);
	snprintf(g.status, sizeof g.status, "USB drive: %s %s, %s%s", g.dev.vendor, g.dev.product, size,
	         g.fs.fs_type == MSFS_TYPE_EXFAT ? " exFAT" : g.fs.fs_type == MSFS_TYPE_FAT32 ? " FAT32" : " FAT");
	return g.state;
}

void usbms_retry(void)
{
	if (g.started && g.state == USBMS_ERROR && g.attach_seen)
		g.attach_seen = 0;        /* usbms_poll() takes the drive as newly attached */
}

int usbms_no_memory(void) { return g.started && g.state == USBMS_ERROR && g.no_memory; }

const char *usbms_status(void)
{
	return g.status[0] ? g.status : PLUG_IN;
}

void usbms_info(usbms_info_t *info)
{
	memset(info, 0, sizeof *info);
	memcpy(info->vendor, g.dev.vendor, sizeof info->vendor);
	memcpy(info->product, g.dev.product, sizeof info->product);
	info->bytes = (uint64_t)g.dev.blocks * g.dev.block_size;
	info->block_size = g.dev.block_size;
	info->commands = g.dev.commands;
	info->resets = g.dev.resets;
	info->cache_hits = g.hits;
	info->cache_misses = g.misses;
	info->filesystem = g.mounted ? (uint32_t)g.fs.fs_type : 0u;
	info->unbuffered = g.unbuffered;
}

/* ---- files ---- */

static int alive(uint32_t epoch)
{
	return g.state == USBMS_READY && epoch == g.epoch && g.attach_seen &&
	       usbms_platform_attached() == g.attach_seen;
}

static void file_update_bytes(usbms_file_t *f)
{
	size_t nb = sizeof *f + msfs_file_mem_bytes(&f->fil);
	g.handle_bytes += nb - f->bytes;
	f->bytes = nb;
}

static usbms_file_t *open_for_reading(const char *path, unsigned how)
{
	if (!alive(g.epoch) || !path)
		return NULL;
	usbms_file_t *f = calloc(1, sizeof *f);
	if (!f)
		return NULL;
	/* (without MSFS_O_LAZY, msfs_open follows the whole chain and refuses a damaged one) */
	g.index_used = time(NULL);
	if (msfs_open(&g.fs, &f->fil, path, MSFS_O_READ | how) != MSFS_OK) {
		free(f);
		return NULL;
	}
	f->epoch = g.epoch;
	f->bytes = sizeof *f + msfs_file_mem_bytes(&f->fil);
	g.handle_bytes += f->bytes;
	return f;
}

usbms_file_t *usbms_open(const char *path) { return open_for_reading(path, 0u); }
usbms_file_t *usbms_open_lazy(const char *path) { return open_for_reading(path, MSFS_O_LAZY); }

long usbms_read(usbms_file_t *f, void *buf, unsigned long len)
{
	if (!f || !alive(f->epoch) || (!buf && len) || len > 0x7FFFFFFFul)
		return -1;
	size_t got = 0;
	msfs_err_t rc = msfs_read(&f->fil, buf, (size_t)len, &got);
	file_update_bytes(f);                /* (a lazy one's cluster map grows as it is read) */
	if (rc != MSFS_OK || !alive(f->epoch))
		return -1;
	return (long)got;
}

long usbms_read_small(usbms_file_t *f, void *buf, unsigned long len)
{
	g.small_read = 1;
	long r = usbms_read(f, buf, len);
	g.small_read = 0;
	return r;
}

int usbms_seek(usbms_file_t *f, uint64_t pos)
{
	if (!f || !alive(f->epoch))
		return -1;
	uint64_t sz = msfs_size(&f->fil);
	if (pos > sz)
		pos = sz;
	return msfs_seek(&f->fil, pos) == MSFS_OK ? 0 : -1;
}

uint64_t usbms_tell(usbms_file_t *f) { return f ? msfs_tell(&f->fil) : 0; }
uint64_t usbms_size(usbms_file_t *f) { return f ? msfs_size(&f->fil) : 0; }

void usbms_close(usbms_file_t *f)
{
	if (!f)
		return;
	if (alive(f->epoch))
		(void)msfs_close(&f->fil);
	else
		msfs_close_discard(&f->fil);
	g.handle_bytes -= f->bytes;
	free(f);
}

/* ---- writing ---- */

/* After a write the drive failed, the cached picture of the drive (the
 * metadata window, the cached blocks, the blocks that waited) is not the
 * drive's: all of it is dropped and the file system read from the drive again. */
static void remount(void)
{
	if (g.mounted)
		msfs_unmount(&g.fs);
	g.mounted = 0;
	g.wblocks = 0;
	g.unsynced = g.werr = 0;
	cache_clear();
	g.epoch++;
	if (!attached() || !g.dev.blocks)
		return;                   /* usbms_poll() finds it gone */
	msfs_err_t rc = mount_fs();
	if (rc == MSFS_OK)
		g.mounted = 1;
	else {
		mem_give_back();
		g.dev.blocks = 0;
		g.state = USBMS_ERROR;
		set_status(fs_error(rc));
	}
}

/* A writing call begins: 0, or why it can't. */
static void remount(void);

static int write_begin(void)
{
	/* (a write that failed while blocks were sent out for a read: what msfs holds is not what the drive has, and a
	 * writer that is open must not go on as if it had all of its file) */
	if (g.werr)
		remount();
	if (!alive(g.epoch))
		return g.last_error = USBMS_E_GONE;
	g.werr = 0;
	int p = msc_write_protected(&g.dev);
	if (p < 0 || !attached())
		return g.last_error = USBMS_E_GONE;
	if (p)
		return g.last_error = USBMS_E_PROTECTED;
	return 0;
}

/* A writing call ends with msfs's result: what to tell the caller. synced 0: what was written since the last
 * SYNCHRONIZE CACHE is the freeing of a replaced file's clusters, which may stay in the drive's cache. */
static int write_end_as(msfs_err_t rc, int full, int synced)
{
	int e;
	/* Nothing may wait once the call returns, whatever msfs returned: flush
	 * any metadata window, pending write buffer, and drive write cache. */
	if (!g.werr && g.mounted && attached()) {
		if (!synced) {
			if ((msfs_vol_flush(&g.fs) != MSFS_OK || wb_flush() != MSC_OK) && rc == MSFS_OK)
				rc = MSFS_ERR_IO;
		} else if (msfs_vol_sync(&g.fs) != MSFS_OK && rc == MSFS_OK)
			rc = MSFS_ERR_IO;
		else if ((g.wblocks || g.unsynced) && blk_sync(NULL) != MSFS_OK && rc == MSFS_OK)
			rc = MSFS_ERR_IO;
	}
	if (g.werr == MSC_PROTECTED || rc == MSFS_ERR_READONLY || (attached() && g.dev.write_protected))
		e = USBMS_E_PROTECTED;
	else if (!attached() || rc == MSFS_ERR_NOT_READY)
		e = USBMS_E_GONE;
	else if (g.werr)
		e = USBMS_E_IO;
	else
		switch (rc) {
		case MSFS_OK: e = full ? USBMS_E_FULL : USBMS_OK; break;
		case MSFS_ERR_FULL: e = USBMS_E_FULL; break;
		case MSFS_ERR_NOENT: e = USBMS_E_NOENT; break;
		case MSFS_ERR_NO_PATH: case MSFS_ERR_INVALID_NAME: case MSFS_ERR_NOTDIR:
			e = USBMS_E_NAME; break;
		case MSFS_ERR_EXIST: case MSFS_ERR_ISDIR:
			e = USBMS_E_EXIST; break;
		case MSFS_ERR_NOTEMPTY: case MSFS_ERR_DENIED:
			e = USBMS_E_PROTECTED; break;
		case MSFS_ERR_NOMEM: e = USBMS_E_MEMORY; break;
		default: e = USBMS_E_IO; break;
		}
	if (g.werr || rc == MSFS_ERR_IO || rc == MSFS_ERR_CORRUPT || rc == MSFS_ERR_NOT_READY ||
	    rc == MSFS_ERR_READONLY)
		remount();
	/* (synced, or dropped by the remount: nothing waits in the write buffer; kept for the burst) */
	g.wbuf_used = time(NULL);
	return g.last_error = e;
}

static int write_end(msfs_err_t rc, int full) { return write_end_as(rc, full, 1); }

int usbms_error(void) { return g.last_error; }

const char *usbms_strerror(int error)
{
	switch (error) {
	case USBMS_OK: return "ok";
	case USBMS_E_GONE: return "USB drive not in";
	case USBMS_E_PROTECTED: return "USB drive is write-protected";
	case USBMS_E_FULL: return "USB drive is full";
	case USBMS_E_NAME: return "USB drive can't hold that name";
	case USBMS_E_NOENT: return "no such file on the USB drive";
	case USBMS_E_EXIST: return "that name is taken on the USB drive";
	case USBMS_E_MEMORY: return "not enough memory";
	default: return "USB drive write error";
	}
}

int usbms_writable(void)
{
	return alive(g.epoch) && msc_write_protected(&g.dev) == 0 && attached();
}

/* <path> and <path>.tmp as a usbms_put that was cut short left them, made
 * one file again. A .tmp gets its size when it is closed, whole and synced:
 * so one with a size is the whole new file, and one without is a write that
 * did not finish.
 *  - no .tmp: nothing was cut;
 *  - an empty .tmp: removed (the old file, if any, is as it was);
 *  - a .tmp with a size and no file of the name: it takes the name (the cut
 *    came between the old file's removal and the rename);
 *  - both, and they share one cluster chain (the rename wrote the new name
 *    and did not get to remove the old one): the .tmp's name alone goes
 *    (msfs_unlink_entry_only: msfs_unlink would free the chain under the other);
 *  - both, two files: the name's is the old one (or an empty entry): removed,
 *    and the .tmp takes the name.
 * Whether two names share a chain is determined via msfs_stat's first_cluster
 * before either is removed; if stat fails with an I/O error nothing is removed. */
static msfs_err_t settle(const char *path, const char *tmp, int *did)
{
	msfs_stat_t st;
	msfs_err_t rc = msfs_stat(&g.fs, tmp, &st);
	if (rc == MSFS_ERR_NOENT || rc == MSFS_ERR_NO_PATH)
		return MSFS_OK;
	if (did)
		*did = 1;
	if (rc != MSFS_OK || st.is_dir)
		return rc;
	uint64_t ft_size = st.size;
	uint32_t ft_clus = st.first_cluster;
	rc = msfs_stat(&g.fs, path, &st);
	if (rc == MSFS_OK && st.is_dir)
		return MSFS_OK;                  /* (a folder of that name: the caller's put is refused) */
	if (rc != MSFS_OK && rc != MSFS_ERR_NOENT)
		return rc;
	int same = (rc == MSFS_OK && st.first_cluster != 0 && st.first_cluster == ft_clus);
	if (ft_size == 0)
		return same ? msfs_unlink_entry_only(&g.fs, tmp) : msfs_unlink(&g.fs, tmp);
	if (rc == MSFS_OK) {
		if (same && st.size == ft_size)
			return msfs_unlink_entry_only(&g.fs, tmp);
		if (!same)
			return msfs_replace(&g.fs, tmp, path);
		rc = msfs_unlink_entry_only(&g.fs, path);
		if (rc != MSFS_OK)
			return rc;
	}
	return msfs_rename(&g.fs, tmp, path);
}

int usbms_settle(const char *path)
{
	char tmp[800];
	if (write_begin())
		return g.last_error;
	if (!path || snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp)
		return g.last_error = USBMS_E_NAME;
	return write_end(settle(path, tmp, NULL), 0);
}

int usbms_discard(const char *path)
{
	char tmp[800];
	msfs_stat_t st;
	msfs_err_t rc;
	if (write_begin())
		return g.last_error;
	if (!path || snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp)
		return g.last_error = USBMS_E_NAME;
	rc = msfs_stat(&g.fs, tmp, &st);
	if (rc == MSFS_ERR_NOENT || rc == MSFS_ERR_NO_PATH)
		rc = MSFS_OK;
	else if (rc == MSFS_OK && !st.is_dir) {
		/* (its name alone when the file of the name has its clusters; nothing when that can't be told) */
		uint32_t ft_clus = st.first_cluster;
		msfs_err_t prc = msfs_stat(&g.fs, path, &st);
		if (prc == MSFS_OK) {
			int same = (st.first_cluster != 0 && st.first_cluster == ft_clus);
			rc = same ? msfs_unlink_entry_only(&g.fs, tmp) : msfs_unlink(&g.fs, tmp);
		} else if (prc == MSFS_ERR_NOENT) {
			rc = msfs_unlink(&g.fs, tmp);
		} else {
			rc = prc;
		}
	}
	return write_end(rc, 0);
}

#if defined(__GNUC__)
#define USBMS_NOINLINE __attribute__((noinline))
#else
#define USBMS_NOINLINE
#endif

/* 1 a folder, 0 a file or nothing, < 0 the drive could not be read (an msfs error) */
static USBMS_NOINLINE int path_is_dir(const char *path)
{
	msfs_stat_t st;
	msfs_err_t rc = msfs_stat(&g.fs, path, &st);
	if (rc == MSFS_ERR_IO || rc == MSFS_ERR_NOT_READY || rc == MSFS_ERR_CORRUPT)
		return (int)rc;
	return rc == MSFS_OK && st.is_dir;
}

/* A writer on path, made and counted. NULL: g.last_error says why. */
static usbms_file_t *new_writer(const char *path, const char *open_path, unsigned how, int *not_atomic)
{
	size_t n = strlen(path) + 1;
	usbms_file_t *f = malloc(sizeof *f + n);
	if (!f) {
		write_end(MSFS_ERR_NOMEM, 0);
		return NULL;
	}
	memset(f, 0, sizeof *f);
	memcpy(f->path, path, n);
	msfs_err_t rc = msfs_open(&g.fs, &f->fil, open_path, MSFS_O_WRITE | MSFS_O_CREATE | how);
	if (rc != MSFS_OK) {
		free(f);
		if (not_atomic && rc == MSFS_ERR_NOT_ATOMIC)
			*not_atomic = 1;
		else
			write_end(rc, 0);
		return NULL;
	}
	f->epoch = g.epoch;
	f->writing = 1;
	f->bytes = sizeof *f + msfs_file_mem_bytes(&f->fil);
	g.handle_bytes += f->bytes;
	g.last_error = USBMS_OK;
	return f;
}

usbms_file_t *usbms_create(const char *path)
{
	if (write_begin())
		return NULL;
	if (!path) {
		g.last_error = USBMS_E_NAME;
		return NULL;
	}
	return new_writer(path, path, MSFS_O_TRUNC | MSFS_O_DEFER_CREATE, NULL);
}

usbms_file_t *usbms_create_safe(const char *path)
{
	char tmp[800];
	if (write_begin())
		return NULL;
	if (!path || snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) {
		g.last_error = USBMS_E_NAME;
		return NULL;
	}
	g.unsure = 0;
	int dir = path_is_dir(path), not_atomic = 0, settled = 0;
	if (dir) {
		if (dir < 0)
			write_end((msfs_err_t)dir, 0);
		else
			g.last_error = USBMS_E_EXIST;     /* (never a folder removed for a file) */
		return NULL;
	}
	usbms_file_t *f = new_writer(path, path, MSFS_O_REPLACE | MSFS_O_NO_FSINFO, &not_atomic);
	if (!f && !not_atomic)
		return NULL;
	/* What a replacement cut short left of this file (an earlier version's, or the way below), first: a .tmp that
	 * shares its clusters with the file must not outlive it. Nothing is written yet by f. */
	msfs_err_t rc = settle(path, tmp, &settled);
	/* (on the medium before anything is written: the new file may get the clusters this gave back) */
	if (rc == MSFS_OK && settled)
		rc = msfs_vol_sync(&g.fs);
	if (rc != MSFS_OK) {
		if (f) {
			g.handle_bytes -= f->bytes;
			msfs_close_discard(&f->fil);
			free(f);
		}
		write_end(rc, 0);
		return NULL;
	}
	if (!f) {
		/* exFAT, and another system put the two entries a new length goes into in two sectors: written as
		 * "<path>.tmp", which then takes the name (and an entry msfs places in one sector). */
		f = new_writer(path, tmp, MSFS_O_REPLACE | MSFS_O_NO_FSINFO, NULL);
		if (f)
			f->by_tmp = 1;
	}
	if (f)
		f->safe = 1;
	return f;
}

/* The .tmp, written and on the drive, takes its file's name. An empty one can't go that way (a .tmp without a length
 * is an unfinished one, to settle): the old file steps aside as the .tmp, whole, until the empty file is there. */
static msfs_err_t tmp_takes_name(usbms_file_t *f)
{
	char tmp[800];
	msfs_err_t rc;
	snprintf(tmp, sizeof tmp, "%s.tmp", f->path);       /* (it fitted in usbms_create_safe) */
	if (msfs_size(&f->fil) == 0) {
		msfs_file_t *e = &f->fil;
		msfs_stat_t st;
		msfs_close_discard(e);
		rc = msfs_stat(&g.fs, f->path, &st);
		if (rc != MSFS_OK || st.size == 0)
			return rc;                  /* (empty already) */
		rc = msfs_rename(&g.fs, f->path, tmp);
		if (rc == MSFS_OK && (rc = msfs_vol_sync(&g.fs)) == MSFS_OK &&
		    (rc = msfs_open(&g.fs, e, f->path, MSFS_O_WRITE | MSFS_O_CREATE)) == MSFS_OK &&
		    (rc = msfs_close(e)) == MSFS_OK && (rc = msfs_vol_sync(&g.fs)) == MSFS_OK) {
			g.unsure = 1;
			rc = msfs_unlink(&g.fs, tmp);
		}
		return rc;
	}
	rc = msfs_file_sync(&f->fil);
	g.unsure = f->fil.publishing;        /* (the .tmp may be there, whole: the next settle makes it the file) */
	if (rc != MSFS_OK)
		return rc;
	msfs_close_discard(&f->fil);
	rc = msfs_replace(&g.fs, tmp, f->path);
	if (rc != MSFS_OK && rc != MSFS_ERR_CORRUPT && !g.werr && attached() && rc != MSFS_ERR_IO) {
		/* Refused (no room for its entry, read-only): no .tmp beside the old file. Only with the old file seen to be
		 * there, though: else the .tmp is the one copy. */
		msfs_stat_t st;
		if (msfs_stat(&g.fs, f->path, &st) == MSFS_OK && msfs_unlink(&g.fs, tmp) == MSFS_OK)
			g.unsure = 0;
	}
	return rc;
}

/* The clusters of a file that is not to be, given back (none of them is in a folder entry). */
static void writer_undo(usbms_file_t *f)
{
	if (f->fil.defer_create && !f->fil.publishing && !g.werr && attached() && msfs_seek(&f->fil, 0) == MSFS_OK)
		(void)msfs_truncate(&f->fil);
	msfs_close_discard(&f->fil);
}

int usbms_put(const char *path, const void *data, unsigned long len)
{
	if ((!data && len) || len > 0x7ffffffful) {
		if (write_begin())
			return g.last_error;
		return g.last_error = USBMS_E_NAME;
	}
	usbms_file_t *f = usbms_create_safe(path);
	if (!f)
		return g.last_error;
	size_t put = 0;
	msfs_err_t rc = msfs_write(&f->fil, data, (size_t)len, &put);
	if (rc == MSFS_OK && put == (size_t)len)
		return usbms_commit(f);
	writer_undo(f);
	g.handle_bytes -= f->bytes;
	free(f);
	return write_end(rc == MSFS_ERR_FULL ? MSFS_OK : rc, rc == MSFS_ERR_FULL || rc == MSFS_OK);
}

long usbms_write(usbms_file_t *f, const void *buf, unsigned long len)
{
	if (!f || !f->writing || (!buf && len) || len > 0x7ffffffful)
		return g.last_error = USBMS_E_IO;
	if (!alive(f->epoch))
		return g.last_error = attached() ? USBMS_E_IO : USBMS_E_GONE;
	if (f->failed)
		return g.last_error = f->failed;
	size_t put = 0;
	msfs_err_t rc = msfs_write(&f->fil, buf, (size_t)len, &put);
	file_update_bytes(f);
	if (rc == MSFS_OK && put == (size_t)len)
		return (long)len;
	uint32_t was = g.epoch;
	f->failed = write_end(rc, rc == MSFS_ERR_FULL || rc == MSFS_OK);
	if (g.epoch != was)
		f->writing = 0;                  /* (remounted: the handle is dead) */
	return f->failed;
}

int usbms_commit(usbms_file_t *f)
{
	g.unsure = 0;
	if (!f)
		return g.last_error = USBMS_E_IO;
	int e = f->failed;
	if (!f->writing && !e)
		e = USBMS_E_IO;
	if (!alive(f->epoch)) {
		msfs_close_discard(&f->fil);
		if (!e)
			e = attached() ? USBMS_E_IO : USBMS_E_GONE;
	} else if (!f->safe) {
		msfs_err_t rc = msfs_close(&f->fil);
		if (!e)
			e = write_end(rc, 0);
	} else if (e) {
		writer_undo(f);                     /* (the part that fitted: never the file) */
		(void)write_end(MSFS_OK, 0);
	} else if (f->by_tmp) {
		msfs_err_t rc = tmp_takes_name(f);
		if (rc != MSFS_OK && f->fil.open)
			writer_undo(f);
		msfs_close_discard(&f->fil);
		e = write_end(rc, 0);
	} else {
		msfs_err_t rc = msfs_file_sync(&f->fil);
		g.unsure = f->fil.publishing;
		if (rc != MSFS_OK)
			writer_undo(f);
		msfs_close_discard(&f->fil);
		e = write_end_as(rc, 0, rc != MSFS_OK);
	}
	if (!e)
		g.unsure = 0;
	g.handle_bytes -= f->bytes;
	free(f);
	return g.last_error = e;
}

int usbms_commit_unsure(void) { return g.unsure; }

void usbms_abort(usbms_file_t *f)
{
	if (!f)
		return;
	if (f->writing && alive(f->epoch)) {
		/* msfs keeps the directory entry empty until close. Reclaim the
		 * unpublished chain when possible. Closing a failed truncate could
		 * expose a partial file, so drop the mount in that case. */
		msfs_err_t rc = msfs_seek(&f->fil, 0);
		if (rc == MSFS_OK)
			rc = msfs_truncate(&f->fil);
		if (rc == MSFS_OK) {
			if (f->fil.defer_create != NULL) {
				msfs_close_discard(&f->fil);
				(void)write_end(MSFS_OK, 0);
			} else {
				(void)write_end(msfs_close(&f->fil), 0);
			}
		} else {
			msfs_close_discard(&f->fil);
			remount();
		}
	} else {
		msfs_close_discard(&f->fil);
	}
	g.handle_bytes -= f->bytes;
	free(f);
}

int usbms_remove(const char *path)
{
	char tmp[800];
	msfs_err_t rc = MSFS_OK;
	size_t n = path ? strlen(path) : 0;
	if (write_begin())
		return g.last_error;
	if (!path)
		return g.last_error = USBMS_E_NAME;
	/* (a file a put was cut short on: made one first, so that its .tmp, which
	 * may share its clusters, does not outlive it; not for a .tmp itself) */
	if (!(n > 4 && !strcmp(path + n - 4, ".tmp")) && snprintf(tmp, sizeof tmp, "%s.tmp", path) < (int)sizeof tmp)
		rc = settle(path, tmp, NULL);
	if (rc == MSFS_OK)
		rc = msfs_unlink(&g.fs, path);
	return write_end(rc, 0);
}

int usbms_rename(const char *from, const char *to)
{
	if (write_begin())
		return g.last_error;
	if (!from || !to)
		return g.last_error = USBMS_E_NAME;
	return write_end(msfs_rename(&g.fs, from, to), 0);
}

int usbms_mkdir(const char *path)
{
	char part[800];
	msfs_err_t rc = MSFS_OK;
	if (write_begin())
		return g.last_error;
	size_t n = path ? strlen(path) : 0;
	if (!n || n >= sizeof part)
		return g.last_error = USBMS_E_NAME;
	for (size_t i = 1; i <= n && (rc == MSFS_OK || rc == MSFS_ERR_EXIST); i++) {
		if (path[i] != '/' && path[i] != '\0')
			continue;
		if (path[i - 1] == '/')
			continue;                    /* ("/", "a//b", a slash at the end) */
		memcpy(part, path, i);
		part[i] = '\0';
		rc = msfs_mkdir(&g.fs, part);
	}
	if (rc == MSFS_ERR_EXIST)            /* there already: fine when it is a folder */
		rc = path_is_dir(path) > 0 ? MSFS_OK : MSFS_ERR_EXIST;
	return write_end(rc, 0);
}

int usbms_stat(const char *path, usbms_entry_t *e)
{
	msfs_stat_t st;
	if (!alive(g.epoch) || !path || !e)
		return USBMS_E_GONE;
	msfs_err_t rc = msfs_stat(&g.fs, path, &st);
	if (rc != MSFS_OK)
		return alive(g.epoch) && rc != MSFS_ERR_IO && rc != MSFS_ERR_NOT_READY ? USBMS_E_NOENT : USBMS_E_GONE;
	snprintf(e->name, sizeof e->name, "%s", st.name);
	e->size = st.size;
	e->is_dir = st.is_dir != 0;
	e->mtime = st.mtime;
	e->where = st.first_cluster;
	return USBMS_OK;
}

/* ---- folders ---- */

usbms_dir_t *usbms_opendir(const char *path)
{
	if (!alive(g.epoch) || !path)
		return NULL;
	usbms_dir_t *d = calloc(1, sizeof *d);
	if (!d)
		return NULL;
	if (msfs_opendir(&g.fs, &d->dir, path) != MSFS_OK) {
		free(d);
		return NULL;
	}
	d->epoch = g.epoch;
	g.handle_bytes += sizeof *d;
	return d;
}

int usbms_readdir(usbms_dir_t *d, usbms_entry_t *e)
{
	if (!d || !e || !alive(d->epoch))
		return -1;
	msfs_stat_t st;
	int has = 0;
	g.index_used = time(NULL);
	if (msfs_readdir(&d->dir, &st, &has) != MSFS_OK)
		return -1;
	if (!has)
		return 0;
	snprintf(e->name, sizeof e->name, "%s", st.name);
	e->size = st.size;
	e->is_dir = st.is_dir != 0;
	e->mtime = st.mtime;
	e->where = st.first_cluster;
	return 1;
}

void usbms_closedir(usbms_dir_t *d)
{
	if (!d)
		return;
	if (alive(d->epoch))
		msfs_closedir(&d->dir);
	g.handle_bytes -= sizeof *d;
	free(d);
}
