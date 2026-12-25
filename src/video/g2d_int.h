/* g2d internals: VRAM access through the 4 KB page tables, palette shadows, the kernels. */
#ifndef G2D_INT_H
#define G2D_INT_H
#include <stddef.h>
#include <stdint.h>
#include "g2d.h"

#define G2D_BIT(n) (1u << (n))

/* The per-line driver code (not the pixel loops) is cold at every line: the CPUs run between two lines and evict it.
 * Compiled for size it touches fewer I-cache lines (v2d2: g2d_draw_line 8.6 KB -> 3.6 KB, nsmb's 2D 5.28 -> 4.59
 * model ms for +10K instructions a frame; DEVNOTES v2d2) */
#if defined(__GNUC__) && !defined(__clang__)
#define G2D_PERLINE __attribute__((optimize("Os")))
#else
#define G2D_PERLINE
#endif

/* VRAM reads relative to the engine's BG base (0x6000000 / 0x6200000) or OBJ base (0x6400000 / 0x6600000),
 * exactly like NooDS's memory.read<T>(0, base + off): the page is readMap9A[(base + off) >> 12] (mirrored at the
 * engine's size), the offset inside it is aligned down to the access size (memory.h read<T>). */
#define G2D_BGP(e, a)   ((e)->bgpg[((a) >> 12) & 0xFF])
#define G2D_BG8(e, a)   (G2D_BGP(e, a)[(a) & 0xFFF])
#define G2D_BG16(e, a)  (*(const uint16_t *) (G2D_BGP(e, a) + ((a) & 0xFFE)))
#define G2D_BG32(e, a)  (*(const uint32_t *) (G2D_BGP(e, a) + ((a) & 0xFFC)))
#define G2D_OBJP(e, a)  ((e)->objpg[((a) >> 12) & 0x7F])
#define G2D_OBJ8(e, a)  (G2D_OBJP(e, a)[(a) & 0xFFF])
#define G2D_OBJ16(e, a) (*(const uint16_t *) (G2D_OBJP(e, a) + ((a) & 0xFFE)))
#define G2D_OBJ32(e, a) (*(const uint32_t *) (G2D_OBJP(e, a) + ((a) & 0xFFC)))

/* NooDS's rgb5ToRgb6 (gpu_2d.cpp:86-93) without the flag bits (for 16-bit colours that have none) */
static inline uint32_t g2d_rgb6(uint32_t c)
{
    return ((c << 1) & 0x3Eu) | ((c << 2) & 0xF80u) | ((c << 3) & 0x3E000u);
}

/* BLDY / master brightness through a 64-entry channel table (g2d.c g2d_bright_lut) */
static inline uint32_t g2d_bright1(const uint8_t *lut, uint32_t p)
{
    return ((uint32_t) lut[(p >> 12) & 0x3F] << 12) | ((uint32_t) lut[(p >> 6) & 0x3F] << 6) | lut[p & 0x3F];
}

/* the RGB6 shadow of an extended palette slot (BG 0-3, OBJ 4), or NULL when the slot is unmapped */
const uint32_t *g2d_extsh_build(g2d_engine *e, int slot);
static inline const uint32_t *g2d_extsh(g2d_engine *e, int slot)
{
    if (!e->extpal[slot]) return NULL;
    if (e->extsh_src[slot] == e->extpal[slot] && e->extsh_gen[slot] == e->mapgen + 1) return e->extsh[slot];
    return g2d_extsh_build(e, slot);
}

/* BG kernels: paint the opaque pixels of one BG line into dst as output words (transparent pixels are not
 * written). The affine kinds read e->ix/iy (the driver advances them). g2d_bg.c */
/* with_backdrop initializes the entire line, including through transparent tiles. */
void g2d_bg_text(g2d_engine *e, int bg, int line, uint32_t *dst, int with_backdrop);
/* 1 if every on-screen pixel of text BG `bg` on `line` has palette index 0 (transparent). */
int g2d_text_line_empty(const g2d_engine *e, int bg, int line);
void g2d_bg_affine(g2d_engine *e, int bg, uint32_t *dst);
void g2d_bg_ext(g2d_engine *e, int bg, uint32_t *dst);
void g2d_bg_large(g2d_engine *e, uint32_t *dst);
/* the 3D line (g2d_bg_3d below): paints pixels with alpha != 0; returns nonzero if one has 0 < alpha < 63 */

/* OBJ (g2d_obj.c). objbuf words: 0 = no OBJ pixel, else G2D_CLEAR | priority << 27 | output word (bits 0-25:
 * RGB6, BIT(25) semi-transparent). With e->objbr set the colours come out brightened (uniform BLDY lines) */
