/* Written from scratch for NDSpire from the Microsoft FAT32 (fatgen103), Microsoft exFAT, and UEFI GPT specifications. */
#include "msfs_internal.h"

#include <string.h>

/* ---- Unified FAT12 / FAT16 / FAT32 / exFAT Table Access ---- */

static const uint32_t g_eoc_min[5] = {
	0u, 0x0FF8u, 0xFFF8u, 0x0FFFFFF8u, 0xFFFFFFF8u
};

int msfs_fat_is_eoc(const msfs_vol_t *vol, uint32_t val)
{
	return val >= g_eoc_min[vol->fs_type];
}

uint32_t msfs_fat_eoc_val(const msfs_vol_t *vol)
{
	return g_eoc_min[vol->fs_type] | 7u;
}

static msfs_err_t fat_load_sec(msfs_vol_t *vol, uint32_t sec)
{
	if (sec >= vol->fat_sectors)
		return MSFS_ERR_CORRUPT;
	return msfs_win_read(vol, vol->fat_lba + (uint64_t)vol->active_fat * vol->fat_sectors + sec);
}

static MSFS_NOINLINE msfs_err_t fat_load_clus(msfs_vol_t *vol, uint32_t clus,
                                              uint32_t *out_sec, uint32_t *out_off)
{
	if (!msfs_clus_valid(vol, clus))
		return MSFS_ERR_CORRUPT;
	uint64_t boff = (vol->fs_type == MSFS_TYPE_FAT12)
	                ? ((uint64_t)clus + ((uint64_t)clus >> 1))
	                : ((uint64_t)clus << ((vol->fs_type == MSFS_TYPE_FAT16) ? 1u : 2u));
	uint32_t sec = (uint32_t)(boff >> vol->sector_shift);
	*out_sec = sec;
	*out_off = (uint32_t)(boff & (vol->sector_size - 1u));
	return fat_load_sec(vol, sec);
}

msfs_err_t msfs_fat_get(msfs_vol_t *vol, uint32_t clus, uint32_t *out_val)
{
	uint32_t sec = 0, off = 0;
	msfs_err_t rc = fat_load_clus(vol, clus, &sec, &off);
	if (rc != MSFS_OK)
		return rc;

	if (vol->fs_type == MSFS_TYPE_FAT12) {
		uint8_t b0 = vol->win_buf[off];
		uint8_t b1;
		if (off + 1u < vol->sector_size) {
			b1 = vol->win_buf[off + 1u];
		} else {
			rc = fat_load_sec(vol, sec + 1u);
			if (rc != MSFS_OK)
				return rc;
			b1 = vol->win_buf[0];
		}
		uint16_t v16 = (uint16_t)((uint16_t)b0 | ((uint16_t)b1 << 8));
		*out_val = (clus & 1u) ? (uint32_t)(v16 >> 4) : (uint32_t)(v16 & 0x0FFFu);
		return MSFS_OK;
	}
	if (vol->fs_type == MSFS_TYPE_FAT16)
		*out_val = (uint32_t)msfs_rd16(vol->win_buf + off);
	else
		*out_val = msfs_rd32(vol->win_buf + off) & msfs_fat_eoc_val(vol);
	return MSFS_OK;
}

static void update_free_delta(msfs_vol_t *vol, uint32_t old_val, uint32_t new_val)
{
	if (vol->fs_type == MSFS_TYPE_EXFAT)
		return;
	if (vol->free_clusters != 0xFFFFFFFFu) {
		if (old_val == 0 && new_val != 0) {
			if (vol->free_clusters > 0)
				vol->free_clusters--;
		} else if (old_val != 0 && new_val == 0) {
			if (vol->free_clusters < vol->cluster_count)
				vol->free_clusters++;
		}
	}
	if (vol->fs_type == MSFS_TYPE_FAT32 && vol->fsinfo_valid)
		vol->fsinfo_dirty = 1;
}

