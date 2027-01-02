/* Written from scratch for NDSpire from the Microsoft FAT32 (fatgen103), Microsoft exFAT, and UEFI GPT specifications. */
#include "msfs_internal.h"

#include <stdlib.h>
#include <string.h>

/* ---- Shared Little-Endian & Metadata Helpers ---- */

uint64_t msfs_rd64(const uint8_t *p)
{
	return (uint64_t)msfs_rd32(p) | ((uint64_t)msfs_rd32(p + 4) << 32);
}

void msfs_wr64(uint8_t *p, uint64_t v)
{
	msfs_wr32(p, (uint32_t)(v & 0xFFFFFFFFu));
	msfs_wr32(p + 4, (uint32_t)(v >> 32));
}

void msfs_fill_stat(msfs_stat_t *out, const msfs_entry_loc_t *loc,
                    const uint16_t *u16, size_t u16_len)
{
	if (u16) {
		memset(out, 0, sizeof *out);
		msfs_u16_to_utf8(u16, u16_len, out->name, MSFS_NAME_MAX);
	}
	out->size = loc->is_dir ? 0u : loc->size;
	out->mtime = loc->mtime;
	out->first_cluster = loc->first_cluster;
	out->attr = loc->attr;
	out->is_dir = loc->is_dir;
}

void msfs_fill_created_loc(msfs_entry_loc_t *out_loc, const msfs_dir_ref_t *dir,
                           const msfs_create_args_t *args, const msfs_dir_cur_t *cur)
{
	memset(out_loc, 0, sizeof *out_loc);
	out_loc->is_dir = (args->attr & MSFS_ATTR_DIR) ? 1u : 0u;
	out_loc->attr = (uint8_t)(args->attr & 0x37u);
	out_loc->no_fat_chain = (args->first_cluster != 0) ? args->no_fat_chain : 0u;
	out_loc->first_cluster = args->first_cluster;
	out_loc->size = (args->attr & MSFS_ATTR_DIR) ? args->valid_data_len : args->data_len;
	out_loc->valid_data_len = args->valid_data_len;
	out_loc->parent_cluster = dir->first_cluster;
	out_loc->parent_clusters = dir->total_clusters;
	out_loc->parent_no_fat_chain = dir->no_fat_chain;
	out_loc->parent_is_fixed_root = dir->is_fixed_root;
	out_loc->entry_lba = cur->slot_lba;
	out_loc->entry_off = cur->slot_off;
	out_loc->entry_index = cur->entry_index;
}

msfs_err_t msfs_chain_advance(msfs_vol_t *vol, uint32_t *cur, msfs_brent_t *brent,
                              uint32_t steps, int *out_eoc)
{
	*out_eoc = 0;
	msfs_brent_t local;
	if (!brent) {
		msfs_brent_init(&local, *cur);
		brent = &local;
	}
	for (uint32_t i = 0; i < steps; i++) {
		if (!msfs_clus_valid(vol, *cur) || i >= vol->cluster_count)
			return MSFS_ERR_CORRUPT;
		uint32_t next = 0;
		msfs_err_t rc = msfs_fat_get(vol, *cur, &next);
		if (rc != MSFS_OK)
			return rc;
		if (msfs_fat_is_eoc(vol, next)) {
			*out_eoc = 1;
			return MSFS_OK;
		}
		if (!msfs_clus_valid(vol, next) || msfs_brent_step(brent, next))
			return MSFS_ERR_CORRUPT;
		*cur = next;
	}
	return MSFS_OK;
}

msfs_err_t msfs_free_clusters(msfs_vol_t *vol, uint32_t first_clus,
                              uint32_t alloc_clusters, uint8_t no_fat_chain)
{
	if (!vol->io.write_sectors)
		return MSFS_ERR_READONLY;
	if (first_clus == 0 || !msfs_clus_valid(vol, first_clus))
		return MSFS_OK;

	if (vol->fs_type == MSFS_TYPE_EXFAT) {
		if (no_fat_chain) {
			uint32_t max_avail = vol->cluster_count - (first_clus - 2u);
			uint32_t cnt = (alloc_clusters < max_avail) ? alloc_clusters : max_avail;
			return msfs_exfat_bmp_set_run(vol, first_clus, cnt, 0);
		}
		/* exFAT spec §5.2: FAT entries of unallocated clusters are unused;
		 * batch contiguous runs from the FAT and clear only the Allocation Bitmap
		 * so win_buf does not ping-pong between FAT and bitmap sectors. */
		struct { uint32_t start, len; } runs[64];
		uint32_t nruns = 0;
		uint32_t cur = first_clus;
		msfs_brent_t brent;
		msfs_brent_init(&brent, cur);

		for (uint32_t step = 0; step < vol->cluster_count && msfs_clus_valid(vol, cur); step++) {
			uint32_t next = 0;
			msfs_err_t rc = msfs_fat_get(vol, cur, &next);
			if (rc != MSFS_OK)
				return rc;
			if (nruns > 0 && runs[nruns - 1u].start + runs[nruns - 1u].len == cur) {
				runs[nruns - 1u].len++;
			} else {
				if (nruns == 64u) {
					for (uint32_t i = 0; i < nruns; i++) {
						rc = msfs_exfat_bmp_set_run(vol, runs[i].start, runs[i].len, 0);
						if (rc != MSFS_OK)
							return rc;
					}
					nruns = 0;
				}
				runs[nruns].start = cur;
				runs[nruns].len = 1u;
				nruns++;
			}
			if (msfs_fat_is_eoc(vol, next) || !msfs_clus_valid(vol, next) ||
			    msfs_brent_step(&brent, next))
				break;
			cur = next;
		}
		for (uint32_t i = 0; i < nruns; i++) {
			msfs_err_t rc = msfs_exfat_bmp_set_run(vol, runs[i].start, runs[i].len, 0);
			if (rc != MSFS_OK)
				return rc;
		}
		return MSFS_OK;
	}

	/* FAT12/FAT16/FAT32: coalesce contiguous runs so multi-sector FAT1/FAT2 writes batch. */
	uint32_t cur = first_clus;
	msfs_brent_t brent;
	msfs_brent_init(&brent, cur);
	uint32_t run_start = 0, run_len = 0;

	for (uint32_t step = 0; step < vol->cluster_count && msfs_clus_valid(vol, cur); step++) {
		uint32_t next = 0;
		msfs_err_t rc = msfs_fat_get(vol, cur, &next);
		if (rc != MSFS_OK)
			return rc;
		if (run_len == 0) {
			run_start = cur;
			run_len = 1u;
		} else if (cur == run_start + run_len) {
			run_len++;
		} else {
			rc = msfs_fat_free_run(vol, run_start, run_len);
			if (rc != MSFS_OK)
				return rc;
			run_start = cur;
			run_len = 1u;
		}
		if (msfs_fat_is_eoc(vol, next) || !msfs_clus_valid(vol, next) ||
		    msfs_brent_step(&brent, next))
			break;
		cur = next;
	}
	if (run_len > 0)
		return msfs_fat_free_run(vol, run_start, run_len);
	return MSFS_OK;
}

/* ---- Unified Cluster Allocator & Directory Growth ---- */

typedef struct {
	uint32_t first_cluster;
	uint32_t last_cluster;
	uint32_t alloc_clusters;
	uint32_t max_clusters;
	uint8_t  no_fat_chain;
	uint8_t  zero_first;
	uint8_t  init_fat_dir;
	uint8_t  defer_fat_tail;
	uint8_t  defer_exfat_fat;
	uint8_t  exfat_fat_deferred;
	uint32_t dotdot_clus;
	uint8_t *fat_raw_times;
	msfs_file_t *file;        /* NULL: a folder's cluster */
	uint32_t run_start;
	uint32_t run_len;
} alloc_req_t;

static msfs_err_t file_write_chain(msfs_file_t *file);

static MSFS_NOINLINE msfs_err_t alloc_run(msfs_vol_t *vol, alloc_req_t *req)
{
	if (!vol->io.write_sectors)
		return MSFS_ERR_READONLY;

	uint32_t hint = vol->alloc_hint, next_hint;
	msfs_err_t rc;
	int is_exfat = (vol->fs_type == MSFS_TYPE_EXFAT);

	/* FAT12/16/32: the chain of one file not yet published stays in its extent map, so that streaming it writes
	 * nothing but its data, and a power cut or an abort leaves the FAT as it was. Its clusters still read as free:
	 * it only ever takes ones past its last, and before anyone else allocates its chain is written. */
	if (!is_exfat && vol->chain_owner && vol->chain_owner != req->file &&
	    (rc = file_write_chain(vol->chain_owner)) != MSFS_OK)
		return rc;
	int in_map = !is_exfat && req->file && !req->file->entry_published &&
	             (vol->chain_owner == req->file || req->alloc_clusters == 0);

again:
	/* Prefer immediate contiguous extension after last_cluster when free. */
	if (req->last_cluster != 0 && msfs_clus_valid(vol, req->last_cluster + 1u)) {
		uint32_t cand = req->last_cluster + 1u;
		int is_free = 0;
		if (is_exfat) {
			int used = 1;
			rc = msfs_exfat_bmp_get(vol, cand, &used);
			if (rc != MSFS_OK)
				return rc;
			is_free = !used;
		} else {
			uint32_t v = 0;
			rc = msfs_fat_get(vol, cand, &v);
			if (rc != MSFS_OK)
				return rc;
			is_free = (v == 0);
		}
		if (is_free)
			hint = cand;
	}

	uint32_t run_start = 0, run_len = 0;
	rc = is_exfat
	     ? msfs_exfat_find_free_run(vol, hint, req->max_clusters, &run_start, &run_len)
	     : msfs_fat_find_free_run(vol, hint, req->max_clusters, &run_start, &run_len);
	if (rc != MSFS_OK)
		return rc;
	if (in_map && req->alloc_clusters > 0 && run_start <= req->last_cluster) {
		/* Round past the volume's end: what looks free there may be this file's own. Its chain is written,
		 * and it goes on as a file whose chain is on the drive. */
		rc = file_write_chain(req->file);
		if (rc != MSFS_OK)
			return rc;
		in_map = 0;
		goto again;
	}

	if (req->init_fat_dir) {
		rc = msfs_fat_init_dir_cluster(vol, run_start, req->dotdot_clus, req->fat_raw_times);
		if (rc != MSFS_OK)
			return rc;
	} else if (req->zero_first) {
		rc = msfs_zero_cluster(vol, run_start);
		if (rc != MSFS_OK)
			return rc;
	}

	if (is_exfat) {
		rc = msfs_exfat_bmp_set_run(vol, run_start, run_len, 1);
		if (rc != MSFS_OK)
			return rc;
		if (req->first_cluster == 0) {
			req->no_fat_chain = 1u;
		} else if (!(req->no_fat_chain && run_start == req->last_cluster + 1u)) {
			if (req->defer_exfat_fat) {
				/* Unpublished file: defer FAT chain materialization until sync
				 * so streaming writes keep win_buf pinned to the Allocation Bitmap. */
				req->no_fat_chain = 0u;
				req->exfat_fat_deferred = 1u;
			} else {
				if (req->no_fat_chain && req->alloc_clusters > 0) {
					rc = msfs_fat_link_run(vol, 0u, req->first_cluster, req->alloc_clusters, 0);
					if (rc != MSFS_OK)
						goto unwind_bmp;
				}
				rc = msfs_fat_link_run(vol, req->last_cluster, run_start, run_len, req->defer_fat_tail);
				if (rc != MSFS_OK)
					goto unwind_bmp;
				req->no_fat_chain = 0u;
			}
		}
	} else if (in_map) {
		req->file->chain_pending = 1u;
		vol->chain_owner = req->file;
	} else {
		rc = msfs_fat_link_run(vol, req->last_cluster, run_start, run_len, req->defer_fat_tail);
		if (rc != MSFS_OK)
			return rc;
	}

	next_hint = run_start + run_len;
	vol->alloc_hint = msfs_clus_valid(vol, next_hint) ? next_hint : 2u;
	req->run_start = run_start;
	req->run_len = run_len;
	return MSFS_OK;

unwind_bmp:
	(void)msfs_exfat_bmp_set_run(vol, run_start, run_len, 0);
	return rc;
}

static MSFS_NOINLINE msfs_err_t dir_grow_one(msfs_vol_t *vol, msfs_dir_ref_t *dir,
                                             uint32_t *last_clus, uint32_t *alloc_clus)
{
	alloc_req_t req;
	memset(&req, 0, sizeof req);
	req.first_cluster = dir->first_cluster;
	req.last_cluster = *last_clus;
	req.alloc_clusters = *alloc_clus;
	req.max_clusters = 1u;
	req.no_fat_chain = dir->no_fat_chain;
	req.zero_first = 1u;

	msfs_err_t rc = alloc_run(vol, &req);
	if (rc != MSFS_OK)
		return rc;

	vol->parent_len = 0;          /* (a folder's first cluster or length is part of what is kept there) */
	dir->no_fat_chain = req.no_fat_chain;
	if (dir->first_cluster == 0)
		dir->first_cluster = req.run_start;   /* a zero-length exFAT folder's first */
	*last_clus = req.run_start;
	(*alloc_clus)++;

	if (vol->fs_type == MSFS_TYPE_EXFAT && !dir->is_root) {
		dir->total_clusters = *alloc_clus;
		uint64_t new_len = (uint64_t)(*alloc_clus) << msfs_clus_shift(vol);
		msfs_entry_loc_t uloc;
		memset(&uloc, 0, sizeof uloc);
		uloc.parent_cluster = dir->parent_cluster;
		uloc.parent_clusters = dir->parent_total_clusters;
		uloc.parent_no_fat_chain = dir->parent_no_fat_chain;
		uloc.entry_index = dir->self_entry_index;
		uloc.sec_count = dir->self_sec_count;
		uloc.first_cluster = dir->first_cluster;
		uloc.no_fat_chain = dir->no_fat_chain;
		uloc.valid_data_len = new_len;
		uloc.size = new_len;
		rc = msfs_exfat_update_entry(vol, &uloc);
		if (rc != MSFS_OK)
			return rc;
		return msfs_win_flush(vol);
	}
	return MSFS_OK;
}