#define G2D_OBJ_PRIO(v) (((v) >> 27) & 3)
#define G2D_OBJ_WORD(v) ((v) & 0x03FFFFFFu)
#define G2D_OBJ_SEMI 0x100u      /* a semi-transparent OBJ pixel was written (flags & 0xF: priority levels used) */
void g2d_obj_lists(g2d_engine *e);
void g2d_obj_window(g2d_engine *e, int line, uint32_t *fbrow);
void g2d_obj_window_mask(g2d_engine *e, int line, uint8_t *wm);
/* Returns 0 when no sprite covers the line on screen; else the priority levels of those sprites (bits 0-3)
 * | G2D_OBJ_SEMI if one is semi-transparent (both conservative: per sprite, not per pixel written), and per
 * level the x range x0[p]..x1[p] (exclusive) they cover. objbuf must be zero on entry (the driver clears it). */
uint32_t g2d_obj_line(g2d_engine *e, int line, uint32_t *objbuf, int *x0, int *x1);
uint32_t g2d_obj_scan(g2d_engine *e, int line, int *x0, int *x1);   /* the same flags/spans, nothing drawn */
/* paint the colour sprites of priority p into out in descending OAM index (wm: the window mask, or NULL);
 * after g2d_obj_scan of the same line (it uses the sprites the scan decoded) */
void g2d_obj_paint(g2d_engine *e, int line, uint32_t *out, int p, const uint8_t *wm);

/* Tile-row runs (the text and identity extended-tile inner loops): n whole on-screen tiles at dst (8 px each),
 * map entries read from map[0..n-1]; row k of tile t is at brow (or bflip when t is v-flipped) + t * bytes per
 * tile, through pg (256 pages, no mask: offsets < 1 MB); the palette is pal + ((t >> 6) & palmask) bytes for
 * 4 bpp (palmask 0x3C0) or pal + ((t >> 2) & palmask) bytes for 8 bpp (0x3C00 extended, 0 standard).
 * C references here (g2d_bg.c), ARM versions in g2d_arm.S; tests/suites/v2d checks they agree. */
typedef struct {
    const uint8_t *const *pg;
    uintptr_t brow, bflip;
    const uint32_t *pal;
    uint32_t palmask;
} g2d_runctx;
void g2d_run4_c(uint32_t *dst, const uint16_t *map, int n, const g2d_runctx *c);
void g2d_run8_c(uint32_t *dst, const uint16_t *map, int n, const g2d_runctx *c);
/* "flat" variants: the tile data is contiguous in host memory (e->bgrun): brow/bflip are host addresses and
 * pg is unused (no page lookup per tile) */
void g2d_run4f_c(uint32_t *dst, const uint16_t *map, int n, const g2d_runctx *c);
/* The backmost 8bpp flat run writes every pixel. Index zero in every palette bank holds the backdrop. */
void g2d_run8basef_c(uint32_t *dst, const uint16_t *map, int n, const g2d_runctx *c);
void g2d_run8f_c(uint32_t *dst, const uint16_t *map, int n, const g2d_runctx *c);
/* set up c for the tile data at VRAM offset base (row offsets fy * bpr): flat when the 1024 tiles of bpt bytes
 * are contiguous; returns 1 if flat */
int g2d_run_setup(const g2d_engine *e, g2d_runctx *c, uint32_t base, uint32_t fy, uint32_t bpr, uint32_t bpt);
uint32_t g2d_bg_3d_c(const uint32_t *src, uint32_t *dst);
void g2d_bg_3d_over_c(const uint32_t *src, uint32_t *dst);
void g2d_bg_3d_copy_c(const uint32_t *src, uint32_t *dst);
/* 1 if every pixel of the 3D line is opaque: alpha != 0 (all63 = 0) or alpha == 63 (all63 != 0) */
uint32_t g2d_3d_full_c(const uint32_t *src, uint32_t all63);
/* fills and copies that do not call libc (newlib's are byte loops on ARMv5); n a multiple of 8 */
void g2d_fill_c(uint32_t *d, uint32_t v, int n);
void g2d_copy_c(uint32_t *d, const uint32_t *s, int n);

/* dec09-2dcache: 16-bit RGB565 tile-strip, 3D, OBJ and turn kernels (C references in g2d_fast.c, ARM in g2d_arm.S) */
#define G2D_STRIP_MAX    4
#define G2D_STRIP_PAD    8
#define G2D_STRIP_STRIDE 272  /* halfwords per strip row (544 bytes = 17 x 32 B; 4 rows = 2,176 B = 1 way of 8 KB D-cache) */