msfs_err_t msfs_fat_set(msfs_vol_t *vol, uint32_t clus, uint32_t val)
{
	if (!vol->io.write_sectors)
		return MSFS_ERR_READONLY;

	uint32_t sec = 0, off = 0;
	msfs_err_t rc = fat_load_clus(vol, clus, &sec, &off);
	if (rc != MSFS_OK)
		return rc;

	uint32_t mask = msfs_fat_eoc_val(vol);
	uint32_t old_val = 0;
	val &= mask;

	if (vol->fs_type == MSFS_TYPE_FAT12) {
		uint8_t b0 = vol->win_buf[off];
		vol->win_buf[off] = (clus & 1u)
		                    ? (uint8_t)((b0 & 0x0Fu) | ((val & 0x0Fu) << 4))
		                    : (uint8_t)(val & 0xFFu);
		msfs_win_mark_dirty(vol, 1);

		uint8_t *p1;
		if (off + 1u < vol->sector_size) {
			p1 = &vol->win_buf[off + 1u];
		} else {
			rc = fat_load_sec(vol, sec + 1u);
			if (rc != MSFS_OK) {
				vol->free_clusters = 0xFFFFFFFFu;
				return rc;
			}
			p1 = &vol->win_buf[0];
		}
		uint8_t b1 = *p1;
		*p1 = (clus & 1u)
		      ? (uint8_t)(val >> 4)
		      : (uint8_t)((b1 & 0xF0u) | ((val >> 8) & 0x0Fu));
		msfs_win_mark_dirty(vol, 1);
		uint16_t old16 = (uint16_t)((uint16_t)b0 | ((uint16_t)b1 << 8));
		old_val = (clus & 1u) ? (uint32_t)(old16 >> 4) : (uint32_t)(old16 & 0x0FFFu);
	} else {
		if (vol->fs_type == MSFS_TYPE_FAT16) {
			old_val = msfs_rd16(vol->win_buf + off);
			msfs_wr16(vol->win_buf + off, (uint16_t)val);
		} else {
			uint32_t raw = msfs_rd32(vol->win_buf + off);
			old_val = raw & mask;
			msfs_wr32(vol->win_buf + off, (raw & ~mask) | val);
		}
		msfs_win_mark_dirty(vol, vol->fs_type != MSFS_TYPE_EXFAT);
	}

	update_free_delta(vol, old_val, val);
	return MSFS_OK;
}

msfs_err_t msfs_fat_link_run(msfs_vol_t *vol, uint32_t prev_clus,
                             uint32_t run_start, uint32_t run_len)
{
	uint32_t eoc = msfs_fat_eoc_val(vol);
	for (uint32_t i = 0; i < run_len; i++) {
		msfs_err_t rc = msfs_fat_set(vol, run_start + i,
		                             (i + 1u < run_len) ? (run_start + i + 1u) : eoc);
		if (rc != MSFS_OK)
			return rc;
	}
	return prev_clus ? msfs_fat_set(vol, prev_clus, run_start) : MSFS_OK;
}

msfs_err_t msfs_fat_count_free(msfs_vol_t *vol, uint32_t *out_free)
{
	uint32_t free_cnt = 0;
	for (uint32_t i = 0; i < vol->cluster_count; i++) {
		uint32_t v = 0;
		msfs_err_t rc = msfs_fat_get(vol, i + 2u, &v);
		if (rc != MSFS_OK)
			return rc;
		if (v == 0)
			free_cnt++;
	}
	*out_free = free_cnt;
	return MSFS_OK;
}

/* ---- FAT Directory Parsing, Lookup & VFAT LFN ---- */

static uint32_t lfn_char_off(size_t idx)
{
	if (idx < 5u)
		return 1u + (uint32_t)idx * 2u;
	if (idx < 11u)
		return 14u + (uint32_t)(idx - 5u) * 2u;
	return 28u + (uint32_t)(idx - 11u) * 2u;
}

static int is_dot_sfn(const uint8_t sfn[11])
{
	return sfn[0] == '.' && (sfn[1] == ' ' || sfn[1] == '.') &&
	       memcmp(sfn + 2, "         ", 9) == 0;
}

typedef struct {
	msfs_entry_loc_t loc;
	uint16_t         lfn[260];
	uint16_t         sfn[13];
	size_t           lfn_len;
	size_t           sfn_len;
} fat_dir_item_t;

static msfs_err_t fat_next_83(msfs_vol_t *vol, msfs_dir_cur_t *c, uint32_t *idx, int *found)
{
	*found = 0;
	while (*idx < 65536u) {
		msfs_err_t rc = msfs_dir_read_slot(vol, c, *idx);
		if (rc != MSFS_OK || c->at_end)
			return rc;
		const uint8_t *e = vol->win_buf + c->slot_off;
		if (e[0] == 0x00u)
			return MSFS_OK;
		(*idx)++;
		if (e[0] == 0xE5u || (e[11] & 0x3Fu) == 0x0Fu || (e[11] & 0x08u))
			continue;
		*found = 1;
		return MSFS_OK;
	}
	return MSFS_OK;
}