/* ---- Unified Directory Cursor & Slot Allocation ---- */

void msfs_dir_cur_init(msfs_dir_cur_t *c, uint32_t start_clus, uint32_t total_clus,
                       uint8_t is_fixed_root, uint8_t no_fat_chain)
{
	memset(c, 0, sizeof *c);
	c->is_fixed_root = is_fixed_root;
	c->no_fat_chain = no_fat_chain;
	c->start_cluster = start_clus;
	c->total_clusters = total_clus;
	c->cur_cluster = start_clus;
	msfs_brent_init(&c->brent, start_clus);
}

void msfs_dir_cur_init_ref(msfs_dir_cur_t *c, const msfs_dir_ref_t *dir)
{
	msfs_dir_cur_init(c, dir->first_cluster, dir->total_clusters,
	                  dir->is_fixed_root, dir->no_fat_chain);
}

msfs_err_t msfs_dir_read_slot(msfs_vol_t *vol, msfs_dir_cur_t *c, uint32_t target_idx)
{
	c->at_end = 0;
	uint32_t sec_idx = target_idx >> (vol->sector_shift - 5u);
	if (c->slot_lba != 0 && sec_idx == c->slot_sec_idx &&
	    vol->win_valid && vol->win_count == 1u && vol->win_lba == c->slot_lba &&
	    (!c->is_fixed_root || target_idx < vol->root_entries)) {
		c->entry_index = target_idx;
		c->slot_off = (target_idx << 5) & (vol->sector_size - 1u);
		return MSFS_OK;
	}

	uint64_t lba;
	uint32_t off;

	if (c->is_fixed_root) {
		if (target_idx >= vol->root_entries) {
			c->at_end = 1;
			return MSFS_OK;
		}
		uint32_t boff = target_idx << 5;
		lba = vol->root_lba + (boff >> vol->sector_shift);
		off = boff & (vol->sector_size - 1u);
	} else if (c->start_cluster == 0) {
		c->at_end = 1;          /* a zero-length exFAT folder: no slots at all */
		return MSFS_OK;
	} else {
		uint32_t epc_shift = msfs_epc_shift(vol);
		uint32_t want_cidx = target_idx >> epc_shift;
		uint32_t in_clus = target_idx & ((1u << epc_shift) - 1u);

		if (c->total_clusters > 0 && want_cidx >= c->total_clusters) {
			c->at_end = 1;
			return MSFS_OK;
		}
		if (c->no_fat_chain) {
			if (c->total_clusters == 0)
				return MSFS_ERR_CORRUPT;
			c->cur_cluster = c->start_cluster + want_cidx;
			c->cur_clus_idx = want_cidx;
		} else {
			if (want_cidx >= vol->cluster_count)
				return MSFS_ERR_CORRUPT;
			if (want_cidx < c->cur_clus_idx) {
				c->cur_cluster = c->start_cluster;
				c->cur_clus_idx = 0;
				msfs_brent_init(&c->brent, c->start_cluster);
			}
			int eoc = 0;
			msfs_err_t rc = msfs_chain_advance(vol, &c->cur_cluster, &c->brent,
			                                   want_cidx - c->cur_clus_idx, &eoc);
			if (rc != MSFS_OK)
				return rc;
			if (eoc) {
				c->at_end = 1;
				return MSFS_OK;
			}
			c->cur_clus_idx = want_cidx;
		}
		if (!msfs_clus_valid(vol, c->cur_cluster))
			return MSFS_ERR_CORRUPT;
		uint32_t boff = in_clus << 5;
		lba = msfs_clus_to_lba(vol, c->cur_cluster) + (boff >> vol->sector_shift);
		off = boff & (vol->sector_size - 1u);
	}

	c->entry_index = target_idx;
	c->slot_sec_idx = sec_idx;
	c->slot_lba = lba;
	c->slot_off = off;
	return msfs_win_read(vol, lba);
}

msfs_err_t msfs_dir_load_slot(msfs_vol_t *vol, msfs_dir_cur_t *c, uint32_t target_idx)
{
	msfs_err_t rc = msfs_dir_read_slot(vol, c, target_idx);
	if (rc == MSFS_OK && c->at_end)
		return MSFS_ERR_CORRUPT;
	return rc;
}

msfs_err_t msfs_dir_alloc_slots(msfs_vol_t *vol, msfs_dir_ref_t *dir,
                                uint32_t need_slots, uint32_t *out_start_idx)
{
	int is_exfat = (vol->fs_type == MSFS_TYPE_EXFAT);
	uint32_t max_slots = is_exfat ? 8388608u : 65536u;
	uint32_t epc = dir->is_fixed_root ? vol->root_entries : (vol->cluster_size >> 5);
	/* exFAT: an entry set never starts in a sector's last slot. Its 0x85 and 0xC0 entries then share a sector, and
	 * the file can be given new contents (MSFS_O_REPLACE) in one write. */
	uint32_t last_slot = is_exfat ? ((vol->sector_size >> 5) - 1u) : 0u;
	uint32_t skip = 0;

	msfs_dir_cur_t cur;
	msfs_dir_cur_init_ref(&cur, dir);

	uint32_t run_start = 0, run_len = 0, last_clus = dir->first_cluster, idx = 0;
	uint32_t alloc_clus = (dir->is_fixed_root || dir->first_cluster != 0) ? 1u : 0u;
	int hit_eod = 0;

	while (idx < max_slots) {
		msfs_err_t rc = msfs_dir_read_slot(vol, &cur, idx);
		if (rc != MSFS_OK)
			return rc;
		if (cur.at_end)
			break;
		if (!dir->is_fixed_root) {
			last_clus = cur.cur_cluster;
			if (cur.cur_clus_idx + 1u > alloc_clus)
				alloc_clus = cur.cur_clus_idx + 1u;
		}

		uint8_t b0 = vol->win_buf[cur.slot_off];
		if (b0 == 0x00u) {
			if (run_len == 0)
				run_start = idx;
			uint32_t rem = dir->is_fixed_root
			               ? (vol->root_entries - idx)
			               : ((cur.cur_clus_idx + 1u) * epc - idx);
			run_len += rem;
			idx += rem;
			hit_eod = 1;
			skip = (last_slot && (run_start & last_slot) == last_slot) ? 1u : 0u;
			if (run_len >= need_slots + skip) {
				*out_start_idx = run_start + skip;
				return MSFS_OK;
			}
			break;
		} else if (is_exfat ? ((b0 & 0x80u) == 0) : (b0 == 0xE5u)) {
			if (run_len == 0)
				run_start = idx;
			skip = (last_slot && (run_start & last_slot) == last_slot) ? 1u : 0u;
			if (++run_len >= need_slots + skip) {
				*out_start_idx = run_start + skip;
				return MSFS_OK;
			}
		} else {
			run_len = 0;
		}
		idx++;
	}

	if (dir->is_fixed_root)
		return MSFS_ERR_FULL;
	if (run_len == 0)
		run_start = idx;
	skip = (last_slot && (run_start & last_slot) == last_slot) ? 1u : 0u;
	need_slots += skip;
	if (run_start + need_slots > max_slots)
		return MSFS_ERR_FULL;

	/* Zero any pre-allocated trailing clusters past 0x00 first. */
	while (hit_eod && run_len < need_slots) {
		msfs_err_t rc = msfs_dir_read_slot(vol, &cur, idx);
		if (rc != MSFS_OK)
			return rc;
		if (cur.at_end)
			break;
		rc = msfs_zero_cluster(vol, cur.cur_cluster);
		if (rc != MSFS_OK)
			return rc;
		last_clus = cur.cur_cluster;
		alloc_clus = cur.cur_clus_idx + 1u;
		idx += epc;
		run_len += epc;
	}

	uint32_t prev_tail = last_clus, first_appended = 0;
	while (run_len < need_slots) {
		uint32_t before = last_clus;
		msfs_err_t rc = dir_grow_one(vol, dir, &last_clus, &alloc_clus);
		if (rc != MSFS_OK) {
			if (!is_exfat && first_appended != 0) {
				(void)msfs_fat_set(vol, prev_tail, msfs_fat_eoc_val(vol));
				(void)msfs_free_clusters(vol, first_appended, 0u, 0u);
			}
			return rc;
		}
		if (first_appended == 0 && last_clus != before)
			first_appended = last_clus;
		run_len += epc;
	}

	*out_start_idx = run_start + skip;
	return MSFS_OK;
}

/* ---- Volume Metadata Window & Raw Sector I/O ---- */

msfs_err_t msfs_win_flush(msfs_vol_t *vol)
{
	if (!vol->win_valid || !vol->win_dirty)
		return MSFS_OK;
	if (!vol->io.write_sectors)
		return MSFS_ERR_READONLY;

	uint8_t cnt = vol->win_count ? vol->win_count : 1u;
	uint8_t mask = vol->win_dirty_mask ? vol->win_dirty_mask : 1u;
	uint8_t copies = (vol->win_is_fat && vol->fat_mirror && vol->num_fats > 1u)
	                 ? vol->num_fats : 1u;
	for (uint8_t f = 0; f < copies; f++) {
		uint64_t copy_base = vol->win_lba + (uint64_t)f * vol->fat_sectors;
		uint8_t i = 0;
		while (i < cnt) {
			if (!(mask & (uint8_t)(1u << i))) {
				i++;
				continue;
			}
			uint8_t start = i;
			while (i < cnt && (mask & (uint8_t)(1u << i)))
				i++;
			uint32_t run = (uint32_t)(i - start);
			uint64_t lba = copy_base + start;
			if (lba >= vol->io.sector_count || (uint64_t)run > vol->io.sector_count - lba) {
				msfs_win_invalidate(vol);
				return MSFS_ERR_CORRUPT;
			}
			msfs_err_t rc = (msfs_err_t)vol->io.write_sectors(
				vol->io.ctx, lba, run, vol->win_buf + ((size_t)start << vol->sector_shift));
			if (rc != MSFS_OK) {
				msfs_win_invalidate(vol);
				return rc;
			}
			vol->wrote_since_sync = 1;
		}
	}

	vol->win_dirty = 0;
	vol->win_dirty_mask = 0;
	vol->win_is_fat = 0;
	return MSFS_OK;
}

msfs_err_t msfs_win_read(msfs_vol_t *vol, uint64_t lba)
{
	if (vol->win_valid && vol->win_lba == lba && vol->win_count == 1u)
		return MSFS_OK;
	if (vol->win_valid && vol->win_dirty) {
		msfs_err_t rc = msfs_win_flush(vol);
		if (rc != MSFS_OK)
			return rc;
	}
	if (vol->win_valid && vol->win_lba == lba) {
		vol->win_count = 1u;
		return MSFS_OK;
	}
	if (lba >= vol->io.sector_count)
		return MSFS_ERR_CORRUPT;

	msfs_win_invalidate(vol);
	msfs_err_t rc = (msfs_err_t)vol->io.read_sectors(vol->io.ctx, lba, 1u, vol->win_buf);
	if (rc != MSFS_OK)
		return rc;
	vol->win_lba = lba;
	vol->win_count = 1u;
	vol->win_valid = 1;
	return MSFS_OK;
}

msfs_err_t msfs_win_read_span(msfs_vol_t *vol, uint64_t lba,
                              uint64_t span_base, uint32_t span_secs,
                              uint8_t **out_ptr, uint32_t *out_idx)
{
	if (vol->win_valid && lba >= vol->win_lba && lba < vol->win_lba + vol->win_count) {
		uint32_t idx = (uint32_t)(lba - vol->win_lba);
		*out_ptr = vol->win_buf + ((size_t)idx << vol->sector_shift);
		if (out_idx)
			*out_idx = idx;
		return MSFS_OK;
	}

	uint32_t batch = MSFS_MAX_SECTOR_SIZE >> vol->sector_shift;
	uint32_t slot = 0u;
	if (batch > 1u && vol->win_valid && vol->win_dirty &&
	    vol->win_count == batch && lba == vol->win_lba + vol->win_count &&
	    (vol->win_dirty_mask & (uint8_t)(1u << (batch - 1u))) != 0) {
		/* Sequential advance past a dirty trailing sector: flush [0..batch-2],
		 * slide trailing sector to slot 0, and load (batch - 1) new sectors so
		 * prev_clus stays hot without double-writing boundary FAT sectors. */
		uint8_t tail_bit = (uint8_t)(1u << (batch - 1u));
		uint8_t keep_is_fat = vol->win_is_fat;
		vol->win_dirty_mask &= (uint8_t)~tail_bit;
		if (vol->win_dirty_mask != 0) {
			msfs_err_t rc = msfs_win_flush(vol);
			if (rc != MSFS_OK)
				return rc;
		}
		memcpy(vol->win_buf, vol->win_buf + ((size_t)(batch - 1u) << vol->sector_shift),
		       vol->sector_size);
		vol->win_lba = lba - 1u;
		vol->win_count = 1u;
		vol->win_valid = 1;
		vol->win_dirty = 1;
		vol->win_dirty_mask = 1u;
		vol->win_is_fat = keep_is_fat;
		slot = 1u;
	} else {
		if (vol->win_valid && vol->win_dirty) {
			msfs_err_t rc = msfs_win_flush(vol);
			if (rc != MSFS_OK)
				return rc;
		}
		msfs_win_invalidate(vol);
	}

	uint32_t rel = (uint32_t)(lba - span_base);
	uint32_t cnt = span_secs - rel;
	uint32_t max_cnt = batch - slot;
	if (cnt > max_cnt)
		cnt = max_cnt;
	if (lba >= vol->io.sector_count || cnt == 0)
		return MSFS_ERR_CORRUPT;
	if ((uint64_t)cnt > vol->io.sector_count - lba)
		cnt = (uint32_t)(vol->io.sector_count - lba);

	uint8_t *dst = vol->win_buf + ((size_t)slot << vol->sector_shift);
	msfs_err_t rc = (msfs_err_t)vol->io.read_sectors(vol->io.ctx, lba, cnt, dst);
	if (rc != MSFS_OK)
		return rc;
	if (slot == 0u) {
		vol->win_lba = lba;
		vol->win_valid = 1;
	}
	vol->win_count = (uint8_t)(slot + cnt);
	*out_ptr = dst;
	if (out_idx)
		*out_idx = slot;
	return MSFS_OK;
}

