/* Written from scratch for NDSpire from the Microsoft FAT32 (fatgen103), Microsoft exFAT, and UEFI GPT specifications. */
#ifndef MSFS_INTERNAL_H
#define MSFS_INTERNAL_H

#include "msfs.h"

#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__)
#define MSFS_NOINLINE __attribute__((noinline))
#else
#define MSFS_NOINLINE
#endif

/* ---- Explicit little-endian byte accessors (strict alignment safe) ---- */

static inline uint16_t msfs_rd16(const uint8_t *p)
{
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline void msfs_wr16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v & 0xFFu);
	p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline uint32_t msfs_rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void msfs_wr32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v & 0xFFu);
	p[1] = (uint8_t)((v >> 8) & 0xFFu);
	p[2] = (uint8_t)((v >> 16) & 0xFFu);
	p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

uint64_t msfs_rd64(const uint8_t *p);
void     msfs_wr64(uint8_t *p, uint64_t v);

/* ---- Overflow-safe arithmetic & cluster helpers ---- */

static inline int msfs_add_u64(uint64_t a, uint64_t b, uint64_t *out)
{
	if (a > UINT64_MAX - b)
		return 0;
	*out = a + b;
	return 1;
}

static inline uint32_t msfs_clus_shift(const msfs_vol_t *vol)
{
	return (uint32_t)vol->sector_shift + (uint32_t)vol->spc_shift;
}

static inline uint32_t msfs_epc_shift(const msfs_vol_t *vol)
{
	return msfs_clus_shift(vol) - 5u;
}

static inline int msfs_clus_valid(const msfs_vol_t *vol, uint32_t c)
{
	return c >= 2u && (c - 2u) < vol->cluster_count;
}

static inline uint64_t msfs_bytes_to_clusters(const msfs_vol_t *vol, uint64_t bytes)
{
	if (bytes == 0)
		return 0u;
	return ((bytes - 1u) >> msfs_clus_shift(vol)) + 1u;
}

static inline uint64_t msfs_clus_to_lba(const msfs_vol_t *vol, uint32_t c)
{
	return vol->data_lba + ((uint64_t)(c - 2u) << vol->spc_shift);
}

static inline uint32_t msfs_fat_eoc_min(const msfs_vol_t *vol)
{
	static const uint32_t eoc_min[5] = {
		0u, 0x0FF8u, 0xFFF8u, 0x0FFFFFF8u, 0xFFFFFFF8u
	};
	return eoc_min[vol->fs_type];
}

static inline int msfs_fat_is_eoc(const msfs_vol_t *vol, uint32_t val)
{
	return val >= msfs_fat_eoc_min(vol);
}

static inline uint32_t msfs_fat_eoc_val(const msfs_vol_t *vol)
{
	return msfs_fat_eoc_min(vol) | 7u;
}

static inline uint32_t msfs_exfat_csum32_byte(uint32_t sum, uint8_t b)
{
	return ((sum & 1u) ? 0x80000000u : 0u) + (sum >> 1) + (uint32_t)b;
}

static inline uint16_t msfs_exfat_csum16_byte(uint16_t sum, uint8_t b)
{
	return (uint16_t)(((sum & 1u) ? 0x8000u : 0u) + (sum >> 1) + (uint16_t)b);
}

/* ---- Brent's cycle detector ---- */

typedef struct {
	uint32_t tortoise;
	uint32_t power;
	uint32_t step;
} msfs_brent_t;

static inline void msfs_brent_init(msfs_brent_t *b, uint32_t start)
{
	b->tortoise = start;
	b->power = 1u;
	b->step = 0u;
}

static inline int msfs_brent_step(msfs_brent_t *b, uint32_t next)
{
	if (next == b->tortoise)
		return 1;
	if (++b->step == b->power) {
		b->tortoise = next;
		if (b->power <= 0x40000000u)
			b->power <<= 1;
		b->step = 0u;
	}
	return 0;
}

/* ---- Unified directory reference, cursor, entry location & creation args ---- */

