/* The autotest server's memory, block by block (heap_track.c) */
#ifndef HEAP_TRACK_H
#define HEAP_TRACK_H
#include <stdint.h>
extern int heap_track_keep;   /* 1: nothing is freed at the exit (the OS still has an address in the program) */
void heap_track_now(uint32_t *blocks, uint32_t *kb);
void heap_track_free_kb(uint32_t *largest, uint32_t *all);
#endif