static inline int lba_range_ok(const msfs_vol_t *vol, uint64_t lba, uint32_t count)
{
	return count > 0 && lba < vol->io.sector_count && (uint64_t)count <= vol->io.sector_count - lba;
}

static int win_overlaps(const msfs_vol_t *vol, uint64_t lba, uint32_t count)
{
	if (!vol->win_valid)
		return 0;
	uint64_t end = lba + count;
	uint8_t copies = (vol->win_is_fat && vol->fat_mirror && vol->num_fats > 1u)
	                 ? vol->num_fats : 1u;
	for (uint8_t f = 0; f < copies; f++) {
		uint64_t wl = vol->win_lba + (uint64_t)f * vol->fat_sectors;
		if (wl < end && lba < wl + vol->win_count)
			return 1;
	}
	return 0;
}

msfs_err_t msfs_raw_read_sectors(msfs_vol_t *vol, uint64_t lba, uint32_t count, void *buf)
{
	if (!lba_range_ok(vol, lba, count))
		return MSFS_ERR_CORRUPT;
	if (vol->win_dirty && win_overlaps(vol, lba, count)) {
		msfs_err_t rc = msfs_win_flush(vol);
		if (rc != MSFS_OK)
			return rc;
	}
	return (msfs_err_t)vol->io.read_sectors(vol->io.ctx, lba, count, buf);
}

msfs_err_t msfs_raw_write_sectors(msfs_vol_t *vol, uint64_t lba, uint32_t count, const void *buf)
{
	if (!vol->io.write_sectors)
		return MSFS_ERR_READONLY;
	if (!lba_range_ok(vol, lba, count))
		return MSFS_ERR_RANGE;
	if (win_overlaps(vol, lba, count)) {
		if (vol->win_dirty) {
			msfs_err_t rc = msfs_win_flush(vol);
			if (rc != MSFS_OK)
				return rc;
		}
		msfs_win_invalidate(vol);
	}
	msfs_err_t rc = (msfs_err_t)vol->io.write_sectors(vol->io.ctx, lba, count, buf);
	if (rc == MSFS_OK)
		vol->wrote_since_sync = 1;
	return rc;
}

msfs_err_t msfs_zero_sectors(msfs_vol_t *vol, uint64_t lba, uint32_t count)
{
	if (!vol->io.write_sectors)
		return MSFS_ERR_READONLY;
	if (count == 0)
		return MSFS_OK;

	msfs_err_t rc = msfs_win_flush(vol);
	if (rc != MSFS_OK)
		return rc;
	msfs_win_invalidate(vol);

	uint32_t chunk_secs = MSFS_MAX_SECTOR_SIZE >> vol->sector_shift;
	uint32_t zero_secs = (count < chunk_secs) ? count : chunk_secs;
	memset(vol->win_buf, 0, (size_t)zero_secs << vol->sector_shift);

	while (count > 0) {
		uint32_t n = (count < chunk_secs) ? count : chunk_secs;
		rc = msfs_raw_write_sectors(vol, lba, n, vol->win_buf);
		if (rc != MSFS_OK)
			return rc;
		lba += n;
		count -= n;
	}
	return MSFS_OK;
}

msfs_err_t msfs_zero_cluster(msfs_vol_t *vol, uint32_t clus)
{
	if (!msfs_clus_valid(vol, clus))
		return MSFS_ERR_CORRUPT;
	return msfs_zero_sectors(vol, msfs_clus_to_lba(vol, clus), vol->sectors_per_cluster);
}

void msfs_now_time(const msfs_vol_t *vol, msfs_time_t *out)
{
	msfs_unix_to_time(vol->io.now_unix ? vol->io.now_unix(vol->io.ctx) : 0ull, out);
}

/* ---- Extent Map Management (O(1) sequential / O(log E) binary search) ---- */

#define MSFS_MAX_EXTENTS 65536u

static msfs_err_t extent_reserve(msfs_file_t *file, uint32_t extra)
{
	if (extra > MSFS_MAX_EXTENTS || file->extent_count > MSFS_MAX_EXTENTS - extra)
		return MSFS_ERR_NOMEM;
	uint32_t need = file->extent_count + extra;
	if (need <= file->extent_cap)
		return MSFS_OK;
	uint32_t new_cap = file->extent_cap ? (file->extent_cap * 2u) : 16u;
	while (new_cap < need)
		new_cap *= 2u;
	if (new_cap > MSFS_MAX_EXTENTS)
		new_cap = MSFS_MAX_EXTENTS;
	msfs_extent_t *p = (msfs_extent_t *)realloc(file->extents, (size_t)new_cap * sizeof(msfs_extent_t));
	if (!p)
		return MSFS_ERR_NOMEM;
	file->extents = p;
	file->extent_cap = new_cap;
	return MSFS_OK;
}

/* Appends a run and updates file->alloc_clusters to keep the prefix-sum invariant exact. */
static msfs_err_t extent_append(msfs_file_t *file, uint32_t start, uint32_t count)
{
	if (count == 0)
		return MSFS_OK;
	if (file->extent_count > 0) {
		msfs_extent_t *last = &file->extents[file->extent_count - 1u];
		uint32_t last_len = file->alloc_clusters - last->logical_cluster;
		if (last->start_cluster + last_len == start) {
			file->alloc_clusters += count;
			return MSFS_OK;
		}
	}
	msfs_err_t rc = extent_reserve(file, 1u);
	if (rc != MSFS_OK)
		return rc;
	file->extents[file->extent_count].logical_cluster = file->alloc_clusters;
	file->extents[file->extent_count].start_cluster = start;
	file->extent_count++;
	file->alloc_clusters += count;
	return MSFS_OK;
}

static int extent_lookup(msfs_file_t *file, uint32_t clus_idx,
                         uint32_t *out_clus, uint32_t *out_rem_clus)
{
	uint32_t n = file->extent_count;
	if (n == 0 || clus_idx >= file->alloc_clusters)
		return 0;

	/* O(1) hint check: current extent or immediate next extent (sequential access). */
	uint32_t idx = file->cur_ext;
	if (idx < n) {
		uint32_t lo = file->extents[idx].logical_cluster;
		uint32_t hi = (idx + 1u < n) ? file->extents[idx + 1u].logical_cluster : file->alloc_clusters;
		if (clus_idx >= lo && clus_idx < hi)
			goto hit;
		if (clus_idx >= hi && idx + 1u < n) {
			idx++;
			lo = hi;
			hi = (idx + 1u < n) ? file->extents[idx + 1u].logical_cluster : file->alloc_clusters;
			if (clus_idx >= lo && clus_idx < hi)
				goto hit;
		}
	}

	/* O(log E) binary search for random seek. */
	{
		uint32_t lo_i = 0, hi_i = n;
		while (lo_i + 1u < hi_i) {
			uint32_t mid = lo_i + ((hi_i - lo_i) >> 1);
			if (file->extents[mid].logical_cluster <= clus_idx)
				lo_i = mid;
			else
				hi_i = mid;
		}
		idx = lo_i;
	}

hit:
	file->cur_ext = idx;
	{
		uint32_t lo = file->extents[idx].logical_cluster;
		uint32_t hi = (idx + 1u < n) ? file->extents[idx + 1u].logical_cluster : file->alloc_clusters;
		*out_clus = file->extents[idx].start_cluster + (clus_idx - lo);
		*out_rem_clus = hi - clus_idx;
		return 1;
	}
}

static void extent_trim(msfs_file_t *file, uint32_t keep_clusters)
{
	if (keep_clusters == 0 || file->extent_count == 0) {
		file->extent_count = 0;
		file->alloc_clusters = 0;
		file->cur_ext = 0;
		return;
	}
	if (keep_clusters >= file->alloc_clusters)
		return;
	uint32_t target = keep_clusters - 1u;
	uint32_t lo_i = 0, hi_i = file->extent_count;
	while (lo_i + 1u < hi_i) {
		uint32_t mid = lo_i + ((hi_i - lo_i) >> 1);
		if (file->extents[mid].logical_cluster <= target)
			lo_i = mid;
		else
			hi_i = mid;
	}
	file->extent_count = lo_i + 1u;
	file->alloc_clusters = keep_clusters;
	if (file->cur_ext >= file->extent_count)
		file->cur_ext = file->extent_count - 1u;
}

/* ---- Folder Index ---- */

#define MSFS_INDEX_MAX 4096u

typedef struct {
	uint16_t hash;
	uint16_t idx;              /* the entry's first slot */
	uint32_t clus;             /* the folder's cluster with that slot */
} msfs_index_slot_t;

struct msfs_dir_index {
	uint32_t dir_cluster, count, cap;
	msfs_index_slot_t e[];
};

static size_t index_bytes(uint32_t cap)
{
	return sizeof(struct msfs_dir_index) + (size_t)cap * sizeof(msfs_index_slot_t);
}

size_t msfs_vol_mem_bytes(const msfs_vol_t *vol)
{
	return (vol && vol->dir_index) ? index_bytes(vol->dir_index->cap) : 0u;
}

void msfs_vol_trim(msfs_vol_t *vol)
{
	if (!vol)
		return;
	free(vol->dir_index);
	vol->dir_index = NULL;
}

void msfs_index_begin(msfs_vol_t *vol, uint32_t dir_cluster)
{
	struct msfs_dir_index *ix = vol->dir_index;
	if (!ix) {
		ix = (struct msfs_dir_index *)malloc(index_bytes(64u));
		if (!ix)
			return;                /* (no memory: every name is looked for from the folder's start) */
		ix->cap = 64u;
		vol->dir_index = ix;
	}
	ix->dir_cluster = dir_cluster;
	ix->count = 0;
}

void msfs_index_add(msfs_vol_t *vol, uint32_t dir_cluster, uint16_t hash, uint32_t idx, uint32_t clus)
{
	struct msfs_dir_index *ix = vol->dir_index;
	if (!ix || ix->dir_cluster != dir_cluster || idx > 0xFFFFu || ix->count >= MSFS_INDEX_MAX ||
	    (ix->count > 0 && idx <= ix->e[ix->count - 1u].idx))
		return;
	if (ix->count == ix->cap) {
		ix = (struct msfs_dir_index *)realloc(ix, index_bytes(ix->cap * 2u));
		if (!ix)
			return;
		ix->cap *= 2u;
		vol->dir_index = ix;
	}
	msfs_index_slot_t *e = &ix->e[ix->count++];
	e->hash = hash;
	e->idx = (uint16_t)idx;
	e->clus = clus;
}

int msfs_index_has(const msfs_vol_t *vol, const msfs_dir_ref_t *dir)
{
	return vol->dir_index && vol->dir_index->count > 0 && vol->dir_index->dir_cluster == dir->first_cluster;
}

int msfs_index_seek(msfs_vol_t *vol, const msfs_dir_ref_t *dir, uint16_t hash, uint32_t *pos, msfs_dir_cur_t *cur)
{
	const struct msfs_dir_index *ix = vol->dir_index;
	for (; *pos < ix->count; (*pos)++) {
		const msfs_index_slot_t *e = &ix->e[*pos];
		if (e->hash != hash)
			continue;
		(*pos)++;
		msfs_dir_cur_init_ref(cur, dir);
		cur->entry_index = e->idx;
		if (!dir->is_fixed_root && !dir->no_fat_chain) {
			cur->cur_cluster = e->clus;
			cur->cur_clus_idx = (uint32_t)e->idx >> msfs_epc_shift(vol);
			msfs_brent_init(&cur->brent, e->clus);
		}
		return 1;
	}
	return 0;
}

/* ---- Validation, Path Resolution & Backend Dispatch Helpers ---- */

static inline msfs_err_t vol_check(const msfs_vol_t *vol, int need_write)
{
	if (!vol || !vol->mounted)
		return MSFS_ERR_BAD_ARG;
	if (need_write && !vol->io.write_sectors)
		return MSFS_ERR_READONLY;
	return MSFS_OK;
}

static inline msfs_err_t file_check(const msfs_file_t *file, unsigned req_flag)
{
	if (!file || !file->open || !file->vol || !file->vol->mounted ||
	    (req_flag && !(file->flags & req_flag)))
		return MSFS_ERR_BAD_ARG;
	if ((req_flag & MSFS_O_WRITE) && !file->vol->io.write_sectors)
		return MSFS_ERR_READONLY;
	return MSFS_OK;
}

typedef struct {
	msfs_dir_ref_t parent;
	uint8_t        is_root_path;
	uint8_t        trailing_slash;
	size_t         last_len;
	uint16_t       last_u16[256];
} msfs_parent_res_t;

static msfs_err_t dir_lookup(msfs_vol_t *vol, const msfs_dir_ref_t *dir,
                             const uint16_t *u16, size_t u16_len,
                             msfs_entry_loc_t *out_loc, char out_name[MSFS_NAME_MAX])
{
	return (vol->fs_type == MSFS_TYPE_EXFAT)
	       ? msfs_exfat_dir_lookup(vol, dir, u16, u16_len, out_loc, out_name)
	       : msfs_fat_dir_lookup(vol, dir, u16, u16_len, out_loc, out_name);
}

static msfs_err_t dir_create(msfs_vol_t *vol, msfs_dir_ref_t *dir,
                             const msfs_create_args_t *args, msfs_entry_loc_t *out_loc)
{
	msfs_vol_trim(vol);           /* (the index: entries move) */
	return (vol->fs_type == MSFS_TYPE_EXFAT)
	       ? msfs_exfat_create_entry(vol, dir, args, out_loc)
	       : msfs_fat_create_entry(vol, dir, args, out_loc);
}

