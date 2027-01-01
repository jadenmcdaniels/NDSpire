/* Written from scratch for NDSpire from the Microsoft FAT32 (fatgen103), Microsoft exFAT, and UEFI GPT specifications. */
#include "msfs_internal.h"

#include <string.h>

/* ---- Path splitting ---- */

int msfs_path_next_comp(const char **p, const char **start, size_t *len,
                        int *is_last, int *trailing_slash)
{
	const char *s = *p;
	while (*s == '/')
		s++;
	if (*s == '\0') {
		*p = s;
		return 0;
	}
	const char *c0 = s;
	while (*s != '\0' && *s != '/')
		s++;
	size_t clen = (size_t)(s - c0);
	int saw_slash = 0;
	while (*s == '/') {
		saw_slash = 1;
		s++;
	}
	*p = s;
	*start = c0;
	*len = clen;
	*is_last = (*s == '\0');
	*trailing_slash = (*s == '\0') ? saw_slash : 0;
	return 1;
}

/* ---- UTF-8 <-> UTF-16LE ---- */

msfs_err_t msfs_utf8_to_u16_name(const char *s, size_t slen, uint16_t *out,
                                 size_t *out_len, int for_create)
{
	if (!s || slen == 0)
		return MSFS_ERR_INVALID_NAME;
	if ((slen == 1 && s[0] == '.') || (slen == 2 && s[0] == '.' && s[1] == '.'))
		return MSFS_ERR_INVALID_NAME;

	size_t i = 0;
	size_t n = 0;
	while (i < slen) {
		uint8_t b0 = (uint8_t)s[i++];
		uint32_t cp = b0;
		if (b0 >= 0x80u) {
			uint32_t extra = 0, min_cp = 0;
			if ((b0 & 0xE0u) == 0xC0u) {
				cp = b0 & 0x1Fu;
				extra = 1u;
				min_cp = 0x80u;
			} else if ((b0 & 0xF0u) == 0xE0u) {
				cp = b0 & 0x0Fu;
				extra = 2u;
				min_cp = 0x800u;
			} else if ((b0 & 0xF8u) == 0xF0u) {
				cp = b0 & 0x07u;
				extra = 3u;
				min_cp = 0x10000u;
			} else {
				return MSFS_ERR_INVALID_NAME;
			}
			if (i + extra > slen)
				return MSFS_ERR_INVALID_NAME;
			while (extra--) {
				uint8_t bx = (uint8_t)s[i++];
				if ((bx & 0xC0u) != 0x80u)
					return MSFS_ERR_INVALID_NAME;
				cp = (cp << 6) | (uint32_t)(bx & 0x3Fu);
			}
			if (cp < min_cp || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu))
				return MSFS_ERR_INVALID_NAME;
		}

		if (cp < 0x20u || (cp < 0x80u && strchr("<>:\"/\\|?*", (int)cp) != NULL))
			return MSFS_ERR_INVALID_NAME;

		if (cp <= 0xFFFFu) {
			if (n >= 255u)
				return MSFS_ERR_INVALID_NAME;
			out[n++] = (uint16_t)cp;
		} else {
			if (n + 2u > 255u)
				return MSFS_ERR_INVALID_NAME;
			uint32_t v = cp - 0x10000u;
			out[n++] = (uint16_t)(0xD800u + (v >> 10));
			out[n++] = (uint16_t)(0xDC00u + (v & 0x3FFu));
		}
	}

	if (n == 0 || (for_create && (out[n - 1u] == '.' || out[n - 1u] == ' ')))
		return MSFS_ERR_INVALID_NAME;

	*out_len = n;
	return MSFS_OK;
}

size_t msfs_u16_to_utf8(const uint16_t *u16, size_t u16_len, char *out, size_t out_cap)
{
	if (!out || out_cap == 0)
		return 0;
	size_t pos = 0;
	size_t max_bytes = out_cap - 1u;
	for (size_t i = 0; i < u16_len; i++) {
		uint32_t cp = u16[i];
		if (cp >= 0xD800u && cp <= 0xDBFFu) {
			if (i + 1u < u16_len && u16[i + 1u] >= 0xDC00u && u16[i + 1u] <= 0xDFFFu) {
				cp = 0x10000u + (((cp - 0xD800u) << 10) | ((uint32_t)u16[i + 1u] - 0xDC00u));
				i++;
			} else {
				cp = 0xFFFDu;
			}
		} else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
			cp = 0xFFFDu;
		}

		uint8_t tmp[4];
		size_t need = (cp < 0x80u) ? 1u : (cp < 0x800u ? 2u : (cp < 0x10000u ? 3u : 4u));
		if (pos + need > max_bytes)
			break;
		if (need == 1u) {
			tmp[0] = (uint8_t)cp;
		} else {
			for (size_t k = need - 1u; k > 0; k--) {
				tmp[k] = (uint8_t)(0x80u | (cp & 0x3Fu));
				cp >>= 6;
			}
			tmp[0] = (uint8_t)((0xF00u >> need) | cp);
		}
		memcpy(out + pos, tmp, need);
		pos += need;
	}
	out[pos] = '\0';
	return pos;
}

