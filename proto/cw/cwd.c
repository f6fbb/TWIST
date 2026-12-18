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
#define M_MIN 6.0             /* a character is sure: margin >= this (5: 1 false in ~500) */
#define Z_MIN 8.0             /* the cycles agree: Z >= this */
#define M_MIN_T 6.0           /* the same for the words of one cycle (telemetry) */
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
typedef struct { double t0, t1, A; double *l; int n; int anch; } seg_t;   /* anch: starts at a carrier's end */

/* the CW segments: after each carrier up to the next (the last: up to 70 s
 * after; the first: from the file's start); level: the carrier before */
static int make_segments(const tune_t *tu, int nt, double dur, seg_t *sg)
{
    int ns = 0;
    if (nt > 0 && tu[0].t0 >= 3.5) { sg[ns] = (seg_t){0.25, tu[0].t0, tu[0].A, NULL, 0, 0}; ns++; }
    for (int i = 0; i < nt && ns < 63; i++) {
        double t0 = tu[i].t1, t1 = i + 1 < nt ? tu[i + 1].t0 : fmin(tu[i].t1 + 70, dur);
        if (t1 - t0 < 3) continue;
        sg[ns] = (seg_t){t0, t1, tu[i].A, NULL, 0, 1}; ns++;
    }
    return ns;
}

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

/* ---------------- 7. decoding with the syntax of a beacon ----------------
 * the same as decode_dp, but the text must read
 *     [words] CALL LOC [words]
 * CALL: (L|LL|DL|LD) D L{1,4} [/X{1,3}]   (L letter, D digit, X either)
 * LOC:  [A-R]{2} D D [[A-X]{2}]
 * The other words are free (telemetry, "DE", "VVV"...). An automaton whose
 * states the dynamic programming follows: best[unit][state]. */
enum { G_B, G_F, G_P1, G_PD, G_P2, G_N0, G_S1, G_S2, G_S3, G_S4, G_X0, G_X1, G_X2, G_X3,
       G_L0, G_L1, G_L2, G_L3, G_L4, G_L5, G_L6, G_T0, G_T1, NST };
/* the mode: 0 [words] CALL LOC [words]; 1 CALL LOC only; 2 free words;
 * 3 CALL LOC [words] (after a carrier: the message starts there) */
static int g_mode;
static int g_start(void) { return g_mode == 2 ? G_T0 : G_B; }
static int is_let(int s) { return s >= 0 && s < 26; }
static int is_dig(int s) { return s >= 26 && s < 36; }
/* the states after state st and symbol s (s == NSYM: the space); count */
static int g_next(int st, int s, int *nx)
{
    int k = 0, L = is_let(s), D = is_dig(s), A = L || D, sp = s == NSYM;
    switch (st) {
    case G_B:                                   /* words before: mode 0 */
        if ((A || s == 36) && g_mode == 0) nx[k++] = G_F;
        if (L) nx[k++] = G_P1;
        if (D) nx[k++] = G_PD;
        break;
    case G_F:
        if (sp) nx[k++] = G_B; else if (s < NSYM) nx[k++] = G_F;
        break;
    case G_P1:
        if (L) nx[k++] = G_P2;
        if (D) { nx[k++] = G_N0; nx[k++] = G_P2; }
        break;
    case G_PD: if (L) nx[k++] = G_P2; break;
    case G_P2: if (D) nx[k++] = G_N0; break;
    case G_N0: if (L) nx[k++] = G_S1; break;
    case G_S1: case G_S2: case G_S3: case G_S4:
        if (L && st != G_S4) nx[k++] = st + 1;
        if (s == 36) nx[k++] = G_X0;
        if (sp) nx[k++] = G_L0;
        break;
    case G_X0: if (A) nx[k++] = G_X1; break;
    case G_X1: case G_X2: case G_X3:
        if (A && st != G_X3) nx[k++] = st + 1;
        if (sp) nx[k++] = G_L0;
        break;
    case G_L0: if (L && s < 18) nx[k++] = G_L1; break;
    case G_L1: if (L && s < 18) nx[k++] = G_L2; break;
    case G_L2: if (D) nx[k++] = G_L3; break;
    case G_L3: if (D) nx[k++] = G_L4; break;
    case G_L4:
        if (L && s < 24) nx[k++] = G_L5;
        if (sp && (g_mode == 0 || g_mode == 3)) nx[k++] = G_T0;
        break;
    case G_L5: if (L && s < 24) nx[k++] = G_L6; break;
    case G_L6: if (sp && (g_mode == 0 || g_mode == 3)) nx[k++] = G_T0; break;
    case G_T0: if (s < NSYM) nx[k++] = G_T1; break;
    case G_T1:
        if (sp) nx[k++] = G_T0; else if (s < NSYM) nx[k++] = G_T1;
        break;
    }
    return k;
}
static int g_boundary(int st) { return st == G_B || st == G_L0 || st == G_T0; }
static int g_final(int st) { return st == G_L4 || st == G_L6 || st == G_T1 || (g_mode == 2 && st == G_T0); }   /* free: maybe nothing */