static msfs_err_t dir_update_entry(msfs_vol_t *vol, const msfs_entry_loc_t *loc)
{
	return (vol->fs_type == MSFS_TYPE_EXFAT)
	       ? msfs_exfat_update_entry(vol, loc)
	       : msfs_fat_update_entry(vol, loc);
}

static msfs_err_t dir_next_stat(msfs_vol_t *vol, msfs_dir_cur_t *cur,
                                msfs_stat_t *out, int *has_entry)
{
	return (vol->fs_type == MSFS_TYPE_EXFAT)
	       ? msfs_exfat_dir_next_stat(vol, cur, out, has_entry)
	       : msfs_fat_dir_next_stat(vol, cur, out, has_entry);
}

static MSFS_NOINLINE msfs_err_t dir_delete(msfs_vol_t *vol, const msfs_dir_ref_t *dir,
                                           const msfs_entry_loc_t *loc)
{
	int is_exfat = (vol->fs_type == MSFS_TYPE_EXFAT);
	msfs_dir_cur_t cur;
	msfs_dir_cur_init_ref(&cur, dir);
	uint32_t first = is_exfat ? loc->entry_index : loc->lfn_start_index;
	uint32_t last = is_exfat ? (loc->entry_index + loc->sec_count) : loc->entry_index;
	uint32_t count = last - first + 1u;

	msfs_vol_trim(vol);
	if (loc->is_dir)
		vol->parent_len = 0;

	/* Crash-safe order: on FAT delete 8.3 SFN (last) FIRST so a cross-sector cut
	 * leaves harmless orphan LFN slots instead of a live SFN with broken LFN.
	 * On exFAT delete 0x85 primary (first) FIRST. */
	for (uint32_t i = 0; i < count; i++) {
		uint32_t idx = is_exfat ? (first + i) : (last - i);
		msfs_err_t rc = msfs_dir_load_slot(vol, &cur, idx);
		if (rc != MSFS_OK)
			return rc;
		if (is_exfat)
			vol->win_buf[cur.slot_off] &= 0x7Fu;
		else
			vol->win_buf[cur.slot_off] = 0xE5u;
		msfs_win_mark_dirty(vol, 0);
	}
	return MSFS_OK;
}

static MSFS_NOINLINE msfs_err_t dir_validate_subdir(const msfs_vol_t *vol,
                                                    const msfs_entry_loc_t *loc,
                                                    uint32_t *out_tclus)
{
	*out_tclus = 0;
	/* exFAT: a folder of length 0 has no cluster yet (the first entry made in it allocates one). */
	if (vol->fs_type == MSFS_TYPE_EXFAT && loc->size == 0)
		return MSFS_OK;
	if (!msfs_clus_valid(vol, loc->first_cluster))
		return MSFS_ERR_CORRUPT;
	if (vol->fs_type == MSFS_TYPE_EXFAT) {
		uint64_t tc64 = loc->size >> msfs_clus_shift(vol);
		if (tc64 == 0 || tc64 > vol->cluster_count)
			return MSFS_ERR_CORRUPT;
		*out_tclus = (uint32_t)tc64;
	}
	return MSFS_OK;
}

static MSFS_NOINLINE msfs_err_t resolve_parent(msfs_vol_t *vol, const char *path,
                                               int for_create, const msfs_entry_loc_t *forbid,
                                               msfs_parent_res_t *out)
{
	if (!path)
		return MSFS_ERR_BAD_ARG;
	if (path[0] == '\0')
		return MSFS_ERR_INVALID_NAME;

	memset(out, 0, sizeof *out);
	msfs_dir_ref_t cur_dir;
	memset(&cur_dir, 0, sizeof cur_dir);
	cur_dir.is_root = 1;
	cur_dir.is_fixed_root = (vol->fs_type == MSFS_TYPE_FAT12 || vol->fs_type == MSFS_TYPE_FAT16);
	cur_dir.first_cluster = cur_dir.is_fixed_root ? 0u : vol->root_cluster;

	const char *p = path;
	const char *cstart = NULL;
	size_t clen = 0;
	int is_last = 0, tslash = 0;

	/* The folders of the path: all before its last name. Resolved last time (most paths follow one into the same
	 * folder): taken from there, and only the name is left. */
	size_t dlen = strlen(path);
	while (dlen > 0 && path[dlen - 1u] == '/')
		dlen--;
	while (dlen > 0 && path[dlen - 1u] != '/')
		dlen--;
	if (!forbid && dlen > 1u && dlen == vol->parent_len && memcmp(path, vol->parent_path, dlen) == 0) {
		cur_dir = vol->parent_dir;
		p = path + dlen;
	}

	if (!msfs_path_next_comp(&p, &cstart, &clen, &is_last, &tslash)) {
		out->parent = cur_dir;
		out->is_root_path = 1;
		return MSFS_OK;
	}

	for (;;) {
		size_t ulen = 0;
		msfs_err_t rc = msfs_utf8_to_u16_name(cstart, clen, out->last_u16, &ulen,
		                                      is_last ? for_create : 0);
		if (rc != MSFS_OK)
			return rc;

		if (is_last) {
			out->parent = cur_dir;
			out->trailing_slash = (uint8_t)tslash;
			out->last_len = ulen;
			if (!cur_dir.is_root && dlen <= sizeof vol->parent_path) {
				memcpy(vol->parent_path, path, dlen);
				vol->parent_len = (uint8_t)dlen;
				vol->parent_dir = cur_dir;
			}
			return MSFS_OK;
		}

		msfs_entry_loc_t loc;
		rc = dir_lookup(vol, &cur_dir, out->last_u16, ulen, &loc, NULL);
		if (rc == MSFS_ERR_NOENT)
			return MSFS_ERR_NO_PATH;
		if (rc != MSFS_OK)
			return rc;
		if (!loc.is_dir)
			return MSFS_ERR_NOTDIR;
		if (forbid && loc.entry_lba == forbid->entry_lba && loc.entry_off == forbid->entry_off)
			return MSFS_ERR_DENIED;

		uint32_t tclus = 0;
		rc = dir_validate_subdir(vol, &loc, &tclus);
		if (rc != MSFS_OK)
			return rc;

		msfs_dir_ref_t next_dir;
		memset(&next_dir, 0, sizeof next_dir);
		next_dir.first_cluster = loc.first_cluster;
		if (vol->fs_type == MSFS_TYPE_EXFAT) {
			next_dir.total_clusters = tclus;
			next_dir.no_fat_chain = loc.no_fat_chain;
			next_dir.parent_cluster = cur_dir.first_cluster;
			next_dir.parent_total_clusters = cur_dir.total_clusters;
			next_dir.parent_no_fat_chain = cur_dir.no_fat_chain;
			next_dir.self_entry_index = loc.entry_index;
			next_dir.self_sec_count = loc.sec_count;
		}
		cur_dir = next_dir;

		if (!msfs_path_next_comp(&p, &cstart, &clen, &is_last, &tslash))
			return MSFS_ERR_INVALID_NAME;
	}
}

static MSFS_NOINLINE msfs_err_t resolve_entry(msfs_vol_t *vol, const char *path,
                                              msfs_parent_res_t *pr, msfs_entry_loc_t *loc,
                                              char out_name[MSFS_NAME_MAX])
{
	msfs_err_t rc = resolve_parent(vol, path, 0, NULL, pr);
	if (rc != MSFS_OK || pr->is_root_path)
		return rc;
	rc = dir_lookup(vol, &pr->parent, pr->last_u16, pr->last_len, loc, out_name);
	if (rc != MSFS_OK)
		return rc;
	if (pr->trailing_slash && !loc->is_dir)
		return MSFS_ERR_NOTDIR;
	return MSFS_OK;
}

/* ---- Volume Lifecycle & Metadata Queries ---- */

static msfs_err_t flush_fsinfo_if_dirty(msfs_vol_t *vol)
{
	if (vol->fs_type == MSFS_TYPE_FAT32 && vol->fsinfo_valid && vol->fsinfo_dirty) {
		if (!vol->io.write_sectors)
			return MSFS_ERR_READONLY;
		if (vol->free_clusters == vol->fsinfo_free) {
			/* The count on the drive is right (a file saved over by one of its size): where to look for free
			 * clusters next is a hint, not worth a write of its own. */
			vol->fsinfo_dirty = 0;
			return MSFS_OK;
		}
		msfs_err_t rc;
		if (vol->fsinfo_valid == 2u) {
			/* Standard zero-reserved FSInfo: reconstruct in win_buf without reading disk. */
			rc = msfs_win_flush(vol);
			if (rc != MSFS_OK)
				return rc;
			msfs_win_invalidate(vol);
			memset(vol->win_buf, 0, vol->sector_size);
			msfs_wr32(vol->win_buf, 0x41615252u);
			msfs_wr32(vol->win_buf + 484, 0x61417272u);
			msfs_wr32(vol->win_buf + 488, vol->free_clusters);
			msfs_wr32(vol->win_buf + 492, vol->alloc_hint);
			msfs_wr32(vol->win_buf + 508, 0xAA550000u);
			vol->win_lba = vol->fsinfo_lba;
			vol->win_count = 1u;
			vol->win_valid = 1;
		} else {
			rc = msfs_win_read(vol, vol->fsinfo_lba);
			if (rc != MSFS_OK)
				return rc;
			msfs_wr32(vol->win_buf + 488, vol->free_clusters);
			msfs_wr32(vol->win_buf + 492, vol->alloc_hint);
		}
		msfs_win_mark_dirty(vol, 0);
		rc = msfs_win_flush(vol);
		if (rc != MSFS_OK)
			return rc;
		vol->fsinfo_dirty = 0;
		vol->fsinfo_free = vol->free_clusters;
	}
	return MSFS_OK;
}

msfs_err_t msfs_mount(msfs_vol_t *vol, const msfs_io_t *io)
{
	if (!vol || !io || !io->read_sectors || io->sector_count == 0)
		return MSFS_ERR_BAD_ARG;

	uint8_t sshift = 9u;
	while (sshift <= 12u && (1u << sshift) != io->sector_size)
		sshift++;
	if (sshift > 12u)
		return MSFS_ERR_BAD_ARG;

	memset(vol, 0, sizeof *vol);
	vol->io = *io;
	vol->sector_size = io->sector_size;
	vol->sector_shift = sshift;
	vol->free_clusters = vol->fsinfo_free = 0xFFFFFFFFu;
	vol->alloc_hint = 2u;

	msfs_err_t rc = msfs_part_mount(vol);
	if (rc != MSFS_OK)
		vol->mounted = 0;
	return rc;
}

void msfs_unmount(msfs_vol_t *vol)
{
	if (!vol)
		return;
	msfs_win_invalidate(vol);
	msfs_vol_trim(vol);
	vol->parent_len = 0;
	vol->chain_owner = NULL;
	vol->mounted = 0;
}

static msfs_err_t vol_sync_impl(msfs_vol_t *vol, int write_fsinfo, int barrier)
{
	msfs_err_t rc = vol_check(vol, 0);
	if (rc != MSFS_OK)
		return rc;
	rc = msfs_win_flush(vol);
	if (rc != MSFS_OK)
		return rc;
	if (write_fsinfo && (rc = flush_fsinfo_if_dirty(vol)) != MSFS_OK)
		return rc;
	if (barrier && vol->wrote_since_sync && vol->io.sync) {
		rc = (msfs_err_t)vol->io.sync(vol->io.ctx);
		if (rc != MSFS_OK)
			return rc;
		vol->wrote_since_sync = 0;
	}
	return MSFS_OK;
}

msfs_err_t msfs_vol_sync(msfs_vol_t *vol)
{
	return vol_sync_impl(vol, 1, 1);
}

msfs_err_t msfs_vol_flush(msfs_vol_t *vol)
{
	return vol_sync_impl(vol, 1, 0);
}

msfs_err_t msfs_vol_info(const msfs_vol_t *vol, msfs_vol_info_t *out)
{
	msfs_err_t rc = vol_check(vol, 0);
	if (rc != MSFS_OK || !out)
		return MSFS_ERR_BAD_ARG;
	memset(out, 0, sizeof *out);
	out->fs_type = vol->fs_type;
	out->sector_size = vol->sector_size;
	out->cluster_size = vol->cluster_size;
	out->total_clusters = vol->cluster_count;
	out->free_clusters = vol->free_clusters;
	if (vol->chain_owner && out->free_clusters != 0xFFFFFFFFu) {
		/* taken, though the FAT does not say so yet */
		uint32_t held = vol->chain_owner->alloc_clusters;
		out->free_clusters = (out->free_clusters > held) ? (out->free_clusters - held) : 0u;
	}
	out->part_lba = vol->part_lba;
	out->part_sectors = vol->part_sectors;
	return MSFS_OK;
}

msfs_err_t msfs_statvfs(msfs_vol_t *vol, msfs_vol_info_t *out)
{
	msfs_err_t rc = vol_check(vol, 0);
	if (rc != MSFS_OK || !out)
		return MSFS_ERR_BAD_ARG;
	if (vol->free_clusters == 0xFFFFFFFFu) {
		uint32_t free_cnt = 0;
		rc = (vol->fs_type == MSFS_TYPE_EXFAT)
		     ? msfs_exfat_count_free(vol, &free_cnt)
		     : msfs_fat_count_free(vol, &free_cnt);
		if (rc != MSFS_OK)
			return rc;
		vol->free_clusters = free_cnt;
	}
	return msfs_vol_info(vol, out);
}

/* ---- File Open, Extent Map Build & Cycle Detection ---- */

/* Follows the FAT on from the extent map's last cluster: until the map covers want clusters, and then as far as the
 * piece of FAT read last goes (up to MSFS_MAX_SECTOR_SIZE bytes at a time, into win_buf). want = UINT32_MAX: to the
 * chain's end. A chain that ends before the file does, or closes on itself, is corrupt. */
