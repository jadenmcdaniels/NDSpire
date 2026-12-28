/* EXP-0118: which VRAM banks were mapped anew, for the texture cache (r3dx_texgen.c, r3dx_vram.cpp). In one line of memory.h
 * and one of memory.cpp: a function that begins on another line there loses its profile (pgo/). */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C"
#endif
uint32_t nds_vram_gen[9]; /* VRAMCNT_A..I: the writes that changed the bank's mapping (Memory::writeVramCnt) */
/* what writeVramCnt lost when it began to count (GCC inlines less there): the code after it keeps its place. v: any live
 * variable (an asm statement without one is volatile, and an arc more than the profile has) */
#if defined(__arm__)
#define NDS_VRAMCNT_ROOM(v) __asm__(".subsection 1\n.space 592\n.previous" : "+r"(v))
#else
#define NDS_VRAMCNT_ROOM(v) ((void)0)
#endif
