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

static int is_illegal_ascii_name_char(uint32_t cp)
{
	/* Control chars 0x00..0x1F plus: " * / : < > ? \ | */
	static const uint32_t bad[4] = {
		0xFFFFFFFFu,
		(1u << 2) | (1u << 10) | (1u << 15) | (1u << 26) | (1u << 28) | (1u << 30) | (1u << 31),
		(1u << 28),
		(1u << 28)
	};
	return cp < 128u && ((bad[cp >> 5] >> (cp & 31u)) & 1u) != 0u;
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

		if (is_illegal_ascii_name_char(cp))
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

/* ---- Complete Unicode BMP simple uppercase mapping for FAT LFN ---- */

uint16_t msfs_fat_upcase(uint16_t c)
{
	if (c < 0x80u)
		return (c >= 'a' && c <= 'z') ? (uint16_t)(c - 0x20u) : c;

	/* Sorted non-overlapping ranges covering all contiguous and stride-2 BMP case pairs
	 * (mode: 0 = all, 1 = odd codepoints only, 2 = even codepoints only; delta is mod 2^16). */
	static const struct {
		uint16_t lo;
		uint16_t hi;
		uint16_t delta;
		uint8_t  mode;
	} rules[] = {
		{ 0x00E0u, 0x00F6u, 0xFFE0u, 0u }, { 0x00F8u, 0x00FEu, 0xFFE0u, 0u },
		{ 0x0101u, 0x012Fu, 0xFFFFu, 1u }, { 0x0133u, 0x0137u, 0xFFFFu, 1u },
		{ 0x013Au, 0x0148u, 0xFFFFu, 2u }, { 0x014Bu, 0x0177u, 0xFFFFu, 1u },
		{ 0x017Au, 0x017Eu, 0xFFFFu, 2u }, { 0x0183u, 0x0185u, 0xFFFFu, 1u },
		{ 0x01A1u, 0x01A5u, 0xFFFFu, 1u }, { 0x01B4u, 0x01B6u, 0xFFFFu, 2u },
		{ 0x01CEu, 0x01DCu, 0xFFFFu, 2u }, { 0x01DFu, 0x01EFu, 0xFFFFu, 1u },
		{ 0x01F9u, 0x021Fu, 0xFFFFu, 1u }, { 0x0223u, 0x0233u, 0xFFFFu, 1u },
		{ 0x023Fu, 0x0240u, 0x2A3Fu, 0u }, { 0x0247u, 0x024Fu, 0xFFFFu, 1u },
		{ 0x0256u, 0x0257u, 0xFF33u, 0u }, { 0x028Au, 0x028Bu, 0xFF27u, 0u },
		{ 0x0371u, 0x0373u, 0xFFFFu, 1u }, { 0x037Bu, 0x037Du, 0x0082u, 0u },
		{ 0x03ADu, 0x03AFu, 0xFFDBu, 0u }, { 0x03B1u, 0x03C1u, 0xFFE0u, 0u },
		{ 0x03C3u, 0x03CBu, 0xFFE0u, 0u }, { 0x03CDu, 0x03CEu, 0xFFC1u, 0u },
		{ 0x03D9u, 0x03EFu, 0xFFFFu, 1u }, { 0x0430u, 0x044Fu, 0xFFE0u, 0u },
		{ 0x0450u, 0x045Fu, 0xFFB0u, 0u }, { 0x0461u, 0x0481u, 0xFFFFu, 1u },
		{ 0x048Bu, 0x04BFu, 0xFFFFu, 1u }, { 0x04C2u, 0x04CEu, 0xFFFFu, 2u },
		{ 0x04D1u, 0x052Fu, 0xFFFFu, 1u }, { 0x0561u, 0x0586u, 0xFFD0u, 0u },
		{ 0x10D0u, 0x10FAu, 0x0BC0u, 0u }, { 0x10FDu, 0x10FFu, 0x0BC0u, 0u },
		{ 0x13F8u, 0x13FDu, 0xFFF8u, 0u }, { 0x1C83u, 0x1C84u, 0xE79Eu, 0u },
		{ 0x1E01u, 0x1E95u, 0xFFFFu, 1u }, { 0x1EA1u, 0x1EFFu, 0xFFFFu, 1u },
		{ 0x1F00u, 0x1F07u, 0x0008u, 0u }, { 0x1F10u, 0x1F15u, 0x0008u, 0u },
		{ 0x1F20u, 0x1F27u, 0x0008u, 0u }, { 0x1F30u, 0x1F37u, 0x0008u, 0u },
		{ 0x1F40u, 0x1F45u, 0x0008u, 0u }, { 0x1F51u, 0x1F57u, 0x0008u, 1u },
		{ 0x1F60u, 0x1F67u, 0x0008u, 0u }, { 0x1F70u, 0x1F71u, 0x004Au, 0u },
		{ 0x1F72u, 0x1F75u, 0x0056u, 0u }, { 0x1F76u, 0x1F77u, 0x0064u, 0u },
		{ 0x1F78u, 0x1F79u, 0x0080u, 0u }, { 0x1F7Au, 0x1F7Bu, 0x0070u, 0u },
		{ 0x1F7Cu, 0x1F7Du, 0x007Eu, 0u }, { 0x1FB0u, 0x1FB1u, 0x0008u, 0u },
		{ 0x1FD0u, 0x1FD1u, 0x0008u, 0u }, { 0x1FE0u, 0x1FE1u, 0x0008u, 0u },
		{ 0x2170u, 0x217Fu, 0xFFF0u, 0u }, { 0x24D0u, 0x24E9u, 0xFFE6u, 0u },
		{ 0x2C30u, 0x2C5Fu, 0xFFD0u, 0u }, { 0x2C68u, 0x2C6Cu, 0xFFFFu, 2u },
		{ 0x2C81u, 0x2CE3u, 0xFFFFu, 1u }, { 0x2CECu, 0x2CEEu, 0xFFFFu, 2u },
		{ 0x2D00u, 0x2D25u, 0xE3A0u, 0u }, { 0xA641u, 0xA66Du, 0xFFFFu, 1u },
		{ 0xA681u, 0xA69Bu, 0xFFFFu, 1u }, { 0xA723u, 0xA72Fu, 0xFFFFu, 1u },
		{ 0xA733u, 0xA76Fu, 0xFFFFu, 1u }, { 0xA77Au, 0xA77Cu, 0xFFFFu, 2u },
		{ 0xA77Fu, 0xA787u, 0xFFFFu, 1u }, { 0xA791u, 0xA793u, 0xFFFFu, 1u },
		{ 0xA797u, 0xA7A9u, 0xFFFFu, 1u }, { 0xA7B5u, 0xA7C3u, 0xFFFFu, 1u },
		{ 0xA7C8u, 0xA7CAu, 0xFFFFu, 2u }, { 0xA7D7u, 0xA7DBu, 0xFFFFu, 1u },
		{ 0xAB70u, 0xABBFu, 0x6830u, 0u }, { 0xFF41u, 0xFF5Au, 0xFFE0u, 0u }
	};
	static const struct { uint16_t lo, up; } singles[] = {
		{ 0x00B5u, 0x039Cu }, { 0x00FFu, 0x0178u }, { 0x0131u, 0x0049u }, { 0x017Fu, 0x0053u },
		{ 0x0180u, 0x0243u }, { 0x0188u, 0x0187u }, { 0x018Cu, 0x018Bu }, { 0x0192u, 0x0191u },
		{ 0x0195u, 0x01F6u }, { 0x0199u, 0x0198u }, { 0x019Au, 0x023Du }, { 0x019Bu, 0xA7DCu },
		{ 0x019Eu, 0x0220u }, { 0x01A8u, 0x01A7u }, { 0x01ADu, 0x01ACu }, { 0x01B0u, 0x01AFu },
		{ 0x01B9u, 0x01B8u }, { 0x01BDu, 0x01BCu }, { 0x01BFu, 0x01F7u }, { 0x01C5u, 0x01C4u },
		{ 0x01C6u, 0x01C4u }, { 0x01C8u, 0x01C7u }, { 0x01C9u, 0x01C7u }, { 0x01CBu, 0x01CAu },
		{ 0x01CCu, 0x01CAu }, { 0x01DDu, 0x018Eu }, { 0x01F2u, 0x01F1u }, { 0x01F3u, 0x01F1u },
		{ 0x01F5u, 0x01F4u }, { 0x023Cu, 0x023Bu }, { 0x0242u, 0x0241u }, { 0x0250u, 0x2C6Fu },
		{ 0x0251u, 0x2C6Du }, { 0x0252u, 0x2C70u }, { 0x0253u, 0x0181u }, { 0x0254u, 0x0186u },
		{ 0x0259u, 0x018Fu }, { 0x025Bu, 0x0190u }, { 0x025Cu, 0xA7ABu }, { 0x0260u, 0x0193u },
		{ 0x0261u, 0xA7ACu }, { 0x0263u, 0x0194u }, { 0x0264u, 0xA7CBu }, { 0x0265u, 0xA78Du },
		{ 0x0266u, 0xA7AAu }, { 0x0268u, 0x0197u }, { 0x0269u, 0x0196u }, { 0x026Au, 0xA7AEu },
		{ 0x026Bu, 0x2C62u }, { 0x026Cu, 0xA7ADu }, { 0x026Fu, 0x019Cu }, { 0x0271u, 0x2C6Eu },
		{ 0x0272u, 0x019Du }, { 0x0275u, 0x019Fu }, { 0x027Du, 0x2C64u }, { 0x0280u, 0x01A6u },
		{ 0x0282u, 0xA7C5u }, { 0x0283u, 0x01A9u }, { 0x0287u, 0xA7B1u }, { 0x0288u, 0x01AEu },
		{ 0x0289u, 0x0244u }, { 0x028Cu, 0x0245u }, { 0x0292u, 0x01B7u }, { 0x029Du, 0xA7B2u },
		{ 0x029Eu, 0xA7B0u }, { 0x0345u, 0x0399u }, { 0x0377u, 0x0376u }, { 0x03ACu, 0x0386u },
		{ 0x03C2u, 0x03A3u }, { 0x03CCu, 0x038Cu }, { 0x03D0u, 0x0392u }, { 0x03D1u, 0x0398u },
		{ 0x03D5u, 0x03A6u }, { 0x03D6u, 0x03A0u }, { 0x03D7u, 0x03CFu }, { 0x03F0u, 0x039Au },
		{ 0x03F1u, 0x03A1u }, { 0x03F2u, 0x03F9u }, { 0x03F3u, 0x037Fu }, { 0x03F5u, 0x0395u },
		{ 0x03F8u, 0x03F7u }, { 0x03FBu, 0x03FAu }, { 0x04CFu, 0x04C0u }, { 0x1C80u, 0x0412u },
		{ 0x1C81u, 0x0414u }, { 0x1C82u, 0x041Eu }, { 0x1C85u, 0x0422u }, { 0x1C86u, 0x042Au },
		{ 0x1C87u, 0x0462u }, { 0x1C88u, 0xA64Au }, { 0x1C8Au, 0x1C89u }, { 0x1D79u, 0xA77Du },
		{ 0x1D7Du, 0x2C63u }, { 0x1D8Eu, 0xA7C6u }, { 0x1E9Bu, 0x1E60u }, { 0x1FBEu, 0x0399u },
		{ 0x1FE5u, 0x1FECu }, { 0x214Eu, 0x2132u }, { 0x2184u, 0x2183u }, { 0x2C61u, 0x2C60u },
		{ 0x2C65u, 0x023Au }, { 0x2C66u, 0x023Eu }, { 0x2C73u, 0x2C72u }, { 0x2C76u, 0x2C75u },
		{ 0x2CF3u, 0x2CF2u }, { 0x2D27u, 0x10C7u }, { 0x2D2Du, 0x10CDu }, { 0xA78Cu, 0xA78Bu },
		{ 0xA794u, 0xA7C4u }, { 0xA7CDu, 0xA7CCu }, { 0xA7D1u, 0xA7D0u }, { 0xA7F6u, 0xA7F5u },
		{ 0xAB53u, 0xA7B3u }
	};

	size_t lo = 0, hi = sizeof(rules) / sizeof(rules[0]);
	while (lo < hi) {
		size_t mid = lo + ((hi - lo) >> 1);
		if (c < rules[mid].lo)
			hi = mid;
		else if (c > rules[mid].hi)
			lo = mid + 1u;
		else {
			uint8_t m = rules[mid].mode;
			if (m == 0 || (m == 1 && (c & 1u)) || (m == 2 && !(c & 1u)))
				return (uint16_t)(c + rules[mid].delta);
			return c;
		}
	}

	lo = 0;
	hi = sizeof(singles) / sizeof(singles[0]);
	while (lo < hi) {
		size_t mid = lo + ((hi - lo) >> 1);
		if (c < singles[mid].lo)
			hi = mid;
		else if (c > singles[mid].lo)
			lo = mid + 1u;
		else
			return singles[mid].up;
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
	/* Legal 8.3 uppercase chars in 0x20..0x7F: A-Z, 0-9, ! # $ % & ' ( ) - @ ^ _ ` { } ~ */
	static const uint32_t legal[3] = {
		0x03FF23FAu, /* 0x20..0x3F: ! # $ % & ' ( ) - 0-9 */
		0xC7FFFFFFu, /* 0x40..0x5F: @ A-Z ^ _ */
		0x68000001u  /* 0x60..0x7F: ` { } ~ */
	};
	if (c < 0x20u || c >= 0x80u)
		return 0;
	uint32_t idx = (uint32_t)c - 0x20u;
	return ((legal[idx >> 5] >> (idx & 31u)) & 1u) != 0u;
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
	/* Standard OEM CP437 mapping for 0x80..0xFF -> Unicode BMP (so 8.3-only
	 * entries like POK\x90MON.NDS decode cleanly to POKÉMON.NDS). */
	static const uint16_t cp437_hi[128] = {
		0x00C7u, 0x00FCu, 0x00E9u, 0x00E2u, 0x00E4u, 0x00E0u, 0x00E5u, 0x00E7u,
		0x00EAu, 0x00EBu, 0x00E8u, 0x00EFu, 0x00EEu, 0x00ECu, 0x00C4u, 0x00C5u,
		0x00C9u, 0x00E6u, 0x00C6u, 0x00F4u, 0x00F6u, 0x00F2u, 0x00FBu, 0x00F9u,
		0x00FFu, 0x00D6u, 0x00DCu, 0x00A2u, 0x00A3u, 0x00A5u, 0x20A7u, 0x0192u,
		0x00E1u, 0x00EDu, 0x00F3u, 0x00FAu, 0x00F1u, 0x00D1u, 0x00AAu, 0x00BAu,
		0x00BFu, 0x2310u, 0x00ACu, 0x00BDu, 0x00BCu, 0x00A1u, 0x00ABu, 0x00BBu,
		0x2591u, 0x2592u, 0x2593u, 0x2502u, 0x2524u, 0x2561u, 0x2562u, 0x2556u,
		0x2555u, 0x2563u, 0x2551u, 0x2557u, 0x255Du, 0x255Cu, 0x255Bu, 0x2510u,
		0x2514u, 0x2534u, 0x252Cu, 0x251Cu, 0x2500u, 0x253Cu, 0x255Eu, 0x255Fu,
		0x255Au, 0x2554u, 0x2569u, 0x2566u, 0x2560u, 0x2550u, 0x256Cu, 0x2567u,
		0x2568u, 0x2564u, 0x2565u, 0x2559u, 0x2558u, 0x2552u, 0x2553u, 0x256Bu,
		0x256Au, 0x2518u, 0x250Cu, 0x2588u, 0x2584u, 0x258Cu, 0x2590u, 0x2580u,
		0x03B1u, 0x00DFu, 0x0393u, 0x03C0u, 0x03A3u, 0x03C3u, 0x00B5u, 0x03C4u,
		0x03A6u, 0x0398u, 0x03A9u, 0x03B4u, 0x221Eu, 0x03C6u, 0x03B5u, 0x2229u,
		0x2261u, 0x00B1u, 0x2265u, 0x2264u, 0x2320u, 0x2321u, 0x00F7u, 0x2248u,
		0x00B0u, 0x2219u, 0x00B7u, 0x221Au, 0x207Fu, 0x00B2u, 0x25A0u, 0x00A0u
	};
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
			out[n++] = (b < 0x80u) ? (uint16_t)b : cp437_hi[b - 0x80u];
		}
	}
	return n;
}

