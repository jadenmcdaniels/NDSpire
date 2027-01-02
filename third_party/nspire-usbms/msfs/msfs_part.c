/* Written from scratch for NDSpire from the Microsoft FAT32 (fatgen103), Microsoft exFAT, and UEFI GPT specifications. */
#include "msfs_internal.h"

#include <string.h>

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
	/* Nibble-indexed IEEE 802.3 CRC-32 (64 B LUT, 4x faster than bit-by-bit on ARM926). */
	static const uint32_t lut[16] = {
		0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu,
		0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
		0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
		0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu
	};
	for (size_t i = 0; i < len; i++) {
		crc ^= (uint32_t)data[i];
		crc = (crc >> 4) ^ lut[crc & 0x0Fu];
		crc = (crc >> 4) ^ lut[crc & 0x0Fu];
	}
	return crc;
}

static int has_boot_sig(const uint8_t *b)
{
	return msfs_rd16(b + 510) == 0xAA55u;
}

static int is_probe_miss(msfs_err_t rc)
{
	return rc == MSFS_ERR_NO_FS || rc == MSFS_ERR_CORRUPT;
}

static void reset_fs_fields(msfs_vol_t *vol)
{
	uint8_t sshift = vol->sector_shift;
	uint32_t ssize = vol->sector_size;
	memset(&vol->mounted, 0, offsetof(msfs_vol_t, win_lba) - offsetof(msfs_vol_t, mounted));
	vol->sector_shift = sshift;
	vol->sector_size = ssize;
	vol->free_clusters = vol->fsinfo_free = 0xFFFFFFFFu;
	vol->alloc_hint = 2u;
}

/* ---- exFAT VBR, Boot Checksum, Root System Entries & Up-case Verification ---- */

