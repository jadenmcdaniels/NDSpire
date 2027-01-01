/* The menus' drawing kit (uikit.h). Ported from the author's own commits in gpSP r19 nspire_ui.c and
 * nspire_ui_screens.c (70e9ce2; relabeled under CC0 1.0 here): the text layout and its 4-bit glyphs, ui_fit, the wrap,
 * the running name (ui_line_text, ui_scroll_after), the top row (ui_nav), the path, the band, the scroll bar, an item's
 * name (tile_name), a settings tile (tile), the area-averaging scaler (ui_scale) and the grey print (ui_picture_fit),
 * ui_when. Changes: names, C99, the battery left out (no platform call for it), pictures 96x72. */
#include <stdio.h>
#include <string.h>
#include "uikit.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#include "ui_font.h"

#define W SCREEN_W
#define H SCREEN_H

uint16_t uk_accent = UK_TEXT, uk_accent_ink = UK_INK;

static inline u16 *fb(void) { return platform_screen(); }

/* ---- colour ---- */

static int luma(u16 c)
{
    int r = (c >> 11) << 3, g = ((c >> 5) & 63) << 2, b = (c & 31) << 3;
    return (r * 77 + g * 150 + b * 29) >> 8;
}

uint16_t uk_ink_on(uint16_t c) { return luma(c) >= 150 ? UK_TEXT : UK_INK; }

void uk_set_accent(uint16_t accent)
{
    uk_accent = accent ? accent : UK_TEXT;
    uk_accent_ink = uk_ink_on(uk_accent);
}

uint16_t uk_accent_of(const uint8_t *banner)
{
    int best = -1, best_s = 0, br = 0, bg = 0, bb = 0;
    for (int i = 1; i < 16; i++) {
        unsigned c = banner[0x220 + 2 * i] | banner[0x221 + 2 * i] << 8;
        int r = (int) (c & 31) * 255 / 31, g = (int) ((c >> 5) & 31) * 255 / 31, b = (int) ((c >> 10) & 31) * 255 / 31;
        int mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
        /* saturation as HSV's (max - min) / max, weighted by the chroma itself so a near-black speck with a tint does
         * not beat a real colour */
        int s = mx ? (mx - mn) * (mx - mn) / mx : 0;
        if (s > best_s) { best_s = s; best = i; br = r; bg = g; bb = b; }
    }
    if (best < 0 || best_s < 24) return 0;
    /* too dark to read as a colour on white: toward white until its light is 90 (of 255) */
    for (int k = 0; k < 8; k++) {
        int l = (br * 77 + bg * 150 + bb * 29) >> 8;
        if (l >= 90) break;
        br += (255 - br) / 4; bg += (255 - bg) / 4; bb += (255 - bb) / 4;
    }
    u16 c = UK_RGB(br, bg, bb);
    return c ? c : 1;
}

/* ---- pixels ---- */

/* fg over bg, alpha 0-16, all three channels at once (r19 blend) */
static inline u16 blend(u16 bg, u16 fg, u32 a)
{
    u32 b = (bg | ((u32) bg << 16)) & 0x07E0F81Fu;
    u32 f = (fg | ((u32) fg << 16)) & 0x07E0F81Fu;
    u32 r = ((f * a + b * (16 - a)) >> 4) & 0x07E0F81Fu;
    return (u16) (r | (r >> 16));
}

static const u8 alpha16[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14, 15, 16 };

static int clip(int *x, int *y, int *w, int *h)
{
    if (*x < 0) { *w += *x; *x = 0; }
    if (*y < 0) { *h += *y; *y = 0; }
    if (*x + *w > W) *w = W - *x;
    if (*y + *h > H) *h = H - *y;
    return *w > 0 && *h > 0;
}

void uk_fill(uint16_t color)
{
    u32 c = color | ((u32) color << 16), *p = (u32 *) fb();
    for (int n = W * H / 2; n-- > 0;) *p++ = c;
}

void uk_rect(int x, int y, int w, int h, uint16_t color)
{
    if (!clip(&x, &y, &w, &h)) return;
    for (int j = 0; j < h; j++) {
        u16 *row = fb() + (y + j) * W + x;
        for (int i = 0; i < w; i++) row[i] = color;
    }
}

void uk_frame(int x, int y, int w, int h, uint16_t color)
{
    uk_rect(x, y, w, 1, color);
    uk_rect(x, y + h - 1, w, 1, color);
    uk_rect(x, y, 1, h, color);
    uk_rect(x + w - 1, y, 1, h, color);
}

