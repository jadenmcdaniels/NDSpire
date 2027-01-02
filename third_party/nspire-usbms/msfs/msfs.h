/* Written from scratch for NDSpire from the Microsoft FAT32 (fatgen103), Microsoft exFAT, and UEFI GPT specifications. */
#ifndef MSFS_H
#define MSFS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Maximum logical sector size supported (power of 2 from 512 to 4096). */
#define MSFS_MAX_SECTOR_SIZE 4096u

/* UTF-8 filename buffer size including terminating NUL (holds full 255 UTF-16 BMP code units). */
#define MSFS_NAME_MAX 768u

/* Mounted filesystem type identifiers. */
typedef enum {
	MSFS_TYPE_NONE  = 0,
	MSFS_TYPE_FAT12 = 1,
	MSFS_TYPE_FAT16 = 2,
	MSFS_TYPE_FAT32 = 3,
	MSFS_TYPE_EXFAT = 4
} msfs_fs_type_t;

/* Status / error codes returned by msfs_* functions and block I/O callbacks. */
typedef enum {
	MSFS_OK = 0,
	MSFS_ERR_IO = -1,           /* Block device read/write/sync I/O failure */
	MSFS_ERR_NOT_READY = -2,    /* Device absent / removed / not ready */
	MSFS_ERR_READONLY = -3,     /* Medium is write-protected or write callback absent */
	MSFS_ERR_NO_FS = -4,        /* No valid FAT12/FAT16/FAT32/exFAT volume found */
	MSFS_ERR_CORRUPT = -5,      /* Corrupt metadata, cyclic chain, truncated chain */
	MSFS_ERR_NOENT = -6,        /* Final path component does not exist */
	MSFS_ERR_NO_PATH = -7,      /* Intermediate directory does not exist */
	MSFS_ERR_INVALID_NAME = -8, /* Empty, illegal, or overlong path or filename */
	MSFS_ERR_EXIST = -9,        /* Target already exists */
	MSFS_ERR_ISDIR = -10,       /* Target is a directory where a regular file is required */
	MSFS_ERR_NOTDIR = -11,      /* Component is not a directory where a directory is required */
	MSFS_ERR_NOTEMPTY = -12,    /* Directory is not empty */
	MSFS_ERR_DENIED = -13,      /* Read-only entry, root directory, or invalid move */
	MSFS_ERR_FULL = -14,        /* No free clusters or fixed root directory full */
	MSFS_ERR_NOMEM = -15,       /* Heap allocation failure */
	MSFS_ERR_BAD_ARG = -16,     /* Invalid argument or unopened handle */
	MSFS_ERR_RANGE = -17,       /* Offset or size exceeds filesystem limit */
	MSFS_ERR_NOT_ATOMIC = -18   /* MSFS_O_REPLACE: the old file's entry can't be changed in one sector write */
} msfs_err_t;

/* File open mode flags (bitmask). */
enum {
	MSFS_O_READ         = 1u << 0,
	MSFS_O_WRITE        = 1u << 1,
	MSFS_O_CREATE       = 1u << 2,
	MSFS_O_TRUNC        = 1u << 3,
	MSFS_O_APPEND       = 1u << 4,
	MSFS_O_EXCL         = 1u << 5,
	MSFS_O_DEFER_CREATE = 1u << 6, /* Defer dir entry creation until sync/close */
	MSFS_O_NO_FSINFO    = 1u << 7, /* Skip advisory FAT32 FSInfo write during file sync */
	/* New contents for path, with MSFS_O_WRITE | MSFS_O_CREATE. The handle starts empty and the file of the
	 * name, if any, stays as it is until the first sync or close. Then, with an io.sync between the steps:
	 * the data and its chain; the one sector of the folder entry, which makes them the file; the old chain
	 * freed. Whatever a power cut or the drive's own cache leaves, the name is the old file or the new one,
	 * whole. (The freeing is not followed by an io.sync: lost, it costs space, never a file.) */
	MSFS_O_REPLACE      = 1u << 8,
	/* Read-only: the FAT is followed only as far as the reads go. A damaged chain shows at the read that
	 * meets it, not at the opening. */
	MSFS_O_LAZY         = 1u << 9
};

/* Standard FAT / exFAT file attribute bits. */
enum {
	MSFS_ATTR_RO  = 0x01u,
	MSFS_ATTR_HID = 0x02u,
	MSFS_ATTR_SYS = 0x04u,
	MSFS_ATTR_DIR = 0x10u,
	MSFS_ATTR_ARC = 0x20u
};

/* Block device I/O callbacks provided by the caller.
 * Sector addresses (lba) are 0-based relative to the whole block device.
 * Callbacks return MSFS_OK (0) on success, or negative msfs_err_t:
 * MSFS_ERR_NOT_READY, MSFS_ERR_READONLY, MSFS_ERR_BAD_ARG, or MSFS_ERR_IO. */