/* ---- Compact algorithmic BMP case folding for FAT LFN ---- */

uint16_t msfs_fat_upcase(uint16_t c)
{
	if (c >= 'a' && c <= 'z')
		return (uint16_t)(c - 0x20u);
	if (c < 0x00B5u)
		return c;
	if (c == 0x00FFu)
		return 0x0178u;
	if (c == 0x00B5u)
		return 0x039Cu;
	if (c == 0x017Fu)
		return 0x0053u;

	/* mode: 0 = all, 1 = odd only, 2 = even only */
	static const struct {
		uint16_t lo;
		uint16_t hi;
		int8_t   delta;
		uint8_t  mode;
	} rules[] = {
		{ 0x00E0u, 0x00F6u, -0x20, 0 },
		{ 0x00F8u, 0x00FEu, -0x20, 0 },
		{ 0x0101u, 0x012Fu, -1,    1 },
		{ 0x0133u, 0x0137u, -1,    1 },
		{ 0x013Au, 0x0148u, -1,    2 },
		{ 0x014Bu, 0x0177u, -1,    1 },
		{ 0x017Au, 0x017Eu, -1,    2 },
		{ 0x01CEu, 0x01DCu, -1,    2 },
		{ 0x01DFu, 0x01EFu, -1,    1 },
		{ 0x01F5u, 0x01F5u, -1,    0 },
		{ 0x01F9u, 0x021Fu, -1,    1 },
		{ 0x0223u, 0x0233u, -1,    1 },
		{ 0x03ACu, 0x03ACu, -0x26, 0 },
		{ 0x03ADu, 0x03AFu, -0x25, 0 },
		{ 0x03B1u, 0x03C1u, -0x20, 0 },
		{ 0x03C2u, 0x03C2u, -0x1F, 0 },
		{ 0x03C3u, 0x03CBu, -0x20, 0 },
		{ 0x03CCu, 0x03CCu, -0x40, 0 },
		{ 0x03CDu, 0x03CEu, -0x3F, 0 },
		{ 0x0430u, 0x044Fu, -0x20, 0 },
		{ 0x0450u, 0x045Fu, -0x50, 0 },
		{ 0x0461u, 0x0481u, -1,    1 },
		{ 0x048Bu, 0x04BFu, -1,    1 },
		{ 0x04C2u, 0x04CEu, -1,    2 },
		{ 0x04D1u, 0x04FFu, -1,    1 },
		{ 0x0561u, 0x0586u, -0x30, 0 },
		{ 0xFF41u, 0xFF5Au, -0x20, 0 }
	};

	for (size_t i = 0; i < sizeof(rules) / sizeof(rules[0]); i++) {
		if (c < rules[i].lo)
			break;
		if (c <= rules[i].hi) {
			uint8_t m = rules[i].mode;
			if (m == 0 || (m == 1 && (c & 1u)) || (m == 2 && !(c & 1u)))
				return (uint16_t)((int32_t)c + (int32_t)rules[i].delta);
			return c;
		}
	}
	return c;
}

int msfs_fat_u16_casecmp(const uint16_t *a, size_t alen, const uint16_t *b, size_t blen)
{
	if (alen != blen)
		return 0;
	for (size_t i = 0; i < alen; i++) {
		if (a[i] != b[i] && msfs_fat_upcase(a[i]) != msfs_fat_upcase(b[i]))
			return 0;
	}
	return 1;
}

/* ---- FAT 8.3 & VFAT LFN helpers ---- */

static int is_legal_83_upper_char(uint16_t c)
{
	if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
		return 1;
	return (c < 0x80u && c != 0 && strchr("$%'-_@~`!(){}^#&", (int)c) != NULL);
}

