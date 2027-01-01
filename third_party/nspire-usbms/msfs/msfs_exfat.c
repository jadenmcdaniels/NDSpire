/* Written from scratch for NDSpire from the Microsoft FAT32 (fatgen103), Microsoft exFAT, and UEFI GPT specifications. */
#include "msfs_internal.h"

#include <string.h>

/* ---- exFAT Allocation Bitmap I/O ---- */

static msfs_err_t exfat_bmp_load_byte(msfs_vol_t *vol, uint32_t byte_off, uint32_t *out_off)
{
	if ((uint64_t)byte_off >= vol->bitmap_len)
		return MSFS_ERR_CORRUPT;
	uint32_t cidx = byte_off >> msfs_clus_shift(vol);
	uint32_t in_clus = byte_off & (vol->cluster_size - 1u);

	uint32_t cur = vol->bitmap_cluster;
	int eoc = 0;
	msfs_err_t rc = msfs_chain_advance(vol, &cur, NULL, cidx, &eoc);
	if (rc != MSFS_OK)
		return rc;
	if (eoc || !msfs_clus_valid(vol, cur))
		return MSFS_ERR_CORRUPT;
	*out_off = in_clus & (vol->sector_size - 1u);
	return msfs_win_read(vol, msfs_clus_to_lba(vol, cur) + (in_clus >> vol->sector_shift));
}

static MSFS_NOINLINE msfs_err_t exfat_bmp_load_bit(msfs_vol_t *vol, uint32_t clus,
                                                   uint32_t *out_off, uint8_t *out_mask)
{
	if (!msfs_clus_valid(vol, clus))
		return MSFS_ERR_CORRUPT;
	uint32_t bit = clus - 2u;
	*out_mask = (uint8_t)(1u << (bit & 7u));
	return exfat_bmp_load_byte(vol, bit >> 3, out_off);
}

msfs_err_t msfs_exfat_bmp_get(msfs_vol_t *vol, uint32_t clus, int *out_used)
{
	uint32_t off = 0;
	uint8_t mask = 0;
	msfs_err_t rc = exfat_bmp_load_bit(vol, clus, &off, &mask);
	if (rc != MSFS_OK)
		return rc;
	*out_used = (vol->win_buf[off] & mask) != 0;
	return MSFS_OK;
}

msfs_err_t msfs_exfat_bmp_set(msfs_vol_t *vol, uint32_t clus, int used)
{
	if (!vol->io.write_sectors)
		return MSFS_ERR_READONLY;
	uint32_t off = 0;
	uint8_t mask = 0;
	msfs_err_t rc = exfat_bmp_load_bit(vol, clus, &off, &mask);
	if (rc != MSFS_OK)
		return rc;
	int old_used = (vol->win_buf[off] & mask) != 0;
	if (used)
		vol->win_buf[off] |= mask;
	else
		vol->win_buf[off] &= (uint8_t)~mask;
	if (old_used != (used != 0)) {
		msfs_win_mark_dirty(vol, 0);
		if (vol->free_clusters != 0xFFFFFFFFu) {
			if (used) {
				if (vol->free_clusters > 0)
					vol->free_clusters--;
			} else if (vol->free_clusters < vol->cluster_count) {
				vol->free_clusters++;
			}
		}
	}
	return MSFS_OK;
}

msfs_err_t msfs_exfat_count_free(msfs_vol_t *vol, uint32_t *out_free)
{
	uint32_t rem_clus = vol->cluster_count;
	uint32_t used_cnt = 0;
	uint32_t cur = vol->bitmap_cluster, clus_seen = 0;
	msfs_brent_t brent;
	msfs_brent_init(&brent, cur);

	while (rem_clus > 0) {
		if (!msfs_clus_valid(vol, cur))
			return MSFS_ERR_CORRUPT;
		uint64_t base_lba = msfs_clus_to_lba(vol, cur);
		for (uint32_t s = 0; s < vol->sectors_per_cluster && rem_clus > 0; s++) {
			msfs_err_t rc = msfs_win_read(vol, base_lba + s);
			if (rc != MSFS_OK)
				return rc;
			for (uint32_t i = 0; i < vol->sector_size && rem_clus > 0; i++) {
				uint8_t b = vol->win_buf[i];
				if (rem_clus < 8u) {
					b &= (uint8_t)((1u << rem_clus) - 1u);
					rem_clus = 0;
				} else {
					rem_clus -= 8u;
				}
				while (b) {
					b &= (uint8_t)(b - 1u);
					used_cnt++;
				}
			}
		}
		if (rem_clus == 0)
			break;
		if (++clus_seen >= vol->cluster_count)
			return MSFS_ERR_CORRUPT;
		int eoc = 0;
		msfs_err_t rc = msfs_chain_advance(vol, &cur, &brent, 1u, &eoc);
		if (rc != MSFS_OK)
			return rc;
		if (eoc)
			return MSFS_ERR_CORRUPT;
	}

	*out_free = (used_cnt <= vol->cluster_count) ? (vol->cluster_count - used_cnt) : 0u;
	return MSFS_OK;
}

