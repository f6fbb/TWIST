/*
 * cwd.c - prototype decoder of CW beacons (proto/cw, outside the main
 * build). For beacons that send a CW message, repeated, and a long
 * carrier ("tune") in each cycle, as the TWIST-Keyer does; nothing is
 * assumed of the order or of the lengths.
 *
 *  1. the beacon's frequency: the strongest line of the averaged spectrum
 *     in the search zone (the carriers dominate);
 *  2. the carriers: runs of steady energy of 3 s or more (a dash lasts
 *     0.4 s at most); their end is the origin of times of the CW after;
 *  3. the unit (1200/wpm ms) and its phase: the likelihood of "keyed in
 *     units of u" against noise, on all the CW;
 *  4. each unit integrated coherently (matched filter) and turned into a
 *     log-likelihood ratio on/off, with the level of the carrier of the
 *     same cycle (fading weighs each cycle by itself);
 *  5. the copies of the message: within a cycle (its period by
 *     autocorrelation) and from one cycle to the next, added up (sums of
 *     log-likelihoods: the optimal combining);
 *  6. decoding: dynamic programming over the Morse codes (maximum
 *     likelihood), no threshold.
 *
 *   cwd [options] file.wav
 *     -f hz -t hz   search zone: centre and half width (800, 300)
 *     -k stage      a  each cycle alone, hard decisions (a "classic" decoder
 *                      knowing the timing)
 *                   b  each cycle alone, soft (dynamic programming)
 *                   c  the copies of each cycle added up
 *                   d  + the cycles added up (default)
 *     -c call       known callsign (a TWIST or PI4 decode): searched as a
 *                   template, then the word after it decoded
 *     -v            details
 * Output: one line per decode, "stage text".
 */
#include <complex.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <fftw3.h>
#include "wavread.h"

static int verbose;
#define V(...) do { if (verbose) fprintf(stderr, __VA_ARGS__); } while (0)

/* ---------------- Morse ---------------- */
static const char *ALPHA = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/.";
static const char *CODE[] = {
    ".-","-...","-.-.","-..",".","..-.","--.","....","..",".---","-.-",".-..","--",
    "-.","---",".--.","--.-",".-.","...","-","..-","...-",".--","-..-","-.--","--..",
    "-----",".----","..---","...--","....-",".....","-....","--...","---..","----.",
    "-..-.",".-.-.-",
};
#define NSYM 38
/* the unit pattern of a letter, with its 3 units of gap after: 1 = on */
static int pattern(int s, unsigned char *b)
{
    int n = 0;
    for (const char *p = CODE[s]; *p; p++) {
        int l = *p == '-' ? 3 : 1;
        for (int i = 0; i < l; i++) b[n++] = 1;
        b[n++] = 0;
    }
    b[n++] = 0; b[n++] = 0;
    return n;
}
static int text_pattern(const char *t, unsigned char *b)
{
    int n = 0;
    for (; *t; t++) {
        if (*t == ' ') { for (int i = 0; i < 4; i++) b[n++] = 0; continue; }
        const char *q = strchr(ALPHA, toupper((unsigned char)*t));
        if (!q) continue;
        n += pattern((int)(q - ALPHA), b + n);
    }
    return n;
}

/* ---------------- the signal at the beacon's frequency ----------------
 * C[n] = sum_{k<n} x[k] e^{-j 2 pi f k / fs}: the coherent sum over any
 * interval [a, b) is C[b] - C[a] */
typedef struct { double complex *C; long n; int fs; double f; } bb_t;
static void bb_make(bb_t *b, const double *x, long n, int fs, double f)
{
    b->C = malloc((n + 1) * sizeof *b->C); b->n = n; b->fs = fs; b->f = f;
    double complex acc = 0, rot = cexp(-2 * M_PI * I * f / fs), ph = 1;
    b->C[0] = 0;
    for (long k = 0; k < n; k++) {
        acc += x[k] * ph; ph *= rot;
        if ((k & 1023) == 1023) ph /= cabs(ph);
        b->C[k + 1] = acc;
    }
}
/* energy of the coherent sum over [t0, t1) seconds */
static double bb_energy(const bb_t *b, double t0, double t1)
{
    long a = (long)(t0 * b->fs), e = (long)(t1 * b->fs);
    if (a < 0) a = 0;
    if (e > b->n) e = b->n;
    if (e <= a) return 0;
    double complex s = b->C[e] - b->C[a];
    return creal(s) * creal(s) + cimag(s) * cimag(s);
}