typedef struct {
	uint8_t      is_fixed_root;
	uint8_t      no_fat_chain;
	uint8_t      at_end;
	uint32_t     start_cluster;
	uint32_t     total_clusters;
	uint32_t     cur_cluster;
	uint32_t     cur_clus_idx;
	uint32_t     entry_index;
	uint32_t     slot_sec_idx;     /* entry_index >> (sector_shift - 5), valid when slot_lba != 0 */
	uint64_t     slot_lba;
	uint32_t     slot_off;
	msfs_brent_t brent;
} msfs_dir_cur_t;

typedef struct {
	uint8_t  is_dir;
	uint8_t  attr;
	uint8_t  no_fat_chain;
	uint32_t first_cluster;
	uint64_t size;                 /* Logical file size on FAT; DataLength on exFAT */
	uint64_t valid_data_len;       /* exFAT ValidDataLength */
	uint32_t mtime;
	uint32_t parent_cluster;
	uint32_t parent_clusters;
	uint8_t  parent_no_fat_chain;
	uint8_t  parent_is_fixed_root;
	uint64_t entry_lba;            /* Primary entry LBA (8.3 on FAT, 0x85 on exFAT) */
	uint32_t entry_off;
	uint32_t entry_index;          /* Primary entry slot index */
	uint32_t lfn_start_index;      /* FAT LFN start index (== entry_index if no LFN) */
	uint8_t  lfn_count;            /* FAT LFN count (0..20) */
	uint8_t  sec_count;            /* exFAT SecondaryCount (2..255) */
	uint8_t  exact_name;           /* 1 if matched entry had bit-exact UTF-16 name */
} msfs_entry_loc_t;

typedef struct {
	const uint16_t *u16;
	size_t          u16_len;
	uint8_t         attr;
	uint8_t         no_fat_chain;
	uint32_t        first_cluster;
	uint64_t        valid_data_len;
	uint64_t        data_len;
	const uint8_t  *raw_times;     /* NULL => now; FAT: 12B e[13..24], exFAT: 17B e[8..24] */
} msfs_create_args_t;

struct msfs_defer_create {
	msfs_dir_ref_t parent;
	uint16_t       name_len;
	uint16_t       name[];
};

/* ---- Timestamp bundle ---- */

typedef struct {
	uint16_t dos_date;
	uint16_t dos_time;
	uint8_t  tenth;
	uint32_t exfat_ts;
} msfs_time_t;

/* ---- Shared volume window, directory cursor, chain & allocation helpers (msfs_vol.c) ---- */

static inline void msfs_win_mark_dirty_idx(msfs_vol_t *vol, uint32_t idx, int is_fat)
{
	vol->win_dirty = 1;
	vol->win_dirty_mask |= (uint8_t)(1u << idx);
	if (is_fat)
		vol->win_is_fat = 1;
}

static inline void msfs_win_mark_dirty(msfs_vol_t *vol, int is_fat)
{
	msfs_win_mark_dirty_idx(vol, 0u, is_fat);
}

static inline void msfs_win_invalidate(msfs_vol_t *vol)
{
	vol->win_valid = 0;
	vol->win_count = 0;
	vol->win_dirty = 0;
	vol->win_dirty_mask = 0;
	vol->win_is_fat = 0;
}

msfs_err_t msfs_win_flush(msfs_vol_t *vol);
msfs_err_t msfs_win_read(msfs_vol_t *vol, uint64_t lba);
msfs_err_t msfs_win_read_span(msfs_vol_t *vol, uint64_t lba,
                              uint64_t span_base, uint32_t span_secs,
                              uint8_t **out_ptr, uint32_t *out_idx);
msfs_err_t msfs_raw_read_sectors(msfs_vol_t *vol, uint64_t lba, uint32_t count, void *buf);
msfs_err_t msfs_raw_write_sectors(msfs_vol_t *vol, uint64_t lba, uint32_t count, const void *buf);
msfs_err_t msfs_zero_cluster(msfs_vol_t *vol, uint32_t clus);
msfs_err_t msfs_zero_sectors(msfs_vol_t *vol, uint64_t lba, uint32_t count);
msfs_err_t msfs_chain_advance(msfs_vol_t *vol, uint32_t *cur, msfs_brent_t *brent,
                              uint32_t steps, int *out_eoc);
msfs_err_t msfs_free_clusters(msfs_vol_t *vol, uint32_t first_clus,
                              uint32_t alloc_clusters, uint8_t no_fat_chain);
