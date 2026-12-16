#ifndef V35_VIEW_H
#define V35_VIEW_H

#include <stdint.h>
#include "../../core/jit/v35_pool.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The geometry witness assigns IDs 1..256 within one pool generation. */
unsigned v35_key(const void *polys, unsigned background);
/* Lazy prefix decoding hooks: materialize deferred prefix polygons/vertices
 * only when the rasterizer misses, verifies, or inspects prefix indices. */
void v35_ensure_decoded(const void *polys);
unsigned v35_deferred_pre(const void *polys);

/* The rasterizer lends its scan ring to the codec after scanning. The
 * codec stores pixels and reserves the caller's variable-length record
 * in one allocation. A zero epoch invalidates both. */
void *v35_stage(unsigned bytes);
int v35_room(void);
int v35_cached(unsigned id);
void *v35_store_record(unsigned id, const uint16_t *pixels, const uint32_t *palette,
                       unsigned used0, unsigned used1, unsigned bytes);
/* Internal to the packed raster. Every pixel must be in 0..1023.
 * For arbitrary input use the fully checked v35_store_record. */
void *v35_store_packed(unsigned id, const uint16_t *pixels, const uint32_t *palette,
                       unsigned used0, unsigned used1, unsigned bytes);
int v35_fetch(unsigned id, uint16_t *dst, uint32_t *colors, unsigned *ncolors);

#ifdef __cplusplus
}
#endif
#endif
