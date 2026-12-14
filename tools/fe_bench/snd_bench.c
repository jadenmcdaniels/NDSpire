/* Instruction counts of the calculator's sound path per emulated frame (src/app/audio.c's volume and resampler, the
 * device ring's put, and the nspire-usbaudio driver's refill of the frame's packets: ring_get + pcm_write per 1 ms
 * packet, which runs in the OS's USB completion), under qemu-arm and the ARM926 plugin, as fe_bench.c. Each kernel
 * runs 60 frames (548 core frames each, 32,728 Hz) between two bench_mark calls; tools/fe_bench/snd_bench.sh
 * divides by 60. */
#include <stdio.h>
#include <string.h>
#include "audio.h"
#include "pcm.h"

void __attribute__((noinline)) bench_mark(void) { __asm__ volatile("" ::: "memory"); }
/* audio.c's other names (the bench calls its kernels only) */
uint32_t nds_core_audio_read(int16_t *d, uint32_t n) { (void) d; (void) n; return 0; }
int devices_built(void) { return 1; }
uint32_t devices_sound_write(const int16_t *f, uint32_t n) { (void) f; return n; }
uint32_t devices_sound_queued(void) { return 0; }
void devices_sound_play(int on) { (void) on; }
uint32_t devices_sound_rate(void) { return 48000; }
void platform_log(const char *fmt, ...) { (void) fmt; }

#define FRAMES 60
static int16_t in[FRAMES][2 * 548], work[2 * 548], out[2 * 1700];
static struct ring ring;
static uint8_t pkt[4 * 200];

int main(void)
{
    static const struct dev_fmt stereo = { 2, 2, 0 };
    uint32_t seed = 1;
    for (int f = 0; f < FRAMES; f++)
        for (int i = 0; i < 2 * 548; i++) { seed = seed * 1103515245u + 12345u; in[f][i] = (int16_t) (seed >> 16); }
    const char *names[] = { "volume_14", "resample_48000", "ring_put_48000", "refill_48000", "resample_44100",
                            "ring_put_44100", "refill_44100" };
    for (int k = 0; k < 7; k++) {
        uint32_t rate = k < 4 ? 48000 : 44100, n = 0;
        resampler rs;
        struct pkt_sched ps;
        resampler_init(&rs, 32728, rate);
        pkt_init(&ps, rate);
        ring_init(&ring);
        /* the frame's output count, outside the measured part */
        memcpy(work, in[0], sizeof work);
        uint32_t per = resampler_run(&rs, work, 548, out, 1700);
        resampler_init(&rs, 32728, rate);
        bench_mark();
        for (int f = 0; f < FRAMES; f++) {
            switch (k) {
            case 0: memcpy(work, in[f], sizeof work); audio_apply_volume(work, 2 * 548, 14); break;
            case 1: case 4: n += resampler_run(&rs, in[f], 548, out, 1700); break;
            case 2: case 5: ring_put(&ring, out, per); (void) ring_get(&ring, NULL, 0); ring.rd = ring.wr; break;
            case 3: case 6: {
                /* a frame's 16.7 ms of 1 ms packets, as ua_os.c's refill: 50 frames of 3 have 17 packets */
                if (ring_used(&ring) < 2 * per) ring_put(&ring, out, per);
                unsigned packets = (f % 3) ? 17 : 16;
                for (unsigned p = 0; p < packets; p++) {
                    unsigned m = pkt_next(&ps), got = ring_get(&ring, work, m);
                    unsigned b = pcm_write(&stereo, work, got, 256, pkt);
                    b += pcm_silence(&stereo, m - got, pkt + b);
                    n += b;
                }
                break;
            }
            }
        }
        bench_mark();
        printf("KERNEL %s %u\n", names[k], (unsigned) n);
        bench_mark();
    }
    bench_mark();
    return 0;
}