/* ---- type ---- */

static int clip_x0 = 0, clip_x1 = W;

void uk_clip(int x0, int x1)
{
    clip_x0 = x0 < 0 ? 0 : x0;
    clip_x1 = x1 > W ? W : x1;
}

static int kern(const struct uk_font *f, int a, int b)
{
    u16 pair = (u16) ((a << 8) | b);
    int lo = 0, hi = f->kern_count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (f->kern[mid].pair == pair) return f->kern[mid].adjust;
        if (f->kern[mid].pair < pair) lo = mid + 1;
        else hi = mid - 1;
    }
    return 0;
}

/* r19: no small letters anywhere ("no lowercase letters": mixed with capitals they read as two type sizes) */
static int code_of(unsigned char c)
{
    if (c >= 'a' && c <= 'z') return c - 'a' + 'A';
    if ((c >= 32 && c < 127) || (c >= 1 && c <= 8)) return c;
    if (c == 0xE9 || c == 0xC9) return 'E';   /* é: Pokémon */
    return c == '\t' || c == '\n' || c == 0xa0 ? ' ' : '?';
}

static void draw_bits(const u8 *bits, int w, int h, int x, int y, u16 color)
{
    int bpr = (w + 1) / 2;
    for (int j = 0; j < h; j++, bits += bpr) {
        int py = y + j;
        if (py < 0 || py >= H) continue;
        u16 *row = fb() + py * W;
        for (int i = 0; i < w; i++) {
            int px = x + i, a = (bits[i >> 1] >> ((i & 1) * 4)) & 15;
            if (!a || px < clip_x0 || px >= clip_x1) continue;
            row[px] = a == 15 ? color : blend(row[px], color, alpha16[a]);
        }
    }
}

/* Lays s out from x (in 1/64 pixel), drawing it when draw is set; returns the pen's end in 1/64 pixel. UTF-8 é
 * (Pokémon's) is one letter. */
static int layout(int x64, int y, const char *s, const struct uk_font *f, u16 color, int draw)
{
    int pen = x64, prev = 0;
    for (; *s; s++) {
        unsigned char ch = (unsigned char) *s;
        if (ch == 0xC3 && ((unsigned char) s[1] == 0xA9 || (unsigned char) s[1] == 0x89)) { ch = 0xE9; s++; }
        int c = code_of(ch);
        if (prev >= 32 && c >= 32) pen += kern(f, prev, c);
        if (draw) {
            int q = (pen * f->phases + 32) >> 6;
            int ph = ((q % f->phases) + f->phases) % f->phases;
            const struct uk_glyph *g = &f->glyphs[c * f->phases + ph];
            if (g->w) {
                int qx = q - ph;
                int gx = (qx >= 0 ? qx / f->phases : -((-qx + f->phases - 1) / f->phases)) + g->x;
                draw_bits(f->bits + g->bits, g->w, g->h, gx, y + g->y, color);
            }
        }
        pen += f->advance[c];
        prev = c;
    }
    return pen;
}

int uk_text(int x, int y, const char *s, const struct uk_font *f, uint16_t color)
{
    return (layout(x * 64, y, s, f, color, 1) + 32) >> 6;
}

int uk_text_width(const char *s, const struct uk_font *f) { return (layout(0, 0, s, f, 0, 0) + 32) >> 6; }

int uk_text_right(int right, int y, const char *s, const struct uk_font *f, uint16_t color)
{
    return uk_text(right - uk_text_width(s, f), y, s, f, color);
}

int uk_text_center(int center, int y, const char *s, const struct uk_font *f, uint16_t color)
{
    return uk_text(center - uk_text_width(s, f) / 2, y, s, f, color);
}

char *uk_fit(const char *s, const struct uk_font *f, int max_w, char *out, size_t size)
{
    snprintf(out, size, "%s", s);
    if (uk_text_width(out, f) <= max_w) return out;
    size_t len = strlen(out);
    while (len > 0) {
        len--;
        while (len > 0 && (out[len - 1] == ' ' || out[len - 1] == ':' || out[len - 1] == ',')) len--;
        if (len + 2 > size) continue;
        out[len] = UK_ELLIPSIS[0];
        out[len + 1] = 0;
        if (uk_text_width(out, f) <= max_w) return out;
    }
    out[0] = 0;
    return out;
}