static msfs_err_t map_follow(msfs_file_t *file, uint32_t want)
{
	msfs_vol_t *vol = file->vol;
	uint32_t need = (uint32_t)msfs_bytes_to_clusters(vol, file->size);
	uint32_t cur = file->last_cluster, collected = file->alloc_clusters;
	uint32_t run_start = 0, run_len = 0;
	msfs_brent_t brent = { file->map_tortoise, file->map_power, file->map_step };
	msfs_err_t rc = MSFS_OK;

	int use_batch = (vol->fs_type != MSFS_TYPE_FAT12);
	int is_fat16 = (vol->fs_type == MSFS_TYPE_FAT16);
	uint32_t max_batch = MSFS_MAX_SECTOR_SIZE >> vol->sector_shift;
	uint64_t fbase = vol->fat_lba + (uint64_t)vol->active_fat * vol->fat_sectors;
	uint32_t batch_start = 0, batch_cnt = 0;
	uint32_t entry_shift = is_fat16 ? 1u : 2u;
	uint32_t mask = msfs_fat_eoc_val(vol);
	uint32_t eoc_min = msfs_fat_eoc_min(vol);
	uint32_t sec_mask = vol->sector_size - 1u;

	if (use_batch) {
		rc = msfs_win_flush(vol);
		if (rc != MSFS_OK)
			return rc;
		msfs_win_invalidate(vol);
	}

	for (;;) {
		uint32_t next = 0;
		if (use_batch) {
			uint64_t boff = (uint64_t)cur << entry_shift;
			uint32_t sec = (uint32_t)(boff >> vol->sector_shift);
			if (sec >= vol->fat_sectors)
				return MSFS_ERR_CORRUPT;
			if (batch_cnt == 0 || sec < batch_start || sec >= batch_start + batch_cnt) {
				if (collected >= want)
					break;
				uint32_t avail = vol->fat_sectors - sec;
				uint32_t n = (avail < max_batch) ? avail : max_batch;
				rc = msfs_raw_read_sectors(vol, fbase + sec, n, vol->win_buf);
				if (rc != MSFS_OK)
					return rc;
				batch_start = sec;
				batch_cnt = n;
			}
			const uint8_t *ep = vol->win_buf +
			                    ((sec - batch_start) << vol->sector_shift) +
			                    (uint32_t)(boff & sec_mask);
			next = is_fat16 ? (uint32_t)msfs_rd16(ep) : (msfs_rd32(ep) & mask);
		} else {
			if (collected >= want)
				break;
			rc = msfs_fat_get(vol, cur, &next);
			if (rc != MSFS_OK)
				return rc;
		}

		if (next >= eoc_min) {
			file->map_partial = 0;
			if (collected < need)
				return MSFS_ERR_CORRUPT;
			break;
		}
		if (!msfs_clus_valid(vol, next) ||
		    msfs_brent_step(&brent, next) || collected >= vol->cluster_count)
			return MSFS_ERR_CORRUPT;

		if (run_len > 0 && next == run_start + run_len) {
			run_len++;
		} else {
			rc = extent_append(file, run_start, run_len);
			if (rc != MSFS_OK)
				return rc;
			run_start = next;
			run_len = 1u;
		}
		cur = next;
		collected++;
	}

	rc = extent_append(file, run_start, run_len);
	if (rc != MSFS_OK)
		return rc;
	file->last_cluster = cur;
	file->map_tortoise = brent.tortoise;
	file->map_power = brent.power;
	file->map_step = brent.step;
	return MSFS_OK;
}

static MSFS_NOINLINE msfs_err_t map_extend(msfs_file_t *file, uint32_t want)
{
	uint32_t count = file->extent_count, clusters = file->alloc_clusters;
	uint8_t partial = file->map_partial;
	msfs_err_t rc = map_follow(file, want);
	if (rc != MSFS_OK) {
		/* As it was: the next try follows the chain from the same cluster again, and must not add its runs twice. */
		file->extent_count = count;
		file->alloc_clusters = clusters;
		file->map_partial = partial;
		if (file->cur_ext >= count)
			file->cur_ext = 0;
	}
	return rc;
}

static MSFS_NOINLINE msfs_err_t build_file_extents(msfs_file_t *file)
{
	msfs_vol_t *vol = file->vol;
	uint64_t need64 = msfs_bytes_to_clusters(vol, file->size);
	if (need64 > vol->cluster_count)
		return MSFS_ERR_CORRUPT;
	uint32_t need = (uint32_t)need64;

	if (need > 0 && file->first_cluster == 0)
		return MSFS_ERR_CORRUPT;
	if (file->first_cluster == 0)
		return MSFS_OK;
	if (!msfs_clus_valid(vol, file->first_cluster))
		return MSFS_ERR_CORRUPT;

	if (vol->fs_type == MSFS_TYPE_EXFAT && file->no_fat_chain) {
		if (need == 0 || (uint64_t)(file->first_cluster - 2u) + need > vol->cluster_count)
			return MSFS_ERR_CORRUPT;
		msfs_err_t rc = extent_append(file, file->first_cluster, need);
		if (rc != MSFS_OK)
			return rc;
		file->last_cluster = file->first_cluster + need - 1u;
		return MSFS_OK;
	}

	msfs_err_t rc = extent_append(file, file->first_cluster, 1u);
	if (rc != MSFS_OK)
		return rc;
	file->last_cluster = file->first_cluster;
	file->map_tortoise = file->first_cluster;
	file->map_power = 1u;
	if ((file->flags & MSFS_O_LAZY) && !(file->flags & MSFS_O_WRITE)) {
		file->map_partial = 1u;
		return MSFS_OK;
	}
	return map_extend(file, 0xFFFFFFFFu);
}

/* The folder entry of an existing file can take new contents in one sector write. */
static int entry_is_atomic(const msfs_vol_t *vol, const msfs_entry_loc_t *loc)
{
	uint32_t sshift = (uint32_t)vol->sector_shift - 5u;
	return vol->fs_type != MSFS_TYPE_EXFAT ||
	       (loc->entry_index >> sshift) == ((loc->entry_index + 1u) >> sshift);
}

msfs_err_t msfs_open(msfs_vol_t *vol, msfs_file_t *file, const char *path, unsigned flags)
{
	if (!file || !path || !(flags & (MSFS_O_READ | MSFS_O_WRITE)) ||
	    ((flags & MSFS_O_REPLACE) && (flags & (MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_EXCL)) != (MSFS_O_WRITE | MSFS_O_CREATE)))
		return MSFS_ERR_BAD_ARG;
	msfs_err_t rc = vol_check(vol, (flags & (MSFS_O_WRITE | MSFS_O_CREATE | MSFS_O_TRUNC | MSFS_O_APPEND)) != 0);
	if (rc != MSFS_OK)
		return rc;

	memset(file, 0, sizeof *file);
	uint8_t *wbuf = NULL;
	struct msfs_defer_create *dc = NULL;   /* (before the first goto fail, which frees both) */
	if (flags & MSFS_O_WRITE) {
		wbuf = (uint8_t *)malloc(vol->sector_size);
		if (!wbuf)
			return MSFS_ERR_NOMEM;
	}

	msfs_parent_res_t pr;
	rc = resolve_parent(vol, path, (flags & MSFS_O_CREATE) != 0, NULL, &pr);
	if (rc != MSFS_OK)
		goto fail;
	if (pr.is_root_path) {
		rc = MSFS_ERR_ISDIR;
		goto fail;
	}

	msfs_entry_loc_t loc;
	rc = dir_lookup(vol, &pr.parent, pr.last_u16, pr.last_len, &loc, NULL);
	if (rc == MSFS_OK) {
		if (loc.is_dir)
			rc = MSFS_ERR_ISDIR;
		else if (pr.trailing_slash)
			rc = MSFS_ERR_NOTDIR;
		else if ((flags & MSFS_O_CREATE) && (flags & MSFS_O_EXCL))
			rc = MSFS_ERR_EXIST;
		else if ((flags & (MSFS_O_WRITE | MSFS_O_TRUNC)) && (loc.attr & MSFS_ATTR_RO))
			rc = MSFS_ERR_DENIED;
		else if ((flags & MSFS_O_REPLACE) && !entry_is_atomic(vol, &loc))
			rc = MSFS_ERR_NOT_ATOMIC;
		if (rc != MSFS_OK)
			goto fail;

		if (flags & MSFS_O_REPLACE) {
			rc = MSFS_ERR_NOENT;       /* (from here on as for a name that is not there) */
		} else if (flags & MSFS_O_TRUNC) {
			uint32_t old_clus = loc.first_cluster;
			uint32_t old_alloc = old_clus ? (uint32_t)msfs_bytes_to_clusters(vol, loc.size) : 0u;
			uint8_t old_nfc = loc.no_fat_chain;
			loc.first_cluster = 0;
			loc.no_fat_chain = 0;
			loc.size = 0;
			loc.valid_data_len = 0;
			/* Clear directory entry FIRST before freeing clusters for power-cut safety. */
			rc = dir_update_entry(vol, &loc);
			if (rc == MSFS_OK)
				rc = msfs_win_flush(vol);
			if (rc == MSFS_OK && old_clus != 0) {
				rc = msfs_free_clusters(vol, old_clus, old_alloc, old_nfc);
				if (rc == MSFS_OK)
					rc = msfs_win_flush(vol);
			}
			if (rc != MSFS_OK)
				goto fail;
		}
	}
	if (rc == MSFS_ERR_NOENT && (flags & MSFS_O_CREATE)) {
		if (pr.trailing_slash) {
			rc = MSFS_ERR_INVALID_NAME;
			goto fail;
		}
		if (flags & (MSFS_O_DEFER_CREATE | MSFS_O_REPLACE)) {
			dc = (struct msfs_defer_create *)malloc(
				offsetof(struct msfs_defer_create, name) + pr.last_len * sizeof(uint16_t));
			if (!dc) {
				rc = MSFS_ERR_NOMEM;
				goto fail;
			}
			dc->parent = pr.parent;
			dc->name_len = (uint16_t)pr.last_len;
			memcpy(dc->name, pr.last_u16, pr.last_len * sizeof(uint16_t));
			memset(&loc, 0, sizeof loc);
			loc.attr = MSFS_ATTR_ARC;
			loc.parent_cluster = pr.parent.first_cluster;
			loc.parent_clusters = pr.parent.total_clusters;
			loc.parent_no_fat_chain = pr.parent.no_fat_chain;
			loc.parent_is_fixed_root = pr.parent.is_fixed_root;
			rc = MSFS_OK;
		} else {
			msfs_create_args_t ca;
			memset(&ca, 0, sizeof ca);
			ca.u16 = pr.last_u16;
			ca.u16_len = pr.last_len;
			ca.attr = MSFS_ATTR_ARC;
			rc = dir_create(vol, &pr.parent, &ca, &loc);
			if (rc == MSFS_OK)
				rc = msfs_win_flush(vol);
			if (rc != MSFS_OK)
				goto fail;
		}
	}
	if (rc != MSFS_OK)
		goto fail;

	file->vol = vol;
	file->flags = (uint16_t)flags;
	file->attr = loc.attr;
	file->no_fat_chain = loc.no_fat_chain;
	file->parent_cluster = loc.parent_cluster;
	file->parent_clusters = loc.parent_clusters;
	file->parent_no_fat_chain = loc.parent_no_fat_chain;
	file->dir_entry_lba = loc.entry_lba;
	file->dir_entry_off = loc.entry_off;
	file->dir_entry_index = loc.entry_index;
	file->dir_sec_count = loc.sec_count;
	file->first_cluster = loc.first_cluster;
	file->size = loc.size;
	file->valid_data_len = (vol->fs_type == MSFS_TYPE_EXFAT) ? loc.valid_data_len : loc.size;
	file->entry_published = (loc.first_cluster != 0 || loc.size != 0) ? 1u : 0u;
	file->wsec_buf = wbuf;
	file->defer_create = dc;

	rc = build_file_extents(file);
	if (rc != MSFS_OK) {
		msfs_close_discard(file);
		return rc;
	}

	file->open = 1;
	file->pos = (flags & MSFS_O_APPEND) ? file->size : 0u;
	return MSFS_OK;

fail:
	free(dc);
	free(wbuf);
	return rc;
}

/* ---- File Read / Write / Seek / Truncate / Sync / Close ---- */

static msfs_err_t file_wsec_flush(msfs_file_t *file)
{
	if (!file->wsec_valid || !file->wsec_dirty)
		return MSFS_OK;
	msfs_err_t rc = msfs_raw_write_sectors(file->vol, file->wsec_lba, 1u, file->wsec_buf);
	if (rc == MSFS_OK)
		file->wsec_dirty = 0;
	return rc;
}

typedef struct {
	uint64_t lba;
	uint32_t in_sec;
	uint32_t max_secs;
} file_span_t;

static int file_pos_span(msfs_file_t *file, file_span_t *sp)
{
	msfs_vol_t *vol = file->vol;
	uint32_t cidx = (uint32_t)(file->pos >> msfs_clus_shift(vol));
	uint32_t in_clus = (uint32_t)(file->pos & (vol->cluster_size - 1u));
	uint32_t sec_in_clus = in_clus >> vol->sector_shift;

	uint32_t clus = 0, rem_clus = 0;
	if (!extent_lookup(file, cidx, &clus, &rem_clus))
		return 0;

	sp->lba = msfs_clus_to_lba(vol, clus) + sec_in_clus;
	sp->in_sec = in_clus & (vol->sector_size - 1u);
	uint64_t ext_rem = ((uint64_t)rem_clus << vol->spc_shift) - sec_in_clus;
	sp->max_secs = (ext_rem > 0x10000u) ? 0x10000u : (uint32_t)ext_rem;
	return 1;
}