/* l[0..n): llr; text; bits (optional, n): the units of the decoded text;
 * margin (optional, one per character of text, spaces included = 1e9): the
 * score of the best text minus that of the best path putting something
 * else (another symbol, or the same shifted) where this character is - the
 * confidence of each character, in the units of the score (sum of l/2) */
static double decode_syntax(const double *l, int n, char *text, int tmax, unsigned char *bits, double *margin)
{
    static unsigned char pat[NSYM + 2][24]; static int plen[NSYM + 2]; static int init;
    if (!init) {
        for (int s = 0; s < NSYM; s++) plen[s] = pattern(s, pat[s]);
        plen[NSYM] = 4; memset(pat[NSYM], 0, 4);
        plen[NSYM + 1] = 1; pat[NSYM + 1][0] = 0;
        init = 1;
    }
    long N = (long)(n + 1) * NST;
    double *best = malloc(N * sizeof *best), *bwd = malloc(N * sizeof *bwd);
    int *from = malloc(N * sizeof *from); short *sym = malloc(N * sizeof *sym);
    double *lead = malloc((n + 1) * sizeof *lead), *trail = malloc((n + 1) * sizeof *trail);
    lead[0] = 0; for (int i = 0; i < n; i++) lead[i + 1] = lead[i] - l[i] / 2;      /* silence 0..i */
    trail[n] = 0; for (int i = n - 1; i >= 0; i--) trail[i] = trail[i + 1] - l[i] / 2; /* silence i..n */
    /* the score of a token s at unit i */
#define TOK(i, s) ({ double _v = 0; for (int _q = 0; _q < plen[s]; _q++) _v += pat[s][_q] ? l[(i) + _q] / 2 : -l[(i) + _q] / 2; _v; })
    for (long i = 0; i < N; i++) { best[i] = -1e300; bwd[i] = -1e300; from[i] = -1; sym[i] = -1; }
    for (int i = 0; i <= n; i++) best[(long)i * NST + g_start()] = lead[i];
    for (int i = 0; i < n; i++)
        for (int st = 0; st < NST; st++) {
            double b0 = best[(long)i * NST + st];
            if (b0 < -1e299) continue;
            for (int s = 0; s <= NSYM + 1; s++) {
                int e = i + plen[s];
                if (e > n) continue;
                int nx[3], k;
                if (s == NSYM + 1) { if (!g_boundary(st)) continue; nx[0] = st; k = 1; }
                else k = g_next(st, s, nx);
                if (!k) continue;
                double sc = b0 + TOK(i, s);
                for (int q = 0; q < k; q++) {
                    long id = (long)e * NST + nx[q];
                    if (sc > best[id]) { best[id] = sc; from[id] = i * NST + st; sym[id] = s; }
                }
            }
        }
    /* backward: the best from unit i in state st to the end */
    for (int i = n; i >= 0; i--)
        for (int st = 0; st < NST; st++) {
            double v = g_final(st) ? trail[i] : -1e300;
            for (int s = 0; s <= NSYM + 1 && i < n; s++) {
                int e = i + plen[s];
                if (e > n) continue;
                int nx[3], k;
                if (s == NSYM + 1) { if (!g_boundary(st)) continue; nx[0] = st; k = 1; }
                else k = g_next(st, s, nx);
                if (!k) continue;
                double t = TOK(i, s);
                for (int q = 0; q < k; q++) {
                    double w = bwd[(long)e * NST + nx[q]];
                    if (w > -1e299 && t + w > v) v = t + w;
                }
            }
            bwd[(long)i * NST + st] = v;
        }
    long endid = -1; double bs = -1e300;
    for (int i = n; i >= 0; i--)
        for (int st = 0; st < NST; st++)
            if (g_final(st) && best[(long)i * NST + st] + trail[i] > bs) { bs = best[(long)i * NST + st] + trail[i]; endid = (long)i * NST + st; }
    if (bits && n > 0) memset(bits, 0, (size_t)n);
    char tmp[1024]; int ti[1024], te[1024], k = 0;
    for (long id = endid; id >= 0 && from[id] >= 0 && k < 1023; id = from[id]) {
        int s = sym[id], i0 = from[id] / NST;
        if (bits) for (int q = 0; q < plen[s]; q++) bits[i0 + q] = pat[s][q];
        if (s < NSYM + 1) { tmp[k] = s == NSYM ? ' ' : ALPHA[s]; ti[k] = i0; te[k] = (int)(id / NST); k++; }
    }
    int j = 0;
    while (k > 0 && j < tmax - 1) {
        k--; text[j] = tmp[k];
        if (margin) {
            if (tmp[k] == ' ') margin[j] = 1e9;
            else {
                /* the best path whose token over the middle of this one differs */
                int mid = (ti[k] + te[k]) / 2; double alt = -1e300;
                for (int i = mid + 1; i <= n; i++)            /* still the leading silence */
                    if (bwd[(long)i * NST + g_start()] > -1e299 && lead[i] + bwd[(long)i * NST + g_start()] > alt) alt = lead[i] + bwd[(long)i * NST + g_start()];
                for (int i = 0; i <= mid; i++)                /* already the trailing silence */
                    for (int st = 0; st < NST; st++)
                        if (g_final(st) && best[(long)i * NST + st] > -1e299 && best[(long)i * NST + st] + trail[i] > alt) alt = best[(long)i * NST + st] + trail[i];
                for (int i = mid - 23 < 0 ? 0 : mid - 23; i <= mid; i++)
                    for (int st = 0; st < NST; st++) {
                        double b0 = best[(long)i * NST + st];
                        if (b0 < -1e299) continue;
                        for (int s = 0; s <= NSYM + 1; s++) {
                            int e = i + plen[s];
                            if (e > n || e <= mid) continue;
                            if (i == ti[k] && e == te[k] && ALPHA[s] == tmp[k] && s < NSYM) continue;   /* this one */
                            int nx[3], kk;
                            if (s == NSYM + 1) { if (!g_boundary(st)) continue; nx[0] = st; kk = 1; }
                            else kk = g_next(st, s, nx);
                            double t = kk ? TOK(i, s) : 0;
                            for (int q = 0; q < kk; q++) {
                                double w = bwd[(long)e * NST + nx[q]];
                                if (w > -1e299 && b0 + t + w > alt) alt = b0 + t + w;
                            }
                        }
                    }
                margin[j] = bs - alt;
            }
        }
        j++;
    }
    text[j] = 0;
    while (j > 0 && text[j - 1] == ' ') text[--j] = 0;
#undef TOK
    free(best); free(bwd); free(from); free(sym); free(lead); free(trail);
    return endid < 0 ? -1e300 : bs;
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
static int rotate_to_gap(double *f, int L)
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
    return best % L;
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

/* ---------------- 8. word by word (telemetry) ----------------
 * the fixed words (CALL LOC) are added over all the copies, the others
 * (telemetry...) are decoded cycle by cycle, from that cycle's copies only */

/* "CALL LOC" in text (the first such pair of words), into cl; 0 if none */
static int nfa_accepts(const char *t)
{
    int set[NST] = {0}, nxt[NST];
    set[G_B] = 1;
    for (; *t; t++) {
        int sy = *t == ' ' ? NSYM : (int)(strchr(ALPHA, *t) ? strchr(ALPHA, *t) - ALPHA : -1);
        if (sy < 0) return 0;
        memset(nxt, 0, sizeof nxt);
        for (int st = 0; st < NST; st++) if (set[st]) {
            int nx[3], k = g_next(st, sy, nx);
            for (int q = 0; q < k; q++) nxt[nx[q]] = 1;
        }
        memcpy(set, nxt, sizeof set);
    }
    return set[G_L4] || set[G_L6];
}
static int extract_cl(const char *text, char *cl)
{
    char w[32][1024]; int nw = 0;
    char tmp[1024]; snprintf(tmp, sizeof tmp, "%s", text);
    for (char *p = strtok(tmp, " "); p && nw < 32; p = strtok(NULL, " ")) snprintf(w[nw++], 1024, "%s", p);
    int m = g_mode; g_mode = 1;
    for (int i = 0; i + 1 < nw; i++) {
        char c[2100]; snprintf(c, sizeof c, "%.1000s %.1000s", w[i], w[i + 1]);
        if (strlen(c) > 120) continue;
        if (nfa_accepts(c)) { strcpy(cl, c); g_mode = m; return 1; }
    }
    g_mode = m; return 0;
}
/* the copies of pattern b (m units) in l[0..n): starts into pos (max), in
 * order; a copy: a peak of the matched filter at least zmin sd above its
 * mean, the copies not overlapping. Returns their number; *sum: scores */
static int find_copies(const double *l, int n, const unsigned char *b, int m, double zmin, int *pos, int max, double *sum)
{
    int np = n - m + 1; if (np <= 0) return 0;
    double *v = malloc(np * sizeof *v), mu = 0, sd = 0;
    for (int p = 0; p < np; p++) {
        double x = 0;
        for (int i = 0; i < m; i++) x += b[i] ? l[p + i] / 2 : -l[p + i] / 2;
        v[p] = x; mu += x;
    }
    /* robust: median and MAD (most positions are not a copy) */
    double *w = malloc(np * sizeof *w);
    memcpy(w, v, np * sizeof *w); qsort(w, np, sizeof *w, cmpd); mu = w[np / 2];
    for (int p = 0; p < np; p++) w[p] = fabs(v[p] - mu);
    qsort(w, np, sizeof *w, cmpd); sd = 1.4826 * w[np / 2] + 1e-12;
    free(w);
    int k = 0; *sum = 0;
    char *used = calloc(np, 1);
    while (k < max) {
        int bp = -1; double bv = -1e300;
        for (int p = 0; p < np; p++) if (!used[p] && v[p] > bv) { bv = v[p]; bp = p; }
        /* a copy: far above the others (weak signals), or most of its
         * units agreeing (strong signals, whose side lobes are large too) */
        double a = 0; for (int i = 0; i < m; i++) a += fabs(l[bp + i]) / 2;
        if (bp < 0 || ((bv - mu) / sd < zmin && bv < 0.6 * a)) break;
        pos[k++] = bp; *sum += bv;
        for (int p = bp - m + 1; p < bp + m; p++) if (p >= 0 && p < np) used[p] = 1;
    }
    free(v); free(used);
    for (int i = 1; i < k; i++) for (int j = i; j > 0 && pos[j] < pos[j - 1]; j--) { int t = pos[j]; pos[j] = pos[j - 1]; pos[j - 1] = t; }
    return k;
}
/* prints the text, doubtful characters (margin < M_MIN) in lower case */
static double show(const char *t, const double *mg, char *out)
{
    double mm = 1e9; int i;
    for (i = 0; t[i]; i++) {
        if (mg[i] < mm) mm = mg[i];
        out[i] = mg[i] < M_MIN ? (char)tolower((unsigned char)t[i]) : t[i];
    }
    out[i] = 0;
    return mm;
}
static int wordwise(seg_t *sg, int ns, const char *cand, double bu, char *res)
{
    /* 1. the cycles aligned on the carrier's end (a few units of play) */
    int nmax = 0; for (int s = 0; s < ns; s++) if (sg[s].n > nmax) nmax = sg[s].n;
    double *S = calloc(nmax + 16, sizeof *S);
    int first = 1;
    for (int s = 0; s < ns; s++) {
        if (!sg[s].anch) continue;
        int bl = 0; double bv = -1e300;
        if (!first) for (int lag = -8; lag <= 8; lag++) {
            double v = 0;
            for (int i = 0; i < sg[s].n; i++) { int j = i + lag; if (j >= 0 && j < nmax) v += soft(S[j]) * soft(sg[s].l[i]); }
            if (v > bv) { bv = v; bl = lag; }
        }
        for (int i = 0; i < sg[s].n; i++) { int j = i + bl; if (j >= 0 && j < nmax) S[j] += sg[s].l[i]; }
        first = 0;
    }
    /* 2. the candidates for the fixed words: the period's, the carrier's */
    char c[2][1024]; int nc = 0;
    if (verbose) { char t[1024]; g_mode = 3; decode_syntax(S, nmax, t, sizeof t, NULL, NULL); printf("aligned on the carriers: %s\n", t); }
    if (cand && extract_cl(cand, c[nc])) nc++;
    { char t[1024]; g_mode = 3; if (decode_syntax(S, nmax, t, sizeof t, NULL, NULL) > -1e299 && extract_cl(t, c[nc])) {
        if (!nc || strcmp(c[0], c[nc])) nc++; } }
    free(S);
    if (!nc) { printf("w -\n"); return 0; }
    /* 3. the best: the most of its copies found */
    int bi = 0; double bsum = -1e300;
    for (int k = 0; k < nc; k++) {
        unsigned char b[1024]; int m = text_pattern(c[k], b); double tot = 0;
        for (int s = 0; s < ns; s++) { int pos[16]; double su; find_copies(sg[s].l, sg[s].n, b, m, 4, pos, 16, &su); tot += su; }
        V("fixed words \"%s\": %.1f\n", c[k], tot);
        if (tot > bsum) { bsum = tot; bi = k; }
    }
    /* 4. all its copies, added; each cycle's apart for the verification;
     * the text of the sum gives the copies again (3 times at most) */
    char cl[1024]; strcpy(cl, c[bi]);
    unsigned char b[1024]; int m = 0, pre = 3, post = 30, M = 0;   /* post: room for a longer word */
    double *G = NULL, *Fc = NULL;
    int pos[64][16], npos[64], ncyc = 0;
    for (int it = 0; it < 3; it++) {
        m = text_pattern(cl, b); M = pre + m + post;
        free(G); free(Fc);
        G = calloc(M, sizeof *G); Fc = calloc((size_t)ns * M, sizeof *Fc);
        ncyc = 0;
        for (int s = 0; s < ns; s++) {
            double su;
            npos[s] = find_copies(sg[s].l, sg[s].n, b, m, 5, pos[s], 16, &su);
            if (npos[s]) ncyc++;
            for (int k = 0; k < npos[s]; k++)
                for (int i = 0; i < M; i++) {
                    int j = pos[s][k] - pre + i;
                    double x = j >= 0 && j < sg[s].n ? sg[s].l[j] : 0;
                    G[i] += x; Fc[(size_t)s * M + i] += x;
                }
        }
        char t2[1024], cl2[1024];
        g_mode = 3;
        if (decode_syntax(G, M, t2, sizeof t2, NULL, NULL) < -1e299 || !extract_cl(t2, cl2)) break;
        V("pass %d: \"%s\" (%d cycles) -> \"%s\"\n", it, cl, ncyc, cl2);
        if (!strcmp(cl2, cl)) break;
        strcpy(cl, cl2);
    }
    if (verbose) for (int s = 0; s < ns; s++) { printf("  copies %.1f:", sg[s].t0); for (int k = 0; k < npos[s]; k++) printf(" %d", pos[s][k]); printf(" (of %d)\n", sg[s].n); }
    /* the text of the sum: CALL LOC then whatever follows in the window
     * (only CALL LOC kept, with their margins) */
    char t[1024], o[1024]; double mg[1024];
    if (!ncyc) { printf("w -\n"); free(G); free(Fc); g_mode = 0; return 0; }
    g_mode = 3;
    decode_syntax(G, M, t, sizeof t, NULL, mg);
    { int sp = 0, j = 0;
      for (; t[j]; j++) if (t[j] == ' ' && ++sp == 2) break;
      t[j] = 0; }
    double mm = show(t, mg, o);
    /* leave-one-cycle-out, as in stage d */
    double Z = 0; int nz = 0;
    if (ncyc >= 2) {
        double *q = malloc(M * sizeof *q); unsigned char *bb = malloc(M); char lt[1024];
        for (int s = 0; s < ns; s++) {
            if (!npos[s]) continue;
            const double *F = Fc + (size_t)s * M;
            for (int i = 0; i < M; i++) q[i] = G[i] - F[i];
            decode_syntax(q, M, lt, sizeof lt, bb, NULL);   /* (mode 3) */
            double mu = 0, w2 = 0, fm = 0, fv = 0, cc = 0;
            for (int i = 0; i < M; i++) { mu += bb[i]; fm += F[i]; }
            mu /= M; fm /= M;
            for (int i = 0; i < M; i++) { w2 += (bb[i] - mu) * (bb[i] - mu); fv += (F[i] - fm) * (F[i] - fm); cc += (bb[i] - mu) * F[i]; }
            Z += cc / sqrt(w2 * fv / M + 1e-30); nz++;
        }
        Z /= sqrt((double)nz);
        free(q); free(bb);
    }
    int wok = mm >= M_MIN && nz && Z >= Z_MIN;
    printf("w %s Z=%.1f M=%.1f %s\n", o, Z, mm, wok ? "OK" : "?");
    strcpy(res, o);
    /* 5. the rest of each cycle: after each copy, up to the next (or 10 s
     * at most), the copies of a cycle added */
    g_mode = 2;
    int tmax = (int)(10 / bu);
    for (int s = 0; s < ns; s++) {
        if (!npos[s]) continue;
        int len = tmax;
        for (int k = 0; k < npos[s]; k++) {
            int a = pos[s][k] + m, e = k + 1 < npos[s] ? pos[s][k + 1] : sg[s].n;
            if (e - a < len) len = e - a;
        }
        if (len < 8) continue;
        double *R = calloc(len, sizeof *R);
        for (int k = 0; k < npos[s]; k++) for (int i = 0; i < len; i++) R[i] += sg[s].l[pos[s][k] + m + i];
        if (decode_syntax(R, len, t, sizeof t, NULL, mg) > -1e299 && t[0]) {
            double m2 = show(t, mg, o);
            printf("t %.1f %s M=%.1f %s\n", sg[s].t0, o, m2, m2 >= M_MIN_T ? "OK" : "?");
        }
        free(R);
    }
    g_mode = 0;
    free(G); free(Fc);
    return wok;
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

    seg_t sg[64]; int ns = make_segments(tu, nt, (double)n / fs, sg);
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
    /* the carriers again, now on the units' grid: a carrier is on all the
     * time; a dense CW message can pass for one at the 4 s scale, but half
     * of its units are off. Level: the carriers' median */
    {
        double As[64]; for (int i = 0; i < nt; i++) As[i] = tu[i].A;
        qsort(As, nt, sizeof *As, cmpd);
        double Am = As[nt / 2];
        int k = 0;
        for (int i = 0; i < nt; i++) {
            /* log-likelihood ratio: all on, against on or off at random
             * (a unit: log 2 - log(1 + e^-l)); > 0: a carrier */
            double G = 0; int all = 0;
            for (double t = tu[i].t0 + 0.3; t + bu <= tu[i].t1 - 0.3; t += bu, all++) {
                double l = unit_llr(&b, t, bu, Am, N0);
                G += log(2) - (l < -30 ? -l : log1p(exp(-l)));
            }
            V("carrier %.2f - %.2f: %.1f per unit%s\n", tu[i].t0, tu[i].t1, all ? G / all : 0, G <= 0 ? ": CW, not a carrier" : "");
            if (G > 0) tu[k++] = tu[i];
        }
        if (k < nt) {
            for (int s = 0; s < ns; s++) free(sg[s].l);
            nt = k; ns = make_segments(tu, nt, (double)n / fs, sg);
        }
    }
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
    double *F = malloc((size_t)ns * L * sizeof *F);   /* each cycle, aligned */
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
        for (int i = 0; i < L; i++) { acc[i] += f1[(i + br) % L]; F[(size_t)s * L + i] = f1[(i + br) % L]; }
    }
    if (stage == 'd') {
        int rot = rotate_to_gap(acc, L);
        for (int s = 0; s < ns; s++) {
            for (int i = 0; i < L; i++) f1[i] = F[(size_t)s * L + (i + rot) % L];
            memcpy(F + (size_t)s * L, f1, L * sizeof *f1);
        }
        decode_dp(acc, L, text, sizeof text);
        printf("d %s\n", text);
        char gt[1024]; unsigned char *bits = malloc(L);
        double mg[1024];
        double gs = decode_syntax(acc, L, gt, sizeof gt, bits, mg);
        /* verification, leaving each cycle out in turn: the text decoded from
         * the others, against that cycle (the best shift); in noise about
         * N(0,1) per cycle before the shift's choice; Z: their sum / sqrt */
        double Z = 0; int nz = 0, agree = 0, gacc = 0;
        if (ns >= 2) {
            double *o = malloc(L * sizeof *o); unsigned char *bb = malloc(L); char lt[1024];
            for (int s = 0; s < ns; s++) {
                const double *Fs = F + (size_t)s * L;
                for (int i = 0; i < L; i++) o[i] = acc[i] - Fs[i];
                decode_syntax(o, L, lt, sizeof lt, bb, NULL);
                agree += !strcmp(lt, gt);
                double m = 0; for (int i = 0; i < L; i++) m += bb[i]; m /= L;
                double w2 = 0; for (int i = 0; i < L; i++) w2 += (bb[i] - m) * (bb[i] - m);
                double fm = 0, fv = 0;
                for (int i = 0; i < L; i++) fm += Fs[i];
                fm /= L;
                for (int i = 0; i < L; i++) fv += (Fs[i] - fm) * (Fs[i] - fm);
                fv /= L;
                double bz = -1e300;
                for (int r = -3; r <= 3; r++) {          /* a few units: the alignment is known */
                    double c = 0;
                    for (int i = 0; i < L; i++) c += (bb[i] - m) * Fs[((i + r) % L + L) % L];
                    double z = c / sqrt(w2 * fv + 1e-30);
                    if (z > bz) bz = z;
                }
                V("  cycle %d: %s z=%.1f\n", s, lt, bz);
                Z += bz; nz++;
            }
            Z /= sqrt((double)nz);
            free(o); free(bb);
        }
        if (gs > -1e299) {
            /* accepted: every character sure (margin >= 3) and the cycles
             * agreeing (Z >= 8, needs 2 cycles); doubtful characters in
             * lower case. Thresholds from simulations: 0 false of 105 */
            double mm = 1e9;
            char shown[1024];
            for (int i = 0; gt[i]; i++) {
                if (mg[i] < mm) mm = mg[i];
                shown[i] = mg[i] < M_MIN ? (char)tolower((unsigned char)gt[i]) : gt[i];
                shown[i + 1] = 0;
            }
            int ok = mm >= M_MIN && nz && Z >= Z_MIN;
            gacc = ok;
            printf("g %s Z=%.1f A=%d/%d M=%.1f %s\n", shown, nz ? Z : 0.0, agree, nz, mm > 1e8 ? 0 : mm, ok ? "OK" : "?");
            if (verbose) { printf("margins:"); for (int i = 0; gt[i]; i++) if (gt[i] != ' ') printf(" %c%.1f", gt[i], mg[i]); printf("\n"); }
        }
        else printf("g - Z=0\n");
        /* the result: the period's text if accepted (a fixed message: all
         * its copies), else the word-by-word fixed words if accepted */
        char wr[1024] = "";
        int wok = wordwise(sg, ns, gs > -1e299 ? gt : NULL, bu, wr);
        int gok = gs > -1e299 && gacc;
        /* (from the period, only CALL LOC: words that change from cycle to
         * cycle, added, can look consistent; they are the t lines' job) */
        char gcl[1024];
        if (gok && extract_cl(gt, gcl)) printf("r %s OK\n", gcl);
        else if (wok) printf("r %s OK\n", wr);
        else printf("r %s ?\n", wr[0] ? wr : "-");
        free(bits);
        if (call) known_call(acc, L, call, 1);
    }
    return 0;
}