typedef struct {
    uintptr_t brow;         /* host address of tile 0, first row in sub-strip */
    uintptr_t bflip;        /* host address of tile 0, first v-flipped row */
    const uint16_t *pal;    /* RGB565 palette base */
    uint32_t palmask;       /* byte offset mask: 0x1E00 (ext 8bpp), 0 (std 8bpp), 0x1E0 (4bpp) */
    int nrows;              /* 1..8 consecutive rows within the same 8x8 tile row */
} g2d_stripctx;

void g2d_turn2_565_c(const uint16_t *a, const uint16_t *b, uint32_t *d, int pitch);
void g2d_turn4_565_c(const uint16_t *r0, const uint16_t *r1, const uint16_t *r2, const uint16_t *r3,
                     uint32_t *d, int pitch);
void g2d_strip8f_565_c(uint16_t *dst, const uint16_t *map, int n, const g2d_stripctx *c);
void g2d_strip8basef_565_c(uint16_t *dst, const uint16_t *map, int n, const g2d_stripctx *c);
void g2d_strip4f_565_c(uint16_t *dst, const uint16_t *map, int n, const g2d_stripctx *c);
void g2d_bg_3d_copy_565_c(const uint32_t *src, uint16_t *dst, uint32_t backdrop565, int init_bd);
void g2d_bg_3d_win_565_c(const uint32_t *src, uint16_t *dst, const uint8_t *wm, uint32_t bgbit,
                         uint32_t backdrop565, int init_bd);
void g2d_bg_3d_over_565_c(const uint32_t *src, uint16_t *dst);
void g2d_obj4f_565_c(uint16_t *dst, const uint8_t *row, int ntiles, const uint16_t *pal, int hflip);
void g2d_obj8f_565_c(uint16_t *dst, const uint8_t *row, int ntiles, const uint16_t *pal, int hflip);
void g2d_obj4fw_565_c(uint16_t *dst, const uint8_t *row, int ntiles, const uint16_t *pal, const uint8_t *wm, int hflip);
void g2d_obj4f_wmask_c(uint8_t *wm, const uint8_t *row, int ntiles, uint32_t ow, int hflip);
void g2d_touch_lines_c(const void *p, int nlines);

/* helpers shared between g2d.c and g2d_fast.c */
void g2d_pages_ensure(g2d_engine *e);
#if defined(__arm__) && !defined(G2D_NO_ASM)
void g2d_run4_arm(uint32_t *dst, const uint16_t *map, int n, const g2d_runctx *c);
void g2d_run8_arm(uint32_t *dst, const uint16_t *map, int n, const g2d_runctx *c);
void g2d_run4f_arm(uint32_t *dst, const uint16_t *map, int n, const g2d_runctx *c);
void g2d_run8basef_arm(uint32_t *dst, const uint16_t *map, int n, const g2d_runctx *c);
void g2d_run8f_arm(uint32_t *dst, const uint16_t *map, int n, const g2d_runctx *c);
uint32_t g2d_bg_3d_arm(const uint32_t *src, uint32_t *dst);
void g2d_bg_3d_over_arm(const uint32_t *src, uint32_t *dst);
void g2d_bg_3d_copy_arm(const uint32_t *src, uint32_t *dst);
uint32_t g2d_3d_full_arm(const uint32_t *src, uint32_t all63);
void g2d_fill_arm(uint32_t *d, uint32_t v, int n);
void g2d_copy_arm(uint32_t *d, const uint32_t *s, int n);
void g2d_turn2_565_arm(const uint16_t *a, const uint16_t *b, uint32_t *d, int pitch);
void g2d_turn4_565_arm(const uint16_t *r0, const uint16_t *r1, const uint16_t *r2, const uint16_t *r3,
                       uint32_t *d, int pitch);
void g2d_strip8f_565_arm(uint16_t *dst, const uint16_t *map, int n, const g2d_stripctx *c);
void g2d_strip8basef_565_arm(uint16_t *dst, const uint16_t *map, int n, const g2d_stripctx *c);
void g2d_strip4f_565_arm(uint16_t *dst, const uint16_t *map, int n, const g2d_stripctx *c);
void g2d_bg_3d_copy_565_arm(const uint32_t *src, uint16_t *dst, uint32_t backdrop565, int init_bd);
void g2d_bg_3d_win_565_arm(const uint32_t *src, uint16_t *dst, const uint8_t *wm, uint32_t bgbit,
                           uint32_t backdrop565, int init_bd);
