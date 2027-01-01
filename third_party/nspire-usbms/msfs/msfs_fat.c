/* Written from scratch for NDSpire from the Microsoft FAT32 (fatgen103), Microsoft exFAT, and UEFI GPT specifications. */
#include "msfs_internal.h"

#include <string.h>

/* ---- Unified FAT12 / FAT16 / FAT32 / exFAT Table Access ---- */

static msfs_err_t fat_load_sec(msfs_vol_t *vol, uint32_t sec)
{
	if (sec >= vol->fat_sectors)
		return MSFS_ERR_CORRUPT;
	return msfs_win_read(vol, vol->fat_lba + (uint64_t)vol->active_fat * vol->fat_sectors + sec);
}

static msfs_err_t fat_load_clus(msfs_vol_t *vol, uint32_t clus,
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

static void apply_free_delta(msfs_vol_t *vol, uint32_t alloc_delta, uint32_t free_delta)
{
	if (vol->fs_type == MSFS_TYPE_EXFAT || (alloc_delta == 0 && free_delta == 0))
		return;
	if (vol->free_clusters != 0xFFFFFFFFu) {
		if (free_delta >= alloc_delta) {
			uint32_t add = free_delta - alloc_delta;
			vol->free_clusters = (vol->cluster_count - vol->free_clusters > add)
			                     ? (vol->free_clusters + add) : vol->cluster_count;
		} else {
			uint32_t sub = alloc_delta - free_delta;
			vol->free_clusters = (vol->free_clusters > sub) ? (vol->free_clusters - sub) : 0u;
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

	apply_free_delta(vol, (old_val == 0 && val != 0) ? 1u : 0u,
	                 (old_val != 0 && val == 0) ? 1u : 0u);
	return MSFS_OK;
}

static void fat_patch_buf(const msfs_vol_t *vol, uint8_t *buf, uint32_t sec_base,
                          uint32_t sec_count, uint32_t run_start, uint32_t run_len,
                          int is_free, uint32_t *alloc_delta, uint32_t *free_delta)
{
	int is_fat16 = (vol->fs_type == MSFS_TYPE_FAT16);
	uint32_t eshift = is_fat16 ? 1u : 2u;
	uint32_t mask = msfs_fat_eoc_val(vol);
	uint32_t eoc = mask;
	uint32_t buf_first_c = sec_base << (vol->sector_shift - eshift);
	uint32_t buf_end_c = buf_first_c + (sec_count << (vol->sector_shift - eshift));
	uint32_t run_end_c = run_start + run_len;
	uint32_t lo = (run_start > buf_first_c) ? run_start : buf_first_c;
	uint32_t hi = (run_end_c < buf_end_c) ? run_end_c : buf_end_c;

	for (uint32_t c = lo; c < hi; c++) {
		uint32_t nv = is_free ? 0u : ((c + 1u < run_end_c) ? (c + 1u) : eoc);
		uint8_t *p = buf + ((size_t)(c - buf_first_c) << eshift);
		uint32_t ov;
		if (is_fat16) {
			ov = msfs_rd16(p);
			msfs_wr16(p, (uint16_t)nv);
		} else {
			uint32_t raw = msfs_rd32(p);
			ov = raw & mask;
			msfs_wr32(p, (raw & ~mask) | nv);
		}
		if (ov == 0 && nv != 0)
			(*alloc_delta)++;
		else if (ov != 0 && nv == 0)
			(*free_delta)++;
	}
}

/* Write a contiguous cluster run (either linked ending in EOC or freed to 0).
 * Single-sector runs stay coalesced in win_buf; multi-sector runs batch-write
 * FAT1 contiguously and then FAT2 contiguously so the block layer emits one
 * WRITE(10) per FAT copy instead of alternating sector-by-sector. */
static msfs_err_t fat_write_run_entries(msfs_vol_t *vol, uint32_t run_start,
                                        uint32_t run_len, int is_free)
{
	if (!vol->io.write_sectors)
		return MSFS_ERR_READONLY;
	if (run_len == 0)
		return MSFS_OK;
	if (!msfs_clus_valid(vol, run_start) || run_len > vol->cluster_count ||
	    !msfs_clus_valid(vol, run_start + run_len - 1u))
		return MSFS_ERR_CORRUPT;

	if (vol->fs_type == MSFS_TYPE_FAT12) {
		uint32_t eoc = msfs_fat_eoc_val(vol);
		for (uint32_t i = 0; i < run_len; i++) {
			uint32_t v = is_free ? 0u : ((i + 1u < run_len) ? (run_start + i + 1u) : eoc);
			msfs_err_t rc = msfs_fat_set(vol, run_start + i, v);
			if (rc != MSFS_OK)
				return rc;
		}
		return MSFS_OK;
	}

	uint32_t eshift = (vol->fs_type == MSFS_TYPE_FAT16) ? 1u : 2u;
	uint32_t s0 = (uint32_t)(((uint64_t)run_start << eshift) >> vol->sector_shift);
	uint32_t s1 = (uint32_t)(((uint64_t)(run_start + run_len - 1u) << eshift) >> vol->sector_shift);
	if (s1 >= vol->fat_sectors)
		return MSFS_ERR_CORRUPT;

	uint32_t alloc_delta = 0, free_delta = 0;

	/* Fast path: entire run fits in one FAT sector -> keep coalesced in win_buf. */
	if (s0 == s1) {
		msfs_err_t rc = fat_load_sec(vol, s0);
		if (rc != MSFS_OK)
			return rc;
		fat_patch_buf(vol, vol->win_buf, s0, 1u, run_start, run_len,
		              is_free, &alloc_delta, &free_delta);
		msfs_win_mark_dirty(vol, vol->fs_type != MSFS_TYPE_EXFAT);
		apply_free_delta(vol, alloc_delta, free_delta);
		return MSFS_OK;
	}

	/* Multi-sector run: flush win_buf and emit contiguous writes per FAT copy. */
	msfs_err_t rc = msfs_win_flush(vol);
	if (rc != MSFS_OK)
		return rc;
	msfs_win_invalidate(vol);

	uint64_t fbase = vol->fat_lba + (uint64_t)vol->active_fat * vol->fat_sectors;
	uint8_t copies = (vol->fs_type != MSFS_TYPE_EXFAT && vol->fat_mirror && vol->num_fats > 1u)
	                 ? vol->num_fats : 1u;
	uint32_t total_secs = s1 - s0 + 1u;
	uint32_t batch_secs = MSFS_MAX_SECTOR_SIZE >> vol->sector_shift;

	if (total_secs <= batch_secs) {
		/* Whole run fits in win_buf at once: read FAT1 once, patch once, write each FAT copy! */
		rc = msfs_raw_read_sectors(vol, fbase + s0, total_secs, vol->win_buf);
		if (rc != MSFS_OK)
			return rc;
		fat_patch_buf(vol, vol->win_buf, s0, total_secs, run_start, run_len,
		              is_free, &alloc_delta, &free_delta);
		for (uint8_t f = 0; f < copies; f++) {
			rc = msfs_raw_write_sectors(vol, fbase + (uint64_t)f * vol->fat_sectors + s0,
			                            total_secs, vol->win_buf);
			if (rc != MSFS_OK) {
				vol->free_clusters = 0xFFFFFFFFu;
				return rc;
			}
		}
		apply_free_delta(vol, alloc_delta, free_delta);
		return MSFS_OK;
	}

	/* Larger run (> 4 KB of FAT): stream contiguous 4 KB batches for FAT1, then copy to FAT2+. */
	for (uint32_t sec = s0; sec <= s1; ) {
		uint32_t n = s1 - sec + 1u;
		if (n > batch_secs)
			n = batch_secs;
		rc = msfs_raw_read_sectors(vol, fbase + sec, n, vol->win_buf);
		if (rc != MSFS_OK) {
			vol->free_clusters = 0xFFFFFFFFu;
			return rc;
		}
		fat_patch_buf(vol, vol->win_buf, sec, n, run_start, run_len,
		              is_free, &alloc_delta, &free_delta);
		rc = msfs_raw_write_sectors(vol, fbase + sec, n, vol->win_buf);
		if (rc != MSFS_OK) {
			vol->free_clusters = 0xFFFFFFFFu;
			return rc;
		}
		sec += n;
	}
	apply_free_delta(vol, alloc_delta, free_delta);

	for (uint8_t f = 1u; f < copies; f++) {
		uint64_t dst_base = fbase + (uint64_t)f * vol->fat_sectors;
		for (uint32_t sec = s0; sec <= s1; ) {
			uint32_t n = s1 - sec + 1u;
			if (n > batch_secs)
				n = batch_secs;
			rc = msfs_raw_read_sectors(vol, fbase + sec, n, vol->win_buf);
			if (rc != MSFS_OK)
				return rc;
			rc = msfs_raw_write_sectors(vol, dst_base + sec, n, vol->win_buf);
			if (rc != MSFS_OK)
				return rc;
			sec += n;
		}
	}
	return MSFS_OK;
}

static void fat_patch_one_in_sec(const msfs_vol_t *vol, uint8_t *sec_buf, uint32_t clus,
                                 uint32_t val, uint32_t *alloc_delta, uint32_t *free_delta)
{
	int is_fat16 = (vol->fs_type == MSFS_TYPE_FAT16);
	uint32_t eshift = is_fat16 ? 1u : 2u;
	uint32_t mask = msfs_fat_eoc_val(vol);
	uint32_t off = (uint32_t)(((uint64_t)clus << eshift) & (vol->sector_size - 1u));
	uint32_t ov;
	val &= mask;
	if (is_fat16) {
		ov = msfs_rd16(sec_buf + off);
		msfs_wr16(sec_buf + off, (uint16_t)val);
	} else {
		uint32_t raw = msfs_rd32(sec_buf + off);
		ov = raw & mask;
		msfs_wr32(sec_buf + off, (raw & ~mask) | val);
	}
	if (ov == 0 && val != 0)
		(*alloc_delta)++;
	else if (ov != 0 && val == 0)
		(*free_delta)++;
}

msfs_err_t msfs_fat_link_run(msfs_vol_t *vol, uint32_t prev_clus,
                             uint32_t run_start, uint32_t run_len, int defer_tail)
{
	if (!vol->io.write_sectors)
		return MSFS_ERR_READONLY;
	if (run_len == 0)
		return MSFS_OK;
	if (vol->fs_type == MSFS_TYPE_FAT12) {
		msfs_err_t rc = fat_write_run_entries(vol, run_start, run_len, 0);
		if (rc != MSFS_OK)
			return rc;
		return prev_clus ? msfs_fat_set(vol, prev_clus, run_start) : MSFS_OK;
	}
	if (!msfs_clus_valid(vol, run_start) || run_len > vol->cluster_count ||
	    !msfs_clus_valid(vol, run_start + run_len - 1u))
		return MSFS_ERR_CORRUPT;

	uint32_t eshift = (vol->fs_type == MSFS_TYPE_FAT16) ? 1u : 2u;
	uint32_t s0 = (uint32_t)(((uint64_t)run_start << eshift) >> vol->sector_shift);
	uint32_t s1 = (uint32_t)(((uint64_t)(run_start + run_len - 1u) << eshift) >> vol->sector_shift);
	if (s1 >= vol->fat_sectors)
		return MSFS_ERR_CORRUPT;
	uint32_t s_prev = prev_clus ? (uint32_t)(((uint64_t)prev_clus << eshift) >> vol->sector_shift) : s0;
	int is_fat = (vol->fs_type != MSFS_TYPE_EXFAT);

	/* Fast single-sector path: keep everything coalesced inside win_buf. */
	if (s0 == s1) {
		if (defer_tail && prev_clus != 0 && s_prev != s0) {
			/* Unpublished file crossing from s_prev into s0: update s_prev first
			 * while it is still hot in win_buf so s_prev flushes once. */
			msfs_err_t rc = msfs_fat_set(vol, prev_clus, run_start);
			if (rc != MSFS_OK)
				return rc;
			prev_clus = 0;
		}
		msfs_err_t rc = fat_load_sec(vol, s0);
		if (rc != MSFS_OK)
			return rc;
		uint32_t alloc_delta = 0, free_delta = 0;
		fat_patch_buf(vol, vol->win_buf, s0, 1u, run_start, run_len, 0, &alloc_delta, &free_delta);
		if (prev_clus != 0 && s_prev == s0) {
			fat_patch_one_in_sec(vol, vol->win_buf, prev_clus, run_start, &alloc_delta, &free_delta);
			prev_clus = 0;
		}
		msfs_win_mark_dirty(vol, is_fat);
		apply_free_delta(vol, alloc_delta, free_delta);
		return prev_clus ? msfs_fat_set(vol, prev_clus, run_start) : MSFS_OK;
	}

	/* Streaming two-sector path for unpublished files being extended: finish s0 in
	 * win_buf, flush s0 once as s1 is loaded, and leave the trailing partial sector s1
	 * dirty in win_buf so subsequent streaming writes coalesce without double-writing FAT. */
	if (defer_tail && prev_clus != 0 && s1 == s0 + 1u) {
		if (prev_clus != 0 && s_prev != s0) {
			msfs_err_t rc = msfs_fat_set(vol, prev_clus, run_start);
			if (rc != MSFS_OK)
				return rc;
			prev_clus = 0;
		}
		msfs_err_t rc = fat_load_sec(vol, s0);
		if (rc != MSFS_OK)
			return rc;
		uint32_t alloc_delta = 0, free_delta = 0;
		fat_patch_buf(vol, vol->win_buf, s0, 1u, run_start, run_len, 0, &alloc_delta, &free_delta);
		if (prev_clus != 0 && s_prev == s0)
			fat_patch_one_in_sec(vol, vol->win_buf, prev_clus, run_start, &alloc_delta, &free_delta);
		msfs_win_mark_dirty(vol, is_fat);
		apply_free_delta(vol, alloc_delta, free_delta);

		rc = fat_load_sec(vol, s1);
		if (rc != MSFS_OK)
			return rc;
		alloc_delta = 0;
		free_delta = 0;
		fat_patch_buf(vol, vol->win_buf, s1, 1u, run_start, run_len, 0, &alloc_delta, &free_delta);
		msfs_win_mark_dirty(vol, is_fat);
		apply_free_delta(vol, alloc_delta, free_delta);
		return MSFS_OK;
	}

	msfs_err_t rc = fat_write_run_entries(vol, run_start, run_len, 0);
	if (rc != MSFS_OK)
		return rc;
	return prev_clus ? msfs_fat_set(vol, prev_clus, run_start) : MSFS_OK;
}

msfs_err_t msfs_fat_free_run(msfs_vol_t *vol, uint32_t run_start, uint32_t run_len)
{
	return fat_write_run_entries(vol, run_start, run_len, 1);
}

msfs_err_t msfs_fat_find_free_run(msfs_vol_t *vol, uint32_t start_hint, uint32_t max_clusters,
                                  uint32_t *out_start, uint32_t *out_len)
{
	if (max_clusters == 0)
		max_clusters = 1u;
	uint32_t max_clus = vol->cluster_count + 1u;
	uint32_t start = msfs_clus_valid(vol, start_hint) ? start_hint : 2u;

	if (vol->fs_type == MSFS_TYPE_FAT12) {
		uint32_t c = start, run_start = 0;
		for (uint32_t scanned = 0; scanned < vol->cluster_count; scanned++) {
			uint32_t v = 0;
			msfs_err_t rc = msfs_fat_get(vol, c, &v);
			if (rc != MSFS_OK)
				return rc;
			if (v == 0) {
				run_start = c;
				break;
			}
			if (++c > max_clus)
				c = 2u;
		}
		if (run_start == 0) {
			vol->free_clusters = 0;
			return MSFS_ERR_FULL;
		}
		uint32_t run_len = 1u;
		while (run_len < max_clusters && run_start + run_len <= max_clus) {
			uint32_t v = 0;
			msfs_err_t rc = msfs_fat_get(vol, run_start + run_len, &v);
			if (rc != MSFS_OK)
				return rc;
			if (v != 0)
				break;
			run_len++;
		}
		*out_start = run_start;
		*out_len = run_len;
		return MSFS_OK;
	}

	int is_fat16 = (vol->fs_type == MSFS_TYPE_FAT16);
	uint32_t eshift = is_fat16 ? 1u : 2u;
	uint32_t epsec_shift = (uint32_t)vol->sector_shift - eshift;
	uint32_t epsec = 1u << epsec_shift;
	uint32_t epsec_mask = epsec - 1u;

	uint32_t ranges[2][2] = { { start, max_clus }, { 2u, start - 1u } };
	int nranges = (start > 2u) ? 2 : 1;
	uint32_t run_start = 0;

	for (int r = 0; r < nranges && run_start == 0; r++) {
		uint32_t cur = ranges[r][0], hi = ranges[r][1];
		while (cur <= hi) {
			uint32_t sec = cur >> epsec_shift;
			uint32_t idx = cur & epsec_mask;
			uint32_t avail = epsec - idx;
			uint32_t span = (hi - cur + 1u < avail) ? (hi - cur + 1u) : avail;

			msfs_err_t rc = fat_load_sec(vol, sec);
			if (rc != MSFS_OK)
				return rc;

			const uint8_t *p = vol->win_buf + ((size_t)idx << eshift);
			if (is_fat16) {
				for (uint32_t j = 0; j < span; j++) {
					if (msfs_rd16(p + (size_t)j * 2u) == 0u) {
						run_start = cur + j;
						break;
					}
				}
			} else {
				for (uint32_t j = 0; j < span; j++) {
					if ((msfs_rd32(p + (size_t)j * 4u) & 0x0FFFFFFFu) == 0u) {
						run_start = cur + j;
						break;
					}
				}
			}
			if (run_start != 0)
				break;
			cur += span;
		}
	}

	if (run_start == 0) {
		vol->free_clusters = 0;
		if (vol->fs_type == MSFS_TYPE_FAT32 && vol->fsinfo_valid)
			vol->fsinfo_dirty = 1;
		return MSFS_ERR_FULL;
	}

	uint32_t run_len = 1u;
	uint32_t limit = max_clus - run_start + 1u;
	if (limit > max_clusters)
		limit = max_clusters;

	while (run_len < limit) {
		uint32_t cur = run_start + run_len;
		uint32_t sec = cur >> epsec_shift;
		uint32_t idx = cur & epsec_mask;
		uint32_t avail = epsec - idx;
		uint32_t span = (limit - run_len < avail) ? (limit - run_len) : avail;

		msfs_err_t rc = fat_load_sec(vol, sec);
		if (rc != MSFS_OK)
			return rc;

		const uint8_t *p = vol->win_buf + ((size_t)idx << eshift);
		uint32_t j = 0;
		if (is_fat16) {
			while (j < span && msfs_rd16(p + (size_t)j * 2u) == 0u)
				j++;
		} else {
			while (j < span && (msfs_rd32(p + (size_t)j * 4u) & 0x0FFFFFFFu) == 0u)
				j++;
		}
		run_len += j;
		if (j < span)
			break;
	}

	*out_start = run_start;
	*out_len = run_len;
	return MSFS_OK;
}

msfs_err_t msfs_fat_count_free(msfs_vol_t *vol, uint32_t *out_free)
{
	uint32_t free_cnt = 0;
	if (vol->fs_type == MSFS_TYPE_FAT12) {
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

	msfs_err_t rc = msfs_win_flush(vol);
	if (rc != MSFS_OK)
		return rc;
	msfs_win_invalidate(vol);

	int is_fat16 = (vol->fs_type == MSFS_TYPE_FAT16);
	uint32_t eshift = is_fat16 ? 1u : 2u;
	uint32_t epsec_shift = (uint32_t)vol->sector_shift - eshift;
	uint32_t max_clus = vol->cluster_count + 1u;
	uint32_t last_sec = max_clus >> epsec_shift;
	if (last_sec >= vol->fat_sectors)
		return MSFS_ERR_CORRUPT;

	uint64_t fbase = vol->fat_lba + (uint64_t)vol->active_fat * vol->fat_sectors;
	uint32_t batch_secs = MSFS_MAX_SECTOR_SIZE >> vol->sector_shift;

	for (uint32_t sec = 0; sec <= last_sec; ) {
		uint32_t n = last_sec - sec + 1u;
		if (n > batch_secs)
			n = batch_secs;
		rc = msfs_raw_read_sectors(vol, fbase + sec, n, vol->win_buf);
		if (rc != MSFS_OK)
			return rc;

		uint32_t c_base = sec << epsec_shift;
		uint32_t c_cnt = n << epsec_shift;
		uint32_t start_j = (sec == 0) ? 2u : 0u;
		uint32_t end_j = (c_base + c_cnt - 1u > max_clus) ? (max_clus - c_base + 1u) : c_cnt;

		if (is_fat16) {
			for (uint32_t j = start_j; j < end_j; j++)
				if (msfs_rd16(vol->win_buf + (size_t)j * 2u) == 0u)
					free_cnt++;
		} else {
			for (uint32_t j = start_j; j < end_j; j++)
				if ((msfs_rd32(vol->win_buf + (size_t)j * 4u) & 0x0FFFFFFFu) == 0u)
					free_cnt++;
		}
		sec += n;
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
	uint16_t         dos_date;
	uint16_t         dos_time;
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
                                             fat_dir_item_t *item, int need_mtime,
                                             int *has_entry)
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
			uint8_t seq = (uint8_t)(b0 & 0x3Fu);
			/* Reject reserved bit 7 (0x80) and out-of-range ordinals (also rejects bit 5). */
			if ((b0 & 0x80u) == 0 && e[12] == 0 && msfs_rd16(e + 26) == 0 &&
			    seq >= 1u && seq <= 20u) {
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
						dst[i] = msfs_rd16(e + lfn_char_off((size_t)i));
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
		item->dos_time = msfs_rd16(e + 22);
		item->dos_date = msfs_rd16(e + 24);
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
		loc->mtime = need_mtime ? msfs_dos_to_unix(item->dos_date, item->dos_time) : 0u;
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
	msfs_err_t rc = fat_dir_next(vol, cur, &item, out != NULL, has_entry);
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
		msfs_err_t rc = fat_dir_next(vol, &cur, &item, 0, &has);
		if (rc != MSFS_OK)
			return rc;
		if (!has)
			return MSFS_ERR_NOENT;

		if ((item.lfn_len > 0 && msfs_fat_u16_casecmp(item.lfn, item.lfn_len, u16, u16_len)) ||
		    msfs_fat_u16_casecmp(item.sfn, item.sfn_len, u16, u16_len)) {
			const uint16_t *nm = item.lfn_len ? item.lfn : item.sfn;
			size_t nlen = item.lfn_len ? item.lfn_len : item.sfn_len;
			item.loc.mtime = msfs_dos_to_unix(item.dos_date, item.dos_time);
			item.loc.exact_name = (nlen == u16_len &&
			                       memcmp(nm, u16, u16_len * sizeof(uint16_t)) == 0) ? 1u : 0u;
			*out_loc = item.loc;
			if (out_name)
				msfs_u16_to_utf8(nm, nlen, out_name, MSFS_NAME_MAX);
			return MSFS_OK;
		}
	}
}

/* ---- FAT Entry Creation & Update ---- */

static void fat_record_alias_hit(const uint8_t *e, const uint8_t sample[11],
                                 const uint16_t *u16, size_t len,
                                 uint32_t base_tail, uint8_t used[128])
{
	if (memcmp(e + 8, sample + 8, 3) != 0)
		return;
	int tilde = -1;
	for (int j = 0; j < 8; j++)
		if (e[j] == '~')
			tilde = j;
	if (tilde < 0 || tilde >= 7)
		return;
	uint32_t num = 0;
	int digits = 0;
	for (int j = tilde + 1; j < 8 && e[j] != ' '; j++) {
		if (e[j] < '0' || e[j] > '9')
			return;
		num = num * 10u + (uint32_t)(e[j] - '0');
		digits++;
	}
	if (digits == 0 || num < base_tail || num >= base_tail + 1024u)
		return;
	uint8_t cand[11];
	msfs_fat_make_alias(u16, len, num, cand);
	if (memcmp(e, cand, 11) == 0) {
		uint32_t bit = num - base_tail;
		used[bit >> 3] |= (uint8_t)(1u << (bit & 7u));
	}
}

static MSFS_NOINLINE msfs_err_t fat_find_unique_alias_from(msfs_vol_t *vol, const msfs_dir_ref_t *dir,
                                                           const uint16_t *u16, size_t len,
                                                           uint32_t first_base, uint8_t out_sfn11[11])
{
	uint8_t used[128];
	uint8_t sample[11];
	msfs_fat_make_alias(u16, len, 1u, sample);

	for (uint32_t base_tail = first_base; base_tail <= 999999u; base_tail += 1024u) {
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
			fat_record_alias_hit(vol->win_buf + cur.slot_off, sample, u16, len, base_tail, used);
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
	uint8_t sfn11[11], sample[11], used[128];
	uint8_t ntres = 0, lfn_count = 0;
	/* Exact floor((u16_len + 12) / 13) for 0..255 without hardware division. */
	uint8_t lfn_need = (uint8_t)((((uint32_t)args->u16_len + 12u) * 5042u) >> 16);
	uint32_t need_lfn_slots = (uint32_t)lfn_need + 1u;

	int fits_83 = msfs_fat_try_83(args->u16, args->u16_len, sfn11, &ntres);
	memset(used, 0, sizeof used);
	msfs_fat_make_alias(args->u16, args->u16_len, 1u, sample);

	/* Single directory scan: simultaneously check 8.3 collision, collect ~1..~1024
	 * alias occupancy, and locate the first free-slot run for either 1 or (lfn_need+1) slots. */
	uint32_t epc = dir->is_fixed_root ? vol->root_entries : (vol->cluster_size >> 5);
	uint32_t run_start = 0, run_len = 0;
	uint32_t free1_idx = 0, freel_idx = 0;
	int has_free1 = 0, has_freel = 0;

	msfs_dir_cur_t sc;
	msfs_dir_cur_init_ref(&sc, dir);
	for (uint32_t idx = 0; idx < 65536u; idx++) {
		msfs_err_t rc = msfs_dir_read_slot(vol, &sc, idx);
		if (rc != MSFS_OK)
			return rc;
		if (sc.at_end)
			break;
		const uint8_t *e = vol->win_buf + sc.slot_off;
		uint8_t b0 = e[0];
		if (b0 == 0x00u) {
			if (run_len == 0)
				run_start = idx;
			uint32_t rem = dir->is_fixed_root
			               ? (vol->root_entries - idx)
			               : ((sc.cur_clus_idx + 1u) * epc - idx);
			run_len += rem;
			if (!has_free1 && run_len >= 1u) {
				free1_idx = run_start;
				has_free1 = 1;
			}
			if (!has_freel && run_len >= need_lfn_slots) {
				freel_idx = run_start;
				has_freel = 1;
			}
			break;
		}
		if (b0 == 0xE5u) {
			if (run_len == 0)
				run_start = idx;
			run_len++;
			if (!has_free1) {
				free1_idx = run_start;
				has_free1 = 1;
			}
			if (!has_freel && run_len >= need_lfn_slots) {
				freel_idx = run_start;
				has_freel = 1;
			}
			continue;
		}
		run_len = 0;
		if ((e[11] & 0x3Fu) == 0x0Fu || (e[11] & 0x08u))
			continue;
		if (fits_83 && memcmp(e, sfn11, 11) == 0)
			fits_83 = 0;
		fat_record_alias_hit(e, sample, args->u16, args->u16_len, 1u, used);
	}

	msfs_err_t rc = MSFS_OK;
	if (!fits_83) {
		ntres = 0;
		lfn_count = lfn_need;
		int picked = 0;
		for (uint32_t bit = 0; bit < 1024u; bit++) {
			if ((used[bit >> 3] & (uint8_t)(1u << (bit & 7u))) == 0) {
				msfs_fat_make_alias(args->u16, args->u16_len, 1u + bit, sfn11);
				picked = 1;
				break;
			}
		}
		if (!picked) {
			rc = fat_find_unique_alias_from(vol, dir, args->u16, args->u16_len, 1025u, sfn11);
			if (rc != MSFS_OK)
				return rc;
		}
	}

	uint32_t start_idx = 0;
	if (lfn_count == 0 && has_free1) {
		start_idx = free1_idx;
	} else if (lfn_count > 0 && has_freel) {
		start_idx = freel_idx;
	} else {
		rc = msfs_dir_alloc_slots(vol, dir, (uint32_t)lfn_count + 1u, &start_idx);
		if (rc != MSFS_OK)
			return rc;
	}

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

msfs_err_t msfs_fat_init_dir_cluster(msfs_vol_t *vol, uint32_t new_clus, uint32_t dotdot_clus,
                                     uint8_t out_raw_times[12])
{
	if (!vol->io.write_sectors)
		return MSFS_ERR_READONLY;
	if (!msfs_clus_valid(vol, new_clus))
		return MSFS_ERR_CORRUPT;

	msfs_err_t rc = msfs_win_flush(vol);
	if (rc != MSFS_OK)
		return rc;
	msfs_win_invalidate(vol);

	fat_build_now_raw_times(vol, out_raw_times);
	uint32_t spc = vol->sectors_per_cluster;
	uint32_t max_secs = MSFS_MAX_SECTOR_SIZE >> vol->sector_shift;
	uint32_t first_n = (spc < max_secs) ? spc : max_secs;
	memset(vol->win_buf, 0, (size_t)first_n << vol->sector_shift);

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

	uint64_t lba = msfs_clus_to_lba(vol, new_clus);
	rc = msfs_raw_write_sectors(vol, lba, first_n, vol->win_buf);
	if (rc != MSFS_OK)
		return rc;
	if (spc > first_n)
		return msfs_zero_sectors(vol, lba + first_n, spc - first_n);
	return MSFS_OK;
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
		return msfs_win_flush(vol);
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