static MSFS_NOINLINE msfs_err_t probe_exfat_vbr(msfs_vol_t *vol)
{
	uint64_t part_lba = vol->part_lba;
	uint64_t dev_avail = vol->io.sector_count - part_lba;
	if (dev_avail < 24u)
		return MSFS_ERR_NO_FS;

	const uint8_t *b = vol->win_buf;
	if (!has_boot_sig(b) || memcmp(b, "\xEB\x76\x90""EXFAT   ", 11) != 0)
		return MSFS_ERR_NO_FS;
	for (int i = 11; i < 64; i++)
		if (b[i] != 0)
			return MSFS_ERR_NO_FS;

	uint8_t bps_shift = b[108], spc_shift = b[109], num_fats = b[110];
	if (bps_shift != vol->sector_shift ||
	    spc_shift > (uint8_t)(25u - bps_shift) || (num_fats != 1u && num_fats != 2u))
		return MSFS_ERR_NO_FS;

	/* Allow partition tables recorded slightly shorter than VolumeLength or running
	 * slightly past device EOF; clamp usable clusters strictly inside dev_avail. */
	uint64_t vol_len = msfs_rd64(b + 72);
	if (vol_len < 24u)
		return MSFS_ERR_NO_FS;
	uint32_t fat_off = msfs_rd32(b + 80);
	uint32_t fat_len = msfs_rd32(b + 84);
	uint32_t heap_off = msfs_rd32(b + 88);
	if (fat_off < 24u || fat_len == 0 ||
	    (uint64_t)heap_off < (uint64_t)fat_off + (uint64_t)num_fats * (uint64_t)fat_len ||
	    (uint64_t)heap_off >= dev_avail || (uint64_t)heap_off >= vol_len)
		return MSFS_ERR_NO_FS;
	uint32_t clus_cnt = msfs_rd32(b + 92);
	uint32_t root_clus = msfs_rd32(b + 96);
	if (clus_cnt < 1u || clus_cnt > 0xFFFFFFF5u ||
	    ((uint64_t)fat_len << vol->sector_shift) < (((uint64_t)clus_cnt + 2u) << 2))
		return MSFS_ERR_NO_FS;
	uint64_t usable_sec = (vol_len <= dev_avail) ? vol_len : dev_avail;
	uint64_t max_clus64 = (usable_sec - (uint64_t)heap_off) >> spc_shift;
	if (max_clus64 < 1u)
		return MSFS_ERR_NO_FS;
	if ((uint64_t)clus_cnt > max_clus64)
		clus_cnt = (uint32_t)max_clus64;
	if (root_clus < 2u || (root_clus - 2u) >= clus_cnt)
		return MSFS_ERR_NO_FS;

	uint32_t spc = 1u << spc_shift;
	vol->fs_type = MSFS_TYPE_EXFAT;
	vol->spc_shift = spc_shift;
	vol->sectors_per_cluster = spc;
	vol->cluster_size = spc << vol->sector_shift;
	vol->part_sectors = usable_sec;
	vol->fat_lba = part_lba + fat_off;
	vol->fat_sectors = fat_len;
	vol->num_fats = num_fats;
	vol->active_fat = (num_fats == 2u) ? (uint8_t)(msfs_rd16(b + 106) & 1u) : 0u;
	vol->data_lba = part_lba + heap_off;
	vol->cluster_count = clus_cnt;
	vol->root_cluster = root_clus;

	/* Verify Boot Region Checksum across sectors 0..10 against sector 11. */
	uint32_t boot_csum = 0;
	for (uint32_t s = 0; s <= 10u; s++) {
		msfs_err_t rc = msfs_win_read(vol, part_lba + s);
		if (rc != MSFS_OK)
			return rc;
		for (uint32_t i = 0; i < vol->sector_size; i++) {
			if (s == 0 && (i == 106u || i == 107u || i == 112u))
				continue;
			boot_csum = msfs_exfat_csum32_byte(boot_csum, vol->win_buf[i]);
		}
	}
	msfs_err_t rc = msfs_win_read(vol, part_lba + 11u);
	if (rc != MSFS_OK)
		return rc;
	for (uint32_t off = 0; off < vol->sector_size; off += 4u)
		if (msfs_rd32(vol->win_buf + off) != boot_csum)
			return MSFS_ERR_NO_FS;

	/* Scan root directory for Allocation Bitmap (0x81) and Up-case Table (0x82). */
	int found_bmp = 0, found_bmp_exact = 0, found_upc = 0;
	uint32_t upc_csum = 0;
	msfs_dir_cur_t rcur;
	msfs_dir_cur_init(&rcur, root_clus, 0u, 0u, 0u);
	for (uint32_t idx = 0; idx < 8388608u; idx++) {
		rc = msfs_dir_read_slot(vol, &rcur, idx);
		if (rc != MSFS_OK)
			return (rc == MSFS_ERR_CORRUPT) ? MSFS_ERR_NO_FS : rc;
		if (rcur.at_end)
			break;
		const uint8_t *e = vol->win_buf + rcur.slot_off;
		if (e[0] == 0x00u)
			break;
		if (e[0] == 0x81u) {
			int exact = ((e[1] & 1u) == vol->active_fat);
			if (!found_bmp || (exact && !found_bmp_exact)) {
				vol->bitmap_cluster = msfs_rd32(e + 20);
				vol->bitmap_len = msfs_rd64(e + 24);
				found_bmp = 1;
				found_bmp_exact = exact;
			}
		} else if (e[0] == 0x82u && !found_upc) {
			upc_csum = msfs_rd32(e + 4);
			vol->upcase_cluster = msfs_rd32(e + 20);
			vol->upcase_len = msfs_rd64(e + 24);
			found_upc = 1;
		}
		if (found_bmp_exact && found_upc)
			break;
	}

	if (!found_bmp || !found_upc || vol->bitmap_len < (((uint64_t)vol->cluster_count + 7u) >> 3))
		return MSFS_ERR_NO_FS;

	/* Validate Allocation Bitmap cluster chain and detect contiguity for O(1) lookup. */
	uint64_t bmp_need = msfs_bytes_to_clusters(vol, vol->bitmap_len);
	if (bmp_need == 0 || bmp_need > vol->cluster_count || !msfs_clus_valid(vol, vol->bitmap_cluster))
		return MSFS_ERR_NO_FS;
	uint32_t cur = vol->bitmap_cluster;
	uint8_t bmp_contig = 1u;
	msfs_brent_t brent;
	msfs_brent_init(&brent, cur);
	for (uint64_t step = 1u; step < bmp_need; step++) {
		uint32_t next = 0;
		rc = msfs_fat_get(vol, cur, &next);
		if (rc != MSFS_OK)
			return (rc == MSFS_ERR_CORRUPT) ? MSFS_ERR_NO_FS : rc;
		if (msfs_fat_is_eoc(vol, next) || !msfs_clus_valid(vol, next) || msfs_brent_step(&brent, next))
			return MSFS_ERR_NO_FS;
		if (next != cur + 1u)
			bmp_contig = 0u;
		cur = next;
	}
	vol->bitmap_contiguous = bmp_contig;
	vol->bitmap_cur_cidx = 0u;
	vol->bitmap_cur_clus = vol->bitmap_cluster;

	/* Verify Up-case Table checksum and populate Latin-1 fast cache. */
	rc = msfs_exfat_upcase_scan(vol, 0u, &upc_csum, NULL);
	if (rc != MSFS_OK)
		return rc;

	vol->mounted = 1;
	return MSFS_OK;
}

