#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "selfstore.h"

#define FOOTER_SIZE 16
static const char magic[8] = { 'N', 'D', 'S', '4', 'N', 'C', 'F', 'G' };

static uint32_t get32(const unsigned char *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t) p[3] << 24);
}

static void put32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char) v;
    p[1] = (unsigned char) (v >> 8);
    p[2] = (unsigned char) (v >> 16);
    p[3] = (unsigned char) (v >> 24);
}

/* Where the area starts in the open file, or -1 without one; *length gets
 * the text's length. The file's size goes to *file_size. A length of
 * SELFSTORE_SIZE or more is no area to read (selfstore_write marks the area
 * so while it writes it); with any_length it is still the place to write. */
static long find_place(FILE *f, long *file_size, uint32_t *length, int any_length)
{
    unsigned char footer[FOOTER_SIZE];
    if (fseek(f, 0, SEEK_END) != 0)
        return -1;
    *file_size = ftell(f);
    if (*file_size < FOOTER_SIZE + SELFSTORE_SIZE || fseek(f, *file_size - FOOTER_SIZE, SEEK_SET) != 0 ||
        fread(footer, 1, FOOTER_SIZE, f) != FOOTER_SIZE || memcmp(footer, magic, 8) != 0 ||
        get32(footer + 12) != SELFSTORE_SIZE || (!any_length && get32(footer + 8) >= SELFSTORE_SIZE))
        return -1;
    *length = get32(footer + 8);
    return *file_size - FOOTER_SIZE - SELFSTORE_SIZE;
}

static long find_area(FILE *f, long *file_size, uint32_t *length)
{
    return find_place(f, file_size, length, 0);
}

static int write_at(FILE *f, long at, const void *data, size_t size)
{
    return fseek(f, at, SEEK_SET) == 0 && fwrite(data, 1, size, f) == size && fflush(f) == 0;
}

static char *read_area(FILE *f, long start, uint32_t length)
{
    char *text = (char *) malloc(length + 1);
    if (!text)
        return NULL;
    if (fseek(f, start, SEEK_SET) != 0 || fread(text, 1, length, f) != length)
    {
        free(text);
        return NULL;
    }
    text[length] = 0;
    return text;
}

char *selfstore_read(const char *program_path)
{
    FILE *f = fopen(program_path, "rb");
    if (!f)
        return NULL;
    long file_size;
    uint32_t length;
    long start = find_area(f, &file_size, &length);
    char *text = start >= 0 ? read_area(f, start, length) : NULL;
    fclose(f);
    return text;
}

int selfstore_write(const char *program_path, const char *text)
{
    size_t length = strlen(text);
    if (length >= SELFSTORE_SIZE)
        return 0;
    FILE *f = fopen(program_path, "r+b");
    if (!f)
        return 0;

    long file_size;
    uint32_t old_length;
    long start = find_place(f, &file_size, &old_length, 1);
    if (start >= 0 && old_length < SELFSTORE_SIZE)
    {
        char *old = read_area(f, start, old_length);
        int same = old && old_length == length && memcmp(old, text, length) == 0;
        free(old);
        if (same)
        {
            fclose(f);
            return 1;
        }
    }
    int in_place = start >= 0;
    if (!in_place)
        start = file_size;

    /* A reset while the area is written must not leave old and new text
     * mixed under a footer that says it is whole: the top byte of the
     * length (0 for any real length) is set first, so a reader sees no area
     * and takes the defaults (nds4nspire keeps no copy outside the program; PocketSNES read its copy in zPocketSNES_files, written
     * safely before this); then the text and the footer, still so marked;
     * then that byte alone is cleared. One byte written can't be half
     * written, and each step is flushed before the next. */
    static const unsigned char not_whole = 0xFF, whole = 0;
    const long top = start + SELFSTORE_SIZE + 11;
    unsigned char *area = (unsigned char *) calloc(1, SELFSTORE_SIZE + FOOTER_SIZE);
    int ok = 0;
    if (area)
    {
        memcpy(area, text, length);
        memcpy(area + SELFSTORE_SIZE, magic, 8);
        put32(area + SELFSTORE_SIZE + 8, (uint32_t) length);
        area[SELFSTORE_SIZE + 11] = not_whole;
        put32(area + SELFSTORE_SIZE + 12, SELFSTORE_SIZE);
        ok = start >= 0 && (!in_place || write_at(f, top, &not_whole, 1)) &&
             write_at(f, start, area, SELFSTORE_SIZE + FOOTER_SIZE) && write_at(f, top, &whole, 1);
        free(area);
    }
    if (fclose(f) != 0)
        ok = 0;
    return ok;
}