/* noise energy of a coherent sum of n samples: measured away from the
 * beacon (+-40..100 Hz), per sample */
static double noise_per_sample(const double *x, long n, int fs, double f)
{
    double tot = 0; int cnt = 0;
    for (int o = -100; o <= 100; o += 20) {
        if (abs(o) < 40) continue;
        bb_t b; bb_make(&b, x, n, fs, f + o);
        double L = 0.1;                         /* 0.1 s sums */
        double s = 0; int k = 0;
        for (double t = 0; t + L < (double)n / fs; t += L) { s += bb_energy(&b, t, t + L); k++; }
        tot += s / k / (L * fs); cnt++;
        free(b.C);
    }
    return tot / cnt;
}

/* ---------------- 1. the frequency ---------------- */
static double find_freq(const double *x, long n, int fs, double fc, double tol)
{
    int N = fs;                                  /* 1 s: 1 Hz bins */
    double *in = fftw_malloc(sizeof(double) * N);
    fftw_complex *out = fftw_malloc(sizeof(fftw_complex) * (N / 2 + 1));
    fftw_plan p = fftw_plan_dft_r2c_1d(N, in, out, FFTW_ESTIMATE);
    double *P = calloc(N / 2 + 1, sizeof *P);
    for (long s = 0; s + N <= n; s += N / 2) {
        for (int i = 0; i < N; i++) in[i] = x[s + i] * (0.5 - 0.5 * cos(2 * M_PI * i / N));
        fftw_execute(p);
        for (int i = 0; i <= N / 2; i++) P[i] += creal(out[i]) * creal(out[i]) + cimag(out[i]) * cimag(out[i]);
    }
    int lo = (int)(fc - tol), hi = (int)(fc + tol), best = lo;
    for (int i = lo; i <= hi; i++) if (P[i] > P[best]) best = i;
    /* parabolic refinement */
    double a = P[best - 1], b = P[best], c = P[best + 1];
    double d = (a - c) / (2 * (a - 2 * b + c));
    fftw_destroy_plan(p); fftw_free(in); fftw_free(out); free(P);
    return best + (fabs(d) < 1 ? d : 0);
}