static MSFS_NOINLINE msfs_err_t file_grow_run(msfs_file_t *file, uint64_t target_end)
{
	msfs_vol_t *vol = file->vol;
	uint64_t need64 = msfs_bytes_to_clusters(vol, target_end);
	uint64_t delta64 = (need64 > file->alloc_clusters) ? (need64 - file->alloc_clusters) : 1u;

	msfs_err_t rc = extent_reserve(file, 1u);
	if (rc != MSFS_OK)
		return rc;

	alloc_req_t req;
	memset(&req, 0, sizeof req);
	req.first_cluster = file->first_cluster;
	req.last_cluster = file->last_cluster;
	req.alloc_clusters = file->alloc_clusters;
	req.max_clusters = (delta64 > 4096u) ? 4096u : (uint32_t)delta64;
	req.no_fat_chain = file->no_fat_chain;
	req.file = file;
	req.defer_fat_tail = !file->entry_published;
	req.defer_exfat_fat = !file->entry_published;

	rc = alloc_run(vol, &req);
	if (rc != MSFS_OK)
		return rc;

	rc = extent_append(file, req.run_start, req.run_len);
	if (rc != MSFS_OK)
		return rc;
	if (file->first_cluster == 0)
		file->first_cluster = req.run_start;
	file->no_fat_chain = req.no_fat_chain;
	if (req.exfat_fat_deferred)
		file->chain_pending = 1u;
	file->last_cluster = req.run_start + req.run_len - 1u;
	file->dirty = 1;
	return MSFS_OK;
}

/* Zero-fill [file->valid_data_len, target_pos) on disk (exFAT ValidDataLength < DataLength). */
static MSFS_NOINLINE msfs_err_t file_zero_gap(msfs_file_t *file, uint64_t target_pos)
{
	msfs_vol_t *vol = file->vol;
	uint64_t saved_pos = file->pos;
	msfs_err_t rc = file_wsec_flush(file);
	if (rc != MSFS_OK)
		return rc;

	file->pos = file->valid_data_len;
	while (file->pos < target_pos) {
		file_span_t sp;
		if (!file_pos_span(file, &sp)) {
			rc = MSFS_ERR_CORRUPT;
			break;
		}
		uint64_t left = target_pos - file->pos;
		if (sp.in_sec == 0 && left >= vol->sector_size) {
			uint64_t want64 = left >> vol->sector_shift;
			uint32_t nsecs = (want64 < sp.max_secs) ? (uint32_t)want64 : sp.max_secs;
			if (file->wsec_valid && file->wsec_lba >= sp.lba &&
			    file->wsec_lba < sp.lba + nsecs) {
				file->wsec_valid = 0;
				file->wsec_dirty = 0;
			}
			rc = msfs_zero_sectors(vol, sp.lba, nsecs);
			if (rc != MSFS_OK)
				break;
			file->pos += (uint64_t)nsecs << vol->sector_shift;
		} else {
			uint32_t take = vol->sector_size - sp.in_sec;
			if ((uint64_t)take > left)
				take = (uint32_t)left;
			if (!file->wsec_valid || file->wsec_lba != sp.lba) {
				rc = file_wsec_flush(file);
				if (rc != MSFS_OK)
					break;
				if (file->pos - sp.in_sec < file->valid_data_len) {
					rc = msfs_raw_read_sectors(vol, sp.lba, 1u, file->wsec_buf);
					if (rc != MSFS_OK)
						break;
				} else {
					memset(file->wsec_buf, 0, vol->sector_size);
				}
				file->wsec_lba = sp.lba;
				file->wsec_valid = 1;
				file->wsec_dirty = 0;
			}
			memset(file->wsec_buf + sp.in_sec, 0, take);
			file->wsec_dirty = 1;
			if (sp.in_sec + take == vol->sector_size) {
				rc = file_wsec_flush(file);
				if (rc != MSFS_OK)
					break;
			}
			file->pos += take;
		}
		file->valid_data_len = file->pos;
		file->dirty = 1;
	}
	file->pos = saved_pos;
	return rc;
}

typedef union {
	uint8_t       *r;
	const uint8_t *w;
} io_buf_t;

static MSFS_NOINLINE msfs_err_t file_io(msfs_file_t *file, io_buf_t buf,
                                        size_t len, int is_write, size_t *out_done)
{
	if (out_done)
		*out_done = 0;
	if ((is_write ? !buf.w : !buf.r) && len > 0)
		return MSFS_ERR_BAD_ARG;
	msfs_err_t rc = file_check(file, is_write ? MSFS_O_WRITE : MSFS_O_READ);
	if (rc != MSFS_OK || len == 0)
		return rc;

	msfs_vol_t *vol = file->vol;
	if (!is_write) {
		if (file->pos >= file->size)
			return MSFS_OK;
		rc = file_wsec_flush(file);
		if (rc != MSFS_OK)
			return rc;
		uint64_t avail = file->size - file->pos;
		if ((uint64_t)len > avail)
			len = (size_t)avail;
		if (file->map_partial) {
			/* (all the read needs at once: its pieces then go out in whole runs) */
			uint32_t want = (uint32_t)msfs_bytes_to_clusters(vol, file->pos + len);
			if (want > file->alloc_clusters && (rc = map_extend(file, want)) != MSFS_OK)
				return rc;
		}
	} else {
		if (file->flags & MSFS_O_APPEND)
			file->pos = file->size;
		uint64_t end_pos = 0;
		if (!msfs_add_u64(file->pos, len, &end_pos) ||
		    (vol->fs_type != MSFS_TYPE_EXFAT && end_pos > 0xFFFFFFFFull))
			return MSFS_ERR_RANGE;
		if (file->pos > file->valid_data_len) {
			rc = file_zero_gap(file, file->pos);
			if (rc != MSFS_OK)
				return rc;
		}
	}

	size_t done = 0;
	while (done < len) {
		if (!is_write && file->pos >= file->valid_data_len) {
			size_t z = len - done;
			memset(buf.r + done, 0, z);
			done += z;
			file->pos += z;
			break;
		}

		file_span_t sp;
		if (!file_pos_span(file, &sp)) {
			if (!is_write) {
				rc = MSFS_ERR_CORRUPT;
				break;
			}
			rc = file_grow_run(file, file->pos + (len - done));
			if (rc != MSFS_OK)
				break;
			if (!file_pos_span(file, &sp)) {
				rc = MSFS_ERR_CORRUPT;
				break;
			}
		}

		size_t left = len - done, take;
		if (!is_write && file->pos + left > file->valid_data_len)
			left = (size_t)(file->valid_data_len - file->pos);

		uint32_t run = (uint32_t)((sp.in_sec + (uint64_t)left + vol->sector_size - 1u) >> vol->sector_shift);
		if (run > sp.max_secs)
			run = sp.max_secs;
		if (sp.in_sec == 0 && left >= vol->sector_size) {
			uint32_t want = (uint32_t)(left >> vol->sector_shift);
			uint32_t nsecs = (want < sp.max_secs) ? want : sp.max_secs;
			if (is_write) {
				/* Keep sequential LBA contiguity into the block write buffer. */
				if (file->wsec_valid && file->wsec_dirty && file->wsec_lba + 1u == sp.lba) {
					rc = file_wsec_flush(file);
					if (rc != MSFS_OK)
						break;
				}
				if (file->wsec_valid && file->wsec_lba >= sp.lba &&
				    file->wsec_lba < sp.lba + nsecs) {
					file->wsec_valid = 0;
					file->wsec_dirty = 0;
				}
				rc = msfs_raw_write_sectors(vol, sp.lba, nsecs, buf.w + done);
			} else {
				vol->data_run = run;
				vol->data_lazy = (uint8_t)((file->flags & MSFS_O_LAZY) != 0);
				rc = msfs_raw_read_sectors(vol, sp.lba, nsecs, buf.r + done);
				vol->data_run = 0;
				vol->data_lazy = 0;
			}
			if (rc != MSFS_OK)
				break;
			take = (size_t)nsecs << vol->sector_shift;
		} else {
			take = vol->sector_size - sp.in_sec;
			if (take > left)
				take = left;
			if (is_write) {
				if (!file->wsec_valid || file->wsec_lba != sp.lba) {
					rc = file_wsec_flush(file);
					if (rc != MSFS_OK)
						break;
					if (file->pos - sp.in_sec < file->valid_data_len) {
						rc = msfs_raw_read_sectors(vol, sp.lba, 1u, file->wsec_buf);
						if (rc != MSFS_OK)
							break;
					} else {
						memset(file->wsec_buf, 0, vol->sector_size);
					}
					file->wsec_lba = sp.lba;
					file->wsec_valid = 1;
					file->wsec_dirty = 0;
				}
				memcpy(file->wsec_buf + sp.in_sec, buf.w + done, take);
				file->wsec_dirty = 1;
				/* Flush immediately once the sector is filled so streaming writes stay
				 * strictly contiguous in the block layer's 64 KB write buffer. */
				if (sp.in_sec + take == vol->sector_size) {
					rc = file_wsec_flush(file);
					if (rc != MSFS_OK)
						break;
				}
			} else {
				vol->data_run = run;
				vol->data_lazy = (uint8_t)((file->flags & MSFS_O_LAZY) != 0);
				rc = msfs_win_read(vol, sp.lba);
				vol->data_run = 0;
				vol->data_lazy = 0;
				if (rc != MSFS_OK)
					break;
				memcpy(buf.r + done, vol->win_buf + sp.in_sec, take);
			}
		}

		done += take;
		file->pos += take;
		if (is_write) {
			if (file->pos > file->size)
				file->size = file->pos;
			if (file->pos > file->valid_data_len)
				file->valid_data_len = file->pos;
			file->dirty = 1;
		}
	}

	if (out_done)
		*out_done = done;
	return rc;
}

msfs_err_t msfs_read(msfs_file_t *file, void *buf, size_t len, size_t *out_read)
{
	io_buf_t b;
	b.r = (uint8_t *)buf;
	return file_io(file, b, len, 0, out_read);
}

msfs_err_t msfs_write(msfs_file_t *file, const void *buf, size_t len, size_t *out_written)
{
	io_buf_t b;
	b.w = (const uint8_t *)buf;
	return file_io(file, b, len, 1, out_written);
}

msfs_err_t msfs_seek(msfs_file_t *file, uint64_t pos)
{
	msfs_err_t rc = file_check(file, 0u);
	if (rc != MSFS_OK)
		return rc;
	if (pos > file->size)
		return MSFS_ERR_RANGE;
	file->pos = pos;
	return MSFS_OK;
}

uint64_t msfs_tell(const msfs_file_t *file)
{
	return (file && file->open) ? file->pos : 0u;
}

uint64_t msfs_size(const msfs_file_t *file)
{
	return (file && file->open) ? file->size : 0u;
}

uint32_t msfs_first_cluster(const msfs_file_t *file)
{
	return (file && file->open) ? file->first_cluster : 0u;
}

size_t msfs_file_mem_bytes(const msfs_file_t *file)
{
	if (!file || !file->open || !file->vol)
		return 0;
	return (size_t)file->extent_cap * sizeof(msfs_extent_t) +
	       (file->wsec_buf ? (size_t)file->vol->sector_size : 0u) +
	       (file->defer_create ? (offsetof(struct msfs_defer_create, name) +
	                              (size_t)file->defer_create->name_len * sizeof(uint16_t)) : 0u);
}

static void file_fill_update_loc(const msfs_file_t *file, msfs_entry_loc_t *uloc,
                                 uint32_t first_cluster, uint8_t no_fat_chain,
                                 uint64_t size, uint64_t valid_data_len)
{
	memset(uloc, 0, sizeof *uloc);
	uloc->parent_cluster = file->parent_cluster;
	uloc->parent_clusters = file->parent_clusters;
	uloc->parent_no_fat_chain = file->parent_no_fat_chain;
	uloc->entry_lba = file->dir_entry_lba;
	uloc->entry_off = file->dir_entry_off;
	uloc->entry_index = file->dir_entry_index;
	uloc->sec_count = file->dir_sec_count;
	uloc->first_cluster = first_cluster;
	uloc->no_fat_chain = no_fat_chain;
	uloc->valid_data_len = valid_data_len;
	uloc->size = size;
}