typedef struct {
	void *ctx;
	uint32_t sector_size;    /* 512, 1024, 2048, or 4096 */
	uint64_t sector_count;   /* Total logical sectors on device */
	int (*read_sectors)(void *ctx, uint64_t lba, uint32_t count, void *buf);
	int (*write_sectors)(void *ctx, uint64_t lba, uint32_t count, const void *buf);
	int (*sync)(void *ctx);
	uint64_t (*now_unix)(void *ctx); /* Optional: UTC seconds since 1970-01-01 (0 => 2025-01-01) */
} msfs_io_t;

/* Metadata returned by msfs_stat and msfs_readdir. */
typedef struct {
	char name[MSFS_NAME_MAX]; /* UTF-8 entry name (NUL-terminated) */
	uint64_t size;            /* File size in bytes (0 for directories) */
	uint32_t mtime;           /* Modification time: UTC seconds since 1970-01-01 (0 if unset) */
	uint32_t first_cluster;   /* First data cluster (0 if empty file or fixed root) */
	uint8_t attr;             /* MSFS_ATTR_* bitmask */
	uint8_t is_dir;           /* 1 if directory, 0 if regular file */
} msfs_stat_t;

/* Volume geometry and free-space information. */
typedef struct {
	msfs_fs_type_t fs_type;
	uint32_t sector_size;
	uint32_t cluster_size;
	uint32_t total_clusters;
	uint32_t free_clusters;   /* 0xFFFFFFFFu if unknown before msfs_statvfs */
	uint64_t part_lba;        /* Starting LBA of mounted partition */
	uint64_t part_sectors;    /* Sector count of mounted partition */
} msfs_vol_info_t;

/* Contiguous cluster run entry used for O(log E) binary search / O(1) sequential seek.
 * Length of extent i is ((i + 1 < extent_count) ? extents[i + 1].logical_cluster : alloc_clusters)
 * - extents[i].logical_cluster. */
typedef struct {
	uint32_t logical_cluster;
	uint32_t start_cluster;
} msfs_extent_t;

/* Where a directory is, and where its own entry is. */
typedef struct {
	uint32_t first_cluster;        /* 0: FAT12/16 fixed root, or a zero-length exFAT folder */
	uint32_t total_clusters;       /* exFAT subdir allocated clusters (0 for FAT / exFAT root) */
	uint8_t  is_fixed_root;        /* FAT12/16 fixed root */
	uint8_t  is_root;              /* root directory on any FS */
	uint8_t  no_fat_chain;         /* exFAT subdir NoFatChain */
	/* exFAT subdir self-entry location inside its parent (valid when exFAT && !is_root). */
	uint32_t parent_cluster;
	uint32_t parent_total_clusters;
	uint8_t  parent_no_fat_chain;
	uint32_t self_entry_index;
	uint8_t  self_sec_count;
} msfs_dir_ref_t;

struct msfs_file;
struct msfs_dir_index;