static int wrap(int x, int y, int line_h, int max_w, int max_lines, const char *s, const struct uk_font *f, u16 color,
                int center)
{
    char rest[400], fit[400];
    int lines = 0;
    snprintf(rest, sizeof rest, "%s", s);
    for (char *c = rest; *c; c++) if (*c == '\n') *c = ' ';
    while (rest[0] && lines < max_lines - 1 && uk_text_width(rest, f) > max_w) {
        char *cut = NULL, *sp = rest;
        while ((sp = strchr(sp + 1, ' ')) != NULL) {
            *sp = 0;
            int n = uk_text_width(rest, f);
            *sp = ' ';
            if (n > max_w) break;
            cut = sp;
        }
        if (!cut) break;
        *cut = 0;
        if (center) uk_text_center(x, y + lines * line_h, rest, f, color);
        else uk_text(x, y + lines * line_h, rest, f, color);
        lines++;
        memmove(rest, cut + 1, strlen(cut + 1) + 1);
    }
    if (!rest[0]) return lines;
    uk_fit(rest, f, max_w, fit, sizeof fit);
    if (center) uk_text_center(x, y + lines * line_h, fit, f, color);
    else uk_text(x, y + lines * line_h, fit, f, color);
    return lines + 1;
}

int uk_wrap(int x, int y, int line_h, int max_w, int max_lines, const char *s, const struct uk_font *f, uint16_t color)
{
    return wrap(x, y, line_h, max_w, max_lines, s, f, color, 0);
}

int uk_wrap_center(int center, int y, int line_h, int max_w, int max_lines, const char *s, const struct uk_font *f,
                   uint16_t color)
{
    return wrap(center, y, line_h, max_w, max_lines, s, f, color, 1);
}

#define MARQUEE_GAP 24
int uk_scroll_after(unsigned ms, int period)
{
    if (period <= 0) return 0;
    unsigned loop = 1000 + (unsigned) period * 1000 / 30, t = ms % loop;
    if (t <= 1000) return 0;
    t = (t - 1000) * 30 / 1000;
    return t >= (unsigned) period ? 0 : (int) t;
}

int uk_line_text(int x, int y, int w, const char *s, const struct uk_font *f, uint16_t color, int picked, unsigned ms)
{
    char fit[200];
    int tw = uk_text_width(s, f), c0 = clip_x0, c1 = clip_x1;
    if (tw <= w) { uk_text(x, y, s, f, color); return 0; }
    if (!picked) { uk_text(x, y, uk_fit(s, f, w, fit, sizeof fit), f, color); return 0; }
    int moved = uk_scroll_after(ms, tw + MARQUEE_GAP);
    uk_clip(x > c0 ? x : c0, x + w < c1 ? x + w : c1);
    uk_text(x - moved, y, s, f, color);
    if (moved && x - moved + tw + MARQUEE_GAP < x + w) uk_text(x - moved + tw + MARQUEE_GAP, y, s, f, color);
    clip_x0 = c0;
    clip_x1 = c1;
    return 1;
}

/* ---- the screen's parts ---- */

void uk_nav(const char *const *names, int count, int on, int focus)
{
    const struct uk_font *f = &uk_font_bold;
    int widths[8], xs[8], total = 0;
    const int gap = 14;
    if (count > 8) count = 8;
    for (int i = 0; i < count; i++) widths[i] = uk_text_width(names[i], f);
    for (int i = 1; i < count - 1; i++) total += widths[i] + (i > 1 ? gap : 0);
    if (count == 1) xs[0] = (W - widths[0]) / 2;
    else if (count > 1) {
        xs[0] = UK_MARGIN;
        xs[count - 1] = W - UK_MARGIN - widths[count - 1];
        for (int i = 1, x = (W - total) / 2; i < count - 1; i++) { xs[i] = x; x += widths[i] + gap; }
    }
    for (int i = 0; i < count; i++) {
        u16 ink = focus || i == on ? UK_TEXT : UK_MUTED;
        if (focus && i == on) {
            uk_rect(xs[i] - 4, UK_HEAD_Y, widths[i] + 7, UK_LINE_H, UK_TEXT);
            ink = UK_INK;
        }
        uk_text(xs[i], UK_HEAD_BASE, names[i], f, ink);
    }
}