/* ---- FAT12 / FAT16 / FAT32 VBR & FSInfo Validation ---- */

static MSFS_NOINLINE msfs_err_t probe_fat_vbr(msfs_vol_t *vol)
{
	const uint8_t *b = vol->win_buf;
	if (!has_boot_sig(b) || (b[0] != 0xEBu && b[0] != 0xE9u && b[0] != 0xE8u))
		return MSFS_ERR_NO_FS;

	uint8_t spc = b[13], num_fats = b[16], media = b[21];
	uint16_t rsvd = msfs_rd16(b + 14);
	uint8_t spc_shift = 0;
	while (spc_shift <= 7u && (1u << spc_shift) != spc)
		spc_shift++;
	if (msfs_rd16(b + 11) != vol->sector_size || spc_shift > 7u ||
	    rsvd < 1u || num_fats < 1u || num_fats > 4u ||
	    (media != 0xF0u && media < 0xF8u))
		return MSFS_ERR_NO_FS;

	uint16_t root_ent_cnt = msfs_rd16(b + 17);
	uint16_t fat_sz16 = msfs_rd16(b + 22);
	uint32_t fat_sectors = fat_sz16 ? (uint32_t)fat_sz16 : msfs_rd32(b + 36);
	uint32_t tot_sec = msfs_rd16(b + 19);
	if (tot_sec == 0)
		tot_sec = msfs_rd32(b + 32);
	if (fat_sectors == 0 || tot_sec == 0)
		return MSFS_ERR_NO_FS;

	uint64_t dev_avail = vol->io.sector_count - vol->part_lba;
	uint32_t root_dir_sectors = (((uint32_t)root_ent_cnt << 5) + (vol->sector_size - 1u)) >> vol->sector_shift;
	uint64_t fats_total = (uint64_t)num_fats * (uint64_t)fat_sectors;
	uint64_t data_off = (uint64_t)rsvd + fats_total + root_dir_sectors;
	if (data_off >= tot_sec || data_off >= dev_avail)
		return MSFS_ERR_NO_FS;

	/* FAT12/FAT16/FAT32 classification follows the BPB's declared cluster count;
	 * usable cluster_count is clamped strictly to physical device capacity so
	 * drives with slightly short or overlong partition tables mount safely. */
	uint32_t bpb_clus = (tot_sec - (uint32_t)data_off) >> spc_shift;
	if (bpb_clus < 1u || bpb_clus > 0x0FFFFFF4u)
		return MSFS_ERR_NO_FS;

	uint64_t usable_sec = ((uint64_t)tot_sec <= dev_avail) ? (uint64_t)tot_sec : dev_avail;
	uint32_t clus_cnt = (uint32_t)((usable_sec - data_off) >> spc_shift);
	if (clus_cnt < 1u)
		return MSFS_ERR_NO_FS;
	if (clus_cnt > bpb_clus)
		clus_cnt = bpb_clus;

	msfs_fs_type_t ftype = (bpb_clus < 4085u) ? MSFS_TYPE_FAT12
	                     : (bpb_clus < 65525u ? MSFS_TYPE_FAT16 : MSFS_TYPE_FAT32);

	vol->fat_mirror = 1u;
	uint16_t fsinfo_sec = 0u;
	if (ftype == MSFS_TYPE_FAT32) {
		uint32_t root_clus = msfs_rd32(b + 44);
		if (root_ent_cnt != 0 || fat_sz16 != 0 || msfs_rd16(b + 42) != 0 ||
		    root_clus < 2u || (root_clus - 2u) >= clus_cnt)
			return MSFS_ERR_NO_FS;
		uint16_t ext_flags = msfs_rd16(b + 40);
		if (ext_flags & 0x0080u) {
			vol->fat_mirror = 0u;
			vol->active_fat = (uint8_t)(ext_flags & 0x000Fu);
			if (vol->active_fat >= num_fats)
				return MSFS_ERR_NO_FS;
		}
		vol->root_cluster = root_clus;
		fsinfo_sec = msfs_rd16(b + 48);
	} else if (root_ent_cnt == 0 || fat_sz16 == 0 || root_dir_sectors == 0) {
		return MSFS_ERR_NO_FS;
	}

	uint64_t req_fat = (ftype == MSFS_TYPE_FAT12) ? (uint64_t)(((bpb_clus + 2u) * 3u + 1u) >> 1)
	                 : (((uint64_t)bpb_clus + 2u) << (ftype == MSFS_TYPE_FAT16 ? 1u : 2u));
	if (((uint64_t)fat_sectors << vol->sector_shift) < req_fat)
		return MSFS_ERR_NO_FS;

	uint64_t plba = vol->part_lba;
	vol->fs_type = ftype;
	vol->spc_shift = spc_shift;
	vol->sectors_per_cluster = spc;
	vol->cluster_size = (uint32_t)spc << vol->sector_shift;
	vol->part_sectors = usable_sec;
	vol->fat_lba = plba + rsvd;
	vol->fat_sectors = fat_sectors;
	vol->num_fats = num_fats;
	vol->root_lba = plba + rsvd + fats_total;
	vol->root_sectors = root_dir_sectors;
	vol->root_entries = root_ent_cnt;
	vol->data_lba = plba + data_off;
	vol->cluster_count = clus_cnt;

	if (ftype == MSFS_TYPE_FAT32 && fsinfo_sec >= 1u && fsinfo_sec < rsvd) {
		uint64_t fsi_lba = plba + fsinfo_sec;
		msfs_err_t rc = msfs_win_read(vol, fsi_lba);
		if (rc != MSFS_OK)
			return rc;
		const uint8_t *f = vol->win_buf;
		if (msfs_rd32(f) == 0x41615252u &&
		    msfs_rd32(f + 484) == 0x61417272u &&
		    msfs_rd32(f + 508) == 0xAA550000u) {
			uint8_t nz = 0;
			for (uint32_t i = 4u; i < 484u; i++)
				nz |= f[i];
			for (uint32_t i = 496u; i < 508u; i++)
				nz |= f[i];
			for (uint32_t i = 512u; i < vol->sector_size; i++)
				nz |= f[i];
			vol->fsinfo_valid = nz ? 1u : 2u;
			vol->fsinfo_lba = fsi_lba;
			uint32_t free_cnt = msfs_rd32(f + 488);
			uint32_t nxt_free = msfs_rd32(f + 492);
			vol->free_clusters = (free_cnt <= clus_cnt) ? free_cnt : 0xFFFFFFFFu;
			vol->fsinfo_free = free_cnt;
			vol->alloc_hint = msfs_clus_valid(vol, nxt_free) ? nxt_free : 2u;
		}
	}

	vol->mounted = 1;
	return MSFS_OK;
}