/* ---------------- 2. the carriers ---------------- */
typedef struct { double t0, t1, A; } tune_t;     /* A: energy per sample^2 */
static int cmpd(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
static int find_tunes(const bb_t *b, double N0, tune_t *tu, int max)
{
    /* coherent 0.5 s blocks, their mean over 4 s; the level of the
     * carriers: the 75th percentile of that mean within +-45 s (a carrier
     * fills more than half of a cycle); a carrier: above 0.6 of the level,
     * until below 0.45, gaps of less than 2 s merged, 3 s at least */
    double B = 0.5, T = (double)b->n / b->fs;
    int nb = (int)(T / B), w = 8, win = 90;
    double nB = B * b->fs, Nb = N0 * nB;
    double *e = malloc(nb * sizeof *e), *s = malloc(nb * sizeof *s), *lv = malloc(nb * sizeof *lv);
    double *tmp = malloc((2 * win + 1) * sizeof *tmp);
    for (int i = 0; i < nb; i++) e[i] = bb_energy(b, i * B, (i + 1) * B) - Nb;
    for (int i = 0; i < nb; i++) {
        double a = 0; int k = 0;
        for (int j = i - w / 2; j < i + w / 2; j++) if (j >= 0 && j < nb) { a += e[j]; k++; }
        s[i] = a / k;
    }
    for (int i = 0; i < nb; i++) {
        int k = 0;
        for (int j = i - win; j <= i + win; j++) if (j >= 0 && j < nb) tmp[k++] = s[j];
        qsort(tmp, k, sizeof *tmp, cmpd);
        lv[i] = tmp[(int)(0.75 * (k - 1))];
    }
    /* runs with hysteresis */
    int n = 0, in = 0, st = 0;
    int rs[256], re[256], nr = 0;
    double sd = Nb * sqrt(2.0 / w);                   /* noise of s, signal-free */
    for (int i = 0; i <= nb; i++) {
        int on = i < nb && lv[i] > 4 * sd && (in ? s[i] > 0.45 * lv[i] : s[i] > 0.6 * lv[i]);
        if (on && !in) { in = 1; st = i; }
        if (!on && in) {
            in = 0;
            if (nr > 0 && (st - re[nr - 1]) * B < 2.0) re[nr - 1] = i;
            else if (nr < 256) { rs[nr] = st; re[nr] = i; nr++; }
        }
    }
    double h = 0.01;
    for (int r = 0; r < nr && n < max; r++) {
        if ((re[r] - rs[r]) * B < 3.0) continue;
        /* the edges, to 10 ms: the change point of the energy, with the
         * threshold half way between the noise and the carrier */
        double c0 = rs[r] * B + w / 2 * B / 2, c1 = re[r] * B - w / 2 * B / 2;   /* inner part */
        if (c1 - c0 < 1) { c0 = rs[r] * B; c1 = re[r] * B; }
        double on_e = bb_energy(b, c0, c1);                       /* coherent: drift-free */
        double per = (on_e / ((c1 - c0) * b->fs) - N0) / ((c1 - c0) * b->fs);
        double m = h * b->fs, thr = (per * m * m + N0 * m + N0 * m) / 2;
        double best0 = rs[r] * B, best1 = re[r] * B, bs = -1e300;
        for (double t = rs[r] * B - 2.5; t < rs[r] * B + 2.5; t += h) {
            double sc = 0;
            for (double u = t; u < t + 1.5; u += h) sc += bb_energy(b, u, u + h) - thr;
            for (double u = t - 1.5; u < t; u += h) sc -= bb_energy(b, u, u + h) - thr;
            if (sc > bs) { bs = sc; best0 = t; }
        }
        bs = -1e300;
        for (double t = re[r] * B - 2.5; t < re[r] * B + 2.5; t += h) {
            double sc = 0;
            for (double u = t - 1.5; u < t; u += h) sc += bb_energy(b, u, u + h) - thr;
            for (double u = t; u < t + 1.5; u += h) sc -= bb_energy(b, u, u + h) - thr;
            if (sc > bs) { bs = sc; best1 = t; }
        }
        if (best1 - best0 < 3.0) continue;
        tu[n].t0 = best0; tu[n].t1 = best1;
        /* level: energy per sample^2, from 0.5 s blocks (robust to drift) */
        double a = 0; int k = 0;
        for (double t = best0 + 0.5; t + B <= best1 - 0.5; t += B) { a += bb_energy(b, t, t + B) - Nb; k++; }
        tu[n].A = k ? a / k / (nB * nB) : 0;
        if (tu[n].A < 0) tu[n].A = 0;
        n++;
    }
    free(e); free(s); free(lv); free(tmp);
    return n;
}

/* ---------------- 4. the units: log-likelihood ratios ----------------
 * coherent sum S over m samples: off, |S|^2 ~ Exp(N0 m); on, Rice with
 * |mean|^2 = A m^2. llr = log I0(2 sqrt(A m^2 S) / (N0 m)) - A m^2 / (N0 m) */
static double log_i0(double x)
{
    if (x < 3.75) { double t = x / 3.75; t *= t;
        return log(1 + t * (3.5156229 + t * (3.0899424 + t * (1.2067492 + t * (0.2659732 + t * (0.0360768 + t * 0.0045813)))))); }
    return x - 0.5 * log(2 * M_PI * x);
}
static double unit_llr(const bb_t *b, double t, double u, double A, double N0)
{
    double m = u * b->fs, S = bb_energy(b, t, t + u);
    double mu = A * m * m, nn = N0 * m;
    return log_i0(2 * sqrt(mu * S) / nn) - mu / nn;
}

/* the CW of a cycle: from the end of a carrier to the start of the next */
typedef struct { double t0, t1, A; double *l; int n; } seg_t;

/* ---------------- 3. the unit and its phase ---------------- */
static double seg_loglik(const bb_t *b, const seg_t *s, double u, double ph, double N0)
{
    double L = 0;
    for (double t = s->t0 + ph; t + u <= s->t1; t += u) {
        double l = unit_llr(b, t, u, s->A, N0);
        L += l > 30 ? l - log(2) : log(0.5 + 0.5 * exp(l));
    }
    return L;
}

/* ---------------- 6. decoding: dynamic programming ----------------
 * the best text for the llr l[0..n), leading and trailing silence free;
 * score = sum over the units of +-l/2 */
static double decode_dp(const double *l, int n, char *text, int tmax)
{
    static unsigned char pat[NSYM + 2][24]; static int plen[NSYM + 2]; static int init;
    if (!init) {
        for (int s = 0; s < NSYM; s++) plen[s] = pattern(s, pat[s]);
        plen[NSYM] = 4; memset(pat[NSYM], 0, 4);      /* word space */
        plen[NSYM + 1] = 1; pat[NSYM + 1][0] = 0;      /* one more unit of silence after a space */
        init = 1;
    }
    double *best = malloc((n + 1) * sizeof *best);
    int *from = malloc((n + 1) * sizeof *from), *sym = malloc((n + 1) * sizeof *sym);
    double off = 0;
    for (int i = 0; i <= n; i++) {                     /* leading silence */
        best[i] = off; from[i] = -1; sym[i] = -1;
        if (i < n) off -= l[i] / 2;
    }
    for (int i = 0; i < n; i++) {
        if (best[i] < -1e299) continue;
        for (int s = 0; s <= NSYM + 1; s++) {
            int e = i + plen[s];
            if (e > n) continue;
            if (s == NSYM && (sym[i] >= NSYM || sym[i] < 0)) continue;   /* a space after a letter */
            if (s == NSYM + 1 && sym[i] < NSYM) continue;                /* silence after a space */
            double sc = best[i];
            for (int k = 0; k < plen[s]; k++) sc += pat[s][k] ? l[i + k] / 2 : -l[i + k] / 2;
            if (sc > best[e]) { best[e] = sc; from[e] = i; sym[e] = s; }
        }
    }
    /* trailing silence */
    int end = n; double bs = best[n], tail = 0;
    for (int i = n - 1; i >= 0; i--) {
        tail -= l[i] / 2;
        if (best[i] + tail > bs) { bs = best[i] + tail; end = i; }
    }
    char tmp[1024]; int k = 0;
    for (int i = end; i > 0 && from[i] >= 0 && k < 1023; i = from[i])
        if (sym[i] < NSYM + 1) tmp[k++] = sym[i] == NSYM ? ' ' : ALPHA[sym[i]];
    int j = 0;
    while (k > 0 && j < tmax - 1) text[j++] = tmp[--k];
    text[j] = 0;
    /* trim */
    while (j > 0 && text[j - 1] == ' ') text[--j] = 0;
    free(best); free(from); free(sym);
    return bs;
}

/* ---------------- 5. copies: period, folding ---------------- */
static double soft(double l) { return tanh(l / 2); }
/* adds the copies of a segment, period L: f[0..L) */
static void fold(const seg_t *s, int L, double *f)
{
    for (int i = 0; i < L; i++) f[i] = 0;
    for (int i = 0; i < s->n; i++) f[i % L] += s->l[i];
}
/* rotates f so that it starts after its longest silence */
static void rotate_to_gap(double *f, int L)
{
    int best = 0; double bv = -1e300;
    for (int r = 0; r < L; r++) {
        double v = 0;
        for (int k = 0; k < 10; k++) v -= f[(r + k) % L];
        if (v > bv) { bv = v; best = r + 10; }
    }
    double *g = malloc(L * sizeof *g);
    for (int i = 0; i < L; i++) g[i] = f[(best + i) % L];
    memcpy(f, g, L * sizeof *f); free(g);
}

/* ---------------- the known callsign: a template ---------------- */
static void known_call(const double *f, int L, const char *call, int circular)
{
    unsigned char b[512]; int m = text_pattern(call, b);
    int bp = 0; double bv = -1e300, sum = 0, sum2 = 0; int k = 0;
    int lim = circular ? L : L - m;
    for (int p = 0; p < lim; p++) {
        double v = 0;
        for (int i = 0; i < m; i++) { double x = f[(p + i) % L]; v += b[i] ? x / 2 : -x / 2; }
        if (v > bv) { bv = v; bp = p; }
        sum += v; sum2 += v * v; k++;
    }
    double mean = sum / k, sd = sqrt(sum2 / k - mean * mean);
    /* the word after it */
    double *g = malloc(L * sizeof *g); int gn = 0;
    for (int i = m; i < L && gn < L; i++) g[gn++] = f[(bp + i) % L];
    char rest[256]; decode_dp(g, gn, rest, sizeof rest);
    printf("call %s z=%.1f then: %s\n", call, sd > 0 ? (bv - mean) / sd : 0, rest);
    free(g);
}

int main(int argc, char **argv)
{
    double fc = 800, tol = 300;
    char stage = 'd'; const char *call = NULL, *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-f") && i + 1 < argc) fc = atof(argv[++i]);
        else if (!strcmp(argv[i], "-t") && i + 1 < argc) tol = atof(argv[++i]);
        else if (!strcmp(argv[i], "-k") && i + 1 < argc) stage = argv[++i][0];
        else if (!strcmp(argv[i], "-c") && i + 1 < argc) call = argv[++i];
        else if (!strcmp(argv[i], "-v")) verbose = 1;
        else path = argv[i];
    }
    if (!path) { fprintf(stderr, "usage: cwd [-f hz] [-t hz] [-k a|b|c|d] [-c call] [-v] file.wav\n"); return 2; }
    wavfile_t w;
    if (wav_read(path, &w)) return 1;
    int fs = w.sample_rate; long n = w.nsamples; double *x = w.samples;

    double f = find_freq(x, n, fs, fc, tol);
    double N0 = noise_per_sample(x, n, fs, f);
    bb_t b; bb_make(&b, x, n, fs, f);
    V("frequency %.2f Hz, noise %.3g per sample\n", f, N0);

    tune_t tu[64]; int nt = find_tunes(&b, N0, tu, 64);
    for (int i = 0; i < nt; i++)
        V("carrier %.2f - %.2f s (%.2f s), level %.1f dB over noise in 2500 Hz\n", tu[i].t0, tu[i].t1,
          tu[i].t1 - tu[i].t0, 10 * log10(2 * tu[i].A / (N0 * 2500.0 / (fs / 2.0)) + 1e-30));
    if (nt == 0) { printf("no carrier\n"); return 0; }

    /* the CW segments: after each carrier, up to the next (the last: up to
     * 70 s after); level: the carrier before */
    seg_t sg[64]; int ns = 0;
    for (int i = 0; i < nt; i++) {
        double t0 = tu[i].t1, t1 = i + 1 < nt ? tu[i + 1].t0 : fmin(tu[i].t1 + 70, (double)n / fs);
        if (t1 - t0 < 3) continue;
        sg[ns].t0 = t0; sg[ns].t1 = t1;
        sg[ns].A = tu[i].A; ns++;
    }
    /* 3. the unit. First the rhythm of the dots: a dot and its gap last
     * 2 units, a pattern that comes back all the time in Morse: the energy
     * (20 ms coherent blocks) has a line at 1/(2u), carried by the signal's own
     * energy, so that it stands well above the noise. Its power, summed
     * over the segments (zero-padded FFT: a continuous spectrum), for u
     * from 40 to 160 ms. Then u to the ms and its phase by the likelihood
     * around it (+-2 ms). */
    double bu = 0, bph = 0;
    {
        double dt = 0.02; int nu = 0; static double uu[2500], sc[2500];
        for (double u = 0.040; u <= 0.1601; u += 0.00005) uu[nu++] = u;
        for (int q = 0; q < nu; q++) sc[q] = 0;
        int NF = 1 << 18;                       /* zero padding: a continuous spectrum */
        double *in = fftw_malloc(sizeof(double) * NF);
        fftw_complex *out = fftw_malloc(sizeof(fftw_complex) * (NF / 2 + 1));
        fftw_plan pl = fftw_plan_dft_r2c_1d(NF, in, out, FFTW_ESTIMATE);
        for (int s2 = 0; s2 < ns; s2++) {
            int m = (int)((sg[s2].t1 - sg[s2].t0) / dt);
            if (m > NF) m = NF;
            double *p = malloc(m * sizeof *p);
            for (int k = 0; k < m; k++) p[k] = bb_energy(&b, sg[s2].t0 + k * dt, sg[s2].t0 + (k + 1) * dt);
            double mean = 0;
            for (int k = 0; k < m; k++) { in[k] = p[k]; mean += in[k]; }
            mean /= m;
            for (int k = 0; k < m; k++) in[k] -= mean;
            for (int k = m; k < NF; k++) in[k] = 0;
            fftw_execute(pl);
            for (int q = 0; q < nu; q++) {
                double bin = (0.5 / uu[q]) * dt * NF;      /* frequency 1/(2u) in bins */
                int k0 = (int)floor(bin); double fr = bin - k0;
                double a0 = creal(out[k0]) * creal(out[k0]) + cimag(out[k0]) * cimag(out[k0]);
                double a1 = creal(out[k0 + 1]) * creal(out[k0 + 1]) + cimag(out[k0 + 1]) * cimag(out[k0 + 1]);
                sc[q] += (1 - fr) * a0 + fr * a1;
            }
            free(p);
        }
        fftw_destroy_plan(pl); fftw_free(in); fftw_free(out);
        double top = 0; for (int q = 0; q < nu; q++) if (sc[q] > top) top = sc[q];
        if (getenv("CWD_ULOG")) for (int q = 0; q < nu; q += 40) fprintf(stderr, "%.0f:%.0f ", uu[q] * 1000, 100 * sc[q] / top);
        double uc = 0.08;
        for (int q = 0; q < nu; q++) if (sc[q] == top) uc = uu[q];
        V("clock: unit about %.2f ms\n", uc * 1000);
        /* phase tracking: with the unit uc a little wrong, the offset of
         * the grid of units drifts along a segment; measured by windows of
         * 6 s (the offset by the likelihood: no bias, the number of units
         * being the same), unwrapped, then one slope for all the segments
         * (least squares, an intercept each): unit = uc (1 + slope) */
        double Wn = 6.0, St = 3.0;
        double sxx = 0, sxy = 0; int nw = 0;
        double ph0[64];
        for (int s2 = 0; s2 < ns; s2++) {
            double tc[64], of[64]; int k = 0;
            double prev = 0;
            for (double a = sg[s2].t0; a + Wn <= sg[s2].t1 && k < 64; a += St) {
                seg_t w = sg[s2]; w.t0 = a; w.t1 = a + Wn;
                double best = 0, bv = -1e300;
                for (double ph = 0; ph < uc; ph += 0.002) {
                    /* the offset relative to the segment's start */
                    double off = fmod(ph + (a - sg[s2].t0), uc);
                    (void)off;
                    double v = seg_loglik(&b, &w, uc, ph, N0);
                    if (v > bv) { bv = v; best = ph; }
                }
                /* the grid's offset from the segment's start, in [0, uc) */
                double o = fmod(best + (a - sg[s2].t0) + 100 * uc, uc);
                if (k > 0) {                             /* unwrap */
                    while (o - prev > uc / 2) o -= uc;
                    while (o - prev < -uc / 2) o += uc;
                }
                prev = o; tc[k] = a + Wn / 2 - sg[s2].t0; of[k] = o; k++;
            }
            if (k < 2) { ph0[s2] = k ? of[0] : 0; continue; }
            double mx = 0, my = 0;
            for (int i = 0; i < k; i++) { mx += tc[i]; my += of[i]; }
            mx /= k; my /= k;
            for (int i = 0; i < k; i++) { sxx += (tc[i] - mx) * (tc[i] - mx); sxy += (tc[i] - mx) * (of[i] - my); }
            ph0[s2] = my - 0 * mx;                       /* refit below */
            sg[s2].A = sg[s2].A;                         /* (unchanged) */
            nw += k;
        }
        double slope = sxx > 0 ? sxy / sxx : 0;         /* s of offset per s */
        bu = uc * (1 + slope);
        if (bu < 0.03) bu = uc;
        /* the TWIST-Keyer's and FbBalise's units are whole ms: snap when close */
        if (fabs(bu * 1000 - lrint(bu * 1000)) < 0.25) bu = lrint(bu * 1000) / 1000.0;
        V("phase tracking: %d windows, slope %.2e: unit %.3f ms\n", nw, slope, bu * 1000);
        bph = 0;
        (void)ph0;
    }
    V("unit %.2f ms (%.1f wpm), phase %.0f ms\n", bu * 1000, 1.2 / bu, bph * 1000);
    /* per segment: its own phase (to 2 ms), then its llr */
    for (int s = 0; s < ns; s++) {
        double best = bph, bv = -1e300;
        for (double ph = bph - bu / 2; ph < bph + bu / 2; ph += 0.002) {
            double v = seg_loglik(&b, &sg[s], bu, ph, N0);
            if (v > bv) { bv = v; best = ph; }
        }
        V("segment %.2f-%.2f: phase %.0f ms\n", sg[s].t0, sg[s].t1, best * 1000);
        int m = (int)((sg[s].t1 - sg[s].t0 - best) / bu);
        sg[s].l = malloc(m * sizeof(double)); sg[s].n = m;
        for (int i = 0; i < m; i++) sg[s].l[i] = unit_llr(&b, sg[s].t0 + best + i * bu, bu, sg[s].A, N0);
    }

    char text[1024];
    if (stage == 'a' || stage == 'b') {
        for (int s = 0; s < ns; s++) {
            double *l = sg[s].l, *h = NULL;
            if (stage == 'a') {
                h = malloc(sg[s].n * sizeof *h);
                for (int i = 0; i < sg[s].n; i++) h[i] = sg[s].l[i] > 0 ? 20 : -20;
                l = h;
            }
            if (verbose) { for (int i = 0; i < sg[s].n && i < 200; i++) fputc(sg[s].l[i] > 0 ? '1' : '0', stderr); fputc('\n', stderr); }
            decode_dp(l, sg[s].n, text, sizeof text);
            printf("%c %.1f %s\n", stage, sg[s].t0, text);
            free(h);
        }
        return 0;
    }
    /* 5. the copies: the period, from the autocorrelations of all the
     * segments added up (the same period adds up from cycle to cycle) */
    int L = 0;
    {
        int nmax = 0; for (int s = 0; s < ns; s++) if (sg[s].n > nmax) nmax = sg[s].n;
        double bv = -1e300;
        for (int Lc = 30; Lc <= nmax / 2 + 10; Lc++) {
            double r = 0; long k = 0;
            for (int s = 0; s < ns; s++)
                for (int i = 0; i + Lc < sg[s].n; i++) { r += soft(sg[s].l[i]) * soft(sg[s].l[i + Lc]); k++; }
            if (k && r / sqrt((double)k) > bv) { bv = r / sqrt((double)k); L = Lc; }
        }
    }
    V("message period %d units (%.1f s)\n", L, L * bu);
    if (L <= 0) { printf("no period\n"); return 0; }
    double *acc = calloc(L, sizeof *acc), *f1 = malloc(L * sizeof *f1);
    for (int s = 0; s < ns; s++) {
        fold(&sg[s], L, f1);
        rotate_to_gap(f1, L);
        if (stage == 'c') {
            decode_dp(f1, L, text, sizeof text);
            printf("c %.1f %s\n", sg[s].t0, text);
            continue;
        }
        /* align on the sum so far (circular cross-correlation) */
        int br = 0; double bv = -1e300;
        if (s > 0) for (int r = 0; r < L; r++) {
            double v = 0;
            for (int i = 0; i < L; i++) v += soft(acc[i]) * soft(f1[(i + r) % L]);
            if (v > bv) { bv = v; br = r; }
        }
        for (int i = 0; i < L; i++) acc[i] += f1[(i + br) % L];
    }
    if (stage == 'd') {
        rotate_to_gap(acc, L);
        decode_dp(acc, L, text, sizeof text);
        printf("d %s\n", text);
        if (call) known_call(acc, L, call, 1);
    }
    return 0;
}
