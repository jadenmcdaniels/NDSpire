/* EXP-0118: which VRAM banks were mapped anew, for the texture cache (r3dx_texgen.c, r3dx_vram.cpp). */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
extern uint32_t nds_vram_gen[9]; /* VRAMCNT_A..I: the writes that changed the bank's mapping (Memory::writeVramCnt) */
#ifdef __cplusplus
}
#endif