/* ---- exFAT Entry-Set Parsing, Lookup, Growth & Mutation ---- */

static uint16_t exfat_csum_entry(uint16_t csum, const uint8_t e[32], int is_primary)
{
	for (uint32_t b = 0; b < 32u; b++) {
		if (is_primary && (b == 2u || b == 3u))
			continue;
		csum = msfs_exfat_csum16_byte(csum, e[b]);
	}
	return csum;
}

static msfs_err_t exfat_cur_write_slot(msfs_vol_t *vol, msfs_dir_cur_t *c,
                                       uint32_t target_idx, const uint8_t entry[32])
{
	msfs_err_t rc = msfs_dir_load_slot(vol, c, target_idx);
	if (rc != MSFS_OK)
		return rc;
	memcpy(vol->win_buf + c->slot_off, entry, 32);
	msfs_win_mark_dirty(vol, 0);
	return MSFS_OK;
}

typedef struct {
	msfs_entry_loc_t loc;
	uint16_t         name[256];
	size_t           name_len;
	uint16_t         name_hash;
} exfat_dir_item_t;

static MSFS_NOINLINE msfs_err_t exfat_dir_next(msfs_vol_t *vol, msfs_dir_cur_t *c,
                                               exfat_dir_item_t *item, int *has_entry)
{
	*has_entry = 0;
	uint32_t idx = c->entry_index;

	for (;;) {
		if (idx >= 8388608u) {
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

		const uint8_t *e0 = vol->win_buf + c->slot_off;
		if (e0[0] == 0x00u) {
			c->entry_index = idx;
			return MSFS_OK;
		}
		if (e0[0] != 0x85u) {
			idx++;
			continue;
		}

		msfs_entry_loc_t *loc = &item->loc;
		memset(loc, 0, sizeof *loc);
		uint8_t sec_count = e0[1];
		uint16_t want_csum = msfs_rd16(e0 + 2);
		uint16_t attr16 = msfs_rd16(e0 + 4);
		uint32_t mtime_raw = msfs_rd32(e0 + 12);
		uint16_t csum = exfat_csum_entry(0u, e0, 1);

		loc->is_dir = (attr16 & MSFS_ATTR_DIR) ? 1u : 0u;
		loc->attr = (uint8_t)(attr16 & 0x37u);
		loc->mtime = msfs_dos_to_unix((uint16_t)(mtime_raw >> 16), (uint16_t)(mtime_raw & 0xFFFFu));
		loc->parent_cluster = c->start_cluster;
		loc->parent_clusters = c->total_clusters;
		loc->parent_no_fat_chain = c->no_fat_chain;
		loc->entry_lba = c->slot_lba;
		loc->entry_off = c->slot_off;
		loc->entry_index = idx;
		loc->sec_count = sec_count;

		int corrupt = (sec_count < 2u || sec_count > 18u);
		uint8_t name_len = 0;
		uint32_t name_entries = 0, scan_idx = idx + 1u;

		for (uint32_t s = 1u; !corrupt && s <= (uint32_t)sec_count; s++) {
			rc = msfs_dir_read_slot(vol, c, scan_idx);
			if (rc != MSFS_OK)
				return rc;
			const uint8_t *es = vol->win_buf + c->slot_off;
			if (c->at_end || (es[0] & 0xC0u) != 0xC0u) {
				corrupt = 1;
				break;
			}
			csum = exfat_csum_entry(csum, es, 0);
			scan_idx++;

			if (s == 1u) {
				if (es[0] != 0xC0u || es[3] == 0) {
					corrupt = 1;
				} else {
					loc->no_fat_chain = (es[1] & 0x02u) ? 1u : 0u;
					name_len = es[3];
					item->name_hash = msfs_rd16(es + 4);
					loc->valid_data_len = msfs_rd64(es + 8);
					loc->first_cluster = msfs_rd32(es + 20);
					loc->size = msfs_rd64(es + 24);
					name_entries = ((uint32_t)name_len + 14u) / 15u;
					if (1u + name_entries > (uint32_t)sec_count)
						corrupt = 1;
				}
			} else if (s <= 1u + name_entries) {
				if (es[0] != 0xC1u) {
					corrupt = 1;
				} else {
					size_t base = (size_t)(s - 2u) * 15u;
					for (size_t j = 0; j < 15u && base + j < name_len; j++)
						item->name[base + j] = msfs_rd16(es + 2u + j * 2u);
				}
			}
		}

		if (corrupt || csum != want_csum || loc->valid_data_len > loc->size ||
		    (loc->is_dir && (loc->size == 0 || (loc->size & (vol->cluster_size - 1u)) != 0))) {
			idx = scan_idx;
			continue;
		}

		item->name_len = name_len;
		*has_entry = 1;
		c->entry_index = scan_idx;
		return MSFS_OK;
	}
}

msfs_err_t msfs_exfat_dir_next_stat(msfs_vol_t *vol, msfs_dir_cur_t *cur,
                                    msfs_stat_t *out, int *has_entry)
{
	exfat_dir_item_t item;
	msfs_err_t rc = exfat_dir_next(vol, cur, &item, has_entry);
	if (rc == MSFS_OK && *has_entry && out)
		msfs_fill_stat(out, &item.loc, item.name, item.name_len);
	return rc;
}

msfs_err_t msfs_exfat_dir_lookup(msfs_vol_t *vol, const msfs_dir_ref_t *dir,
                                 const uint16_t *u16, size_t u16_len,
                                 msfs_entry_loc_t *out_loc, char out_name[MSFS_NAME_MAX])
{
	uint16_t target_hash = 0;
	msfs_err_t rc = msfs_exfat_name_hash(vol, u16, u16_len, &target_hash);
	if (rc != MSFS_OK)
		return rc;

	msfs_dir_cur_t cur;
	msfs_dir_cur_init_ref(&cur, dir);

	exfat_dir_item_t item;
	for (;;) {
		int has = 0;
		rc = exfat_dir_next(vol, &cur, &item, &has);
		if (rc != MSFS_OK)
			return rc;
		if (!has)
			return MSFS_ERR_NOENT;
		if (item.name_len != u16_len || item.name_hash != target_hash)
			continue;

		int eq = 0;
		rc = msfs_exfat_u16_casecmp(vol, item.name, item.name_len, u16, u16_len, &eq);
		if (rc != MSFS_OK)
			return rc;
		if (eq) {
			*out_loc = item.loc;
			if (out_name)
				msfs_u16_to_utf8(item.name, item.name_len, out_name, MSFS_NAME_MAX);
			return MSFS_OK;
		}
	}
}

msfs_err_t msfs_exfat_update_entry(msfs_vol_t *vol, const msfs_entry_loc_t *loc)
{
	msfs_dir_cur_t cur;
	msfs_dir_cur_init(&cur, loc->parent_cluster, loc->parent_clusters, 0u, loc->parent_no_fat_chain);

	uint64_t lba0 = 0;
	uint32_t off0 = 0;
	uint16_t csum = 0;
	for (uint32_t s = 0; s <= (uint32_t)loc->sec_count; s++) {
		msfs_err_t rc = msfs_dir_load_slot(vol, &cur, loc->entry_index + s);
		if (rc != MSFS_OK)
			return rc;
		uint8_t *e = vol->win_buf + cur.slot_off;
		if (s == 0) {
			lba0 = cur.slot_lba;
			off0 = cur.slot_off;
			msfs_time_t now;
			msfs_now_time(vol, &now);
			msfs_wr32(e + 12, now.exfat_ts);
			msfs_wr32(e + 16, now.exfat_ts);
			e[21] = now.tenth;
			e[23] = 0x80u;
			e[24] = 0x80u;
			msfs_win_mark_dirty(vol, 0);
		} else if (s == 1u) {
			e[1] = (loc->first_cluster != 0 && loc->no_fat_chain) ? 0x03u : 0x01u;
			msfs_wr64(e + 8, loc->valid_data_len);
			msfs_wr32(e + 20, loc->first_cluster);
			msfs_wr64(e + 24, loc->size);
			msfs_win_mark_dirty(vol, 0);
		}
		csum = exfat_csum_entry(csum, e, s == 0);
	}

	msfs_err_t rc = msfs_win_read(vol, lba0);
	if (rc != MSFS_OK)
		return rc;
	msfs_wr16(vol->win_buf + off0 + 2, csum);
	msfs_win_mark_dirty(vol, 0);
	return MSFS_OK;
}

msfs_err_t msfs_exfat_create_entry(msfs_vol_t *vol, msfs_dir_ref_t *dir,
                                   const msfs_create_args_t *args, msfs_entry_loc_t *out_loc)
{
	uint8_t name_entries = (uint8_t)((args->u16_len + 14u) / 15u);
	uint8_t sec_count = (uint8_t)(1u + name_entries);

	uint16_t name_hash = 0;
	msfs_err_t rc = msfs_exfat_name_hash(vol, args->u16, args->u16_len, &name_hash);
	if (rc != MSFS_OK)
		return rc;

	uint32_t start_idx = 0;
	rc = msfs_dir_alloc_slots(vol, dir, (uint32_t)sec_count + 1u, &start_idx);
	if (rc != MSFS_OK)
		return rc;

	uint8_t e85[32], ebuf[32];
	memset(e85, 0, sizeof e85);
	e85[0] = 0x85u;
	e85[1] = sec_count;
	msfs_wr16(e85 + 4, (uint16_t)args->attr);
	if (args->raw_times) {
		memcpy(e85 + 8, args->raw_times, 17);
	} else {
		msfs_time_t now;
		msfs_now_time(vol, &now);
		msfs_wr32(e85 + 8, now.exfat_ts);
		msfs_wr32(e85 + 12, now.exfat_ts);
		msfs_wr32(e85 + 16, now.exfat_ts);
		e85[20] = e85[21] = now.tenth;
		e85[22] = e85[23] = e85[24] = 0x80u;
	}
	uint16_t csum = exfat_csum_entry(0u, e85, 1);

	msfs_dir_cur_t cur;
	msfs_dir_cur_init_ref(&cur, dir);

	memset(ebuf, 0, sizeof ebuf);
	ebuf[0] = 0xC0u;
	ebuf[1] = (args->first_cluster != 0 && args->no_fat_chain) ? 0x03u : 0x01u;
	ebuf[3] = (uint8_t)args->u16_len;
	msfs_wr16(ebuf + 4, name_hash);
	msfs_wr64(ebuf + 8, args->valid_data_len);
	msfs_wr32(ebuf + 20, args->first_cluster);
	msfs_wr64(ebuf + 24, args->data_len);
	csum = exfat_csum_entry(csum, ebuf, 0);
	rc = exfat_cur_write_slot(vol, &cur, start_idx + 1u, ebuf);
	if (rc != MSFS_OK)
		return rc;

	for (uint8_t k = 0; k < name_entries; k++) {
		memset(ebuf, 0, sizeof ebuf);
		ebuf[0] = 0xC1u;
		size_t base = (size_t)k * 15u;
		for (size_t j = 0; j < 15u && base + j < args->u16_len; j++)
			msfs_wr16(ebuf + 2u + j * 2u, args->u16[base + j]);
		csum = exfat_csum_entry(csum, ebuf, 0);
		rc = exfat_cur_write_slot(vol, &cur, start_idx + 2u + k, ebuf);
		if (rc != MSFS_OK)
			return rc;
	}
	msfs_wr16(e85 + 2, csum);

	rc = exfat_cur_write_slot(vol, &cur, start_idx, e85);
	if (rc != MSFS_OK)
		return rc;

	if (out_loc) {
		msfs_fill_created_loc(out_loc, dir, args, &cur);
		out_loc->sec_count = sec_count;
	}
	return MSFS_OK;
}