void uk_path(const char *path, const char *note)
{
    char step[96], fit[96];
    int right = W - UK_MARGIN, x = UK_MARGIN;
    const char *p = path ? path : "";
    if (note && note[0]) {
        const char *n = uk_fit(note, &uk_font, 150, fit, sizeof fit);
        right -= uk_text_width(n, &uk_font);
        uk_text(right, UK_HEAD_BASE, n, &uk_font, UK_TEXT);
        right -= 12;
    }
    while (*p) {
        const char *slash = strchr(p, '/');
        size_t n = slash ? (size_t) (slash - p) : strlen(p);
        snprintf(step, sizeof step, "%.*s", (int) n, p);
        if (slash) {
            int room = right - x - uk_text_width(" / ", &uk_font) - 40;
            if (room > 100) room = 100;
            if (room < 14) break;
            x = uk_text(x, UK_HEAD_BASE, uk_fit(step, &uk_font_bold, room, fit, sizeof fit), &uk_font_bold, UK_MUTED);
            x = uk_text(x, UK_HEAD_BASE, " / ", &uk_font, UK_MUTED);
            p = slash + 1;
        } else {
            uk_text(x, UK_HEAD_BASE, uk_fit(step, &uk_font_bold, right - x, fit, sizeof fit), &uk_font_bold, UK_TEXT);
            break;
        }
    }
}

#define LEGEND_GAP 12
static int legend_width(const char *key, const char *what)
{
    return uk_text_width(key, &uk_font_bold) + (what[0] ? 5 + uk_text_width(what, &uk_font) : 0);
}
static int legend(int x, const char *key, const char *what)
{
    int end = uk_text(x, UK_FOOT_BASE, key, &uk_font_bold, UK_TEXT);
    return what[0] ? uk_text(end + 5, UK_FOOT_BASE, what, &uk_font, UK_TEXT) : end;
}

void uk_footer(const char *const *pairs, int count)
{
    int x = UK_MARGIN;
    uk_rect(0, UK_FOOT_Y, W, H - UK_FOOT_Y, UK_BG);
    for (int k = 0; k < count; k++)
        if (x + legend_width(pairs[2 * k], pairs[2 * k + 1]) <= W - UK_MARGIN)
            x = legend(x, pairs[2 * k], pairs[2 * k + 1]) + LEGEND_GAP;
}

void uk_band(const char *left, const char *const *pairs, int count)
{
    int x = UK_MARGIN, right = W - UK_MARGIN, n = 0, w = 0;
    char fit[96];
    uk_rect(0, UK_FOOT_Y, W, H - UK_FOOT_Y, UK_BG);
    if (left && left[0]) {
        const char *t = uk_fit(left, &uk_font, right - UK_MARGIN, fit, sizeof fit);
        x = uk_text(UK_MARGIN, UK_FOOT_BASE, t, &uk_font, UK_TEXT) + 16;
    }
    int room = right - x;
    for (int k = 0; k < count; k++) {
        int lw = legend_width(pairs[2 * k], pairs[2 * k + 1]) + (n ? LEGEND_GAP : 0);
        if (w + lw > room) break;
        w += lw;
        n++;
    }
    x = right - w;
    for (int k = 0; k < n; k++) x = legend(x, pairs[2 * k], pairs[2 * k + 1]) + LEGEND_GAP;
}

void uk_status(const char *text)
{
    char fit[120];
    uk_rect(0, UK_FOOT_Y, W, H - UK_FOOT_Y, UK_BG);
    /* (r19's rule: a sentence must fit the band; the PC tests look for this line) */
    if (uk_text_width(text, &uk_font) > W - 2 * UK_MARGIN) platform_log("ui: text cut short: %s", text);
    uk_text(UK_MARGIN, UK_FOOT_BASE, uk_fit(text, &uk_font, W - 2 * UK_MARGIN, fit, sizeof fit), &uk_font, UK_TEXT);
}

void uk_scrollbar(int x, int y0, int y1, int first, int shown, int count)
{
    int track = y1 - y0;
    if (count <= shown) return;
    int bar = track * shown / count;
    if (bar < 12) bar = 12;
    int top = (track - bar) * first / (count - shown);
    uk_rect(x - 1, y0 + top, 3, bar, UK_TEXT);
}

int uk_item_name(int x, int y, const char *name, int picked, unsigned ms)
{
    const struct uk_font *f = &uk_font_bold;
    u16 ink = picked ? uk_accent_ink : UK_TEXT;
    int w = uk_text_width(name, f), base = y + UK_G_BLOCK + UK_LINE_BASE;
    if (picked) uk_rect(x - UK_G_PLATE, y + UK_G_BLOCK, UK_PIC_W + 2 * UK_G_PLATE, UK_LINE_H, uk_accent);
    if (w <= UK_PIC_W) { uk_text(x + (UK_PIC_W - w) / 2, base, name, f, ink); return 0; }
    if (!picked) {
        char fit[200];
        name = uk_fit(name, f, UK_PIC_W, fit, sizeof fit);
        uk_text(x + (UK_PIC_W - uk_text_width(name, f)) / 2, base, name, f, ink);
        return 0;
    }
    return uk_line_text(x, base, UK_PIC_W, name, f, ink, 1, ms);
}

