/* The settings, kept inside the program file itself (PocketSNES frontend/selfstore.h, f166d34), so they go
 * wherever the program goes and no helper config file is needed. A fixed-size area after the program (Ndless
 * loads the whole file; the loader uses only its own part), with a footer:
 *
 *   SELFSTORE_SIZE bytes: the settings text, then zeros
 *   16 bytes: "NDS4NCFG", the text's length, SELFSTORE_SIZE (little-endian)
 *
 * The first save appends the area; later ones write over it in place. While it is written the length's top byte
 * is 0xFF (no area to a reader), so a reset never leaves a mixed text. */
#ifndef SELFSTORE_H
#define SELFSTORE_H
#include <stddef.h>

#define SELFSTORE_SIZE 4096

/* The text stored in the program file (malloc'd, 0-terminated), or NULL when it has none. */
char *selfstore_read(const char *program_path);
/* Stores text in the program file, unless it holds that already. Returns 1 if the file has it afterwards. */
int selfstore_write(const char *program_path, const char *text);
#endif
