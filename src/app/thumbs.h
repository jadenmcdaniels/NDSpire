/* Save states' pictures: a 96x72 picture of what the screen showed and the time, for each slot, in ONE file per
 * game beside its states: <game>.thm.tns in the files folder (znds4nspire_files). Not appended to the state: the
 * core reads its 8-byte frame-counter trailer from the state file's end. One file for all five slots (as
 * few files on the calculator as possible): 16 + 5 x 13,840 = 69,216 bytes, written whole through the same temp +
 * replace as the states (saves_write_file) and only when a state was just written (the same USB-quiet window).
 *
 * Format (little-endian, fixed width):
 *   0  "NDS4THM1"   8 bytes
 *   8  u16 width (96), u16 height (72), u16 slots (5), u16 0
 *   16 per slot (13,840 bytes): u32 used (1), u32 time (seconds since 1970, UTC: platform_time), u32 the state
 *      file's size when the picture was made, u32 the state's signature (thumbs.c state_sig: FNV-1a of its first
 *      4 KB and its 8-byte frame-counter trailer; 0 in files of the first F3 build), then width x height RGB565
 *      pixels, rows top to bottom.
 * A record counts only while its state file exists with that size and signature (review-ui U1: a state written
 * again after a failed picture write, by another build, or copied in has no picture rather than a wrong one; a
 * first-F3 file's records, signature 0, never match: no picture, the state's own time). */
#ifndef APP_THUMBS_H
#define APP_THUMBS_H
#include <stdint.h>
#include "layout.h"
#include "saves.h"

#define THUMB_W 96
#define THUMB_H 72
#define THUMB_REC (16 + THUMB_W * THUMB_H * 2)
#define THUMB_FILE (16 + STATE_SLOTS * THUMB_REC)

/* What the screen showed, as a picture: the shown DS screens where the layout has them, scaled into 96x72 (one
 * screen: the whole picture; side by side or stacked: both at half that; with the inset: the main screen and the
 * other in its corner). top / bottom: 256x192 RGB565. */
void thumb_make(const view_state *v, const uint16_t *top, const uint16_t *bottom, uint16_t out[THUMB_W * THUMB_H]);

void thumbs_path(const char *game_path, char *out, size_t n);
/* The running game's pictures: read at its open, kept in memory. */
void thumbs_open(const char *game_path);
void thumbs_close(void);
/* After a state was written to slot (1..5): its picture and time, the whole file written (temp + replace). 0 ok.
 * write_now 0 (review-ui U5: the state's write was forced while the USB tree is busy): the picture is kept in
 * memory and written by thumbs_flush once the tree is quiet (thumbs_pending), never forced; at the game's end
 * still busy, it is dropped (the slot then shows no picture: the old record does not match the new state). */
int thumbs_save(int slot, const uint16_t *pic, uint32_t time, int write_now);
int thumbs_pending(void);
int thumbs_flush(void);
/* the held pictures dropped unwritten (the game left after its drive went: romsrc_dead) */
void thumbs_drop(void);
/* A slot of the running game: 1 when its state file exists (size, time: the picture's time, else the file's);
 * *pic its picture or NULL. */
int thumbs_slot(int slot, const uint16_t **pic, uint32_t *time, uint32_t *size);
/* Any game's slot without the picture (the games grid's facts), in the steps the menus take one a frame
 * (review-ui U4): the picture file's five record heads (one file read), then each slot (its state: a stat and, when
 * its head matches the size, the signature's 4 KB read): 1 when the state exists, *time the picture's time when
 * the record matches it, else the file's. thumbs_info does both at once. */
int thumbs_heads(const char *game_path, uint32_t heads[STATE_SLOTS][4]);
int thumbs_slot_time(const char *game_path, int slot, const uint32_t *head, uint32_t *time);
int thumbs_info(const char *game_path, int slot, uint32_t *time, uint32_t *size);
#endif