uint8_t msfs_fat_lfn_checksum(const uint8_t sfn11[11])
{
	uint8_t sum = 0;
	for (int i = 0; i < 11; i++)
		sum = (uint8_t)(((sum & 1u) ? 0x80u : 0u) + (sum >> 1) + sfn11[i]);
	return sum;
}

static int encode_83_part(const uint16_t *src, size_t len, uint8_t *dst, int *out_lo)
{
	int has_lo = 0, has_hi = 0;
	for (size_t i = 0; i < len; i++) {
		uint16_t c = src[i];
		if (c >= 'a' && c <= 'z') {
			has_lo = 1;
			dst[i] = (uint8_t)(c - 0x20u);
		} else if (c >= 'A' && c <= 'Z') {
			has_hi = 1;
			dst[i] = (uint8_t)c;
		} else if (is_legal_83_upper_char(c)) {
			dst[i] = (uint8_t)c;
		} else {
			return 0;
		}
	}
	if (has_lo && has_hi)
		return 0;
	*out_lo = has_lo;
	return 1;
}

int msfs_fat_try_83(const uint16_t *u16, size_t len, uint8_t sfn11[11], uint8_t *ntres)
{
	if (len == 0 || len > 12u || u16[0] == '.' || u16[len - 1u] == '.')
		return 0;

	size_t dot = len;
	for (size_t i = 0; i < len; i++) {
		if (u16[i] == '.') {
			if (dot != len)
				return 0;
			dot = i;
		}
	}

	size_t base_len = dot;
	size_t ext_len = (dot < len) ? (len - dot - 1u) : 0u;
	if (base_len == 0 || base_len > 8u || ext_len > 3u || (dot < len && ext_len == 0))
		return 0;

	uint8_t tmp[11];
	memset(tmp, ' ', 11);
	int base_lo = 0, ext_lo = 0;
	if (!encode_83_part(u16, base_len, tmp, &base_lo) ||
	    !encode_83_part(u16 + dot + 1u, ext_len, tmp + 8u, &ext_lo))
		return 0;

	memcpy(sfn11, tmp, 11);
	*ntres = (uint8_t)((base_lo ? 0x08u : 0u) | (ext_lo ? 0x10u : 0u));
	return 1;
}

static size_t sanitize_83_part(const uint16_t *src, size_t start, size_t end,
                               uint8_t *dst, size_t max_len)
{
	size_t n = 0;
	for (size_t i = start; i < end && n < max_len; i++) {
		uint16_t c = src[i];
		if (c == ' ' || c == '.')
			continue;
		if (c >= 'a' && c <= 'z')
			c = (uint16_t)(c - 0x20u);
		dst[n++] = is_legal_83_upper_char(c) ? (uint8_t)c : (uint8_t)'_';
	}
	return n;
}

void msfs_fat_make_alias(const uint16_t *u16, size_t len, uint32_t tail_num, uint8_t sfn11[11])
{
	int seen_valid = 0;
	size_t dot = len;
	for (size_t i = 0; i < len; i++) {
		if (u16[i] == '.' && seen_valid)
			dot = i;
		else if (u16[i] != '.' && u16[i] != ' ')
			seen_valid = 1;
	}

	uint8_t base[8];
	size_t blen = sanitize_83_part(u16, 0, dot, base, 8u);
	if (blen == 0) {
		base[0] = '_';
		blen = 1;
	}

	uint8_t ext[3];
	size_t elen = (dot < len) ? sanitize_83_part(u16, dot + 1u, len, ext, 3u) : 0u;

	uint8_t tail[8];
	size_t tp = sizeof tail;
	uint32_t v = tail_num ? tail_num : 1u;
	while (v > 0 && tp > 1u) {
		tail[--tp] = (uint8_t)('0' + (v % 10u));
		v /= 10u;
	}
	tail[--tp] = '~';
	size_t tlen = sizeof tail - tp;
	size_t keep = (tlen < 8u) ? (8u - tlen) : 0u;
	if (keep > blen)
		keep = blen;

	memset(sfn11, ' ', 11);
	memcpy(sfn11, base, keep);
	memcpy(sfn11 + keep, tail + tp, tlen);
	memcpy(sfn11 + 8u, ext, elen);
}

