/* The sound path, frontend side. The core mixes 32,728 Hz stereo s16 into its ring (NDS_OPT_AUDIO); every
 * fe_vblank, audio_pump drains it, applies the volume, resamples to the device's rate and hands the frames to an
 * audio_out back end, never blocking: when the device's queue is full the frames are dropped.
 *
 * A back end (audio_out) is a device that wants its own rate (44.1 / 48 kHz for a USB adapter) and has its own
 * queue:
 *   open(rate_wanted) -> the rate it runs at, 0 = no device
 *   write(frames, n)  -> frames taken (never blocks; may take fewer)
 *   queued()          -> frames still in its queue
 *   close()
 *   rate()            -> the rate it runs at now (NULL: open's, fixed); 0 = nothing to play to now (a USB adapter
 *                        not plugged in yet): the core's frames are drained and dropped. A change re-starts the
 *                        resampler (an adapter plugged in, or another one at another rate).
 * Back ends: PC WAV writer (tests) and a null sink; the USB device (devices.h: the nspire-usbaudio driver on the
 * calculator, the fake adapter on the PC): audio_out_usb. audio_out_nspire is audio_out_usb (SOUND=1) or a stub that
 * reports "no sound device" (SOUND=0, devices_none.c). */
#ifndef APP_AUDIO_H
#define APP_AUDIO_H
#include <stdint.h>

typedef struct audio_out {
    const char *name;
    uint32_t (*open)(uint32_t rate_wanted);
    uint32_t (*write)(const int16_t *frames, uint32_t n);
    uint32_t (*queued)(void);
    void (*close)(void);
    uint32_t (*rate)(void);
} audio_out;

extern const audio_out audio_out_null;
extern const audio_out audio_out_wav;    /* PC: audio_wav_path names the file */
extern const audio_out audio_out_usb;    /* devices.h's sound device */
extern const audio_out audio_out_nspire; /* the calculator's: audio_out_usb, or "none" with SOUND=0 */
extern const char *audio_wav_path;

/* Integer resampler, linear interpolation with a 16.16 phase step in = from Hz, out = to Hz. */
typedef struct {
    uint32_t step;      /* from / to, 16.16 */
    uint32_t phase;     /* 16.16 position between prev and cur */
    int16_t prev[2], cur[2];
    int primed;
} resampler;
void resampler_init(resampler *r, uint32_t from, uint32_t to);
/* Converts n input frames; writes at most max_out output frames, returns how many. */
uint32_t resampler_run(resampler *r, const int16_t *in, uint32_t n, int16_t *out, uint32_t max_out);

/* The pipeline. audio_start: open the device (0 when there is none; then audio_pump only drains the core's ring).
 * volume 0..20 (20 = unity). */
int  audio_start(const audio_out *dev);
void audio_stop(void);
void audio_set_volume(int volume);
/* Drains the core's ring (nds_core_audio_read) into the device. Returns the frames read from the core. */
uint32_t audio_pump(void);
/* What audio_pump did since the game opened (audio_new_game) (tests, the device page): frames from the core, frames handed to the device
 * and taken by it. */
typedef struct { uint64_t core_frames, out_frames, taken_frames; uint32_t restarts; } audio_counts;
void audio_get_counts(audio_counts *c);
/* The counts from 0 again (a game opened: core_frames is then the core's sample number). */
void audio_new_game(void);
uint32_t audio_device_rate(void);
const char *audio_device_name(void);   /* NULL without a device */
/* Volume on interleaved samples in place: s * gain >> 12, gain from the 0..20 table (squared curve). */
void audio_apply_volume(int16_t *s, uint32_t n_samples, int volume);
#endif
