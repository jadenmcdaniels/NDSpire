/* Host-only WAV block recorder for the independent PC referee. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FILE *pcm_file;
static FILE *blocks_file;
static size_t stereo_samples;

static void capture_error(const char *message)
{
    fprintf(stderr, "PC PCM capture: %s\n", message);
    _Exit(EXIT_FAILURE);
}

FILE *fopen(const char *path, const char *mode)
{
    FILE *(*original)(const char *, const char *) = dlsym(RTLD_NEXT, "fopen");
    FILE *file = original(path, mode);
    const char *wav = getenv("PCM_WAV");
    if (file && wav && strcmp(path, wav) == 0) {
        pcm_file = file;
        blocks_file = original(getenv("PCM_BLOCKS"), "w");
        if (!blocks_file)
            capture_error("cannot open sample counts");
    }
    return file;
}

size_t fwrite(const void *data, size_t size, size_t count, FILE *stream)
{
    size_t (*original)(const void *, size_t, size_t, FILE *) = dlsym(RTLD_NEXT, "fwrite");
    size_t written = original(data, size, count, stream);
    if (stream == pcm_file && size == 4) {
        if (written != count)
            capture_error("short WAV write");
        stereo_samples += written;
    }
    return written;
}

static void record_frame(const char *format, va_list args)
{
    if (pcm_file && strcmp(format, "frame %u top=%s bottom=%s\n") == 0) {
        va_list frame_args;
        va_copy(frame_args, args);
        unsigned frame = va_arg(frame_args, unsigned);
        va_end(frame_args);
        if (fprintf(blocks_file, "%u %zu\n", frame, stereo_samples) < 0)
            capture_error("cannot write frame sample count");
        stereo_samples = 0;
    }
}

int printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    record_frame(format, args);
    int result = vprintf(format, args);
    va_end(args);
    return result;
}

int __printf_chk(int flag, const char *format, ...)
{
    int (*original)(int, const char *, va_list) = dlsym(RTLD_NEXT, "__vprintf_chk");
    va_list args;
    va_start(args, format);
    record_frame(format, args);
    int result = original(flag, format, args);
    va_end(args);
    return result;
}

int fclose(FILE *stream)
{
    int (*original)(FILE *) = dlsym(RTLD_NEXT, "fclose");
    if (stream == pcm_file) {
        pcm_file = NULL;
        if (stereo_samples)
            capture_error("WAV samples left without a frame mark");
        if (original(blocks_file) != 0)
            capture_error("cannot close sample counts");
    }
    return original(stream);
}