msfs_err_t msfs_truncate(msfs_file_t *file)
{
	msfs_err_t rc = file_check(file, MSFS_O_WRITE);
	if (rc != MSFS_OK)
		return rc;
	if (file->pos >= file->size)
		return MSFS_OK;

	msfs_vol_t *vol = file->vol;
	if (file->pos > 0) {
		rc = file_wsec_flush(file);
		if (rc != MSFS_OK)
			return rc;
	}
	file->wsec_valid = 0;
	file->wsec_dirty = 0;

	uint64_t new_size = file->pos;
	uint64_t new_vdl = (new_size < file->valid_data_len) ? new_size : file->valid_data_len;
	uint32_t keep = (uint32_t)msfs_bytes_to_clusters(vol, new_size);
	uint32_t old_alloc = file->alloc_clusters;

	if (keep < old_alloc) {
		uint32_t tail_clus = 0, rem = 0;
		if (keep > 0 && !extent_lookup(file, keep - 1u, &tail_clus, &rem))
			return MSFS_ERR_CORRUPT;

		uint32_t new_first = (keep == 0) ? 0u : file->first_cluster;
		uint8_t new_nfc = (keep == 0) ? 0u : file->no_fat_chain;

		/* Crash-safety: if the on-disk dir entry already points to this file, shrink
		 * and flush the directory entry BEFORE freeing clusters in FAT/bitmap! */
		if (file->entry_published) {
			msfs_entry_loc_t uloc;
			file_fill_update_loc(file, &uloc, new_first, new_nfc, new_size, new_vdl);
			rc = dir_update_entry(vol, &uloc);
			if (rc != MSFS_OK || (rc = msfs_win_flush(vol)) != MSFS_OK)
				return rc;
		}

		if (file->chain_pending && vol->fs_type != MSFS_TYPE_EXFAT) {
			/* Nothing on the drive knows of these clusters: the next file may as well start there. */
			uint32_t back = (keep == 0) ? file->first_cluster : (tail_clus + 1u);
			rc = MSFS_OK;
			if (vol->alloc_hint > back)
				vol->alloc_hint = back;
			if (keep == 0)
				vol->chain_owner = NULL;
		} else if (file->chain_pending) {
			/* FAT chain was never written yet: free bitmap bits directly from extents[]. */
			rc = MSFS_OK;
			for (uint32_t i = 0; i < file->extent_count && rc == MSFS_OK; i++) {
				uint32_t elo = file->extents[i].logical_cluster;
				uint32_t ehi = (i + 1u < file->extent_count)
				               ? file->extents[i + 1u].logical_cluster : old_alloc;
				if (ehi <= keep)
					continue;
				uint32_t cut = (keep > elo) ? (keep - elo) : 0u;
				rc = msfs_exfat_bmp_set_run(vol, file->extents[i].start_cluster + cut,
				                            (ehi - elo) - cut, 0);
			}
		} else if (keep == 0) {
			rc = msfs_free_clusters(vol, file->first_cluster, old_alloc, file->no_fat_chain);
		} else if (vol->fs_type == MSFS_TYPE_EXFAT && file->no_fat_chain) {
			rc = msfs_free_clusters(vol, tail_clus + 1u, old_alloc - keep, 1u);
		} else {
			uint32_t drop_head = 0;
			rc = msfs_fat_get(vol, tail_clus, &drop_head);
			if (rc == MSFS_OK)
				rc = msfs_fat_set(vol, tail_clus, msfs_fat_eoc_val(vol));
			if (rc == MSFS_OK && msfs_clus_valid(vol, drop_head))
				rc = msfs_free_clusters(vol, drop_head, 0u, 0u);
		}
		if (rc != MSFS_OK)
			return rc;
		rc = msfs_win_flush(vol);
		if (rc != MSFS_OK)
			return rc;

		extent_trim(file, keep);
		file->first_cluster = new_first;
		file->last_cluster = (keep == 0) ? 0u : tail_clus;
		file->no_fat_chain = new_nfc;
		if (keep == 0)
			file->chain_pending = 0;
		else if (vol->fs_type == MSFS_TYPE_EXFAT && file->chain_pending && file->extent_count <= 1u) {
			file->no_fat_chain = 1u;
			file->chain_pending = 0;
		}
		file->size = new_size;
		file->valid_data_len = new_vdl;
		if (file->entry_published) {
			file->entry_published = (new_first != 0 || new_size != 0) ? 1u : 0u;
			file->dirty = 0;
		} else {
			file->dirty = (new_first != 0 || new_size != 0) ? 1u : 0u;
		}
		return MSFS_OK;
	}

	file->size = new_size;
	file->valid_data_len = new_vdl;
	file->dirty = 1;
	return MSFS_OK;
}

/* The chain a replaced entry pointed to, freed once nothing on the drive refers to it. */
static msfs_err_t free_old_chain(msfs_vol_t *vol, uint32_t clus, uint32_t alloc, uint8_t no_fat_chain)
{
	if (clus == 0)
		return MSFS_OK;
	msfs_err_t rc = msfs_free_clusters(vol, clus, alloc, no_fat_chain);
	return (rc != MSFS_OK) ? rc : msfs_win_flush(vol);
}

/* The chain of a file whose clusters are only in its extent map so far, written to the FAT. */
static MSFS_NOINLINE msfs_err_t file_write_chain(msfs_file_t *file)
{
	msfs_vol_t *vol = file->vol;
	msfs_err_t rc = msfs_win_flush(vol);
	if (rc != MSFS_OK)
		return rc;
	uint32_t prev_end = 0;
	for (uint32_t i = 0; i < file->extent_count; i++) {
		uint32_t elo = file->extents[i].logical_cluster;
		uint32_t ehi = (i + 1u < file->extent_count)
		               ? file->extents[i + 1u].logical_cluster : file->alloc_clusters;
		uint32_t elen = ehi - elo;
		rc = msfs_fat_link_run(vol, prev_end, file->extents[i].start_cluster, elen, 1);
		if (rc != MSFS_OK)
			return rc;
		prev_end = file->extents[i].start_cluster + elen - 1u;
	}
	file->chain_pending = 0;
	if (vol->chain_owner == file)
		vol->chain_owner = NULL;
	return MSFS_OK;
}

/* The handle's entry is the one at loc from now on. */
static void file_bind_entry(msfs_file_t *file, const msfs_entry_loc_t *loc)
{
	file->attr = loc->attr;
	file->parent_cluster = loc->parent_cluster;
	file->parent_clusters = loc->parent_clusters;
	file->parent_no_fat_chain = loc->parent_no_fat_chain;
	file->dir_entry_lba = loc->entry_lba;
	file->dir_entry_off = loc->entry_off;
	file->dir_entry_index = loc->entry_index;
	file->dir_sec_count = loc->sec_count;
	free(file->defer_create);
	file->defer_create = NULL;
}

/* A file opened with MSFS_O_DEFER_CREATE or MSFS_O_REPLACE gets its folder entry (data and chain are written). *over:
 * it took the place of an old file, whose chain is freed, and the new one is on the medium. */
static MSFS_NOINLINE msfs_err_t file_publish(msfs_file_t *file, int *over)
{
	msfs_vol_t *vol = file->vol;
	struct msfs_defer_create *dc = file->defer_create;
	msfs_entry_loc_t loc;
	*over = 0;

	if (file->flags & MSFS_O_REPLACE) {
		/* The entry must not reach the medium before what it points to. */
		msfs_err_t rc = vol_sync_impl(vol, 0, 1);
		if (rc != MSFS_OK)
			return rc;
	}
	/* (the folder may have got its first cluster, or more, since this file was opened) */
	msfs_err_t rc = msfs_exfat_dir_ref_refresh(vol, &dc->parent);
	if (rc != MSFS_OK)
		return rc;

	if (file->flags & MSFS_O_REPLACE) {
		rc = dir_lookup(vol, &dc->parent, dc->name, dc->name_len, &loc, NULL);
		if (rc == MSFS_OK) {
			if (loc.is_dir)
				return MSFS_ERR_ISDIR;
			if (loc.attr & MSFS_ATTR_RO)
				return MSFS_ERR_DENIED;
			if (!entry_is_atomic(vol, &loc))
				return MSFS_ERR_NOT_ATOMIC;
			msfs_entry_loc_t now = loc;
			now.first_cluster = file->first_cluster;
			now.no_fat_chain = file->no_fat_chain;
			now.valid_data_len = file->valid_data_len;
			now.size = file->size;
			file->publishing = 1;
			rc = dir_update_entry(vol, &now);
			/* Nor may the old chain be freed on the medium while the entry there still points to it. */
			if (rc == MSFS_OK)
				rc = vol_sync_impl(vol, 0, 1);
			if (rc != MSFS_OK)
				return rc;
			file_bind_entry(file, &now);
			*over = 1;
			return free_old_chain(vol, loc.first_cluster, (uint32_t)msfs_bytes_to_clusters(vol, loc.size),
			                      loc.no_fat_chain);
		}
		if (rc != MSFS_ERR_NOENT)
			return rc;
	}

	msfs_create_args_t ca;
	memset(&ca, 0, sizeof ca);
	ca.u16 = dc->name;
	ca.u16_len = dc->name_len;
	ca.attr = file->attr;
	ca.no_fat_chain = file->no_fat_chain;
	ca.first_cluster = file->first_cluster;
	ca.valid_data_len = file->valid_data_len;
	ca.data_len = file->size;
	rc = dir_create(vol, &dc->parent, &ca, &loc);
	if (rc != MSFS_OK)
		return rc;
	file->publishing = 1;
	file_bind_entry(file, &loc);
	return MSFS_OK;
}

msfs_err_t msfs_file_sync(msfs_file_t *file)
{
	msfs_err_t rc = file_check(file, 0u);
	if (rc != MSFS_OK)
		return rc;
	if (!(file->flags & MSFS_O_WRITE))
		return MSFS_OK;

	msfs_vol_t *vol = file->vol;
	int write_fsinfo = !(file->flags & MSFS_O_NO_FSINFO), over = 0;
	rc = file_wsec_flush(file);
	if (rc != MSFS_OK)
		return rc;

	if (file->dirty || file->defer_create != NULL) {
		/* Data, FAT chain and bitmap BEFORE the directory entry. */
		if (file->chain_pending && (rc = file_write_chain(file)) != MSFS_OK)
			return rc;
		rc = msfs_win_flush(vol);
		if (rc != MSFS_OK)
			return rc;
		if (file->defer_create != NULL) {
			rc = file_publish(file, &over);
		} else {
			msfs_entry_loc_t uloc;
			file_fill_update_loc(file, &uloc, file->first_cluster, file->no_fat_chain,
			                     file->size, file->valid_data_len);
			rc = dir_update_entry(vol, &uloc);
		}
		if (rc != MSFS_OK)
			return rc;
		rc = vol_sync_impl(vol, write_fsinfo, !over);
		if (rc != MSFS_OK)
			return rc;
		file->entry_published = (file->first_cluster != 0 || file->size != 0) ? 1u : 0u;
		file->dirty = 0;
		return MSFS_OK;
	}

	return vol_sync_impl(vol, write_fsinfo, 1);
}

msfs_err_t msfs_close(msfs_file_t *file)
{
	if (!file || !file->open)
		return MSFS_ERR_BAD_ARG;
	msfs_err_t rc = MSFS_OK;
	if ((file->flags & MSFS_O_WRITE) &&
	    (file->dirty || file->wsec_dirty || file->defer_create != NULL)) {
		rc = msfs_file_sync(file);
		if (rc != MSFS_OK && file->defer_create != NULL &&
		    rc != MSFS_ERR_IO && rc != MSFS_ERR_NOT_READY && rc != MSFS_ERR_CORRUPT) {
			/* Deferred dir_create never published an entry: reclaim clusters before discard. */
			if (msfs_seek(file, 0) == MSFS_OK)
				(void)msfs_truncate(file);
		}
	}
	msfs_close_discard(file);
	return rc;
}

void msfs_close_discard(msfs_file_t *file)
{
	if (!file)
		return;
	if (file->vol && file->vol->chain_owner == file)
		file->vol->chain_owner = NULL;     /* (never published: its clusters are free, as the FAT says) */
	free(file->extents);
	free(file->wsec_buf);
	free(file->defer_create);
	memset(file, 0, sizeof *file);
}

/* ---- Unified Directory & Namespace Operations ---- */

msfs_err_t msfs_stat(msfs_vol_t *vol, const char *path, msfs_stat_t *out)
{
	if (!path || !out)
		return MSFS_ERR_BAD_ARG;
	msfs_err_t rc = vol_check(vol, 0);
	if (rc != MSFS_OK)
		return rc;

	memset(out, 0, sizeof *out);
	msfs_parent_res_t pr;
	msfs_entry_loc_t loc;
	rc = resolve_entry(vol, path, &pr, &loc, out->name);
	if (rc != MSFS_OK)
		return rc;

	if (pr.is_root_path) {
		out->name[0] = '/';
		out->attr = MSFS_ATTR_DIR;
		out->is_dir = 1;
		out->first_cluster = pr.parent.first_cluster;
		return MSFS_OK;
	}
	msfs_fill_stat(out, &loc, NULL, 0u);
	return MSFS_OK;
}

msfs_err_t msfs_opendir(msfs_vol_t *vol, msfs_dir_t *dir, const char *path)
{
	if (!dir || !path)
		return MSFS_ERR_BAD_ARG;
	msfs_err_t rc = vol_check(vol, 0);
	if (rc != MSFS_OK)
		return rc;

	msfs_parent_res_t pr;
	msfs_entry_loc_t loc;
	rc = resolve_entry(vol, path, &pr, &loc, NULL);
	if (rc != MSFS_OK)
		return rc;

	uint32_t clus = pr.parent.first_cluster, tclus = 0;
	uint8_t is_fixed = pr.parent.is_fixed_root, nfc = 0;

	if (!pr.is_root_path) {
		if (!loc.is_dir)
			return MSFS_ERR_NOTDIR;
		rc = dir_validate_subdir(vol, &loc, &tclus);
		if (rc != MSFS_OK)
			return rc;
		clus = loc.first_cluster;
		is_fixed = 0;
		nfc = loc.no_fat_chain;
	}

	memset(dir, 0, sizeof *dir);
	dir->vol = vol;
	dir->open = 1;
	dir->is_fixed_root = is_fixed;
	dir->no_fat_chain = nfc;
	dir->start_cluster = clus;
	dir->total_clusters = tclus;
	return msfs_rewinddir(dir);
}

msfs_err_t msfs_readdir(msfs_dir_t *dir, msfs_stat_t *out, int *has_entry)
{
	if (!dir || !dir->open || !dir->vol || !dir->vol->mounted || !out || !has_entry)
		return MSFS_ERR_BAD_ARG;
	*has_entry = 0;

	msfs_dir_cur_t cur;
	memset(&cur, 0, sizeof cur);
	cur.is_fixed_root = dir->is_fixed_root;
	cur.no_fat_chain = dir->no_fat_chain;
	cur.start_cluster = dir->start_cluster;
	cur.total_clusters = dir->total_clusters;
	cur.cur_cluster = dir->cur_cluster;
	cur.cur_clus_idx = dir->cur_clus_idx;
	cur.entry_index = dir->entry_index;
	cur.brent.tortoise = dir->cycle_tortoise;
	cur.brent.power = dir->cycle_power;
	cur.brent.step = dir->cycle_step;

	if (cur.entry_index == 0)
		msfs_index_begin(dir->vol, dir->start_cluster);
	msfs_err_t rc = dir_next_stat(dir->vol, &cur, out, has_entry);

	dir->cur_cluster = cur.cur_cluster;
	dir->cur_clus_idx = cur.cur_clus_idx;
	dir->entry_index = cur.entry_index;
	dir->cycle_tortoise = cur.brent.tortoise;
	dir->cycle_power = cur.brent.power;
	dir->cycle_step = cur.brent.step;
	return rc;
}

