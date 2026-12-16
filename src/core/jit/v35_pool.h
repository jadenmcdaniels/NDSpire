#ifndef V35_POOL_H
#define V35_POOL_H

#ifdef __cplusplus
extern "C" {
#endif

/* Single-threaded pilot. Check the saved epoch before ANY access through a
 * borrowed pointer after running CPU code. A zero epoch disables borrowing. */
unsigned v35_epoch(void);
void *v35_take(unsigned n);

#if defined(V35_VIDEO_POOL) && defined(NO_THREADS) && !defined(R3D_CHECK) && !defined(R3D_STATS)
#define V35_AUX_LAYERS
void v35_video_fast(void *core, void *back, void *depth0, void *depth1, void *attr0, void *attr1);
void v35_video_end(void *core, int restore);
#endif

struct interp_cpu;
void v35_revoke(void);
void v35_forget(struct interp_cpu *st);
void v35_decode(struct interp_cpu *st, unsigned records);

#ifdef __cplusplus
}
#endif
#endif