void       msfs_dir_cur_init(msfs_dir_cur_t *c, uint32_t start_clus, uint32_t total_clus,
                             uint8_t is_fixed_root, uint8_t no_fat_chain);
void       msfs_dir_cur_init_ref(msfs_dir_cur_t *c, const msfs_dir_ref_t *dir);
msfs_err_t msfs_dir_read_slot(msfs_vol_t *vol, msfs_dir_cur_t *c, uint32_t target_idx);
msfs_err_t msfs_dir_load_slot(msfs_vol_t *vol, msfs_dir_cur_t *c, uint32_t target_idx);
msfs_err_t msfs_dir_alloc_slots(msfs_vol_t *vol, msfs_dir_ref_t *dir,
                                uint32_t need_slots, uint32_t *out_start_idx);
void       msfs_fill_stat(msfs_stat_t *out, const msfs_entry_loc_t *loc,
                          const uint16_t *u16, size_t u16_len);
void       msfs_fill_created_loc(msfs_entry_loc_t *out_loc, const msfs_dir_ref_t *dir,
                                 const msfs_create_args_t *args, const msfs_dir_cur_t *cur);
void       msfs_now_time(const msfs_vol_t *vol, msfs_time_t *out);

/* The index of the folder listed last (msfs_vol.c): begun by the first msfs_readdir of a listing, a name added
 * per entry returned, dropped by whatever changes a folder's entries. */
void msfs_index_begin(msfs_vol_t *vol, uint32_t dir_cluster);
void msfs_index_add(msfs_vol_t *vol, uint32_t dir_cluster, uint16_t hash, uint32_t idx, uint32_t clus);
int  msfs_index_has(const msfs_vol_t *vol, const msfs_dir_ref_t *dir);
/* The next slot noted under hash, from *pos on: 1 with the cursor on it, 0 when there is none. */
int  msfs_index_seek(msfs_vol_t *vol, const msfs_dir_ref_t *dir, uint16_t hash, uint32_t *pos, msfs_dir_cur_t *cur);

/* ---- UTF, path, case folding, 8.3/LFN, NameHash, timestamps (msfs_utf.c) ---- */

int        msfs_path_next_comp(const char **p, const char **start, size_t *len,
                               int *is_last, int *trailing_slash);
msfs_err_t msfs_utf8_to_u16_name(const char *s, size_t slen, uint16_t *out,
                                 size_t *out_len, int for_create);
size_t     msfs_u16_to_utf8(const uint16_t *u16, size_t u16_len, char *out, size_t out_cap);
uint16_t   msfs_fat_upcase(uint16_t c);
int        msfs_fat_u16_casecmp(const uint16_t *a, size_t alen, const uint16_t *b, size_t blen);
uint8_t    msfs_fat_lfn_checksum(const uint8_t sfn11[11]);
int        msfs_fat_try_83(const uint16_t *u16, size_t len, uint8_t sfn11[11], uint8_t *ntres);
void       msfs_fat_make_alias(const uint16_t *u16, size_t len, uint32_t tail_num, uint8_t sfn11[11]);
size_t     msfs_fat_decode_83(const uint8_t sfn11[11], uint8_t ntres, uint16_t out[13]);
msfs_err_t msfs_exfat_upcase_scan(msfs_vol_t *vol, uint16_t target_cp,
                                  const uint32_t *verify_csum, uint16_t *out_up);
msfs_err_t msfs_exfat_name_hash(msfs_vol_t *vol, const uint16_t *u16, size_t len, uint16_t *out_hash);
msfs_err_t msfs_exfat_u16_casecmp(msfs_vol_t *vol, const uint16_t *a, size_t alen,
                                  const uint16_t *b, size_t blen, int *out_eq);
void       msfs_unix_to_time(uint64_t unix_sec, msfs_time_t *out);
uint32_t   msfs_dos_to_unix(uint16_t dos_date, uint16_t dos_time);

/* ---- Partition & VBR mount (msfs_part.c) ---- */

msfs_err_t msfs_part_mount(msfs_vol_t *vol);

/* ---- FAT12/16/32 (and shared FAT table I/O) backend (msfs_fat.c) ---- */