/* Caller-owned volume state (zero heap allocation at mount). */
typedef struct msfs_vol {
	msfs_io_t io;
	uint8_t mounted;
	msfs_fs_type_t fs_type;
	uint8_t sector_shift;
	uint8_t spc_shift;
	uint32_t sector_size;
	uint32_t sectors_per_cluster;
	uint32_t cluster_size;

	/* Partition & filesystem layout (all LBAs relative to device sector 0). */
	uint64_t part_lba;
	uint64_t part_sectors;
	uint64_t fat_lba;
	uint32_t fat_sectors;
	uint8_t num_fats;
	uint8_t active_fat;
	uint8_t fat_mirror;       /* Non-zero if writes mirror to all num_fats copies */
	uint64_t root_lba;        /* FAT12/FAT16 fixed root directory start LBA */
	uint32_t root_sectors;    /* FAT12/FAT16 fixed root directory sector count */
	uint32_t root_entries;    /* FAT12/FAT16 fixed root entry count */
	uint64_t data_lba;        /* First sector of cluster 2 */
	uint32_t cluster_count;   /* Valid clusters are 2 .. cluster_count + 1 */
	uint32_t root_cluster;    /* FAT32 / exFAT root directory first cluster */

	/* FAT32 FSInfo tracking. */
	uint64_t fsinfo_lba;      /* 0 if absent/invalid */
	uint8_t fsinfo_valid;
	uint8_t fsinfo_dirty;
	uint32_t fsinfo_free;     /* FSI_Free_Count as the drive has it: the same again is not written */

	/* Free cluster tracking & allocation hint. */
	uint32_t free_clusters;   /* 0xFFFFFFFFu if unknown */
	uint32_t alloc_hint;      /* Next cluster candidate in [2 .. cluster_count + 1] */

	/* exFAT Allocation Bitmap & Up-case Table locations and caches. */
	uint32_t bitmap_cluster;
	uint64_t bitmap_len;
	uint8_t  bitmap_contiguous;  /* 1 if bitmap clusters are contiguous from bitmap_cluster */
	uint32_t bitmap_cur_cidx;    /* Cached bitmap cluster index (when !bitmap_contiguous) */
	uint32_t bitmap_cur_clus;    /* Physical cluster for bitmap_cur_cidx */

	uint32_t upcase_cluster;
	uint64_t upcase_len;
	uint8_t  upcase_contiguous;  /* 1 if up-case table clusters are contiguous */
	uint16_t upcase_max_mapped;  /* Highest codepoint >= 0x100 with up(cp) != cp */
	uint16_t upcase_latin1[256]; /* Fast direct lookup for U+0000..U+00FF */
	uint32_t upcase_skip_lo[4];  /* Largest identity ranges [lo, hi) >= 0x100 */
	uint32_t upcase_skip_hi[4];
	uint16_t upcase_cache_k[16]; /* Direct-mapped cache for >= U+0100 lookups */
	uint16_t upcase_cache_v[16];

	/* Metadata cache window (1 sector for general metadata; up to 4 KiB multi-sector
	 * window for FAT16/FAT32/exFAT FAT table accesses on < 4 KiB sectors). */
	uint64_t win_lba;
	uint8_t win_count;        /* Valid contiguous sectors in win_buf (1..8) */
	uint8_t win_dirty_mask;   /* Bit i = sector (win_lba + i) is dirty */
	uint8_t win_valid;
	uint8_t win_dirty;
	uint8_t win_is_fat;       /* When dirty, mirror dirty spans across FAT copies on flush */
	uint8_t wrote_since_sync;
	uint8_t win_buf[MSFS_MAX_SECTOR_SIZE];

	/* For the caller's cache, while io.read_sectors runs: how many sectors from its lba on the msfs_read under way
	 * wants (it may ask for the first of them alone: a read that starts inside a sector); 0 for the file system's
	 * own sectors (folders, FAT, bitmap), which the next calls are likely to want again. data_lazy is 1 when the
	 * active read belongs to an MSFS_O_LAZY handle (header/banner peeks: bounded small cache window). */
	uint32_t data_run;
	uint8_t  data_lazy;

	/* FAT12/16/32: the unpublished file whose chain is only in its extent map so far (its clusters are still
	 * free in the FAT). Whoever else allocates has it written first. */
	struct msfs_file *chain_owner;

	/* The folder the last path led to: the next path through it skips the walk from the root. */
	uint8_t parent_len;       /* 0: none */
	char    parent_path[95];
	msfs_dir_ref_t parent_dir;

	/* Where the names of the folder listed last are (heap; msfs_vol_trim gives it back): the files of a list
	 * opened one after the other are each found in one step. A hint only: what it points to is compared. */
	struct msfs_dir_index *dir_index;
} msfs_vol_t;

struct msfs_defer_create;

/* Caller-owned open file handle. */
typedef struct msfs_file {
	msfs_vol_t *vol;
	uint16_t flags;
	uint8_t open;
	uint8_t dirty;            /* Entry metadata (size/first_cluster/mtime) needs commit */
	uint8_t entry_published;  /* 1 if on-disk dir entry already points to data/size */
	uint8_t no_fat_chain;     /* exFAT contiguous allocation flag */
	uint8_t chain_pending;    /* The chain is only in extents[]: written to the FAT at sync (unpublished file) */
	uint8_t publishing;       /* The folder entry's write was begun: after an error, it may be on the drive */
	uint8_t map_partial;      /* MSFS_O_LAZY: extents[] does not reach the file's end yet */
	uint8_t attr;

	/* Parent directory & entry location for deferred metadata commit on sync/close. */
	uint32_t parent_cluster;  /* 0 = FAT12/16 fixed root */
	uint32_t parent_clusters; /* exFAT parent subdir cluster count when parent_no_fat_chain */
	uint8_t parent_no_fat_chain;
	uint64_t dir_entry_lba;   /* Sector of primary entry (8.3 on FAT, 0x85 on exFAT) */
	uint32_t dir_entry_off;   /* Byte offset within dir_entry_lba */
	uint32_t dir_entry_index; /* 32-byte entry index within parent directory */
	uint8_t dir_sec_count;    /* exFAT SecondaryCount for entry-set rewrite */

	/* Current file state. */
	uint32_t first_cluster;
	uint32_t cur_ext;         /* Cached extent index for O(1) sequential access */
	uint32_t last_cluster;    /* Last allocated cluster (for fast append) */
	uint32_t alloc_clusters;  /* Total clusters currently allocated to this file */
	uint64_t size;            /* Logical file size in bytes (DataLength on exFAT) */
	uint64_t valid_data_len;  /* Bytes initialized on disk (exFAT ValidDataLength; == size on FAT) */
	uint64_t pos;             /* Current byte cursor */

	/* Dynamic cluster-run extent map (O(1) sequential / O(log E) binary-search random seek). */
	msfs_extent_t *extents;
	uint32_t extent_count;
	uint32_t extent_cap;
	uint32_t map_tortoise, map_power, map_step;   /* (map_partial) cycle detection, kept between steps */

	/* Dynamic single-sector write buffer (sector_size bytes, allocated only on write handles). */
	uint8_t *wsec_buf;
	uint64_t wsec_lba;
	uint8_t wsec_valid;
	uint8_t wsec_dirty;

	/* Deferred directory-entry creation state (allocated only when MSFS_O_DEFER_CREATE). */
	struct msfs_defer_create *defer_create;
} msfs_file_t;

