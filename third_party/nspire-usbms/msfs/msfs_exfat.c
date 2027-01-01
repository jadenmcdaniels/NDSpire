/* Written from scratch for NDSpire from the Microsoft FAT32 (fatgen103), Microsoft exFAT, and UEFI GPT specifications. */
#include "msfs_internal.h"

#include <string.h>

/* ---- exFAT Allocation Bitmap I/O ---- */

static inline uint32_t popcnt32(uint32_t v)
{
	v -= (v >> 1) & 0x55555555u;
	v = (v & 0x33333333u) + ((v >> 2) & 0x33333333u);
	return (((v + (v >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24;
}

/* Resolve bitmap cluster index cidx to its physical cluster without touching FAT
 * when the bitmap is contiguous (common case) or cached at bitmap_cur_cidx. */
static msfs_err_t exfat_bmp_clus(msfs_vol_t *vol, uint32_t cidx, uint32_t *out_clus)
{
	if (vol->bitmap_contiguous) {
		uint32_t c = vol->bitmap_cluster + cidx;
		if (!msfs_clus_valid(vol, c))
			return MSFS_ERR_CORRUPT;
		*out_clus = c;
		return MSFS_OK;
	}
	if (cidx == vol->bitmap_cur_cidx && msfs_clus_valid(vol, vol->bitmap_cur_clus)) {
		*out_clus = vol->bitmap_cur_clus;
		return MSFS_OK;
	}
	uint32_t cur, steps;
	if (cidx > vol->bitmap_cur_cidx && msfs_clus_valid(vol, vol->bitmap_cur_clus)) {
		cur = vol->bitmap_cur_clus;
		steps = cidx - vol->bitmap_cur_cidx;
	} else {
		cur = vol->bitmap_cluster;
		steps = cidx;
	}
	int eoc = 0;
	msfs_err_t rc = msfs_chain_advance(vol, &cur, NULL, steps, &eoc);
	if (rc != MSFS_OK)
		return rc;
	if (eoc || !msfs_clus_valid(vol, cur))
		return MSFS_ERR_CORRUPT;
	vol->bitmap_cur_cidx = cidx;
	vol->bitmap_cur_clus = cur;
	*out_clus = cur;
	return MSFS_OK;
}

static msfs_err_t exfat_bmp_load_byte(msfs_vol_t *vol, uint32_t byte_off, uint32_t *out_off)
{
	if ((uint64_t)byte_off >= vol->bitmap_len)
		return MSFS_ERR_CORRUPT;
	uint32_t cidx = byte_off >> msfs_clus_shift(vol);
	uint32_t in_clus = byte_off & (vol->cluster_size - 1u);
	uint32_t bclus = 0;
	msfs_err_t rc = exfat_bmp_clus(vol, cidx, &bclus);
	if (rc != MSFS_OK)
		return rc;
	*out_off = in_clus & (vol->sector_size - 1u);
	return msfs_win_read(vol, msfs_clus_to_lba(vol, bclus) + (in_clus >> vol->sector_shift));
}

msfs_err_t msfs_exfat_bmp_get(msfs_vol_t *vol, uint32_t clus, int *out_used)
{
	if (!msfs_clus_valid(vol, clus))
		return MSFS_ERR_CORRUPT;
	uint32_t bit = clus - 2u;
	uint32_t off = 0;
	msfs_err_t rc = exfat_bmp_load_byte(vol, bit >> 3, &off);
	if (rc != MSFS_OK)
		return rc;
	*out_used = (vol->win_buf[off] & (uint8_t)(1u << (bit & 7u))) != 0;
	return MSFS_OK;
}

msfs_err_t msfs_exfat_bmp_set_run(msfs_vol_t *vol, uint32_t start_clus, uint32_t count, int used)
{
	if (!vol->io.write_sectors)
		return MSFS_ERR_READONLY;
	if (count == 0)
		return MSFS_OK;
	if (!msfs_clus_valid(vol, start_clus) || count > vol->cluster_count ||
	    !msfs_clus_valid(vol, start_clus + count - 1u))
		return MSFS_ERR_CORRUPT;

	uint32_t bit_pos = start_clus - 2u;
	uint32_t bit_end = bit_pos + count;
	if ((uint64_t)((bit_end - 1u) >> 3) >= vol->bitmap_len)
		return MSFS_ERR_CORRUPT;

	uint8_t fill = used ? 0xFFu : 0x00u;

	while (bit_pos < bit_end) {
		uint32_t byte_off = bit_pos >> 3;
		uint32_t sec_off = 0;
		msfs_err_t rc = exfat_bmp_load_byte(vol, byte_off, &sec_off);
		if (rc != MSFS_OK)
			return rc;

		uint32_t bi = bit_pos & 7u;
		uint32_t rem = bit_end - bit_pos;
		uint32_t sec_rem = ((vol->sector_size - sec_off) << 3) - bi;
		uint32_t take = (rem < sec_rem) ? rem : sec_rem;
		uint32_t left = take, bo = sec_off, changed = 0;

		if (bi != 0 || left < 8u) {
			uint32_t n = 8u - bi;
			if (n > left)
				n = left;
			uint8_t mask = (uint8_t)(((1u << n) - 1u) << bi);
			uint8_t old_b = vol->win_buf[bo];
			uint8_t new_b = used ? (uint8_t)(old_b | mask) : (uint8_t)(old_b & (uint8_t)~mask);
			uint8_t diff = old_b ^ new_b;
			if (diff) {
				vol->win_buf[bo] = new_b;
				changed += popcnt32(diff);
			}
			bo++;
			left -= n;
		}

		if (left >= 8u) {
			uint32_t full_bytes = left >> 3;
			uint32_t mid_changed = 0;
			uint32_t j = 0;
			uint32_t fill32 = used ? 0xFFFFFFFFu : 0x00000000u;
			while (j + 4u <= full_bytes) {
				uint32_t d = msfs_rd32(vol->win_buf + bo + j) ^ fill32;
				if (d)
					mid_changed += popcnt32(d);
				j += 4u;
			}
			while (j < full_bytes) {
				uint8_t d = vol->win_buf[bo + j] ^ fill;
				if (d)
					mid_changed += popcnt32(d);
				j++;
			}
			if (mid_changed) {
				memset(vol->win_buf + bo, fill, full_bytes);
				changed += mid_changed;
			}
			bo += full_bytes;
			left -= (full_bytes << 3);
		}

		if (left > 0) {
			uint8_t mask = (uint8_t)((1u << left) - 1u);
			uint8_t old_b = vol->win_buf[bo];
			uint8_t new_b = used ? (uint8_t)(old_b | mask) : (uint8_t)(old_b & (uint8_t)~mask);
			uint8_t diff = old_b ^ new_b;
			if (diff) {
				vol->win_buf[bo] = new_b;
				changed += popcnt32(diff);
			}
		}

		if (changed) {
			msfs_win_mark_dirty(vol, 0);
			if (vol->free_clusters != 0xFFFFFFFFu) {
				if (used) {
					vol->free_clusters = (vol->free_clusters > changed)
					                     ? (vol->free_clusters - changed) : 0u;
				} else {
					vol->free_clusters = (vol->cluster_count - vol->free_clusters > changed)
					                     ? (vol->free_clusters + changed) : vol->cluster_count;
				}
			}
		}
		bit_pos += take;
	}
	return MSFS_OK;
}

msfs_err_t msfs_exfat_find_free_run(msfs_vol_t *vol, uint32_t start_hint, uint32_t max_clusters,
                                    uint32_t *out_start, uint32_t *out_len)
{
	if (max_clusters == 0)
		max_clusters = 1u;
	uint32_t total_bits = vol->cluster_count;
	uint32_t start_bit = msfs_clus_valid(vol, start_hint) ? (start_hint - 2u) : 0u;

	uint32_t ranges[2][2] = { { start_bit, total_bits }, { 0u, start_bit } };
	int nranges = (start_bit > 0) ? 2 : 1;
	uint32_t run_bit = total_bits;

	for (int r = 0; r < nranges && run_bit == total_bits; r++) {
		uint32_t bit = ranges[r][0], hi = ranges[r][1];
		while (bit < hi) {
			uint32_t sec_off = 0;
			msfs_err_t rc = exfat_bmp_load_byte(vol, bit >> 3, &sec_off);
			if (rc != MSFS_OK)
				return rc;

			uint32_t bi = bit & 7u;
			uint32_t rem = hi - bit;
			uint32_t sec_rem = ((vol->sector_size - sec_off) << 3) - bi;
			uint32_t left = (rem < sec_rem) ? rem : sec_rem;
			uint32_t bo = sec_off;

			if (bi != 0) {
				uint32_t n = 8u - bi;
				if (n > left)
					n = left;
				uint8_t b = vol->win_buf[bo];
				for (uint32_t k = 0; k < n; k++) {
					if ((b & (uint8_t)(1u << (bi + k))) == 0) {
						run_bit = bit + k;
						goto found;
					}
				}
				bo++;
				bit += n;
				left -= n;
			}

			while (left >= 32u && (bo & 3u) == 0 && msfs_rd32(vol->win_buf + bo) == 0xFFFFFFFFu) {
				bo += 4u;
				bit += 32u;
				left -= 32u;
			}

			while (left >= 8u) {
				uint8_t b = vol->win_buf[bo];
				if (b != 0xFFu) {
					uint32_t k = 0;
					while ((b & (uint8_t)(1u << k)) != 0)
						k++;
					run_bit = bit + k;
					goto found;
				}
				bo++;
				bit += 8u;
				left -= 8u;
			}

			if (left > 0) {
				uint8_t b = vol->win_buf[bo];
				for (uint32_t k = 0; k < left; k++) {
					if ((b & (uint8_t)(1u << k)) == 0) {
						run_bit = bit + k;
						goto found;
					}
				}
				bit += left;
			}
		}
	}

	vol->free_clusters = 0;
	return MSFS_ERR_FULL;

found:;
	uint32_t run_len = 1u;
	uint32_t limit = total_bits - run_bit;
	if (limit > max_clusters)
		limit = max_clusters;

	while (run_len < limit) {
		uint32_t bit = run_bit + run_len;
		uint32_t sec_off = 0;
		msfs_err_t rc = exfat_bmp_load_byte(vol, bit >> 3, &sec_off);
		if (rc != MSFS_OK)
			return rc;

		uint32_t bi = bit & 7u;
		uint32_t rem = limit - run_len;
		uint32_t sec_rem = ((vol->sector_size - sec_off) << 3) - bi;
		uint32_t left = (rem < sec_rem) ? rem : sec_rem;
		uint32_t bo = sec_off;

		if (bi != 0) {
			uint32_t n = 8u - bi;
			if (n > left)
				n = left;
			uint8_t b = vol->win_buf[bo];
			for (uint32_t k = 0; k < n; k++) {
				if ((b & (uint8_t)(1u << (bi + k))) != 0)
					goto done;
				run_len++;
			}
			bo++;
			left -= n;
		}

		while (left >= 32u && (bo & 3u) == 0 && msfs_rd32(vol->win_buf + bo) == 0u) {
			bo += 4u;
			run_len += 32u;
			left -= 32u;
		}

		while (left >= 8u) {
			uint8_t b = vol->win_buf[bo];
			if (b != 0u) {
				uint32_t k = 0;
				while ((b & (uint8_t)(1u << k)) == 0)
					k++;
				run_len += k;
				goto done;
			}
			bo++;
			run_len += 8u;
			left -= 8u;
		}

		if (left > 0) {
			uint8_t b = vol->win_buf[bo];
			for (uint32_t k = 0; k < left; k++) {
				if ((b & (uint8_t)(1u << k)) != 0)
					goto done;
				run_len++;
			}
		}
	}

done:
	*out_start = run_bit + 2u;
	*out_len = run_len;
	return MSFS_OK;
}

static uint32_t popcnt_buf_bits(const uint8_t *buf, uint32_t bit_count)
{
	uint32_t used = 0;
	uint32_t full_bytes = bit_count >> 3;
	uint32_t j = 0;
	while (j + 4u <= full_bytes) {
		used += popcnt32(msfs_rd32(buf + j));
		j += 4u;
	}
	while (j < full_bytes) {
		used += popcnt32(buf[j]);
		j++;
	}
	uint32_t tail_bits = bit_count & 7u;
	if (tail_bits)
		used += popcnt32(buf[full_bytes] & (uint8_t)((1u << tail_bits) - 1u));
	return used;
}

msfs_err_t msfs_exfat_count_free(msfs_vol_t *vol, uint32_t *out_free)
{
	uint32_t rem_clus = vol->cluster_count;
	uint32_t used_cnt = 0;

	if (vol->bitmap_contiguous) {
		msfs_err_t rc = msfs_win_flush(vol);
		if (rc != MSFS_OK)
			return rc;
		msfs_win_invalidate(vol);

		uint64_t lba = msfs_clus_to_lba(vol, vol->bitmap_cluster);
		uint32_t batch_secs = MSFS_MAX_SECTOR_SIZE >> vol->sector_shift;
		uint32_t total_bytes = (rem_clus + 7u) >> 3;
		uint32_t total_secs = (total_bytes + vol->sector_size - 1u) >> vol->sector_shift;
		uint32_t done_secs = 0;

		while (done_secs < total_secs && rem_clus > 0) {
			uint32_t n = total_secs - done_secs;
			if (n > batch_secs)
				n = batch_secs;
			rc = msfs_raw_read_sectors(vol, lba + done_secs, n, vol->win_buf);
			if (rc != MSFS_OK)
				return rc;
			uint32_t chunk_bits = n << (vol->sector_shift + 3u);
			uint32_t take = (rem_clus < chunk_bits) ? rem_clus : chunk_bits;
			used_cnt += popcnt_buf_bits(vol->win_buf, take);
			rem_clus -= take;
			done_secs += n;
		}
		*out_free = (used_cnt <= vol->cluster_count) ? (vol->cluster_count - used_cnt) : 0u;
		return MSFS_OK;
	}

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
			uint32_t sec_bits = vol->sector_size << 3;
			uint32_t take = (rem_clus < sec_bits) ? rem_clus : sec_bits;
			used_cnt += popcnt_buf_bits(vol->win_buf, take);
			rem_clus -= take;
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

static uint32_t exfat_decode_mtime(uint32_t mtime_raw, uint8_t tenth)
{
	uint32_t t = msfs_dos_to_unix((uint16_t)(mtime_raw >> 16), (uint16_t)(mtime_raw & 0xFFFFu));
	if (tenth >= 100u && t < 0xFFFFFFFFu)
		t++;
	return t;
}

typedef struct {
	msfs_entry_loc_t loc;
	uint16_t         name[256];
	size_t           name_len;
	uint16_t         name_hash;
	uint32_t         mtime_raw;
	uint8_t          mtime_10ms;
	uint32_t         start_clus;   /* the folder's cluster with the 0x85 entry */
} exfat_dir_item_t;

static MSFS_NOINLINE msfs_err_t exfat_dir_next(msfs_vol_t *vol, msfs_dir_cur_t *c,
                                               exfat_dir_item_t *item, int need_mtime,
                                               int *has_entry)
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
		item->mtime_raw = msfs_rd32(e0 + 12);
		item->mtime_10ms = e0[21];
		uint16_t csum = exfat_csum_entry(0u, e0, 1);

		loc->is_dir = (attr16 & MSFS_ATTR_DIR) ? 1u : 0u;
		loc->attr = (uint8_t)(attr16 & 0x37u);
		loc->mtime = need_mtime ? exfat_decode_mtime(item->mtime_raw, item->mtime_10ms) : 0u;
		loc->parent_cluster = c->start_cluster;
		loc->parent_clusters = c->total_clusters;
		loc->parent_no_fat_chain = c->no_fat_chain;
		loc->entry_lba = c->slot_lba;
		loc->entry_off = c->slot_off;
		loc->entry_index = idx;
		loc->sec_count = sec_count;
		item->start_clus = c->cur_cluster;

		/* exFAT spec §7.4.1 allows 2..255 secondary entries (including benign 0xE0..0xFF). */
		int corrupt = (sec_count < 2u);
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
					/* Exact floor((name_len + 14) / 15) for 0..255 without division. */
					name_entries = (((uint32_t)name_len + 14u) * 4370u) >> 16;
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
		    (loc->is_dir && (loc->size & (vol->cluster_size - 1u)) != 0)) {
			idx = scan_idx;
			continue;
		}
		if (loc->is_dir && loc->size == 0) {
			/* A folder of length 0 is a valid one without a cluster (fsck.exfat agrees). Passed over as
			 * damaged, it was missing from listings and a new folder of its name made a second entry. */
			loc->first_cluster = 0;
			loc->no_fat_chain = 0;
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
	msfs_err_t rc = exfat_dir_next(vol, cur, &item, out != NULL, has_entry);
	if (rc == MSFS_OK && *has_entry && out) {
		msfs_fill_stat(out, &item.loc, item.name, item.name_len);
		msfs_index_add(vol, cur->start_cluster, item.name_hash, item.loc.entry_index, item.start_clus);
	}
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

	/* The slots the index has for the name first, then the folder from its start. */
	int noted = msfs_index_has(vol, dir);
	uint32_t pos = 0;

	exfat_dir_item_t item;
	for (;;) {
		if (noted && !msfs_index_seek(vol, dir, target_hash, &pos, &cur)) {
			noted = 0;
			msfs_dir_cur_init_ref(&cur, dir);
		}
		int has = 0;
		rc = exfat_dir_next(vol, &cur, &item, 0, &has);
		if (rc != MSFS_OK)
			return rc;
		if (!has) {
			if (noted)
				continue;
			return MSFS_ERR_NOENT;
		}
		if (item.name_len != u16_len || item.name_hash != target_hash)
			continue;

		int eq = 0;
		rc = msfs_exfat_u16_casecmp(vol, item.name, item.name_len, u16, u16_len, &eq);
		if (rc != MSFS_OK)
			return rc;
		if (eq) {
			item.loc.mtime = exfat_decode_mtime(item.mtime_raw, item.mtime_10ms);
			item.loc.exact_name = (memcmp(item.name, u16, u16_len * sizeof(uint16_t)) == 0) ? 1u : 0u;
			*out_loc = item.loc;
			if (out_name)
				msfs_u16_to_utf8(item.name, item.name_len, out_name, MSFS_NAME_MAX);
			return MSFS_OK;
		}
	}
}

/* A folder's first cluster, length and NoFatChain flag read again from its own entry: a reference kept
 * across other calls goes stale when the folder grows. Nothing for a root or a FAT volume. */
msfs_err_t msfs_exfat_dir_ref_refresh(msfs_vol_t *vol, msfs_dir_ref_t *dir)
{
	if (vol->fs_type != MSFS_TYPE_EXFAT || dir->is_root)
		return MSFS_OK;
	msfs_dir_cur_t cur;
	msfs_dir_cur_init(&cur, dir->parent_cluster, dir->parent_total_clusters, 0u, dir->parent_no_fat_chain);
	msfs_err_t rc = msfs_dir_load_slot(vol, &cur, dir->self_entry_index);
	if (rc != MSFS_OK)
		return rc;
	const uint8_t *e = vol->win_buf + cur.slot_off;
	if (e[0] != 0x85u || !(e[4] & MSFS_ATTR_DIR))
		return MSFS_ERR_NO_PATH;
	rc = msfs_dir_load_slot(vol, &cur, dir->self_entry_index + 1u);
	if (rc != MSFS_OK)
		return rc;
	e = vol->win_buf + cur.slot_off;
	uint64_t clusters = msfs_rd64(e + 24) >> msfs_clus_shift(vol);
	if (e[0] != 0xC0u || clusters > vol->cluster_count)
		return MSFS_ERR_CORRUPT;
	dir->total_clusters = (uint32_t)clusters;
	dir->first_cluster = clusters ? msfs_rd32(e + 20) : 0u;
	dir->no_fat_chain = (clusters && (e[1] & 0x02u)) ? 1u : 0u;
	return (clusters && !msfs_clus_valid(vol, dir->first_cluster)) ? MSFS_ERR_CORRUPT : MSFS_OK;
}

static msfs_err_t exfat_rewrite_entry(msfs_vol_t *vol, const msfs_entry_loc_t *loc,
                                      uint16_t new_attr, const uint8_t *raw_times)
{
	msfs_dir_cur_t cur;
	msfs_dir_cur_init(&cur, loc->parent_cluster, loc->parent_clusters, 0u, loc->parent_no_fat_chain);

	uint8_t e85[32], eC0[32];
	uint16_t csum = 0;

	/* Pass 1 (read-only): stage updated 0x85 and 0xC0 on the stack and compute
	 * the complete checksum across all secondary entries without dirtying win_buf,
	 * so a sector-straddling entry set NEVER flushes a stale checksum to disk. */
	for (uint32_t s = 0; s <= (uint32_t)loc->sec_count; s++) {
		msfs_err_t rc = msfs_dir_load_slot(vol, &cur, loc->entry_index + s);
		if (rc != MSFS_OK)
			return rc;
		const uint8_t *e = vol->win_buf + cur.slot_off;
		if (s == 0) {
			memcpy(e85, e, 32);
			if (raw_times) {
				msfs_wr16(e85 + 4, new_attr);
				memcpy(e85 + 8, raw_times, 17);
			} else {
				msfs_time_t now;
				msfs_now_time(vol, &now);
				msfs_wr32(e85 + 12, now.exfat_ts);
				msfs_wr32(e85 + 16, now.exfat_ts);
				e85[21] = now.tenth;
				e85[23] = 0x80u;
				e85[24] = 0x80u;
				if (!(e85[4] & MSFS_ATTR_DIR))
					e85[4] |= MSFS_ATTR_ARC;   /* (changed since the last backup) */
			}
			csum = exfat_csum_entry(csum, e85, 1);
		} else if (s == 1u) {
			memcpy(eC0, e, 32);
			eC0[1] = (loc->first_cluster != 0 && loc->no_fat_chain) ? 0x03u : 0x01u;
			msfs_wr64(eC0 + 8, loc->valid_data_len);
			msfs_wr32(eC0 + 20, loc->first_cluster);
			msfs_wr64(eC0 + 24, loc->size);
			csum = exfat_csum_entry(csum, eC0, 0);
		} else {
			csum = exfat_csum_entry(csum, e, 0);
		}
	}

	/* Pass 2: stamp final checksum into e85, then write e85 (slot 0) and eC0 (slot 1)
	 * in ascending slot order: same-sector pairs coalesce into one win_buf write, and
	 * cross-sector pairs (slot 15 / slot 16) emit contiguous ascending LBAs so the block
	 * layer coalesces both sectors into a single WRITE(10) command. */
	msfs_wr16(e85 + 2, csum);
	msfs_err_t rc = exfat_cur_write_slot(vol, &cur, loc->entry_index, e85);
	if (rc != MSFS_OK)
		return rc;
	return exfat_cur_write_slot(vol, &cur, loc->entry_index + 1u, eC0);
}

msfs_err_t msfs_exfat_update_entry(msfs_vol_t *vol, const msfs_entry_loc_t *loc)
{
	return exfat_rewrite_entry(vol, loc, 0u, NULL);
}

msfs_err_t msfs_exfat_replace_entry(msfs_vol_t *vol, const msfs_entry_loc_t *dst_loc,
                                    const msfs_entry_loc_t *src_loc, const uint8_t raw_times[17])
{
	msfs_entry_loc_t merged = *dst_loc;
	merged.first_cluster = src_loc->first_cluster;
	merged.no_fat_chain = src_loc->no_fat_chain;
	merged.valid_data_len = src_loc->valid_data_len;
	merged.size = src_loc->size;
	return exfat_rewrite_entry(vol, &merged, (uint16_t)src_loc->attr, raw_times);
}

msfs_err_t msfs_exfat_create_entry(msfs_vol_t *vol, msfs_dir_ref_t *dir,
                                   const msfs_create_args_t *args, msfs_entry_loc_t *out_loc)
{
	uint8_t name_entries = (uint8_t)((((uint32_t)args->u16_len + 14u) * 4370u) >> 16);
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

	/* (msfs_dir_alloc_slots left out a sector's last slot: 0x00 there would end the folder before this set) */
	if (start_idx > 0 && (start_idx & ((vol->sector_size >> 5) - 1u)) == 0) {
		rc = msfs_dir_load_slot(vol, &cur, start_idx - 1u);
		if (rc != MSFS_OK)
			return rc;
		if (vol->win_buf[cur.slot_off] == 0x00u) {
			vol->win_buf[cur.slot_off] = 0x05u;
			msfs_win_mark_dirty(vol, 0);
		}
	}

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
