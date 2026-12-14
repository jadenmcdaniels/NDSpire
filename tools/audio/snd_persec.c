/* snd_persec: two headless WAVs (32,728 Hz stereo s16, wav=FILE) second by second, the game's own ARM7 sound driver
 * (A, sndhle=0) against the audible SND HLE (B, sndhle=3). Per second of A: the mono sum (L+R), the lag of B within
 * +-M samples (default 64) that leaves the least squared difference, that difference in dB of A's energy (-inf:
 * sample-identical), both levels (RMS dBFS of the mono mean) and B's level against A's. Then a summary over the seconds
 * where A plays (mean |L+R| / 2 above the level threshold, default 200): the median and worst difference, the median
 * and spread of the lags, the identical seconds, the total level difference, and the seconds where A plays and B is
 * silent (B's mean |sample| under a quarter of A's: a gap, as snd_shadow_games' wav_gaps counts them).
 *   cc -O2 -o build/tools/snd_persec tools/audio/snd_persec.c -lm
 *   build/tools/snd_persec A.wav B.wav [M] [LEVEL] [FROM_S] [TO_S] [-q]
 * (-q: the summary only.) The difference is what is left after the best whole-second lag: it is 0 dB when B is
 * uncorrelated with A at equal level and far below 0 when B is A delayed. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { S = 32728 };

static int16_t *load(const char *p, long *frames)
{
    FILE *f = fopen(p, "rb");
    if (!f) { perror(p); exit(2); }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    if (size < 44) { fprintf(stderr, "%s: too short\n", p); exit(2); }
    *frames = (size - 44) / 4;
    int16_t *a = malloc((size_t) *frames * 4 + 4);
    fseek(f, 44, SEEK_SET);
    if (!a || fread(a, 4, (size_t) *frames, f) != (size_t) *frames) { fprintf(stderr, "%s: read\n", p); exit(2); }
    fclose(f);
    return a;
}

static int cmpd(const void *x, const void *y)
{
    double a = *(const double *) x, b = *(const double *) y;
    return a < b ? -1 : a > b;
}

static int cmpi(const void *x, const void *y) { return *(const int *) x - *(const int *) y; }

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: %s A.wav B.wav [M] [LEVEL] [FROM_S] [TO_S] [-q]\n", argv[0]); return 2; }
    int quiet = 0;
    for (int i = 3; i < argc; i++) if (!strcmp(argv[i], "-q")) { quiet = 1; argc = i; break; }
    long na, nb;
    int16_t *a = load(argv[1], &na), *b = load(argv[2], &nb);
    int M = argc > 3 ? atoi(argv[3]) : 64;
    double level = argc > 4 ? atof(argv[4]) : 200;
    long n = na < nb ? na : nb, secs = n / S;
    long from = argc > 5 ? atol(argv[5]) : 0, to = argc > 6 ? atol(argv[6]) : secs;
    if (to > secs) to = secs;
    int32_t *ma = malloc(sizeof(int32_t) * (size_t) n), *mb = malloc(sizeof(int32_t) * (size_t) n);
    for (long i = 0; i < n; i++) { ma[i] = a[2 * i] + a[2 * i + 1]; mb[i] = b[2 * i] + b[2 * i + 1]; }
    double *diffs = malloc(sizeof(double) * (size_t) (secs + 1));
    int *lags = malloc(sizeof(int) * (size_t) (secs + 1));
    long played = 0, ident = 0, gaps = 0, quietb = 0;
    double ea_all = 0, eb_all = 0, worst = -1e9;
    long worst_at = -1;
    if (!quiet) printf("sec  lag  diff_dB  levelA_dBFS  levelB_dBFS  B-A_dB  playing\n");
    for (long s = from; s < to; s++) {
        const int32_t *x = ma + s * S;
        double ea = 0, eb = 0, la = 0, lb = 0;
        for (long i = 0; i < S; i++) { ea += (double) x[i] * x[i]; la += abs(x[i]); }
        for (long i = 0; i < S; i++) { eb += (double) mb[s * S + i] * mb[s * S + i]; lb += abs(mb[s * S + i]); }
        double best = -1;
        int bl = 0;
        for (int L = -M; L <= M; L++) {
            long lo = s * S + L, hi = lo + S;
            if (lo < 0 || hi > n) continue;
            const int32_t *y = mb + lo;
            double d = 0;
            for (long i = 0; i < S; i++) { double e = (double) (x[i] - y[i]); d += e * e; }
            if (best < 0 || d < best || (d == best && abs(L) < abs(bl))) { best = d; bl = L; }
        }
        la /= 2.0 * S;   /* mean |L+R| / 2: the scale of one channel's mean |sample| */
        lb /= 2.0 * S;
        int playing = la > level;
        double dd = best <= 0 ? -INFINITY : 10 * log10(best / (ea > 0 ? ea : 1));
        double lva = 20 * log10(sqrt(ea / S) / 2 / 32768 + 1e-12), lvb = 20 * log10(sqrt(eb / S) / 2 / 32768 + 1e-12);
        if (!quiet)
            printf("%3ld  %4d  %7.1f  %10.1f  %10.1f  %6.1f  %s\n", s, bl, dd, lva, lvb, lvb - lva,
                   playing ? (lb < la / 4 ? "GAP" : "yes") : "-");
        if (!playing) { if (lb > level) quietb++; continue; }
        if (lb < la / 4) gaps++;
        ea_all += ea;
        eb_all += eb;
        lags[played] = bl;
        diffs[played++] = best <= 0 ? -200 : dd;
        if (best <= 0) ident++;
        if (dd > worst) { worst = dd; worst_at = s; }
    }
    if (!played) { printf("summary: no second of A above level %.0f\n", level); return 0; }
    qsort(diffs, (size_t) played, sizeof(double), cmpd);
    qsort(lags, (size_t) played, sizeof(int), cmpi);
    double med = played & 1 ? diffs[played / 2] : (diffs[played / 2 - 1] + diffs[played / 2]) / 2;
    printf("summary: seconds %ld..%ld, A plays in %ld; diff median %.1f dB (p90 %.1f), worst %.1f dB at %ld s; "
           "identical %ld; lag median %d (p10 %d, p90 %d, min %d, max %d); level B-A %.2f dB; gaps %ld; "
           "B plays where A is quiet %ld\n", from, to - 1, played, med, diffs[(played * 9) / 10 < played ? (played * 9) / 10 : played - 1],
           worst, worst_at, ident, lags[played / 2], lags[played / 10], lags[(played * 9) / 10 < played ? (played * 9) / 10 : played - 1],
           lags[0], lags[played - 1], 10 * log10(eb_all / ea_all), gaps, quietb);
    return 0;
}