size_t msfs_fat_decode_83(const uint8_t sfn11[11], uint8_t ntres, uint16_t out[13])
{
	size_t n = 0;
	for (int part = 0; part < 2; part++) {
		size_t off = part ? 8u : 0u;
		size_t len = part ? 3u : 8u;
		uint8_t mask = part ? 0x10u : 0x08u;
		while (len > 0 && sfn11[off + len - 1u] == ' ')
			len--;
		if (part && len > 0)
			out[n++] = '.';
		for (size_t i = 0; i < len; i++) {
			uint8_t b = (!part && i == 0 && sfn11[0] == 0x05u) ? 0xE5u : sfn11[off + i];
			if ((ntres & mask) && b >= 'A' && b <= 'Z')
				b = (uint8_t)(b + 0x20u);
			out[n++] = (uint16_t)b;
		}
	}
	return n;
}

/* ---- Unified exFAT Up-case Table Scanner (mount verification + runtime >= U+0100 lookup) ---- */

msfs_err_t msfs_exfat_upcase_scan(msfs_vol_t *vol, uint16_t target_cp,
                                  const uint32_t *verify_csum, uint16_t *out_up)
{
	msfs_err_t cerr = verify_csum ? MSFS_ERR_NO_FS : MSFS_ERR_CORRUPT;
	if (!msfs_clus_valid(vol, vol->upcase_cluster) ||
	    vol->upcase_len < 2u || (vol->upcase_len & 1u) != 0 || vol->upcase_len > 131072u)
		return cerr;

	if (verify_csum) {
		for (uint32_t i = 0; i < 256u; i++)
			vol->upcase_latin1[i] = (uint16_t)i;
	} else if (out_up) {
		*out_up = target_cp;
	}

	uint32_t cur = vol->upcase_cluster;
	uint32_t rem = (uint32_t)vol->upcase_len;
	uint32_t csum = 0, cp = 0, clus_seen = 0;
	int in_skip = 0;
	msfs_brent_t brent;
	msfs_brent_init(&brent, cur);

	while (rem > 0) {
		uint64_t base_lba = msfs_clus_to_lba(vol, cur);
		for (uint32_t s = 0; s < vol->sectors_per_cluster && rem > 0; s++) {
			msfs_err_t rc = msfs_win_read(vol, base_lba + s);
			if (rc != MSFS_OK)
				return rc;
			uint32_t n = (vol->sector_size < rem) ? vol->sector_size : rem;
			for (uint32_t off = 0; off < n; off += 2u) {
				uint16_t w = msfs_rd16(vol->win_buf + off);
				csum = msfs_exfat_csum32_byte(csum, (uint8_t)w);
				csum = msfs_exfat_csum32_byte(csum, (uint8_t)(w >> 8));
				if (in_skip) {
					in_skip = 0;
					cp += w;
				} else if (w == 0xFFFFu) {
					in_skip = 1;
				} else {
					if (verify_csum) {
						if (cp < 256u)
							vol->upcase_latin1[cp] = w;
					} else if (cp == target_cp) {
						if (out_up)
							*out_up = w;
						return MSFS_OK;
					}
					cp++;
				}
				if (!verify_csum && cp > target_cp)
					return MSFS_OK;
			}
			rem -= n;
		}
		if (rem == 0)
			break;
		if (++clus_seen >= vol->cluster_count)
			return cerr;
		int eoc = 0;
		msfs_err_t rc = msfs_chain_advance(vol, &cur, &brent, 1u, &eoc);
		if (rc != MSFS_OK)
			return (rc == MSFS_ERR_CORRUPT) ? cerr : rc;
		if (eoc)
			return verify_csum ? MSFS_ERR_NO_FS : MSFS_OK;
	}

	return (verify_csum && csum != *verify_csum) ? MSFS_ERR_NO_FS : MSFS_OK;
}

static msfs_err_t exfat_upcase_char(msfs_vol_t *vol, uint16_t c, uint16_t *out)
{
	if (c < 256u) {
		*out = vol->upcase_latin1[c];
		return MSFS_OK;
	}
	return msfs_exfat_upcase_scan(vol, c, NULL, out);
}

msfs_err_t msfs_exfat_name_hash(msfs_vol_t *vol, const uint16_t *u16, size_t len, uint16_t *out_hash)
{
	uint16_t hash = 0;
	for (size_t i = 0; i < len; i++) {
		uint16_t up = u16[i];
		msfs_err_t rc = exfat_upcase_char(vol, u16[i], &up);
		if (rc != MSFS_OK)
			return rc;
		hash = msfs_exfat_csum16_byte(hash, (uint8_t)(up & 0xFFu));
		hash = msfs_exfat_csum16_byte(hash, (uint8_t)(up >> 8));
	}
	*out_hash = hash;
	return MSFS_OK;
}