static MSFS_NOINLINE msfs_err_t fat_dir_next(msfs_vol_t *vol, msfs_dir_cur_t *c,
                                             fat_dir_item_t *item, int *has_entry)
{
	*has_entry = 0;
	uint8_t lfn_active = 0, lfn_expected = 0, lfn_csum = 0, lfn_count = 0;
	uint32_t lfn_start = 0;
	uint32_t idx = c->entry_index;

	for (;;) {
		if (idx >= 65536u) {
			c->entry_index = idx;
			return MSFS_OK;
		}
		msfs_err_t rc = msfs_dir_read_slot(vol, c, idx);
		if (rc != MSFS_OK)
			return rc;
		if (c->at_end) {
			c->entry_index = idx;
			return MSFS_OK;
		}

		const uint8_t *e = vol->win_buf + c->slot_off;
		uint8_t b0 = e[0];
		if (b0 == 0x00u) {
			c->entry_index = idx;
			return MSFS_OK;
		}
		if (b0 == 0xE5u) {
			lfn_active = 0;
			idx++;
			continue;
		}

		uint8_t attr = e[11];
		if ((attr & 0x3Fu) == 0x0Fu) {
			uint8_t seq = (b0 & 0x40u) ? (uint8_t)(b0 & 0x3Fu) : b0;
			if (e[12] == 0 && msfs_rd16(e + 26) == 0 && seq >= 1u && seq <= 20u) {
				if (b0 & 0x40u) {
					lfn_active = 1;
					lfn_count = seq;
					lfn_expected = (uint8_t)(seq - 1u);
					lfn_csum = e[13];
					lfn_start = idx;
				} else if (lfn_active && seq == lfn_expected && e[13] == lfn_csum) {
					lfn_expected = (uint8_t)(seq - 1u);
				} else {
					lfn_active = 0;
				}
				if (lfn_active) {
					uint16_t *dst = item->lfn + (size_t)(seq - 1u) * 13u;
					for (int i = 0; i < 13; i++)
						dst[i] = msfs_rd16(e + lfn_char_off(i));
				}
			} else {
				lfn_active = 0;
			}
			idx++;
			continue;
		}

		if ((attr & 0x08u) || is_dot_sfn(e)) {
			lfn_active = 0;
			idx++;
			continue;
		}

		size_t lfn_len = 0;
		if (lfn_active && lfn_expected == 0 && lfn_csum == msfs_fat_lfn_checksum(e)) {
			size_t max_chars = (size_t)lfn_count * 13u;
			while (lfn_len < max_chars && lfn_len < 255u &&
			       item->lfn[lfn_len] != 0x0000u && item->lfn[lfn_len] != 0xFFFFu)
				lfn_len++;
		}

		item->lfn_len = lfn_len;
		item->sfn_len = msfs_fat_decode_83(e, e[12], item->sfn);
		uint32_t fclus = (uint32_t)msfs_rd16(e + 26);
		if (vol->fs_type == MSFS_TYPE_FAT32)
			fclus |= ((uint32_t)msfs_rd16(e + 20) << 16);
		uint8_t is_dir = (attr & MSFS_ATTR_DIR) ? 1u : 0u;

		msfs_entry_loc_t *loc = &item->loc;
		memset(loc, 0, sizeof *loc);
		loc->is_dir = is_dir;
		loc->attr = (uint8_t)(attr & 0x37u);
		loc->first_cluster = fclus;
		loc->size = is_dir ? 0u : (uint64_t)msfs_rd32(e + 28);
		loc->mtime = msfs_dos_to_unix(msfs_rd16(e + 24), msfs_rd16(e + 22));
		loc->parent_cluster = c->start_cluster;
		loc->parent_is_fixed_root = c->is_fixed_root;
		loc->entry_lba = c->slot_lba;
		loc->entry_off = c->slot_off;
		loc->entry_index = idx;
		loc->lfn_start_index = (lfn_len > 0) ? lfn_start : idx;
		loc->lfn_count = (lfn_len > 0) ? lfn_count : 0u;

		*has_entry = 1;
		c->entry_index = idx + 1u;
		return MSFS_OK;
	}
}