/* Caller-owned open directory handle (zero heap allocation). */
typedef struct msfs_dir {
	msfs_vol_t *vol;
	uint8_t open;
	uint8_t is_fixed_root;
	uint8_t no_fat_chain;
	uint32_t start_cluster;
	uint32_t cur_cluster;
	uint32_t cur_clus_idx;
	uint32_t total_clusters;  /* exFAT subdir allocated clusters (0 if unknown / FAT-chained) */
	uint32_t entry_index;     /* Next 32-byte directory entry index to inspect */
	/* Brent's cycle-detection state while advancing directory cluster chains. */
	uint32_t cycle_tortoise;
	uint32_t cycle_power;
	uint32_t cycle_step;
} msfs_dir_t;

/* Volume lifecycle and metadata queries. */
msfs_err_t msfs_mount(msfs_vol_t *vol, const msfs_io_t *io);
void       msfs_unmount(msfs_vol_t *vol);
msfs_err_t msfs_vol_sync(msfs_vol_t *vol);
msfs_err_t msfs_vol_flush(msfs_vol_t *vol);   /* as msfs_vol_sync, without the io.sync */
size_t     msfs_vol_mem_bytes(const msfs_vol_t *vol);   /* heap held for the volume (the folder index) */
void       msfs_vol_trim(msfs_vol_t *vol);              /* that heap given back */
msfs_err_t msfs_vol_info(const msfs_vol_t *vol, msfs_vol_info_t *out);
msfs_err_t msfs_statvfs(msfs_vol_t *vol, msfs_vol_info_t *out);

/* File operations. (A handle open for writing stays where it is: the volume may point to it.) */
msfs_err_t msfs_open(msfs_vol_t *vol, msfs_file_t *file, const char *path, unsigned flags);
msfs_err_t msfs_read(msfs_file_t *file, void *buf, size_t len, size_t *out_read);
msfs_err_t msfs_write(msfs_file_t *file, const void *buf, size_t len, size_t *out_written);
msfs_err_t msfs_seek(msfs_file_t *file, uint64_t pos);
uint64_t   msfs_tell(const msfs_file_t *file);
uint64_t   msfs_size(const msfs_file_t *file);
uint32_t   msfs_first_cluster(const msfs_file_t *file);
size_t     msfs_file_mem_bytes(const msfs_file_t *file);
msfs_err_t msfs_truncate(msfs_file_t *file);
msfs_err_t msfs_file_sync(msfs_file_t *file);
msfs_err_t msfs_close(msfs_file_t *file);
void       msfs_close_discard(msfs_file_t *file);

/* Directory and namespace operations.
 * Mutating calls flush metadata sectors to io.write_sectors in crash-safe order;
 * call msfs_vol_sync() to persist FAT32 FSInfo and flush the device write cache. */
msfs_err_t msfs_stat(msfs_vol_t *vol, const char *path, msfs_stat_t *out);
msfs_err_t msfs_opendir(msfs_vol_t *vol, msfs_dir_t *dir, const char *path);
msfs_err_t msfs_readdir(msfs_dir_t *dir, msfs_stat_t *out, int *has_entry);
msfs_err_t msfs_rewinddir(msfs_dir_t *dir);
void       msfs_closedir(msfs_dir_t *dir);
msfs_err_t msfs_mkdir(msfs_vol_t *vol, const char *path);
msfs_err_t msfs_unlink(msfs_vol_t *vol, const char *path);
msfs_err_t msfs_unlink_entry_only(msfs_vol_t *vol, const char *path);
msfs_err_t msfs_rename(msfs_vol_t *vol, const char *from, const char *to);
msfs_err_t msfs_replace(msfs_vol_t *vol, const char *src, const char *dst);

#ifdef __cplusplus
}
#endif

#endif /* MSFS_H */
