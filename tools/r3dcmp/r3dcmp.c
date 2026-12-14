/* tools/r3dcmp: image difference between two sets of 3D layers (headless layer3d=1 dumps: 256x192 words, RGBA6 in
 * bits 0-23 as Gpu3DRenderer::framebuffer[0] holds them, before 2D composition).
 *   r3dcmp [-d DIFFDIR] A_PREFIX B_PREFIX FRAME...    compare A_PREFIX_fNNNN.3d with B_PREFIX_fNNNN.3d
 * Metrics (DESIGN 7, M5 3D criteria), over every frame given:
 *   drawn      = 6-bit alpha != 0 (what the 2D engine draws, gpu_2d.cpp drawText: data & 0xFC0000)
 *   coverage   = pixels drawn in exactly one of the two / all pixels
 *   mae        = mean |a - b| of the 5-bit R, G, B channels (6-bit value >> 1) over pixels drawn in both
 *   mae_a      = the same for the 5-bit alpha
 *   within2    = pixels with every channel (R, G, B, alpha) within 2 (5-bit), among the pixels drawn in either; a
 *                pixel drawn in only one is not within
 *   identical  = pixels with equal 24-bit words / all pixels
 * One line per frame (with -v) and a total line. With -d, writes DIFFDIR/fNNNN.ppm: A | B | |A-B| x 4 (RGB),
 * undrawn pixels magenta in A and B, coverage differences white in the difference panel. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int load(const char *prefix, int f, uint32_t *buf) {
    char path[1024];
    snprintf(path, sizeof path, "%s_f%04d.3d", prefix, f);
    FILE *o = fopen(path, "rb");
    if (!o) return 0;
    int ok = fread(buf, 4, 256 * 192, o) == 256 * 192;
    fclose(o);
    return ok;
}

static void px(const uint32_t w, uint8_t *o) {
    if (!(w & 0xFC0000)) { o[0] = 255; o[1] = 0; o[2] = 255; return; }
    o[0] = (uint8_t)((w & 0x3F) * 255 / 63); o[1] = (uint8_t)(((w >> 6) & 0x3F) * 255 / 63); o[2] = (uint8_t)(((w >> 12) & 0x3F) * 255 / 63);
}

int main(int argc, char **argv) {
    const char *dd = 0;
    int verbose = 0, ai = 1;
    while (ai < argc && argv[ai][0] == '-') {
        if (!strcmp(argv[ai], "-d") && ai + 1 < argc) { dd = argv[ai + 1]; ai += 2; }
        else if (!strcmp(argv[ai], "-v")) { verbose = 1; ai++; }
        else break;
    }
    if (argc - ai < 3) { fprintf(stderr, "usage: r3dcmp [-v] [-d DIR] A_PREFIX B_PREFIX FRAME...\n"); return 2; }
    const char *A = argv[ai], *B = argv[ai + 1];
    static uint32_t a[256 * 192], b[256 * 192];
    uint64_t T = 0, cov = 0, both = 0, sum = 0, suma = 0, uni = 0, w2 = 0, ident = 0;
    int nf = 0;
    double worstMae = 0; int worstF = -1;
    for (int i = ai + 2; i < argc; i++) {
        int f = atoi(argv[i]);
        if (!load(A, f, a) || !load(B, f, b)) { fprintf(stderr, "frame %d: missing dump\n", f); continue; }
        nf++;
        uint64_t fcov = 0, fboth = 0, fsum = 0, funi = 0, fw2 = 0;
        static uint8_t img[192][256 * 3][3];
        for (int p = 0; p < 256 * 192; p++) {
            uint32_t x = a[p] & 0xFFFFFF, y = b[p] & 0xFFFFFF;
            int da = (x & 0xFC0000) != 0, db = (y & 0xFC0000) != 0;
            T++;
            ident += x == y;
            int dr = 0, dg = 0, dbl = 0, dal = 0;
            if (da && db) {
                dr = abs((int)((x & 0x3F) >> 1) - (int)((y & 0x3F) >> 1));
                dg = abs((int)(((x >> 6) & 0x3F) >> 1) - (int)(((y >> 6) & 0x3F) >> 1));
                dbl = abs((int)(((x >> 12) & 0x3F) >> 1) - (int)(((y >> 12) & 0x3F) >> 1));
                dal = abs((int)(((x >> 18) & 0x3F) >> 1) - (int)(((y >> 18) & 0x3F) >> 1));
                fboth++; fsum += (uint64_t)(dr + dg + dbl); suma += (uint64_t)dal;
                funi++;
                if (dr <= 2 && dg <= 2 && dbl <= 2 && dal <= 2) fw2++;
            }
            else if (da != db) { fcov++; funi++; }
            if (dd) {
                int yy = p / 256, xx = p % 256;
                px(x, img[yy][xx]); px(y, img[yy][256 + xx]);
                uint8_t *o = img[yy][512 + xx];
                if (da != db) { o[0] = o[1] = o[2] = 255; }
                else { int k = 4 * 255 / 31; o[0] = (uint8_t)(dr * k > 255 ? 255 : dr * k); o[1] = (uint8_t)(dg * k > 255 ? 255 : dg * k); o[2] = (uint8_t)(dbl * k > 255 ? 255 : dbl * k); }
            }
        }
        cov += fcov; both += fboth; sum += fsum; uni += funi; w2 += fw2;
        double mae = fboth ? (double)fsum / (3.0 * (double)fboth) : 0;
        if (mae > worstMae || worstF < 0) { worstMae = mae; worstF = f; }
        if (verbose)
            printf("frame %d mae %.4f within2 %.3f%% coverage %.4f%%\n", f, mae, funi ? 100.0 * (double)fw2 / (double)funi : 100.0, 100.0 * (double)fcov / 49152.0);
        if (dd) {
            char path[1024];
            snprintf(path, sizeof path, "%s/f%04d.ppm", dd, f);
            FILE *o = fopen(path, "wb");
            if (o) { fprintf(o, "P6\n768 192\n255\n"); fwrite(img, 1, sizeof img, o); fclose(o); }
        }
    }
    if (!nf) { printf("no frames\n"); return 1; }
    printf("frames %d mae %.4f mae_alpha %.4f within2 %.3f%% coverage %.4f%% identical %.2f%% drawn_both %.1f%% worst_frame %d (mae %.4f)\n",
        nf, both ? (double)sum / (3.0 * (double)both) : 0.0, both ? (double)suma / (double)both : 0.0,
        uni ? 100.0 * (double)w2 / (double)uni : 100.0, 100.0 * (double)cov / (double)T, 100.0 * (double)ident / (double)T,
        100.0 * (double)both / (double)T, worstF, worstMae);
    return 0;
}