#define T_NAME 12   /* the name's baseline under the tile's top */
#define T_VALUE 24  /* the value's */
#define T_ONE 18    /* a name alone: the tile's middle */

int uk_tile_w(int cols) { return (W - 16 - (cols - 1) * 8) / cols; }
int uk_tile_x(int cols, int col) { return 8 + col * (uk_tile_w(cols) + 8); }

int uk_tile(int x, int y, int w, const char *name, const char *value, int picked, int editing, unsigned ms)
{
    u16 ink = picked ? uk_accent_ink : UK_TEXT;
    char line[96];
    int r = 0;
    if (picked) uk_rect(x - UK_G_PLATE, y, w + 2 * UK_G_PLATE, UK_TILE_BLOCK, uk_accent);
    int nw = uk_text_width(name, &uk_font_bold);
    if (!value[0]) {
        if (nw <= w) { uk_text(x + (w - nw) / 2, y + T_ONE, name, &uk_font_bold, ink); return 0; }
        return uk_line_text(x, y + T_ONE, w, name, &uk_font_bold, ink, picked, ms);
    }
    if (nw <= w) uk_text(x + (w - nw) / 2, y + T_NAME, name, &uk_font_bold, ink);
    else r |= uk_line_text(x, y + T_NAME, w, name, &uk_font_bold, ink, picked, ms);
    snprintf(line, sizeof line, editing ? "<%s>" : "%s", value);
    int vw = uk_text_width(line, &uk_font);
    if (vw <= w) uk_text(x + (w - vw) / 2, y + T_VALUE, line, &uk_font, ink);
    else r |= uk_line_text(x, y + T_VALUE, w, line, &uk_font, ink, picked, ms);
    return r;
}

/* ---- pictures ---- */

void uk_blit(int x, int y, const uint16_t *src, int w, int h, int pitch)
{
    int x0 = x, y0 = y, cw = w, ch = h;
    if (!clip(&x0, &y0, &cw, &ch)) return;
    src += (y0 - y) * pitch + (x0 - x);
    for (int j = 0; j < ch; j++) memcpy(fb() + (y0 + j) * W + x0, src + j * pitch, (size_t) cw * 2);
}

#define SPREAD_MASK 0x07E0F81Fu
#define SPREAD(p) (((u32) (p) | (u32) (p) << 16) & SPREAD_MASK)

/* The source pixels under output pixel i of n (out of m) and how much of each, in 1/32, summing to 32 (r19 spans,
 * spans32). */
static int spans32(int i, int n, int m, int *first, int *weight)
{
    int a = i * m * 256 / n, b = (i + 1) * m * 256 / n, k = 0, s = a >> 8, total = b - a;
    *first = s;
    while (s * 256 < b && k < 8) {
        int lo = s * 256 > a ? s * 256 : a, hi = (s + 1) * 256 < b ? (s + 1) * 256 : b;
        weight[k++] = (hi - lo) * 256 / total;
        s++;
    }
    int sum = 0, big = 0;
    for (int j = 0; j < k; j++) {
        weight[j] = (weight[j] + 4) >> 3;
        sum += weight[j];
        if (weight[j] > weight[big]) big = j;
    }
    weight[big] += 32 - sum;
    return k;
}