/* ---- Unified exFAT Up-case Table Scanner (mount verification + fast >= U+0100 lookup) ---- */

static void upcase_record_skip(msfs_vol_t *vol, uint32_t lo, uint32_t hi)
{
	if (lo < 0x100u)
		lo = 0x100u;
	if (hi <= lo)
		return;
	uint32_t span = hi - lo;
	int worst = 0;
	uint32_t worst_span = vol->upcase_skip_hi[0] - vol->upcase_skip_lo[0];
	for (int i = 1; i < 4; i++) {
		uint32_t s = vol->upcase_skip_hi[i] - vol->upcase_skip_lo[i];
		if (s < worst_span) {
			worst_span = s;
			worst = i;
		}
	}
	if (span > worst_span) {
		vol->upcase_skip_lo[worst] = lo;
		vol->upcase_skip_hi[worst] = hi;
	}
}

static inline uint32_t upcase_cache_slot(uint16_t c)
{
	return ((uint32_t)c ^ ((uint32_t)c >> 4)) & 15u;
}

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
		vol->upcase_contiguous = 1u;
		vol->upcase_max_mapped = 0u;
		memset(vol->upcase_skip_lo, 0, sizeof vol->upcase_skip_lo);
		memset(vol->upcase_skip_hi, 0, sizeof vol->upcase_skip_hi);
		memset(vol->upcase_cache_k, 0, sizeof vol->upcase_cache_k);
		memset(vol->upcase_cache_v, 0, sizeof vol->upcase_cache_v);
	} else if (out_up) {
		*out_up = target_cp;
	}

	uint32_t cur = vol->upcase_cluster;
	uint32_t rem = (uint32_t)vol->upcase_len;
	uint32_t csum = 0, cp = 0, clus_seen = 0;
	uint32_t id_lo = 0, id_hi = 0;
	int in_skip = 0;
	msfs_brent_t brent;
	msfs_brent_init(&brent, cur);

	/* On mount verification, batch-read up to 4 KB per I/O call into win_buf. */
	uint32_t max_batch = MSFS_MAX_SECTOR_SIZE >> vol->sector_shift;
	if (verify_csum) {
		msfs_err_t rc = msfs_win_flush(vol);
		if (rc != MSFS_OK)
			return rc;
		msfs_win_invalidate(vol);
	}

	while (rem > 0) {
		uint64_t base_lba = msfs_clus_to_lba(vol, cur);
		for (uint32_t s = 0; s < vol->sectors_per_cluster && rem > 0; ) {
			uint32_t nsecs = 1u;
			if (verify_csum) {
				uint32_t rem_secs = ((rem - 1u) >> vol->sector_shift) + 1u;
				uint32_t clus_left = vol->sectors_per_cluster - s;
				nsecs = (rem_secs < clus_left) ? rem_secs : clus_left;
				if (nsecs > max_batch)
					nsecs = max_batch;
				msfs_err_t rc = msfs_raw_read_sectors(vol, base_lba + s, nsecs, vol->win_buf);
				if (rc != MSFS_OK)
					return rc;
			} else {
				msfs_err_t rc = msfs_win_read(vol, base_lba + s);
				if (rc != MSFS_OK)
					return rc;
			}

			uint32_t chunk_bytes = nsecs << vol->sector_shift;
			uint32_t n = (chunk_bytes < rem) ? chunk_bytes : rem;
			for (uint32_t off = 0; off < n; off += 2u) {
				uint16_t w = msfs_rd16(vol->win_buf + off);
				if (verify_csum) {
					csum = msfs_exfat_csum32_byte(csum, (uint8_t)w);
					csum = msfs_exfat_csum32_byte(csum, (uint8_t)(w >> 8));
					if (in_skip) {
						in_skip = 0;
						if (id_hi == cp)
							id_hi = cp + w;
						else {
							upcase_record_skip(vol, id_lo, id_hi);
							id_lo = cp;
							id_hi = cp + w;
						}
						cp += w;
					} else if (w == 0xFFFFu) {
						in_skip = 1;
					} else {
						if (cp < 256u) {
							vol->upcase_latin1[cp] = w;
						} else if (w == cp) {
							if (id_hi == cp)
								id_hi = cp + 1u;
							else {
								upcase_record_skip(vol, id_lo, id_hi);
								id_lo = cp;
								id_hi = cp + 1u;
							}
						} else {
							upcase_record_skip(vol, id_lo, id_hi);
							id_lo = id_hi = 0u;
							if (cp <= 0xFFFFu && cp > vol->upcase_max_mapped)
								vol->upcase_max_mapped = (uint16_t)cp;
						}
						cp++;
					}
				} else {
					if (in_skip) {
						in_skip = 0;
						cp += w;
					} else if (w == 0xFFFFu) {
						in_skip = 1;
					} else {
						if (cp == target_cp) {
							if (out_up)
								*out_up = w;
							uint32_t slot = upcase_cache_slot(target_cp);
							vol->upcase_cache_k[slot] = target_cp;
							vol->upcase_cache_v[slot] = w;
							return MSFS_OK;
						}
						cp++;
					}
					if (cp > target_cp) {
						uint32_t slot = upcase_cache_slot(target_cp);
						vol->upcase_cache_k[slot] = target_cp;
						vol->upcase_cache_v[slot] = target_cp;
						return MSFS_OK;
					}
				}
			}
			rem -= n;
			s += nsecs;
		}
		if (rem == 0)
			break;
		if (++clus_seen >= vol->cluster_count)
			return cerr;
		if (!verify_csum && vol->upcase_contiguous) {
			if (!msfs_clus_valid(vol, cur + 1u))
				return cerr;
			cur++;
		} else {
			uint32_t prev = cur;
			int eoc = 0;
			msfs_err_t rc = msfs_chain_advance(vol, &cur, &brent, 1u, &eoc);
			if (rc != MSFS_OK)
				return (rc == MSFS_ERR_CORRUPT) ? cerr : rc;
			if (eoc)
				return verify_csum ? MSFS_ERR_NO_FS : MSFS_OK;
			if (verify_csum && cur != prev + 1u)
				vol->upcase_contiguous = 0u;
		}
	}

	if (verify_csum) {
		if (cp < 0x10000u) {
			if (id_hi == cp)
				id_hi = 0x10000u;
			else {
				upcase_record_skip(vol, id_lo, id_hi);
				id_lo = cp;
				id_hi = 0x10000u;
			}
		}
		upcase_record_skip(vol, id_lo, id_hi);
		return (csum != *verify_csum) ? MSFS_ERR_NO_FS : MSFS_OK;
	}

	uint32_t slot = upcase_cache_slot(target_cp);
	vol->upcase_cache_k[slot] = target_cp;
	vol->upcase_cache_v[slot] = target_cp;
	return MSFS_OK;
}