void g2d_bg_3d_over_565_arm(const uint32_t *src, uint16_t *dst);
void g2d_obj4f_565_arm(uint16_t *dst, const uint8_t *row, int ntiles, const uint16_t *pal, int hflip);
void g2d_obj8f_565_arm(uint16_t *dst, const uint8_t *row, int ntiles, const uint16_t *pal, int hflip);
void g2d_obj4fw_565_arm(uint16_t *dst, const uint8_t *row, int ntiles, const uint16_t *pal, const uint8_t *wm, int hflip);
void g2d_obj4f_wmask_arm(uint8_t *wm, const uint8_t *row, int ntiles, uint32_t ow, int hflip);
void g2d_touch_lines_arm(const void *p, int nlines);
#define g2d_run4 g2d_run4_arm
#define g2d_run8 g2d_run8_arm
#define g2d_run4f g2d_run4f_arm
#define g2d_run8basef g2d_run8basef_arm
#define g2d_run8f g2d_run8f_arm
#define g2d_bg_3d g2d_bg_3d_arm
#define g2d_bg_3d_over g2d_bg_3d_over_arm
#define g2d_bg_3d_copy g2d_bg_3d_copy_arm
#define g2d_3d_full g2d_3d_full_arm
#define g2d_fill g2d_fill_arm
#define g2d_copy g2d_copy_arm
#define g2d_turn2_565 g2d_turn2_565_arm
#define g2d_turn4_565 g2d_turn4_565_arm
#define g2d_strip8f_565 g2d_strip8f_565_arm
#define g2d_strip8basef_565 g2d_strip8basef_565_arm
#define g2d_strip4f_565 g2d_strip4f_565_arm
#define g2d_bg_3d_copy_565 g2d_bg_3d_copy_565_arm
#define g2d_bg_3d_win_565 g2d_bg_3d_win_565_arm
#define g2d_bg_3d_over_565 g2d_bg_3d_over_565_arm
#define g2d_obj4f_565 g2d_obj4f_565_arm
#define g2d_obj8f_565 g2d_obj8f_565_arm
#define g2d_obj4fw_565 g2d_obj4fw_565_arm
#define g2d_obj4f_wmask g2d_obj4f_wmask_arm
#define g2d_touch_lines g2d_touch_lines_arm
#else
#define g2d_run4 g2d_run4_c
#define g2d_run8 g2d_run8_c
#define g2d_run4f g2d_run4f_c
#define g2d_run8basef g2d_run8basef_c
#define g2d_run8f g2d_run8f_c
#define g2d_bg_3d g2d_bg_3d_c
#define g2d_bg_3d_over g2d_bg_3d_over_c
#define g2d_bg_3d_copy g2d_bg_3d_copy_c
#define g2d_3d_full g2d_3d_full_c
#define g2d_fill g2d_fill_c
#define g2d_copy g2d_copy_c
#define g2d_turn2_565 g2d_turn2_565_c
#define g2d_turn4_565 g2d_turn4_565_c
#define g2d_strip8f_565 g2d_strip8f_565_c
#define g2d_strip8basef_565 g2d_strip8basef_565_c
#define g2d_strip4f_565 g2d_strip4f_565_c
#define g2d_bg_3d_copy_565 g2d_bg_3d_copy_565_c
#define g2d_bg_3d_win_565 g2d_bg_3d_win_565_c
#define g2d_bg_3d_over_565 g2d_bg_3d_over_565_c
#define g2d_obj4f_565 g2d_obj4f_565_c
#define g2d_obj8f_565 g2d_obj8f_565_c
#define g2d_obj4fw_565 g2d_obj4fw_565_c
#define g2d_obj4f_wmask g2d_obj4f_wmask_c
#define g2d_touch_lines g2d_touch_lines_c
#endif

/* W1.3 (g2d_lcd.c) */
typedef void (*g2d_emit_fn)(const g2d_batch_out *out, g2d_engine *e, int y, int h, const uint32_t *const *rows,
                            const uint32_t *lut);
void g2d_turn8_tokens(const uint32_t *row, uint32_t *dst, int pitch, const uint32_t *lut);
void g2d_lcd_turn8(const g2d_batch_out *out, const uint32_t *row, uint32_t *dst, const uint32_t *lut);
void g2d_lcd_emit(const g2d_batch_out *out, g2d_engine *e, int y, int h, const uint32_t *const *rows,
                  const uint32_t *lut, void *strip, uint32_t strip_bytes, g2d_emit_fn direct);
#endif