/* r19 ui_scale: across, then down, each source line spread once; up to 8 source pixels an output pixel. */
#define SCALE_SRC_MAX 512
void uk_scale(uint16_t *dst, int dw, int dh, const uint16_t *src, int sw, int sh, int pitch)
{
    static u16 xfirst[W];
    static u8 xcount[W], xweight[W][8];
    static u32 across[8][W], spread[SCALE_SRC_MAX];
    int across_of[8] = { -1, -1, -1, -1, -1, -1, -1, -1 }, w[8], last = 0;
    int ring = sh <= 2 * dh ? 3 : 7;
    if (dw <= 0 || dw > W || sw > SCALE_SRC_MAX) return;
    for (int x = 0; x < dw; x++) {
        int first, n = spans32(x, dw, sw, &first, w);
        xfirst[x] = (u16) first;
        xcount[x] = (u8) n;
        for (int i = 0; i < n; i++) xweight[x][i] = (u8) w[i];
        if (first + n > last) last = first + n;
    }
    for (int y = 0; y < dh; y++) {
        int fy, wy[8], ny = spans32(y, dh, sh, &fy, wy);
        u16 *out = dst + y * dw;
        for (int j = 0; j < ny; j++) {
            int line = fy + j;
            u32 *a = across[line & ring];
            const u16 *in = src + line * pitch;
            if (across_of[line & ring] == line) continue;
            across_of[line & ring] = line;
            for (int i = xfirst[0]; i < last; i++) spread[i] = SPREAD(in[i]);
            for (int x = 0; x < dw; x++) {
                const u32 *p = spread + xfirst[x];
                const u8 *wx = xweight[x];
                u32 sum = 0;
                if (xcount[x] == 1) { a[x] = p[0]; continue; }
                for (int i = 0; i < xcount[x]; i++) sum += p[i] * wx[i];
                a[x] = (sum >> 5) & SPREAD_MASK;
            }
        }
        for (int x = 0; x < dw; x++) {
            u32 sum = 0;
            for (int j = 0; j < ny; j++) sum += across[(fy + j) & ring][x] * (u32) wy[j];
            u32 v = (sum >> 5) & SPREAD_MASK;
            out[x] = (u16) (v | v >> 16);
        }
    }
}

static inline u16 grey_of(u16 c)
{
    int l = luma(c);
    return UK_RGB(l, l, l);
}

void uk_picture(int x, int y, const uint16_t *src, int w, int h, int pitch, int grey)
{
    if (!grey) { uk_blit(x, y, src, w, h, pitch); return; }
    int x0 = x, y0 = y, cw = w, ch = h;
    if (!clip(&x0, &y0, &cw, &ch)) return;
    src += (y0 - y) * pitch + (x0 - x);
    for (int j = 0; j < ch; j++) {
        u16 *row = fb() + (y0 + j) * W + x0;
        const u16 *s = src + j * pitch;
        for (int i = 0; i < cw; i++) row[i] = grey_of(s[i]);
    }
}

void uk_icon_2x(int x, int y, const uint16_t *icon, int grey)
{
    for (int j = 0; j < 64; j++) {
        int py = y + j;
        if (py < 0 || py >= H) continue;
        u16 *row = fb() + py * W;
        const u16 *s = icon + (j >> 1) * 32;
        for (int i = 0; i < 64; i++) {
            int px = x + i;
            if (px < 0 || px >= W) continue;
            row[px] = grey ? grey_of(s[i >> 1]) : s[i >> 1];
        }
    }
}

/* ---- when ---- */

static void civil(long days, int *month, int *day)
{
    long z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
    long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *day = (int) (doy - (153 * mp + 2) / 5 + 1);
    *month = (int) (mp < 10 ? mp + 3 : mp - 9);
}

void uk_when(uint32_t then, uint32_t now, int style, char *out, size_t size)
{
    static const char months[] = "JANFEBMARAPRMAYJUNJULAUGSEPOCTNOVDEC";
    static const char weekdays[] = "SUNMONTUEWEDTHUFRISAT";
    long diff = (long) now - (long) then, d_now = (long) now / 86400, d_then = (long) then / 86400, gone = d_now - d_then;
    int month, day;
    out[0] = 0;
    if (then < 1577836800u || diff < -120) return;
    if (diff < 0) diff = 0;
    if (diff < 60) snprintf(out, size, style ? "NOW" : "JUST NOW");
    else if (diff < 3600) snprintf(out, size, style ? "%ld MIN" : "%ld MIN AGO", diff / 60);
    else if (diff < 86400) snprintf(out, size, style ? "%ld H" : (diff < 7200 ? "%ld HOUR AGO" : "%ld HOURS AGO"), diff / 3600);
    else if (gone == 1 && !style) snprintf(out, size, "YESTERDAY");
    else if (gone < 7 && style) snprintf(out, size, "%.3s", weekdays + ((d_then + 4) % 7) * 3);
    else if (gone < 7) snprintf(out, size, "%ld DAYS AGO", gone);
    else if (gone < 14 && !style) snprintf(out, size, "LAST WEEK");
    else {
        civil(d_then, &month, &day);
        snprintf(out, size, "%.3s %d", months + (month - 1) * 3, day);
    }
}