msfs_err_t msfs_fat_dir_next_stat(msfs_vol_t *vol, msfs_dir_cur_t *cur,
                                  msfs_stat_t *out, int *has_entry)
{
	fat_dir_item_t item;
	msfs_err_t rc = fat_dir_next(vol, cur, &item, has_entry);
	if (rc == MSFS_OK && *has_entry && out) {
		const uint16_t *nm = item.lfn_len ? item.lfn : item.sfn;
		size_t nlen = item.lfn_len ? item.lfn_len : item.sfn_len;
		msfs_fill_stat(out, &item.loc, nm, nlen);
	}
	return rc;
}

msfs_err_t msfs_fat_dir_lookup(msfs_vol_t *vol, const msfs_dir_ref_t *dir,
                               const uint16_t *u16, size_t u16_len,
                               msfs_entry_loc_t *out_loc, char out_name[MSFS_NAME_MAX])
{
	msfs_dir_cur_t cur;
	msfs_dir_cur_init_ref(&cur, dir);

	fat_dir_item_t item;
	for (;;) {
		int has = 0;
		msfs_err_t rc = fat_dir_next(vol, &cur, &item, &has);
		if (rc != MSFS_OK)
			return rc;
		if (!has)
			return MSFS_ERR_NOENT;

		if ((item.lfn_len > 0 && msfs_fat_u16_casecmp(item.lfn, item.lfn_len, u16, u16_len)) ||
		    msfs_fat_u16_casecmp(item.sfn, item.sfn_len, u16, u16_len)) {
			*out_loc = item.loc;
			if (out_name) {
				const uint16_t *nm = item.lfn_len ? item.lfn : item.sfn;
				size_t nlen = item.lfn_len ? item.lfn_len : item.sfn_len;
				msfs_u16_to_utf8(nm, nlen, out_name, MSFS_NAME_MAX);
			}
			return MSFS_OK;
		}
	}
}

/* ---- FAT Entry Creation & Update ---- */

static MSFS_NOINLINE msfs_err_t fat_find_unique_alias(msfs_vol_t *vol, const msfs_dir_ref_t *dir,
                                                      const uint16_t *u16, size_t len,
                                                      uint8_t out_sfn11[11])
{
	uint8_t used[128];
	uint8_t sample[11];
	msfs_fat_make_alias(u16, len, 1u, sample);

	for (uint32_t base_tail = 1u; base_tail <= 999999u; base_tail += 1024u) {
		memset(used, 0, sizeof used);
		msfs_dir_cur_t cur;
		msfs_dir_cur_init_ref(&cur, dir);
		uint32_t idx = 0;
		for (;;) {
			int found = 0;
			msfs_err_t rc = fat_next_83(vol, &cur, &idx, &found);
			if (rc != MSFS_OK)
				return rc;
			if (!found)
				break;
			const uint8_t *e = vol->win_buf + cur.slot_off;
			if (memcmp(e + 8, sample + 8, 3) != 0)
				continue;
			int tilde = -1;
			for (int j = 0; j < 8; j++)
				if (e[j] == '~')
					tilde = j;
			if (tilde < 0 || tilde >= 7)
				continue;
			uint32_t num = 0;
			int ok = 1, digits = 0;
			for (int j = tilde + 1; j < 8 && e[j] != ' '; j++) {
				if (e[j] < '0' || e[j] > '9') {
					ok = 0;
					break;
				}
				num = num * 10u + (uint32_t)(e[j] - '0');
				digits++;
			}
			if (!ok || digits == 0 || num < base_tail || num >= base_tail + 1024u)
				continue;
			uint8_t cand[11];
			msfs_fat_make_alias(u16, len, num, cand);
			if (memcmp(e, cand, 11) == 0) {
				uint32_t bit = num - base_tail;
				used[bit >> 3] |= (uint8_t)(1u << (bit & 7u));
			}
		}

		for (uint32_t bit = 0; bit < 1024u && base_tail + bit <= 999999u; bit++) {
			if ((used[bit >> 3] & (uint8_t)(1u << (bit & 7u))) == 0) {
				msfs_fat_make_alias(u16, len, base_tail + bit, out_sfn11);
				return MSFS_OK;
			}
		}
	}
	return MSFS_ERR_FULL;
}

/* Packed FAT timestamps (11 bytes): CrtTimeTenth(0), CrtTime(1..2), CrtDate(3..4),
 * LstAccDate(5..6), WrtTime(7..8), WrtDate(9..10). */
