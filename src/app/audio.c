#include <stdio.h>
#include <string.h>
#include "audio.h"
#include "platform.h"
#include "usbdev.h"
#include "fe_api.h"

/* ---- the resampler ---- */
void resampler_init(resampler *r, uint32_t from, uint32_t to)
{
    memset(r, 0, sizeof *r);
    r->step = to ? (uint32_t) (((uint64_t) from << 16) / to) : 0x10000;   /* once per stream, not per sample */
}

uint32_t resampler_run(resampler *r, const int16_t *in, uint32_t n, int16_t *out, uint32_t max_out)
{
    uint32_t i = 0, o = 0;
    if (!r->primed && n) {
        r->cur[0] = in[0];   /* the first output is in[0]: the loop shifts it into prev with phase 0 */
        r->cur[1] = in[1];
        r->primed = 1;
        i = 1;
        r->phase = 0x10000;
    }
    for (;;) {
        /* produce outputs while the phase is between prev (0) and cur (0x10000) */
        while (r->phase < 0x10000) {
            if (o >= max_out) return o;
            int32_t f = (int32_t) (r->phase >> 1);   /* 15 bits: a 17-bit difference times it fits 32 */
            out[2 * o] = (int16_t) (r->prev[0] + (((r->cur[0] - r->prev[0]) * f) >> 15));
            out[2 * o + 1] = (int16_t) (r->prev[1] + (((r->cur[1] - r->prev[1]) * f) >> 15));
            o++;
            r->phase += r->step;
        }
        if (i >= n) return o;
        r->phase -= 0x10000;
        r->prev[0] = r->cur[0];
        r->prev[1] = r->cur[1];
        r->cur[0] = in[2 * i];
        r->cur[1] = in[2 * i + 1];
        i++;
    }
}

/* ---- volume: gain = 4096 * (v/20)^2, in a table ---- */
static const uint16_t gains[21] = {
    0, 10, 41, 92, 164, 256, 369, 502, 655, 829, 1024, 1239, 1475, 1731, 2007, 2304, 2621, 2959, 3318, 3697, 4096
};

void audio_apply_volume(int16_t *s, uint32_t n, int volume)
{
    if (volume >= 20) return;
    int32_t g = gains[volume < 0 ? 0 : volume];
    for (uint32_t i = 0; i < n; i++) s[i] = (int16_t) ((s[i] * g) >> 12);
}

/* ---- the pipeline ---- */
static const audio_out *dev;
static uint32_t dev_rate;
static resampler rs;
static int vol = 20;
static audio_counts counts;

static void set_rate(uint32_t r)
{
    if (r == dev_rate) return;
    dev_rate = r;
    if (r) resampler_init(&rs, NDS_AUDIO_RATE, r);
    counts.restarts++;
    /* (the tests' reference starts its resampler at this sample: tests/suites/fe_sound/devcmp.py) */
    platform_log("audio: device rate %u from core frame %llu", (unsigned) r, (unsigned long long) counts.core_frames);
}

int audio_start(const audio_out *d)
{
    audio_stop();
    if (!d) return 0;
    uint32_t r = d->open(48000);
    if (!r) return 0;
    dev = d;
    dev_rate = 0;
    set_rate(d->rate ? d->rate() : r);
    return 1;
}

void audio_stop(void)
{
    if (dev) dev->close();
    dev = NULL;
    dev_rate = 0;
}

void audio_set_volume(int v) { vol = v; }
uint32_t audio_device_rate(void) { return dev_rate; }
const char *audio_device_name(void) { return dev ? dev->name : NULL; }
void audio_get_counts(audio_counts *c) { *c = counts; }
void audio_new_game(void) { memset(&counts, 0, sizeof counts); }

/* Per frame: at most ~1100 frames from the core (two frames' worth when one was late), the volume, the resampler,
 * one write. Integer only. */
/* review-fe2 N3: read in 256-frame pieces so the output always fits: 256 frames at 32,728 Hz are 1,502 at
 * 192 kHz, the most the driver runs (usbsound.c); with 1024-frame pieces anything above ~55 kHz lost the rest of
 * each piece (a 96 kHz device played 57% of the stream). */
#define PUMP_IN 256
#define PUMP_OUT 1700
uint32_t audio_pump(void)
{
    static int16_t in[2 * PUMP_IN], out[2 * PUMP_OUT];
    uint32_t total = 0, got;
    if (dev && dev->rate) set_rate(dev->rate());
    while ((got = nds_core_audio_read(in, PUMP_IN)) > 0) {
        total += got;
        counts.core_frames += got;
        if (dev && dev_rate) {
            audio_apply_volume(in, got * 2, vol);
            uint32_t n = rs.step == 0x10000 ? (memcpy(out, in, got * 4), got) : resampler_run(&rs, in, got, out, PUMP_OUT);
            counts.out_frames += n;
            counts.taken_frames += dev->write(out, n);   /* what the device doesn't take is dropped: never block */
        }
        if (got < PUMP_IN) break;
    }
    return total;
}

/* ---- back ends ---- */
static uint32_t null_open(uint32_t r) { return r; }
static uint32_t null_write(const int16_t *f, uint32_t n) { (void) f; return n; }
static uint32_t null_queued(void) { return 0; }
static void null_close(void) {}
const audio_out audio_out_null = { "null", null_open, null_write, null_queued, null_close, NULL };

/* The USB device (devices.h): open says yes when this build has one (the rate comes later, from rate()) */
static uint32_t usb_open(uint32_t r) { (void) r; return devices_built() ? 1 : 0; }
static uint32_t usb_write(const int16_t *f, uint32_t n) { return devices_sound_write(f, n); }
static uint32_t usb_queued(void) { return devices_sound_queued(); }
static void usb_close(void) { devices_sound_play(0); }
const audio_out audio_out_usb = { "usb", usb_open, usb_write, usb_queued, usb_close, devices_sound_rate };
const audio_out audio_out_nspire = { "usb", usb_open, usb_write, usb_queued, usb_close, devices_sound_rate };

/* WAV writer: 16-bit stereo at the asked rate (48000), the header's sizes patched at close. */
const char *audio_wav_path;
static FILE *wav;
static uint32_t wav_frames, wav_rate;

static void put32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

static void wav_header(void)
{
    uint8_t h[44];
    memcpy(h, "RIFF", 4); put32(h + 4, 36 + wav_frames * 4); memcpy(h + 8, "WAVEfmt ", 8);
    put32(h + 16, 16); h[20] = 1; h[21] = 0; h[22] = 2; h[23] = 0; put32(h + 24, wav_rate);
    put32(h + 28, wav_rate * 4); h[32] = 4; h[33] = 0; h[34] = 16; h[35] = 0;
    memcpy(h + 36, "data", 4); put32(h + 40, wav_frames * 4);
    fseek(wav, 0, SEEK_SET);
    fwrite(h, 1, 44, wav);
    fseek(wav, 0, SEEK_END);
}

static uint32_t wav_open(uint32_t r)
{
    if (!audio_wav_path || !(wav = fopen(audio_wav_path, "wb"))) return 0;
    wav_rate = r;
    wav_frames = 0;
    wav_header();
    return r;
}
static uint32_t wav_write(const int16_t *f, uint32_t n)
{
    if (!wav) return 0;
    uint32_t k = (uint32_t) fwrite(f, 4, n, wav);   /* little-endian host */
    wav_frames += k;
    return k;
}
static void wav_close(void)
{
    if (!wav) return;
    wav_header();
    fclose(wav);
    wav = NULL;
}
const audio_out audio_out_wav = { "wav", wav_open, wav_write, null_queued, wav_close, NULL };