static msfs_err_t exfat_upcase_char(msfs_vol_t *vol, uint16_t c, uint16_t *out)
{
	if (c < 256u) {
		*out = vol->upcase_latin1[c];
		return MSFS_OK;
	}
	if (c > vol->upcase_max_mapped) {
		*out = c;
		return MSFS_OK;
	}
	for (int i = 0; i < 4; i++) {
		if ((uint32_t)c >= vol->upcase_skip_lo[i] && (uint32_t)c < vol->upcase_skip_hi[i]) {
			*out = c;
			return MSFS_OK;
		}
	}
	uint32_t slot = upcase_cache_slot(c);
	if (vol->upcase_cache_k[slot] == c) {
		*out = vol->upcase_cache_v[slot];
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
	static const uint16_t mdays[12] = {
		0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334
	};
	if (dos_date == 0)
		return 0;
	uint32_t dy = (uint32_t)((dos_date >> 9) & 0x7Fu);
	uint32_t year = 1980u + dy;
	uint32_t month = (uint32_t)((dos_date >> 5) & 0x0Fu);
	uint32_t day = (uint32_t)(dos_date & 0x1Fu);
	uint32_t hour = (uint32_t)((dos_time >> 11) & 0x1Fu);
	uint32_t min = (uint32_t)((dos_time >> 5) & 0x3Fu);
	uint32_t sec2 = (uint32_t)(dos_time & 0x1Fu);

	uint32_t dim = days_in_month(year, month);
	if (dim == 0 || day < 1u || day > dim || hour > 23u || min > 59u || sec2 > 29u)
		return 0;

	/* Closed-form O(1) day count since 1970-01-01 (years 1980..2107; 2100 is non-leap). */
	uint32_t leaps = ((dy + 3u) >> 2) - (year > 2100u ? 1u : 0u);
	uint32_t days = 3652u + dy * 365u + leaps + (uint32_t)mdays[month - 1u] +
	                ((month > 2u && is_leap_dos_year(year)) ? 1u : 0u) + (day - 1u);

	uint64_t secs = (uint64_t)days * 86400ull +
	                (uint64_t)hour * 3600ull +
	                (uint64_t)min * 60ull +
	                (uint64_t)sec2 * 2ull;
	return (secs > 0xFFFFFFFFull) ? 0xFFFFFFFFu : (uint32_t)secs;
}