static MSFS_NOINLINE msfs_err_t probe_vbr(msfs_vol_t *vol, uint64_t part_lba, uint64_t part_sectors)
{
	if (part_lba >= vol->io.sector_count)
		return MSFS_ERR_NO_FS;
	uint64_t dev_avail = vol->io.sector_count - part_lba;
	if (dev_avail < 2u || part_sectors < 2u)
		return MSFS_ERR_NO_FS;
	if (part_sectors > dev_avail)
		part_sectors = dev_avail;

	for (int pass = 0; pass < 2; pass++) {
		reset_fs_fields(vol);
		vol->part_lba = part_lba;
		vol->part_sectors = part_sectors;
		msfs_err_t rc = msfs_win_read(vol, part_lba);
		if (rc != MSFS_OK)
			return rc;
		rc = (pass == 0) ? probe_exfat_vbr(vol) : probe_fat_vbr(vol);
		if (rc == MSFS_OK || !is_probe_miss(rc))
			return rc;
	}
	return MSFS_ERR_NO_FS;
}

/* ---- GPT Discovery ---- */

static MSFS_NOINLINE msfs_err_t probe_gpt(msfs_vol_t *vol)
{
	if (!has_boot_sig(vol->win_buf) || vol->io.sector_count < 3u)
		return MSFS_ERR_NO_FS;

	int has_ee = 0;
	for (int i = 0; i < 4; i++) {
		const uint8_t *e = vol->win_buf + 446 + i * 16;
		uint32_t start = msfs_rd32(e + 8);
		if (e[4] == 0xEEu && start >= 1u && (uint64_t)start < vol->io.sector_count) {
			has_ee = 1;
			break;
		}
	}
	if (!has_ee)
		return MSFS_ERR_NO_FS;

	msfs_err_t rc = msfs_win_read(vol, 1u);
	if (rc != MSFS_OK)
		return rc;

	uint8_t *h = vol->win_buf;
	uint32_t hdr_size = msfs_rd32(h + 12);
	if (memcmp(h, "EFI PART", 8) != 0 ||
	    hdr_size < 92u || hdr_size > vol->sector_size || msfs_rd64(h + 24) != 1u)
		return MSFS_ERR_NO_FS;

	uint32_t want_crc = msfs_rd32(h + 16);
	msfs_wr32(h + 16, 0u);
	uint32_t crc = crc32_update(0xFFFFFFFFu, h, hdr_size);
	msfs_wr32(h + 16, want_crc);
	if ((crc ^ 0xFFFFFFFFu) != want_crc)
		return MSFS_ERR_NO_FS;

	uint64_t part_lba = msfs_rd64(h + 72);
	uint32_t num_entries = msfs_rd32(h + 80);
	uint32_t entry_size = msfs_rd32(h + 84);
	uint32_t entries_crc_want = msfs_rd32(h + 88);
	if (num_entries == 0 || num_entries > 2048u ||
	    entry_size < 128u || entry_size > vol->sector_size)
		return MSFS_ERR_NO_FS;

	uint32_t total_bytes = num_entries * entry_size;
	if (total_bytes > 262144u)
		return MSFS_ERR_NO_FS;
	uint32_t arr_sectors = ((total_bytes - 1u) >> vol->sector_shift) + 1u;
	if (part_lba < 2u || part_lba >= vol->io.sector_count ||
	    (uint64_t)arr_sectors > vol->io.sector_count - part_lba)
		return MSFS_ERR_NO_FS;

	/* Batch-read up to 4 KB per I/O call while verifying the partition entry array CRC32. */
	uint32_t max_batch = MSFS_MAX_SECTOR_SIZE >> vol->sector_shift;
	msfs_win_invalidate(vol);
	uint32_t ecrc = 0xFFFFFFFFu;
	uint32_t rem = total_bytes;
	for (uint32_t s = 0; s < arr_sectors; ) {
		uint32_t nsecs = arr_sectors - s;
		if (nsecs > max_batch)
			nsecs = max_batch;
		rc = msfs_raw_read_sectors(vol, part_lba + s, nsecs, vol->win_buf);
		if (rc != MSFS_OK)
			return rc;
		uint32_t chunk = nsecs << vol->sector_shift;
		uint32_t n = (rem < chunk) ? rem : chunk;
		ecrc = crc32_update(ecrc, vol->win_buf, n);
		rem -= n;
		s += nsecs;
	}
	if ((ecrc ^ 0xFFFFFFFFu) != entries_crc_want)
		return MSFS_ERR_NO_FS;

	/* Microsoft Basic Data Partition GUID (UEFI mixed-endian): EBD0A0A2-B9E5-4433-87C0-68B6B72699C7.
	 * Pass 0 prefers Basic Data partitions so macOS/Windows GPT drives with a leading
	 * FAT32 EFI System Partition don't mount the hidden ESP instead of user data.
	 * Pass 1 falls back to any other non-zero partition GUID if no Basic Data matched. */
	static const uint8_t ms_basic_guid[16] = {
		0xA2u, 0xA0u, 0xD0u, 0xEBu, 0xE5u, 0xB9u, 0x33u, 0x44u,
		0x87u, 0xC0u, 0x68u, 0xB6u, 0xB7u, 0x26u, 0x99u, 0xC7u
	};
	uint32_t lim = (num_entries < 1024u) ? num_entries : 1024u;
	for (int pass = 0; pass < 2; pass++) {
		for (uint32_t i = 0; i < lim; i++) {
			uint8_t ent[48];
			uint32_t base_off = i * entry_size;
			for (uint32_t got = 0; got < (uint32_t)sizeof ent; ) {
				uint32_t co = base_off + got;
				uint32_t off = co & (vol->sector_size - 1u);
				rc = msfs_win_read(vol, part_lba + (co >> vol->sector_shift));
				if (rc != MSFS_OK)
					return rc;
				uint32_t take = vol->sector_size - off;
				if (take > (uint32_t)sizeof ent - got)
					take = (uint32_t)sizeof ent - got;
				memcpy(ent + got, vol->win_buf + off, take);
				got += take;
			}
			uint8_t or_all = 0;
			for (int g = 0; g < 16; g++)
				or_all |= ent[g];
			if (!or_all)
				continue;
			int is_basic = (memcmp(ent, ms_basic_guid, 16) == 0);
			if ((pass == 0) != is_basic)
				continue;
			uint64_t first_lba = msfs_rd64(ent + 32);
			uint64_t last_lba = msfs_rd64(ent + 40);
			if (first_lba == 0 || last_lba < first_lba || first_lba >= vol->io.sector_count)
				continue;
			uint64_t dev_avail = vol->io.sector_count - first_lba;
			uint64_t psec = (last_lba >= vol->io.sector_count) ? dev_avail : ((last_lba - first_lba) + 1u);
			rc = probe_vbr(vol, first_lba, psec);
			if (rc == MSFS_OK || !is_probe_miss(rc))
				return rc;
		}
	}
	return MSFS_ERR_NO_FS;
}