msfs_err_t msfs_rewinddir(msfs_dir_t *dir)
{
	if (!dir || !dir->open || !dir->vol || !dir->vol->mounted)
		return MSFS_ERR_BAD_ARG;
	dir->cur_cluster = dir->start_cluster;
	dir->cur_clus_idx = 0;
	dir->entry_index = 0;
	dir->cycle_tortoise = dir->start_cluster;
	dir->cycle_power = 1;
	dir->cycle_step = 0;
	return MSFS_OK;
}

void msfs_closedir(msfs_dir_t *dir)
{
	if (!dir)
		return;
	dir->open = 0;
	dir->vol = NULL;
}

msfs_err_t msfs_mkdir(msfs_vol_t *vol, const char *path)
{
	if (!path)
		return MSFS_ERR_BAD_ARG;
	msfs_err_t rc = vol_check(vol, 1);
	if (rc != MSFS_OK)
		return rc;

	msfs_parent_res_t pr;
	rc = resolve_parent(vol, path, 1, NULL, &pr);
	if (rc != MSFS_OK)
		return rc;
	if (pr.is_root_path)
		return MSFS_ERR_EXIST;

	msfs_entry_loc_t existing;
	rc = dir_lookup(vol, &pr.parent, pr.last_u16, pr.last_len, &existing, NULL);
	if (rc == MSFS_OK)
		return MSFS_ERR_EXIST;
	if (rc != MSFS_ERR_NOENT)
		return rc;

	int is_exfat = (vol->fs_type == MSFS_TYPE_EXFAT);
	uint8_t fat_rt[12];
	alloc_req_t req;
	memset(&req, 0, sizeof req);
	req.max_clusters = 1u;
	if (is_exfat) {
		req.zero_first = 1u;
	} else {
		req.init_fat_dir = 1u;
		req.dotdot_clus = pr.parent.is_root ? 0u : pr.parent.first_cluster;
		req.fat_raw_times = fat_rt;
	}
	rc = alloc_run(vol, &req);
	if (rc != MSFS_OK)
		return rc;

	uint32_t new_clus = req.run_start;
	uint8_t nfc = req.no_fat_chain;

	msfs_create_args_t ca;
	memset(&ca, 0, sizeof ca);
	ca.u16 = pr.last_u16;
	ca.u16_len = pr.last_len;
	ca.attr = MSFS_ATTR_DIR;
	ca.no_fat_chain = nfc;
	ca.first_cluster = new_clus;
	ca.valid_data_len = is_exfat ? vol->cluster_size : 0u;
	ca.data_len = ca.valid_data_len;
	ca.raw_times = is_exfat ? NULL : fat_rt;
	rc = dir_create(vol, &pr.parent, &ca, NULL);
	if (rc != MSFS_OK) {
		(void)msfs_free_clusters(vol, new_clus, 1u, nfc);
		(void)msfs_win_flush(vol);
		return rc;
	}
	return msfs_win_flush(vol);
}

static msfs_err_t unlink_common(msfs_vol_t *vol, const char *path, int entry_only)
{
	if (!path)
		return MSFS_ERR_BAD_ARG;
	msfs_err_t rc = vol_check(vol, 1);
	if (rc != MSFS_OK)
		return rc;

	msfs_parent_res_t pr;
	msfs_entry_loc_t loc;
	rc = resolve_entry(vol, path, &pr, &loc, NULL);
	if (rc != MSFS_OK)
		return rc;
	if (pr.is_root_path)
		return entry_only ? MSFS_ERR_ISDIR : MSFS_ERR_DENIED;
	if (entry_only && loc.is_dir)
		return MSFS_ERR_ISDIR;
	if (loc.attr & MSFS_ATTR_RO)
		return MSFS_ERR_DENIED;

	if (!entry_only && loc.is_dir) {
		uint32_t tclus = 0;
		rc = dir_validate_subdir(vol, &loc, &tclus);
		if (rc != MSFS_OK)
			return rc;
		msfs_dir_cur_t dcur;
		msfs_dir_cur_init(&dcur, loc.first_cluster, tclus, 0u, loc.no_fat_chain);
		int has = 0;
		rc = dir_next_stat(vol, &dcur, NULL, &has);
		if (rc != MSFS_OK)
			return rc;
		if (has)
			return MSFS_ERR_NOTEMPTY;
	}

	rc = dir_delete(vol, &pr.parent, &loc);
	if (rc != MSFS_OK || (rc = msfs_win_flush(vol)) != MSFS_OK)
		return rc;

	if (!entry_only && loc.first_cluster != 0) {
		uint32_t alloc_c = (uint32_t)msfs_bytes_to_clusters(vol, loc.size);
		rc = msfs_free_clusters(vol, loc.first_cluster, alloc_c, loc.no_fat_chain);
		if (rc != MSFS_OK)
			return rc;
	}
	return msfs_win_flush(vol);
}

msfs_err_t msfs_unlink(msfs_vol_t *vol, const char *path)
{
	return unlink_common(vol, path, 0);
}

msfs_err_t msfs_unlink_entry_only(msfs_vol_t *vol, const char *path)
{
	return unlink_common(vol, path, 1);
}

static msfs_err_t read_entry_raw_times(msfs_vol_t *vol, const msfs_entry_loc_t *loc,
                                       uint8_t raw_times[17], uint8_t orig_sfn[11])
{
	msfs_err_t rc = msfs_win_read(vol, loc->entry_lba);
	if (rc != MSFS_OK)
		return rc;
	const uint8_t *fe = vol->win_buf + loc->entry_off;
	if (vol->fs_type == MSFS_TYPE_EXFAT) {
		memcpy(raw_times, fe + 8, 17);
	} else {
		if (orig_sfn)
			memcpy(orig_sfn, fe, 11);
		memcpy(raw_times, fe + 13, 7);
		memcpy(raw_times + 7, fe + 22, 4);
		raw_times[11] = 0;
	}
	return MSFS_OK;
}

static MSFS_NOINLINE msfs_err_t rename_or_replace(msfs_vol_t *vol, const char *from,
                                                  const char *to, int allow_replace)
{
	if (!from || !to)
		return MSFS_ERR_BAD_ARG;
	msfs_err_t rc = vol_check(vol, 1);
	if (rc != MSFS_OK)
		return rc;

	int is_exfat = (vol->fs_type == MSFS_TYPE_EXFAT);
	msfs_parent_res_t pr;
	msfs_entry_loc_t from_loc;
	rc = resolve_entry(vol, from, &pr, &from_loc, NULL);
	if (rc != MSFS_OK)
		return rc;
	if (pr.is_root_path)
		return allow_replace ? MSFS_ERR_ISDIR : MSFS_ERR_DENIED;
	if (allow_replace && from_loc.is_dir)
		return MSFS_ERR_ISDIR;

	msfs_dir_ref_t from_parent = pr.parent;

	/* Preserve original timestamps (and FAT SFN for case-only rename check). */
	uint8_t orig_sfn[11];
	uint8_t raw_times[17];
	rc = read_entry_raw_times(vol, &from_loc, raw_times, orig_sfn);
	if (rc != MSFS_OK)
		return rc;

	/* Resolve destination parent (also rejecting moves of a dir into itself). */
	rc = resolve_parent(vol, to, 1, from_loc.is_dir ? &from_loc : NULL, &pr);
	if (rc != MSFS_OK)
		return rc;
	if (pr.is_root_path)
		return allow_replace ? MSFS_ERR_ISDIR : MSFS_ERR_DENIED;
	if (pr.trailing_slash && !from_loc.is_dir)
		return MSFS_ERR_NOTDIR;

	int same_parent = (from_parent.is_fixed_root == pr.parent.is_fixed_root &&
	                   from_parent.first_cluster == pr.parent.first_cluster);
	uint32_t sshift = (uint32_t)vol->sector_shift - 5u;
	uint32_t fr_first = is_exfat ? from_loc.entry_index : from_loc.lfn_start_index;
	uint32_t fr_last = is_exfat ? (from_loc.entry_index + from_loc.sec_count) : from_loc.entry_index;

	uint32_t old_clus = 0, old_alloc = 0;
	uint8_t old_nfc = 0;

	msfs_entry_loc_t to_existing;
	rc = dir_lookup(vol, &pr.parent, pr.last_u16, pr.last_len, &to_existing, NULL);
	if (rc == MSFS_OK) {
		if (same_parent && to_existing.entry_index == from_loc.entry_index) {
			if (to_existing.exact_name)
				return MSFS_OK;
			if (!is_exfat) {
				int handled = 0;
				rc = msfs_fat_try_inplace_case_rename(vol, &from_loc, orig_sfn,
				                                      pr.last_u16, pr.last_len, &handled);
				if (handled || rc != MSFS_OK)
					return rc;
			}
		} else {
			if (!allow_replace)
				return MSFS_ERR_EXIST;
			if (to_existing.is_dir)
				return MSFS_ERR_ISDIR;
			if (to_existing.attr & MSFS_ATTR_RO)
				return MSFS_ERR_DENIED;

			int shared = (from_loc.first_cluster != 0 &&
			              from_loc.first_cluster == to_existing.first_cluster);
			if (!shared && to_existing.first_cluster != 0) {
				old_clus = to_existing.first_cluster;
				old_alloc = (uint32_t)msfs_bytes_to_clusters(vol, to_existing.size);
				old_nfc = to_existing.no_fat_chain;
			}

			uint32_t dst_sec = to_existing.entry_index >> sshift;
			if (!is_exfat || ((to_existing.entry_index + 1u) >> sshift) == dst_sec) {
				/* In-place replace: update dst and delete src in ONE atomic sector
				 * write when both live in the same sector, then free dst's old chain. */
				int same_sec = same_parent &&
				               ((fr_first >> sshift) == dst_sec) &&
				               ((fr_last >> sshift) == dst_sec);
				rc = is_exfat
				     ? msfs_exfat_replace_entry(vol, &to_existing, &from_loc, raw_times)
				     : msfs_fat_replace_entry(vol, &to_existing, &from_loc, raw_times);
				if (rc != MSFS_OK)
					return rc;
				/* (each step on the medium before the next: a drive's own cache may write out of order) */
				if (!same_sec && (rc = vol_sync_impl(vol, 0, 1)) != MSFS_OK)
					return rc;
				rc = dir_delete(vol, same_parent ? &pr.parent : &from_parent, &from_loc);
				if (rc != MSFS_OK || (rc = vol_sync_impl(vol, 0, old_clus != 0)) != MSFS_OK)
					return rc;
				return free_old_chain(vol, old_clus, old_alloc, old_nfc);
			}
			/* exFAT 0x85/0xC0 sector-straddle fallback: delete dst before creating new entry. Its place found
			 * first, the folder grown for it if need be: on a full drive that fails, and dst is still there. (The
			 * slots dst gives back may be one short: a set does not start in a sector's last slot.) */
			uint32_t place = 0;
			rc = msfs_dir_alloc_slots(vol, &pr.parent,
			                          2u + ((((uint32_t)pr.last_len + 14u) * 4370u) >> 16), &place);
			if (rc != MSFS_OK || (rc = msfs_win_flush(vol)) != MSFS_OK)
				return rc;
			rc = dir_delete(vol, &pr.parent, &to_existing);
			if (rc != MSFS_OK || (rc = msfs_win_flush(vol)) != MSFS_OK)
				return rc;
		}
	} else if (rc != MSFS_ERR_NOENT) {
		return rc;
	}

	/* Crash-safe write order:
	 * 1. Write destination entry; if src and dst span different sectors, flush
	 *    dst to the block device BEFORE deleting src so a power cut never loses the file.
	 *    When both entries sit completely within a single sector, coalesce both
	 *    mutations into one atomic sector write. */
	msfs_create_args_t ca;
	memset(&ca, 0, sizeof ca);
	ca.u16 = pr.last_u16;
	ca.u16_len = pr.last_len;
	ca.attr = from_loc.attr;
	ca.no_fat_chain = from_loc.no_fat_chain;
	ca.first_cluster = from_loc.first_cluster;
	ca.valid_data_len = from_loc.valid_data_len;
	ca.data_len = from_loc.size;
	ca.raw_times = raw_times;

	msfs_entry_loc_t to_loc;
	rc = dir_create(vol, &pr.parent, &ca, &to_loc);
	if (rc != MSFS_OK)
		return rc;

	uint32_t to_first = is_exfat ? to_loc.entry_index : to_loc.lfn_start_index;
	uint32_t to_last = is_exfat ? (to_loc.entry_index + to_loc.sec_count) : to_loc.entry_index;
	int same_sec = same_parent &&
	               ((to_first >> sshift) == (to_last >> sshift)) &&
	               ((fr_first >> sshift) == (fr_last >> sshift)) &&
	               ((to_first >> sshift) == (fr_first >> sshift));

	if (!same_sec) {
		/* (on the medium: were only the deletion to get there, the file would have no name at all) */
		rc = vol_sync_impl(vol, 0, 1);
		if (rc != MSFS_OK)
			return rc;
	}

	/* 2. Delete source entry (WITHOUT freeing clusters) and flush. */
	rc = dir_delete(vol, same_parent ? &pr.parent : &from_parent, &from_loc);
	if (rc != MSFS_OK || (rc = vol_sync_impl(vol, 0, old_clus != 0)) != MSFS_OK)
		return rc;

	/* 3. Update '..' on FAT if moving a directory across parents. */
	if (!is_exfat && from_loc.is_dir && !same_parent) {
		rc = msfs_fat_update_dotdot(vol, from_loc.first_cluster,
		                            pr.parent.is_root ? 0u : pr.parent.first_cluster);
		if (rc != MSFS_OK)
			return rc;
		return msfs_win_flush(vol);
	}

	return free_old_chain(vol, old_clus, old_alloc, old_nfc);
}

msfs_err_t msfs_rename(msfs_vol_t *vol, const char *from, const char *to)
{
	return rename_or_replace(vol, from, to, 0);
}

msfs_err_t msfs_replace(msfs_vol_t *vol, const char *src, const char *dst)
{
	return rename_or_replace(vol, src, dst, 1);
}