msfs_err_t msfs_exfat_u16_casecmp(msfs_vol_t *vol, const uint16_t *a, size_t alen,
                                  const uint16_t *b, size_t blen, int *out_eq)
{
	if (alen != blen) {
		*out_eq = 0;
		return MSFS_OK;
	}
	for (size_t i = 0; i < alen; i++) {
		if (a[i] == b[i])
			continue;
		uint16_t ua = a[i], ub = b[i];
		msfs_err_t rc = exfat_upcase_char(vol, a[i], &ua);
		if (rc != MSFS_OK)
			return rc;
		rc = exfat_upcase_char(vol, b[i], &ub);
		if (rc != MSFS_OK)
			return rc;
		if (ua != ub) {
			*out_eq = 0;
			return MSFS_OK;
		}
	}
	*out_eq = 1;
	return MSFS_OK;
}

/* ---- Compact 32-bit Gregorian calendar timestamps (years 1980..2107) ---- */

#define MSFS_UNIX_MIN     315532800ull   /* 1980-01-01 00:00:00 UTC */
#define MSFS_UNIX_MAX     4354819199ull  /* 2107-12-31 23:59:59 UTC */
#define MSFS_UNIX_DEFAULT 1735689600ull  /* 2025-01-01 00:00:00 UTC */

static int is_leap_dos_year(uint32_t y)
{
	return ((y & 3u) == 0 && y != 2100u);
}

static uint32_t days_in_month(uint32_t y, uint32_t m)
{
	static const uint8_t dim[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	if (m < 1u || m > 12u)
		return 0;
	return (m == 2u && is_leap_dos_year(y)) ? 29u : (uint32_t)dim[m - 1u];
}

void msfs_unix_to_time(uint64_t unix_sec, msfs_time_t *out)
{
	if (unix_sec < MSFS_UNIX_MIN || unix_sec > MSFS_UNIX_MAX)
		unix_sec = MSFS_UNIX_DEFAULT;

	uint32_t t = (uint32_t)(unix_sec - MSFS_UNIX_MIN);
	uint32_t sec = t % 60u; t /= 60u;
	uint32_t min = t % 60u; t /= 60u;
	uint32_t hour = t % 24u;
	uint32_t days = t / 24u;

	uint32_t year = 1980u;
	for (;;) {
		uint32_t diy = is_leap_dos_year(year) ? 366u : 365u;
		if (days < diy)
			break;
		days -= diy;
		year++;
	}

	uint32_t month = 1u;
	for (;;) {
		uint32_t dim = days_in_month(year, month);
		if (days < dim)
			break;
		days -= dim;
		month++;
	}

	out->dos_date = (uint16_t)(((year - 1980u) << 9) | (month << 5) | (days + 1u));
	out->dos_time = (uint16_t)((hour << 11) | (min << 5) | (sec >> 1));
	out->tenth = (uint8_t)((sec & 1u) * 100u);
	out->exfat_ts = ((uint32_t)out->dos_date << 16) | (uint32_t)out->dos_time;
}

uint32_t msfs_dos_to_unix(uint16_t dos_date, uint16_t dos_time)
{
	if (dos_date == 0)
		return 0;
	uint32_t year = 1980u + (uint32_t)((dos_date >> 9) & 0x7Fu);
	uint32_t month = (uint32_t)((dos_date >> 5) & 0x0Fu);
	uint32_t day = (uint32_t)(dos_date & 0x1Fu);
	uint32_t hour = (uint32_t)((dos_time >> 11) & 0x1Fu);
	uint32_t min = (uint32_t)((dos_time >> 5) & 0x3Fu);
	uint32_t sec2 = (uint32_t)(dos_time & 0x1Fu);

	uint32_t dim = days_in_month(year, month);
	if (dim == 0 || day < 1u || day > dim || hour > 23u || min > 59u || sec2 > 29u)
		return 0;

	uint32_t days = 3652u; /* 1970-01-01 .. 1979-12-31 */
	for (uint32_t y = 1980u; y < year; y++)
		days += is_leap_dos_year(y) ? 366u : 365u;
	for (uint32_t m = 1u; m < month; m++)
		days += days_in_month(year, m);
	days += day - 1u;

	uint64_t secs = (uint64_t)days * 86400ull +
	                (uint64_t)hour * 3600ull +
	                (uint64_t)min * 60ull +
	                (uint64_t)sec2 * 2ull;
	return (secs > 0xFFFFFFFFull) ? 0xFFFFFFFFu : (uint32_t)secs;
}