/* ---- Standard MBR + EBR Discovery ---- */

static MSFS_NOINLINE msfs_err_t probe_ebr_chain(msfs_vol_t *vol, uint64_t ext_base, uint64_t ext_len)
{
	uint64_t seen[16];
	int seen_cnt = 0;
	uint64_t cur_ebr = ext_base;

	for (int step = 0; step < 16 && cur_ebr < vol->io.sector_count; step++) {
		for (int j = 0; j < seen_cnt; j++)
			if (seen[j] == cur_ebr)
				return MSFS_ERR_NO_FS;
		seen[seen_cnt++] = cur_ebr;

		msfs_err_t rc = msfs_win_read(vol, cur_ebr);
		if (rc != MSFS_OK)
			return rc;
		if (!has_boot_sig(vol->win_buf))
			break;

		uint8_t eb[32];
		memcpy(eb, vol->win_buf + 446, 32);

		uint32_t rel0 = msfs_rd32(eb + 8);
		uint32_t cnt0 = msfs_rd32(eb + 12);
		if (eb[4] != 0 && rel0 != 0 && cnt0 != 0) {
			uint64_t log_lba = 0;
			if (msfs_add_u64(cur_ebr, rel0, &log_lba) && log_lba < vol->io.sector_count) {
				uint64_t dev_avail = vol->io.sector_count - log_lba;
				uint64_t psec = ((uint64_t)cnt0 > dev_avail) ? dev_avail : (uint64_t)cnt0;
				rc = probe_vbr(vol, log_lba, psec);
				if (rc == MSFS_OK || !is_probe_miss(rc))
					return rc;
			}
		}

		uint32_t rel1 = msfs_rd32(eb + 24);
		uint32_t cnt1 = msfs_rd32(eb + 28);
		uint64_t next_ebr = 0;
		if (eb[20] == 0 || rel1 == 0 || cnt1 == 0 ||
		    !msfs_add_u64(ext_base, rel1, &next_ebr) ||
		    next_ebr < ext_base || next_ebr - ext_base >= ext_len)
			break;
		cur_ebr = next_ebr;
	}
	return MSFS_ERR_NO_FS;
}