msfs_err_t msfs_fat_get(msfs_vol_t *vol, uint32_t clus, uint32_t *out_val);
msfs_err_t msfs_fat_set(msfs_vol_t *vol, uint32_t clus, uint32_t val);
msfs_err_t msfs_fat_link_run(msfs_vol_t *vol, uint32_t prev_clus,
                             uint32_t run_start, uint32_t run_len, int defer_tail);
msfs_err_t msfs_fat_free_run(msfs_vol_t *vol, uint32_t run_start, uint32_t run_len);
msfs_err_t msfs_fat_find_free_run(msfs_vol_t *vol, uint32_t start_hint, uint32_t max_clusters,
                                  uint32_t *out_start, uint32_t *out_len);
msfs_err_t msfs_fat_count_free(msfs_vol_t *vol, uint32_t *out_free);
msfs_err_t msfs_fat_dir_next_stat(msfs_vol_t *vol, msfs_dir_cur_t *cur,
                                  msfs_stat_t *out, int *has_entry);
msfs_err_t msfs_fat_dir_lookup(msfs_vol_t *vol, const msfs_dir_ref_t *dir,
                               const uint16_t *u16, size_t u16_len,
                               msfs_entry_loc_t *out_loc, char out_name[MSFS_NAME_MAX]);
msfs_err_t msfs_fat_create_entry(msfs_vol_t *vol, msfs_dir_ref_t *dir,
                                 const msfs_create_args_t *args, msfs_entry_loc_t *out_loc);
msfs_err_t msfs_fat_update_entry(msfs_vol_t *vol, const msfs_entry_loc_t *loc);
msfs_err_t msfs_fat_replace_entry(msfs_vol_t *vol, const msfs_entry_loc_t *dst_loc,
                                  const msfs_entry_loc_t *src_loc, const uint8_t raw_times[12]);
msfs_err_t msfs_fat_init_dir_cluster(msfs_vol_t *vol, uint32_t new_clus, uint32_t dotdot_clus,
                                     uint8_t out_raw_times[12]);
msfs_err_t msfs_fat_try_inplace_case_rename(msfs_vol_t *vol, const msfs_entry_loc_t *from_loc,
                                            const uint8_t orig_sfn[11],
                                            const uint16_t *to_u16, size_t to_len, int *handled);
msfs_err_t msfs_fat_update_dotdot(msfs_vol_t *vol, uint32_t dir_clus, uint32_t new_dotdot);

/* ---- exFAT backend (msfs_exfat.c) ---- */

msfs_err_t msfs_exfat_bmp_get(msfs_vol_t *vol, uint32_t clus, int *out_used);
msfs_err_t msfs_exfat_bmp_set_run(msfs_vol_t *vol, uint32_t start_clus, uint32_t count, int used);
msfs_err_t msfs_exfat_find_free_run(msfs_vol_t *vol, uint32_t start_hint, uint32_t max_clusters,
                                    uint32_t *out_start, uint32_t *out_len);
msfs_err_t msfs_exfat_count_free(msfs_vol_t *vol, uint32_t *out_free);
msfs_err_t msfs_exfat_dir_next_stat(msfs_vol_t *vol, msfs_dir_cur_t *cur,
                                    msfs_stat_t *out, int *has_entry);
msfs_err_t msfs_exfat_dir_lookup(msfs_vol_t *vol, const msfs_dir_ref_t *dir,
                                 const uint16_t *u16, size_t u16_len,
                                 msfs_entry_loc_t *out_loc, char out_name[MSFS_NAME_MAX]);
msfs_err_t msfs_exfat_create_entry(msfs_vol_t *vol, msfs_dir_ref_t *dir,
                                   const msfs_create_args_t *args, msfs_entry_loc_t *out_loc);
msfs_err_t msfs_exfat_dir_ref_refresh(msfs_vol_t *vol, msfs_dir_ref_t *dir);
msfs_err_t msfs_exfat_update_entry(msfs_vol_t *vol, const msfs_entry_loc_t *loc);
msfs_err_t msfs_exfat_replace_entry(msfs_vol_t *vol, const msfs_entry_loc_t *dst_loc,
                                    const msfs_entry_loc_t *src_loc, const uint8_t raw_times[17]);

#endif /* MSFS_INTERNAL_H */