static MSFS_NOINLINE void fat_build_now_raw_times(const msfs_vol_t *vol, uint8_t rt[12])
{
	msfs_time_t now;
	msfs_now_time(vol, &now);
	rt[0] = now.tenth;
	msfs_wr16(rt + 1, now.dos_time);
	msfs_wr16(rt + 3, now.dos_date);
	msfs_wr16(rt + 5, now.dos_date);
	msfs_wr16(rt + 7, now.dos_time);
	msfs_wr16(rt + 9, now.dos_date);
	rt[11] = 0;
}

static void fat_write_sfn(uint8_t *e, const uint8_t sfn11[11], uint8_t attr, uint8_t ntres,
                          uint32_t first_clus, uint32_t size, int is_fat32, const uint8_t rt[12])
{
	memset(e, 0, 32);
	memcpy(e, sfn11, 11);
	e[11] = attr;
	e[12] = ntres;
	memcpy(e + 13, rt, 7); /* CrtTimeTenth, CrtTime, CrtDate, LstAccDate */
	if (is_fat32)
		msfs_wr16(e + 20, (uint16_t)(first_clus >> 16));
	memcpy(e + 22, rt + 7, 4); /* WrtTime, WrtDate */
	msfs_wr16(e + 26, (uint16_t)(first_clus & 0xFFFFu));
	msfs_wr32(e + 28, (attr & MSFS_ATTR_DIR) ? 0u : size);
}

msfs_err_t msfs_fat_create_entry(msfs_vol_t *vol, msfs_dir_ref_t *dir,
                                 const msfs_create_args_t *args, msfs_entry_loc_t *out_loc)
{
	uint8_t sfn11[11];
	uint8_t ntres = 0, lfn_count = 0;

	int fits_83 = msfs_fat_try_83(args->u16, args->u16_len, sfn11, &ntres);
	if (fits_83) {
		msfs_dir_cur_t sc;
		msfs_dir_cur_init_ref(&sc, dir);
		uint32_t idx = 0;
		for (;;) {
			int found = 0;
			msfs_err_t rc = fat_next_83(vol, &sc, &idx, &found);
			if (rc != MSFS_OK)
				return rc;
			if (!found)
				break;
			if (memcmp(vol->win_buf + sc.slot_off, sfn11, 11) == 0) {
				fits_83 = 0;
				break;
			}
		}
	}
	if (!fits_83) {
		ntres = 0;
		lfn_count = (uint8_t)((args->u16_len + 12u) / 13u);
		msfs_err_t rc = fat_find_unique_alias(vol, dir, args->u16, args->u16_len, sfn11);
		if (rc != MSFS_OK)
			return rc;
	}

	uint32_t start_idx = 0;
	msfs_err_t rc = msfs_dir_alloc_slots(vol, dir, (uint32_t)lfn_count + 1u, &start_idx);
	if (rc != MSFS_OK)
		return rc;

	msfs_dir_cur_t cur;
	msfs_dir_cur_init_ref(&cur, dir);

	if (lfn_count > 0) {
		uint8_t csum = msfs_fat_lfn_checksum(sfn11);
		for (uint8_t k = 0; k < lfn_count; k++) {
			uint8_t seq = (uint8_t)(lfn_count - k);
			rc = msfs_dir_load_slot(vol, &cur, start_idx + k);
			if (rc != MSFS_OK)
				return rc;

			uint8_t *e = vol->win_buf + cur.slot_off;
			memset(e, 0, 32);
			e[0] = (k == 0) ? (uint8_t)(seq | 0x40u) : seq;
			e[11] = 0x0Fu;
			e[13] = csum;
			size_t base = (size_t)(seq - 1u) * 13u;
			for (size_t j = 0; j < 13u; j++) {
				size_t ci = base + j;
				uint16_t ch = (ci < args->u16_len) ? args->u16[ci]
				            : ((ci == args->u16_len) ? 0x0000u : 0xFFFFu);
				msfs_wr16(e + lfn_char_off(j), ch);
			}
			msfs_win_mark_dirty(vol, 0);
		}
	}

	rc = msfs_dir_load_slot(vol, &cur, start_idx + lfn_count);
	if (rc != MSFS_OK)
		return rc;

	uint8_t now_rt[12];
	const uint8_t *rt = args->raw_times;
	if (!rt) {
		fat_build_now_raw_times(vol, now_rt);
		rt = now_rt;
	}

	fat_write_sfn(vol->win_buf + cur.slot_off, sfn11, args->attr, ntres,
	              args->first_cluster, (uint32_t)args->data_len,
	              vol->fs_type == MSFS_TYPE_FAT32, rt);
	msfs_win_mark_dirty(vol, 0);

	if (out_loc) {
		msfs_fill_created_loc(out_loc, dir, args, &cur);
		out_loc->lfn_start_index = start_idx;
		out_loc->lfn_count = lfn_count;
	}
	return MSFS_OK;
}