/* ---- Top-level Partition & Volume Discovery ---- */

msfs_err_t msfs_part_mount(msfs_vol_t *vol)
{
	msfs_err_t rc = msfs_win_read(vol, 0u);
	if (rc != MSFS_OK)
		return rc;

	/* Step 1: Protective MBR / UEFI GPT */
	rc = probe_gpt(vol);
	if (rc == MSFS_OK || !is_probe_miss(rc))
		return rc;

	/* Step 2: Superfloppy VBR at LBA 0 */
	rc = probe_vbr(vol, 0u, vol->io.sector_count);
	if (rc == MSFS_OK || !is_probe_miss(rc))
		return rc;

	/* Step 3: Standard MBR + EBR chain (pass 0 skips 0xEF EFI System Partition; pass 1 fallback). */
	rc = msfs_win_read(vol, 0u);
	if (rc != MSFS_OK)
		return rc;
	if (has_boot_sig(vol->win_buf)) {
		uint8_t parts[64];
		memcpy(parts, vol->win_buf + 446, 64);
		for (int pass = 0; pass < 2; pass++) {
			for (int i = 0; i < 4; i++) {
				const uint8_t *e = parts + i * 16;
				uint8_t ptype = e[4];
				uint32_t start = msfs_rd32(e + 8);
				uint32_t count = msfs_rd32(e + 12);
				if (ptype == 0 || ptype == 0xEEu || start == 0 || count == 0 ||
				    (uint64_t)start >= vol->io.sector_count)
					continue;
				if ((pass == 0) == (ptype == 0xEFu))
					continue;
				uint64_t dev_avail = vol->io.sector_count - (uint64_t)start;
				uint64_t psec = ((uint64_t)count > dev_avail) ? dev_avail : (uint64_t)count;
				rc = (ptype == 0x05u || ptype == 0x0Fu)
				     ? probe_ebr_chain(vol, start, psec)
				     : probe_vbr(vol, start, psec);
				if (rc == MSFS_OK || !is_probe_miss(rc))
					return rc;
			}
		}
	}

	reset_fs_fields(vol);
	return MSFS_ERR_NO_FS;
}