msfs_err_t msfs_fat_update_entry(msfs_vol_t *vol, const msfs_entry_loc_t *loc)
{
	msfs_err_t rc = msfs_win_read(vol, loc->entry_lba);
	if (rc != MSFS_OK)
		return rc;
	msfs_time_t now;
	msfs_now_time(vol, &now);
	uint8_t *e = vol->win_buf + loc->entry_off;
	msfs_wr16(e + 18, now.dos_date);
	if (vol->fs_type == MSFS_TYPE_FAT32)
		msfs_wr16(e + 20, (uint16_t)(loc->first_cluster >> 16));
	msfs_wr16(e + 22, now.dos_time);
	msfs_wr16(e + 24, now.dos_date);
	msfs_wr16(e + 26, (uint16_t)(loc->first_cluster & 0xFFFFu));
	msfs_wr32(e + 28, (uint32_t)loc->size);
	msfs_win_mark_dirty(vol, 0);
	return MSFS_OK;
}

msfs_err_t msfs_fat_init_dir_dots(msfs_vol_t *vol, uint32_t new_clus, uint32_t dotdot_clus,
                                  uint8_t out_raw_times[12])
{
	msfs_err_t rc = msfs_win_read(vol, msfs_clus_to_lba(vol, new_clus));
	if (rc != MSFS_OK)
		return rc;
	fat_build_now_raw_times(vol, out_raw_times);
	uint8_t sfn[11];
	memset(sfn, ' ', 11);
	sfn[0] = '.';
	for (int i = 0; i < 2; i++) {
		if (i == 1)
			sfn[1] = '.';
		fat_write_sfn(vol->win_buf + (size_t)i * 32u, sfn, MSFS_ATTR_DIR, 0,
		              i ? dotdot_clus : new_clus, 0, vol->fs_type == MSFS_TYPE_FAT32,
		              out_raw_times);
	}
	msfs_win_mark_dirty(vol, 0);
	return msfs_win_flush(vol);
}

msfs_err_t msfs_fat_try_inplace_case_rename(msfs_vol_t *vol, const msfs_entry_loc_t *from_loc,
                                            const uint8_t orig_sfn[11],
                                            const uint16_t *to_u16, size_t to_len, int *handled)
{
	*handled = 0;
	uint8_t new_sfn[11];
	uint8_t new_ntres = 0;
	if (from_loc->lfn_count == 0 &&
	    msfs_fat_try_83(to_u16, to_len, new_sfn, &new_ntres) &&
	    memcmp(new_sfn, orig_sfn, 11) == 0) {
		msfs_err_t rc = msfs_win_read(vol, from_loc->entry_lba);
		if (rc != MSFS_OK)
			return rc;
		vol->win_buf[from_loc->entry_off + 12] = new_ntres;
		msfs_win_mark_dirty(vol, 0);
		*handled = 1;
		return msfs_vol_sync(vol);
	}
	return MSFS_OK;
}

msfs_err_t msfs_fat_update_dotdot(msfs_vol_t *vol, uint32_t dir_clus, uint32_t new_dotdot)
{
	if (!msfs_clus_valid(vol, dir_clus))
		return MSFS_OK;
	msfs_err_t rc = msfs_win_read(vol, msfs_clus_to_lba(vol, dir_clus));
	if (rc != MSFS_OK)
		return rc;
	uint8_t *e = vol->win_buf + 32;
	if (memcmp(e, "..         ", 11) == 0 && (e[11] & MSFS_ATTR_DIR)) {
		if (vol->fs_type == MSFS_TYPE_FAT32)
			msfs_wr16(e + 20, (uint16_t)(new_dotdot >> 16));
		msfs_wr16(e + 26, (uint16_t)(new_dotdot & 0xFFFFu));
		msfs_win_mark_dirty(vol, 0);
	}
	return MSFS_OK;
}
