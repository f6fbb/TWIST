/*
 * cwdec.c - The CW decoder of beacons (cwdec.h): the steps
 *
 *  1. the beacon's tone: the strongest line of the averaged spectrum in
 *     the search zone (the carriers dominate);
 *  2. the carriers: runs of steady energy of 3 s or more (a dash lasts
 *     0.4 s at most); their end is the origin of times of the CW after;
 *  3. the unit (1200/wpm ms): the rhythm of the dots (a line at 1/(2u) in
 *     the energy), then refined by tracking the phase of the units' grid;
 *     the carriers checked again on that grid (a dense CW message can
 *     pass for a carrier at the 4 s scale, not unit by unit);
 *  4. each unit integrated coherently (matched filter) and turned into a
 *     log-likelihood ratio on/off, with the level of the carrier of the
 *     same cycle (fading weighs each cycle by itself);
 *  5. the copies of the message: its period (autocorrelation of all the
 *     cycles), the copies added within each cycle and from cycle to cycle
 *     (sums of log-likelihoods: the optimal combining);
 *  6. decoding: dynamic programming over the Morse codes, constrained by
 *     the syntax of a beacon ([words] CALL LOC [words]), with the margin
 *     of each character (best text against the best that puts something
 *     else there) and the agreement of the cycles (each one left out in
 *     turn);
 *  7. word by word: the fixed words found in every copy (matched filter)
 *     and added, the other words (telemetry) decoded cycle by cycle.
 *
 * The thresholds come from simulations (tests/gen_cw.c): no false
 * decode accepted in about 1500 files, noise-only cycles included.
 */
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <fftw3.h>
#include "cwdec.h"
#include "twbb.h"                 /* tw_fftw_lock: the FFTW planner is shared */

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define V(...) do { if (lg) fprintf(lg, __VA_ARGS__); } while (0)

#define M_MIN   8.0   /* a character is sure: margin >= this (6: a Z read ME, 1 in ~200 files) */
#define Z_MIN   8.0   /* the cycles agree: Z >= this                         */
#define M_MIN_T 8.0   /* the same for the words of one cycle (telemetry)     */
#define MAXSEG  64
#define TXT     1024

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
/* the spacing of the keyer, in units: between letters lg (3 standard,
 * some keyers 4 or 5), between words wg (7 standard, 11 seen) */
typedef struct { int lg, wg; } spacing_t;
static const spacing_t STD_SPACING = {3, 7};

static int text_pattern(const char *t, unsigned char *b, int max, spacing_t sp)
{
    int n = 0;
    for (; *t; t++) {
        if (n + 40 > max) break;
        if (*t == ' ') { for (int i = 0; i < sp.wg - sp.lg; i++) b[n++] = 0; continue; }
        const char *q = strchr(ALPHA, toupper((unsigned char)*t));
        if (!q) continue;
        n += pattern((int)(q - ALPHA), b + n);
        for (int i = 3; i < sp.lg; i++) b[n++] = 0;
    }
    return n;
}
/* the tokens of the decoders: each letter with 3, 4 or 5 units of gap
 * after it (NV variants: keyers that space their letters more), a word
 * space (3 units after a letter's gap: words at 6 units or more), one
 * more unit of silence (after a space) */
#define NV   3
#define T_SP (NSYM * NV)
#define T_SL (T_SP + 1)
#define NTOK (T_SL + 1)
typedef struct { unsigned char p[NTOK][26]; int n[NTOK]; } tokens_t;
static void tokens(tokens_t *k)
{
    for (int s = 0; s < NSYM; s++)
        for (int v = 0; v < NV; v++) {
            int t = s * NV + v;
            k->n[t] = pattern(s, k->p[t]);
            for (int i = 0; i < v; i++) k->p[t][k->n[t]++] = 0;
        }
    k->n[T_SP] = 3; memset(k->p[T_SP], 0, 3);
    k->n[T_SL] = 1; k->p[T_SL][0] = 0;
}
/* the symbol of a token for the automaton (NSYM: the space), its character */
static int tok_sym(int t) { return t < T_SP ? t / NV : NSYM; }

/* the spacing seen in a decode: letter gaps (3 + variant) and word gaps */
typedef struct { int lg[NV]; int w[64], wn; } gapstat_t;     /* w: the word gaps seen */

static int cmpd(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}
static double soft(double l) { return tanh(l / 2); }

/* ---------------- the signal at the beacon's tone ----------------
 * C[j] = sum of x[k] e^{-j 2 pi f k / fs} over the samples before the
 * millisecond j: the coherent sum over [t0, t1) is C[t1] - C[t0], to the
 * millisecond (the units of the keyers are whole milliseconds) */
#define BBR 1000.0
typedef struct { double *C; long n; int fs; double f; } bb_t;     /* C: re, im pairs */
static int bb_make(bb_t *b, const float *x, long n, int fs, double f)
{
    long nj = (long)(n / (fs / BBR));
    b->C = malloc(2 * (nj + 1) * sizeof *b->C);
    if (!b->C) return -1;
    b->n = nj; b->fs = fs; b->f = f;
    double ar = 0, ai = 0, pr = 1, pi = 0;
    double rr = cos(-2 * M_PI * f / fs), ri = sin(-2 * M_PI * f / fs);
    long k = 0;
    b->C[0] = b->C[1] = 0;
    for (long j = 1; j <= nj; j++) {
        long e = (long)llround(j * (fs / BBR));
        if (e > n) e = n;
        for (; k < e; k++) {
            ar += x[k] * pr; ai += x[k] * pi;
            double t = pr * rr - pi * ri; pi = pr * ri + pi * rr; pr = t;
            if ((k & 1023) == 1023) { double m = hypot(pr, pi); pr /= m; pi /= m; }
        }
        b->C[2 * j] = ar; b->C[2 * j + 1] = ai;
    }
    return 0;
}
static double bb_energy(const bb_t *b, double t0, double t1)
{
    long a = lround(t0 * BBR), e = lround(t1 * BBR);
    if (a < 0) a = 0;
    if (e > b->n) e = b->n;
    if (e <= a) return 0;
    double re = b->C[2 * e] - b->C[2 * a], im = b->C[2 * e + 1] - b->C[2 * a + 1];
    return re * re + im * im;
}

/* ---------------- 1. the tone ---------------- */
/* the tone, and the noise beside it: the median of the averaged spectrum
 * (Hann, 1 Hz) from 30 to 150 Hz on either side - per sample, as the
 * detector wants it (*N0). Windowed, so that a strong carrier does not
 * leak there; beside the tone, because the noise of a receiver is seldom
 * white (14 to 16 dB lower near the tone than over the band, seen) */
static int cmpd(const void *a, const void *b);
static double find_freq(const float *x, long n, int fs, double fc, double tol, double *N0)
{
    int N = fs;                                  /* 1 s: 1 Hz bins */
    double *in = fftw_malloc(sizeof(double) * N);
    fftw_complex *out = fftw_malloc(sizeof(fftw_complex) * (N / 2 + 1));
    double *P = calloc(N / 2 + 1, sizeof *P);
    if (!in || !out || !P) { fftw_free(in); fftw_free(out); free(P); return -1; }
    long nseg = 0;
    double w2 = 0;
    for (int i = 0; i < N; i++) { double w = 0.5 - 0.5 * cos(2 * M_PI * i / N); w2 += w * w; }
    tw_fftw_lock();
    fftw_plan p = fftw_plan_dft_r2c_1d(N, in, out, FFTW_ESTIMATE);
    tw_fftw_unlock();
    for (long s = 0; s + N <= n; s += N / 2) {
        for (int i = 0; i < N; i++) in[i] = x[s + i] * (0.5 - 0.5 * cos(2 * M_PI * i / N));
        fftw_execute(p);
        for (int i = 0; i <= N / 2; i++) P[i] += out[i][0] * out[i][0] + out[i][1] * out[i][1];
        nseg++;
    }
    int lo = (int)(fc - tol), hi = (int)(fc + tol);
    if (lo < 1) lo = 1;
    if (hi > N / 2 - 1) hi = N / 2 - 1;
    int best = lo;
    for (int i = lo; i <= hi; i++) if (P[i] > P[best]) best = i;
    double a = P[best - 1], b = P[best], c = P[best + 1], den = a - 2 * b + c;
    double d = den != 0 ? (a - c) / (2 * den) : 0;              /* parabolic refinement */
    double f = best + (fabs(d) < 1 ? d : 0);
    /* the noise: |FFT|^2 of white noise of variance s2 is s2 * sum(w^2) */
    double v[242]; int k = 0;
    for (int o = 30; o <= 150; o++) {
        int a = (int)lrint(f) - o, b2 = (int)lrint(f) + o;
        if (a >= 1) v[k++] = P[a];
        if (b2 <= N / 2 - 1) v[k++] = P[b2];
    }
    qsort(v, k, sizeof *v, cmpd);
    *N0 = k && nseg ? v[k / 2] / (nseg * w2) : -1;
    tw_fftw_lock(); fftw_destroy_plan(p); tw_fftw_unlock();
    fftw_free(in); fftw_free(out); free(P);
    return f;
}

/* the noise beside the tone f measured during the carriers only (steady:
 * nothing of a keying - CW, frames - spread around the tone there): the
 * same median of the averaged spectrum. -1 if less than 4 s of carrier */
typedef struct { double t0, t1, A; } tune_t;     /* A: energy per sample^2 */
static double noise_on_carriers(const float *x, long n, int fs, double f, const tune_t *tu, int nt)
{
    int N = fs;
    double *in = fftw_malloc(sizeof(double) * N);
    fftw_complex *out = fftw_malloc(sizeof(fftw_complex) * (N / 2 + 1));
    double *P = calloc(N / 2 + 1, sizeof *P);
    if (!in || !out || !P) { fftw_free(in); fftw_free(out); free(P); return -1; }
    tw_fftw_lock();
    fftw_plan p = fftw_plan_dft_r2c_1d(N, in, out, FFTW_ESTIMATE);
    tw_fftw_unlock();
    long nseg = 0; double w2 = 0;
    for (int i = 0; i < N; i++) { double w = 0.5 - 0.5 * cos(2 * M_PI * i / N); w2 += w * w; }
    for (int c = 0; c < nt; c++) {
        long a = (long)((tu[c].t0 + 0.3) * fs), e = (long)((tu[c].t1 - 0.3) * fs);
        if (e > n) e = n;
        for (long s0 = a; s0 + N <= e; s0 += N / 2) {
            for (int i = 0; i < N; i++) in[i] = x[s0 + i] * (0.5 - 0.5 * cos(2 * M_PI * i / N));
            fftw_execute(p);
            for (int i = 0; i <= N / 2; i++) P[i] += out[i][0] * out[i][0] + out[i][1] * out[i][1];
            nseg++;
        }
    }
    double N0 = -1;
    if (nseg >= 8) {
        double v[242]; int k = 0;
        for (int o = 30; o <= 150; o++) {
            int a = (int)lrint(f) - o, b2 = (int)lrint(f) + o;
            if (a >= 1) v[k++] = P[a];
            if (b2 <= N / 2 - 1) v[k++] = P[b2];
        }
        qsort(v, k, sizeof *v, cmpd);
        if (k) N0 = v[k / 2] / (nseg * w2);
    }
    tw_fftw_lock(); fftw_destroy_plan(p); tw_fftw_unlock();
    fftw_free(in); fftw_free(out); free(P);
    return N0;
}

/* ---------------- 2. the carriers ---------------- */
static int find_tunes(const bb_t *b, double N0, tune_t *tu, int max)
{
    /* coherent 0.5 s blocks, their mean over 4 s; the level of the
     * carriers: the 90th percentile of that mean within +-45 s (carriers
     * may be short - 5 s in 40, F1ZXK - and dense CW comes to half their
     * level); a carrier: above 0.7 of the level, until below 0.55, gaps
     * of less than 2 s merged, 3 s at least */
    double B = 0.5, T = (double)b->n / BBR;
    int nb = (int)(T / B), w = 8, win = 90;
    if (nb < 8) return 0;
    double nB = B * b->fs, Nb = N0 * nB;
    double *e = malloc(nb * sizeof *e), *s = malloc(nb * sizeof *s), *lv = malloc(nb * sizeof *lv);
    double *tmp = malloc((2 * win + 1) * sizeof *tmp);
    if (!e || !s || !lv || !tmp) { free(e); free(s); free(lv); free(tmp); return -1; }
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
        lv[i] = tmp[(int)(0.9 * (k - 1))];
    }
    int n = 0, in = 0, st = 0;
    int rs[256], re[256], nr = 0;
    double sd = Nb * sqrt(2.0 / w);                   /* noise of s, signal-free */
    for (int i = 0; i <= nb; i++) {
        int on = i < nb && lv[i] > 4 * sd && (in ? s[i] > 0.55 * lv[i] : s[i] > 0.7 * lv[i]);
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
        if (best0 < 0) best0 = 0;
        if (best1 > T) best1 = T;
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
    if (x < 3.75) {
        double t = x / 3.75; t *= t;
        return log(1 + t * (3.5156229 + t * (3.0899424 + t * (1.2067492 + t * (0.2659732 + t * (0.0360768 + t * 0.0045813))))));
    }
    return x - 0.5 * log(2 * M_PI * x);
}
static double unit_llr(const bb_t *b, double t, double u, double A, double N0)
{
    double m = u * b->fs, S = bb_energy(b, t, t + u);
    double mu = A * m * m, nn = N0 * m;
    return log_i0(2 * sqrt(mu * S) / nn) - mu / nn;
}

/* the llr of m units from t, the level followed along: fading (QSB,
 * aircraft) takes elements down for a second or two, and an llr made
 * with the carrier's level then says "surely off" where the ear only
 * hears "too weak to tell" - the copies summed, one faded copy outweighs
 * the good ones (I read E, F read N). The level of each unit: the
 * strongest units around it (85th percentile within +-win - 1.2 s: a
 * dash or two always there) less the noise, never above the carrier's; in a deep
 * fade the llr goes to 0, unknown. Strong signals only. */
static int cmp_s(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }
static void llr_follow(const bb_t *b, double t0, double u, int m, double A, double N0, double *l, double win)
{
    double mm = u * b->fs, *S = A * mm / N0 >= 20 ? malloc(m * sizeof *S) : NULL, w[64];
    /* (a weak signal - a unit under 13 dB over the noise - its level
     * along not measurable unit by unit: the carrier's) */
    if (!S) { for (int i = 0; i < m; i++) l[i] = unit_llr(b, t0 + i * u, u, A, N0); return; }
    for (int i = 0; i < m; i++) S[i] = bb_energy(b, t0 + i * u, t0 + (i + 1) * u);
    int W = (int)(win / u + 0.5);
    if (W > 31) W = 31;
    if (W < 3) W = 3;
    for (int i = 0; i < m; i++) {
        int a = i - W < 0 ? 0 : i - W, z = i + W >= m ? m - 1 : i + W, n = 0;
        for (int j = a; j <= z; j++) w[n++] = S[j];
        qsort(w, n, sizeof *w, cmp_s);
        double Al = (w[(int)(0.85 * (n - 1))] - N0 * mm) / (mm * mm);
        if (Al > A) Al = A;
        if (Al < 0.02 * A) Al = 0.02 * A;
        double mu = Al * mm * mm, nn = N0 * mm;
        l[i] = log_i0(2 * sqrt(mu * S[i]) / nn) - mu / nn;
    }
    free(S);
}

/* the CW of a cycle: from the end of a carrier to the start of the next */
typedef struct { double t0, t1, A; double *l; int n; int anch; double ph; int open; int nomorse; } seg_t;
/* nomorse: its own decode far from what Morse explains (a digital frame,
 * a cycle cut): no words read from it.
 * anch: starts at a carrier's end; open: no carrier after it yet (the
 * cycle in progress, or the end of the audio) */

/* after each carrier up to the next (the last: up to 70 s after; the
 * first: from the start); level: the carrier before */
static int make_segments(const tune_t *tu, int nt, double dur, seg_t *sg)
{
    int ns = 0;
    if (nt > 0 && tu[0].t0 >= 3.5) { sg[ns] = (seg_t){0.25, tu[0].t0, tu[0].A, NULL, 0, 0, 0, 0, 0}; ns++; }
    for (int i = 0; i < nt && ns < MAXSEG; i++) {
        double t0 = tu[i].t1, t1 = i + 1 < nt ? tu[i + 1].t0 : fmin(tu[i].t1 + 70, dur);
        if (t1 - t0 < 3) continue;
        sg[ns] = (seg_t){t0, t1, tu[i].A, NULL, 0, 1, 0, i + 1 >= nt, 0}; ns++;
    }
    return ns;
}

static double seg_loglik(const bb_t *b, const seg_t *s, double u, double ph, double N0)
{
    double L = 0;
    for (double t = s->t0 + ph; t + u <= s->t1; t += u) {
        double l = unit_llr(b, t, u, s->A, N0);
        L += l > 30 ? l - log(2) : log(0.5 + 0.5 * exp(l));
    }
    return L;
}

/* ---------------- 3. the unit ----------------
 * the rhythm of the dots: a dot and its gap last 2 units, a pattern that
 * comes back all the time in Morse: the energy (20 ms coherent blocks)
 * has a line at 1/(2u), carried by the signal's own energy. Its power,
 * summed over the segments (zero-padded FFT: a continuous spectrum), for
 * u from 40 to 160 ms (7.5 to 30 wpm). Then the phase of the grid of
 * units tracked along each segment (4 s windows every 0.5 s): with u a little wrong
 * it drifts; its slope corrects u. Returns 0 if none. */
static double find_unit(const bb_t *b, const seg_t *sg, int ns, double N0, FILE *lg)
{
    double dt = 0.02;
    enum { NU = 2401 };
    double *uu = malloc(NU * sizeof *uu), *sc = calloc(NU, sizeof *sc);
    int NF = 1 << 18;
    double *in = fftw_malloc(sizeof(double) * NF);
    fftw_complex *out = fftw_malloc(sizeof(fftw_complex) * (NF / 2 + 1));
    if (!uu || !sc || !in || !out) { free(uu); free(sc); fftw_free(in); fftw_free(out); return 0; }
    int nu = 0;
    for (double u = 0.040; u <= 0.1601 && nu < NU; u += 0.00005) uu[nu++] = u;
    tw_fftw_lock();
    fftw_plan pl = fftw_plan_dft_r2c_1d(NF, in, out, FFTW_ESTIMATE);
    tw_fftw_unlock();
    for (int s = 0; s < ns; s++) {
        int m = (int)((sg[s].t1 - sg[s].t0) / dt);
        if (m > NF) m = NF;
        if (m < 2) continue;
        double mean = 0;
        for (int k = 0; k < m; k++) { in[k] = bb_energy(b, sg[s].t0 + k * dt, sg[s].t0 + (k + 1) * dt); mean += in[k]; }
        mean /= m;
        for (int k = 0; k < m; k++) in[k] -= mean;
        for (int k = m; k < NF; k++) in[k] = 0;
        fftw_execute(pl);
        for (int q = 0; q < nu; q++) {
            double bin = (0.5 / uu[q]) * dt * NF;      /* frequency 1/(2u) in bins */
            int k0 = (int)floor(bin); double fr = bin - k0;
            double a0 = out[k0][0] * out[k0][0] + out[k0][1] * out[k0][1];
            double a1 = out[k0 + 1][0] * out[k0 + 1][0] + out[k0 + 1][1] * out[k0 + 1][1];
            sc[q] += (1 - fr) * a0 + fr * a1;
        }
    }
    tw_fftw_lock(); fftw_destroy_plan(pl); tw_fftw_unlock();
    fftw_free(in); fftw_free(out);
    double top = 0, uc = 0;
    for (int q = 0; q < nu; q++) if (sc[q] > top) { top = sc[q]; uc = uu[q]; }
    free(uu); free(sc);
    if (uc <= 0) return 0;
    V("rhythm of the dots: unit about %.2f ms\n", uc * 1000);
    /* phase tracking: the offset of the grid by the likelihood (no bias:
     * the number of units is the same), unwrapped, one slope for all the
     * segments (least squares, an intercept each): unit = uc (1 + slope) */
    double Wn = 4.0, St = 0.5, sxx = 0, sxy = 0;    /* (steps short enough to follow a unit 8 % off) */
    int nw = 0;
    for (int s = 0; s < ns; s++) {
        double tc[256], of[256], prev = 0; int k = 0;
        for (double a = sg[s].t0; a + Wn <= sg[s].t1 && k < 256; a += St) {
            seg_t w = sg[s]; w.t0 = a; w.t1 = a + Wn;
            double best = 0, bv = -1e300;
            for (double ph = 0; ph < uc; ph += 0.002) {
                double v = seg_loglik(b, &w, uc, ph, N0);
                if (v > bv) { bv = v; best = ph; }
            }
            double o = fmod(best + (a - sg[s].t0) + 100 * uc, uc);
            if (k > 0) {
                while (o - prev > uc / 2) o -= uc;
                while (o - prev < -uc / 2) o += uc;
            }
            prev = o; tc[k] = a + Wn / 2 - sg[s].t0; of[k] = o; k++;
        }
        if (k < 2) continue;
        double mx = 0, my = 0;
        for (int i = 0; i < k; i++) { mx += tc[i]; my += of[i]; }
        mx /= k; my /= k;
        for (int i = 0; i < k; i++) { sxx += (tc[i] - mx) * (tc[i] - mx); sxy += (tc[i] - mx) * (of[i] - my); }
        nw += k;
    }
    double slope = sxx > 0 ? sxy / sxx : 0, u = uc * (1 + slope);
    if (u < 0.03) u = uc;
    /* the TWIST-Keyer's and FbBalise's units are whole milliseconds */
    if (fabs(u * 1000 - lrint(u * 1000)) < 0.25) u = lrint(u * 1000) / 1000.0;
    V("phase tracking: %d windows, slope %.2e: unit %.3f ms (%.1f wpm)\n", nw, slope, u * 1000, 1.2 / u);

    return u;
}

/* ---------------- 6. decoding with the syntax of a beacon ----------------
 * dynamic programming over the units, the text following the automaton
 *     [words] CALL LOC [words]
 * CALL: (L|LL|DL|LD) D L{2,4} [/X{1,3}]   (L letter, D digit, X either;
 *       a suffix of one letter - special event stations - not a beacon's:
 *       left out, "F1Z" was a cut F1ZSA)
 * LOC:  [A-R]{2} D D [[A-X]{2}]
 * The other words are free (telemetry, "DE", "VVV"...). */
enum { G_B, G_F, G_P1, G_PD, G_P2, G_N0, G_S1, G_S2, G_S3, G_S4, G_X0, G_X1, G_X2, G_X3,
       G_L0, G_L1, G_L2, G_L3, G_L4, G_L5, G_L6, G_T0, G_T1, NST };
/* the modes: */
enum { MODE_ANY,       /* [words] CALL LOC [words]                       */
       MODE_CL,        /* CALL LOC only                                  */
       MODE_FREE,      /* free words, maybe none                         */
       MODE_CL_FIRST   /* CALL LOC [words]: after a carrier, the message
                          starts there                                   */
};
/* or'ed to a mode: letters followed by 3 to 5 units (keyers that space
 * their letters more); without it 3 exactly (the confusions between a
 * letter and two - Z and ME - stay as rare as they are) */
#define MODE_VAR 16
static int g_start(int mode) { return mode == MODE_FREE ? G_T0 : G_B; }
static int is_let(int s) { return s >= 0 && s < 26; }
static int is_dig(int s) { return s >= 26 && s < 36; }
/* the states after state st and symbol s (s == NSYM: the space); count */
static int g_next(int mode, int st, int s, int *nx)
{
    int k = 0, L = is_let(s), D = is_dig(s), A = L || D, sp = s == NSYM;
    int tail = mode == MODE_ANY || mode == MODE_CL_FIRST;
    switch (st) {
    case G_B:
        if ((A || s == 36) && mode == MODE_ANY) nx[k++] = G_F;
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
        if (s == 36 && st != G_S1) nx[k++] = G_X0;
        if (sp && st != G_S1) nx[k++] = G_L0;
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
        if (sp && tail) nx[k++] = G_T0;
        break;
    case G_L5: if (L && s < 24) nx[k++] = G_L6; break;
    case G_L6: if (sp && tail) nx[k++] = G_T0; break;
    case G_T0: if (s < NSYM) nx[k++] = G_T1; break;
    case G_T1:
        if (sp) nx[k++] = G_T0; else if (s < NSYM) nx[k++] = G_T1;
        break;
    }
    return k;
}
static int g_boundary(int st) { return st == G_B || st == G_L0 || st == G_T0; }
static int g_final(int mode, int st)
{
    return st == G_L4 || st == G_L6 || st == G_T1 || (mode == MODE_FREE && st == G_T0);
}

/* l[0..n): llr; text; bits (optional, n): the units of the decoded text;
 * margin (optional, one per character of text, spaces: 1e9): the score of
 * the best text minus that of the best path putting something else
 * (another symbol, or the same shifted) where this character is - its
 * confidence, in the units of the score (sum of +-l/2). Returns the
 * score, -1e300 if no text fits (or out of memory). */
static double decode_syntax_g(int mode, const double *l, int n, char *text, int tmax,
                              unsigned char *bits, double *margin, gapstat_t *gs)
{
    int nvar = (mode & MODE_VAR) ? NV : 1;
    mode &= ~MODE_VAR;
    tokens_t K; tokens(&K);
    text[0] = 0;
    if (n <= 0) return -1e300;
    long N = (long)(n + 1) * NST;
    double *best = malloc(N * sizeof *best), *bwd = malloc(N * sizeof *bwd);
    int *from = malloc(N * sizeof *from); short *sym = malloc(N * sizeof *sym);
    double *lead = malloc((n + 1) * sizeof *lead), *trail = malloc((n + 1) * sizeof *trail);
    if (!best || !bwd || !from || !sym || !lead || !trail) {
        free(best); free(bwd); free(from); free(sym); free(lead); free(trail);
        return -1e300;
    }
    lead[0] = 0; for (int i = 0; i < n; i++) lead[i + 1] = lead[i] - l[i] / 2;      /* silence 0..i */
    trail[n] = 0; for (int i = n - 1; i >= 0; i--) trail[i] = trail[i + 1] - l[i] / 2; /* silence i..n */
    for (long i = 0; i < N; i++) { best[i] = -1e300; bwd[i] = -1e300; from[i] = -1; sym[i] = -1; }
    int g0 = g_start(mode);
    for (int i = 0; i <= n; i++) best[(long)i * NST + g0] = lead[i];
#define TOKSC(i, s, v) do { v = 0; for (int q_ = 0; q_ < K.n[s]; q_++) v += K.p[s][q_] ? l[(i) + q_] / 2 : -l[(i) + q_] / 2; } while (0)
    double tokv[NTOK];                       /* the tokens' scores at unit i */
    for (int i = 0; i < n; i++) {
        int any = 0;
        for (int st = 0; st < NST && !any; st++) any = best[(long)i * NST + st] > -1e299;
        if (!any) continue;
        for (int s = 0; s < NTOK; s++) { if (i + K.n[s] <= n) TOKSC(i, s, tokv[s]); else tokv[s] = 0; }
        for (int st = 0; st < NST; st++) {
            double b0 = best[(long)i * NST + st];
            if (b0 < -1e299) continue;
            for (int s = 0; s < NTOK; s++) {
                if (s < T_SP && s % NV >= nvar) continue;
                int e = i + K.n[s];
                if (e > n) continue;
                int nx[3] = {0}, k;
                if (s == T_SL) { if (!g_boundary(st)) continue; nx[0] = st; k = 1; }
                else k = g_next(mode, st, tok_sym(s), nx);
                if (!k) continue;
                double sc = b0 + tokv[s];
                for (int q = 0; q < k; q++) {
                    long id = (long)e * NST + nx[q];
                    if (sc > best[id]) { best[id] = sc; from[id] = i * NST + st; sym[id] = (short)s; }
                }
            }
        }
    }
    /* backward: the best from unit i in state st to the end (for the margins) */
    for (int i = n; i >= 0 && margin; i--) {
        if (i < n) for (int s = 0; s < NTOK; s++) { if (i + K.n[s] <= n) TOKSC(i, s, tokv[s]); else tokv[s] = 0; }
        for (int st = 0; st < NST; st++) {
            double v = g_final(mode, st) ? trail[i] : -1e300;
            for (int s = 0; s < NTOK && i < n; s++) {
                if (s < T_SP && s % NV >= nvar) continue;
                int e = i + K.n[s];
                if (e > n) continue;
                int nx[3] = {0}, k;
                if (s == T_SL) { if (!g_boundary(st)) continue; nx[0] = st; k = 1; }
                else k = g_next(mode, st, tok_sym(s), nx);
                if (!k) continue;
                double t = tokv[s];
                for (int q = 0; q < k; q++) {
                    double w = bwd[(long)e * NST + nx[q]];
                    if (w > -1e299 && t + w > v) v = t + w;
                }
            }
            bwd[(long)i * NST + st] = v;
        }
    }
    long endid = -1; double bs = -1e300;
    for (int i = n; i >= 0; i--)
        for (int st = 0; st < NST; st++)
            if (g_final(mode, st) && best[(long)i * NST + st] + trail[i] > bs) {
                bs = best[(long)i * NST + st] + trail[i]; endid = (long)i * NST + st;
            }
    if (bits) memset(bits, 0, (size_t)n);
    char tmp[TXT]; int ti[TXT], te[TXT], tv[TXT], tsl[TXT], k = 0, pend = 0;
    memset(tsl, 0, sizeof tsl);
    for (long id = endid; id >= 0 && from[id] >= 0 && k < TXT - 1; id = from[id]) {
        int s = sym[id], i0 = from[id] / NST;
        if (bits) for (int q = 0; q < K.n[s]; q++) bits[i0 + q] = K.p[s][q];
        if (s < T_SL) {
            tmp[k] = s == T_SP ? ' ' : ALPHA[s / NV]; ti[k] = i0; te[k] = (int)(id / NST);
            tv[k] = s < T_SP ? s % NV : -1;
            if (s == T_SP) { tsl[k] = pend; pend = 0; }
            k++;
        }
        else pend++;                                               /* silence: after the space met next */
    }
    if (gs)                                   /* (reversed: tmp[q] comes before tmp[q - 1]) */
        for (int q = k - 1; q >= 1; q--) {
            if (tmp[q] == ' ') continue;
            if (tmp[q - 1] != ' ') gs->lg[tv[q]]++;
            else if (gs->wn < 64) gs->w[gs->wn++] = 3 + tv[q] + 3 + tsl[q - 1];
        }
    int j = 0;
    while (k > 0 && j < tmax - 1) {
        k--; text[j] = tmp[k];
        if (margin) {
            if (tmp[k] == ' ') margin[j] = 1e9;
            else {
                /* the best path whose token over the middle of this one differs */
                int mid = (ti[k] + te[k]) / 2; double alt = -1e300;
                for (int i = mid + 1; i <= n; i++) {          /* still the leading silence */
                    double w = bwd[(long)i * NST + g0];
                    if (w > -1e299 && lead[i] + w > alt) alt = lead[i] + w;
                }
                for (int i = 0; i <= mid; i++)                /* already the trailing silence */
                    for (int st = 0; st < NST; st++) {
                        double b0 = best[(long)i * NST + st];
                        if (g_final(mode, st) && b0 > -1e299 && b0 + trail[i] > alt) alt = b0 + trail[i];
                    }
                for (int i = mid - 23 < 0 ? 0 : mid - 23; i <= mid; i++)
                    for (int st = 0; st < NST; st++) {
                        double b0 = best[(long)i * NST + st];
                        if (b0 < -1e299) continue;
                        for (int s = 0; s < NTOK; s++) {
                            if (s < T_SP && s % NV >= nvar) continue;
                            int e = i + K.n[s];
                            if (e > n || e <= mid) continue;
                            if (i == ti[k] && s < T_SP && ALPHA[s / NV] == tmp[k]) continue;  /* this one (any gap after it) */
                            int nx[3] = {0}, kk;
                            if (s == T_SL) { if (!g_boundary(st)) continue; nx[0] = st; kk = 1; }
                            else kk = g_next(mode, st, tok_sym(s), nx);
                            if (!kk) continue;
                            double t; TOKSC(i, s, t);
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
#undef TOKSC
    text[j] = 0;
    while (j > 0 && text[j - 1] == ' ') text[--j] = 0;
    free(best); free(bwd); free(from); free(sym); free(lead); free(trail);
    return endid < 0 ? -1e300 : bs;
}

static double decode_syntax(int mode, const double *l, int n, char *text, int tmax,
                            unsigned char *bits, double *margin)
{
    return decode_syntax_g(mode, l, n, text, tmax, bits, margin, NULL);
}

/* ---------------- 5. copies: period, folding ---------------- */
static void fold(const seg_t *s, int L, double *f)
{
    for (int i = 0; i < L; i++) f[i] = 0;
    for (int i = 0; i < s->n; i++) f[i % L] += s->l[i];
}
/* rotates f so that it starts after its longest silence; the rotation */
static int rotate_to_gap(double *f, int L, double *g)
{
    int best = 0; double bv = -1e300;
    for (int r = 0; r < L; r++) {
        double v = 0;
        for (int k = 0; k < 10; k++) v -= f[(r + k) % L];
        if (v > bv) { bv = v; best = r + 10; }
    }
    for (int i = 0; i < L; i++) g[i] = f[(best + i) % L];
    memcpy(f, g, L * sizeof *f);
    return best % L;
}

/* ---------------- 7. word by word ---------------- */
/* is t "CALL LOC" exactly */
static int is_call_loc(const char *t)
{
    int set[NST] = {0}, nxt[NST];
    set[G_B] = 1;
    for (; *t; t++) {
        const char *q = strchr(ALPHA, *t);
        int sy = *t == ' ' ? NSYM : q ? (int)(q - ALPHA) : -1;
        if (sy < 0) return 0;
        memset(nxt, 0, sizeof nxt);
        for (int st = 0; st < NST; st++) if (set[st]) {
            int nx[3], k = g_next(MODE_CL, st, sy, nx);
            for (int i = 0; i < k; i++) nxt[nx[i]] = 1;
        }
        memcpy(set, nxt, sizeof set);
    }
    return set[G_L4] || set[G_L6];
}
/* could t be "CALL LOC" ('?': a character not read, any) */
static int is_call_loc_wild(const char *t)
{
    int set[NST] = {0}, nxt[NST];
    set[G_B] = 1;
    for (; *t; t++) {
        const char *q = strchr(ALPHA, *t);
        int s0, s1;
        if (*t == ' ') s0 = s1 = NSYM;
        else if (*t == '?') { s0 = 0; s1 = 35; }
        else if (q) s0 = s1 = (int)(q - ALPHA);
        else return 0;
        memset(nxt, 0, sizeof nxt);
        for (int st = 0; st < NST; st++) if (set[st])
            for (int sy = s0; sy <= s1; sy++) {
                int nx[3], k = g_next(MODE_CL, st, sy, nx);
                for (int i = 0; i < k; i++) nxt[nx[i]] = 1;
            }
        memcpy(set, nxt, sizeof set);
    }
    return set[G_L4] || set[G_L6];
}
int cw_is_call_loc(const char *t) { return is_call_loc(t); }
int cw_is_call_loc_wild(const char *t) { return is_call_loc_wild(t); }
/* is w a callsign (the CALL of the syntax) */
static int is_callsign(const char *w)
{
    int set[NST] = {0}, nxt[NST];
    set[G_B] = 1;
    for (; *w; w++) {
        const char *q = strchr(ALPHA, *w);
        if (!q || *w == ' ') return 0;
        memset(nxt, 0, sizeof nxt);
        for (int st = 0; st < NST; st++) if (set[st]) {
            int nx[3], k = g_next(MODE_CL, st, (int)(q - ALPHA), nx);
            for (int i = 0; i < k; i++) nxt[nx[i]] = 1;
        }
        memcpy(set, nxt, sizeof set);
    }
    for (int st = G_S2; st <= G_X3; st++) if (set[st] && st != G_X0) return 1;
    return 0;
}

/* "CALL LOC" in text (the first such pair of words), into cl; 0 if none */
static int extract_cl(const char *text, char *cl, int max)
{
    char tmp[TXT], *w[64]; int nw = 0;
    snprintf(tmp, sizeof tmp, "%s", text);
    for (char *p = strtok(tmp, " "); p && nw < 64; p = strtok(NULL, " ")) w[nw++] = p;
    for (int i = 0; i + 1 < nw; i++) {
        char c[TXT];
        if (strlen(w[i]) + strlen(w[i + 1]) + 2 > 40) continue;
        snprintf(c, sizeof c, "%s %s", w[i], w[i + 1]);
        if (is_call_loc(c)) { snprintf(cl, max, "%s", c); return 1; }
    }
    return 0;
}
/* the copies of pattern b (m units) in l[0..n): their starts into pos
 * (max), in order. A copy: a peak of the matched filter far above the
 * others (robust: median and MAD; weak signals), or with most of its
 * units agreeing (strong signals, whose side lobes are large too); the
 * copies do not overlap. *sum: their scores */
static int find_copies(const double *l, int n, const unsigned char *b, int m, double zmin,
                       int *pos, int max, double *sum)
{
    *sum = 0;
    int np = n - m + 1;
    if (np <= 0) return 0;
    double *v = malloc(np * sizeof *v), *w = malloc(np * sizeof *w);
    char *used = calloc(np, 1);
    if (!v || !w || !used) { free(v); free(w); free(used); return 0; }
    for (int p = 0; p < np; p++) {
        double x = 0;
        for (int i = 0; i < m; i++) x += b[i] ? l[p + i] / 2 : -l[p + i] / 2;
        v[p] = x;
    }
    memcpy(w, v, np * sizeof *w); qsort(w, np, sizeof *w, cmpd);
    double mu = w[np / 2];
    for (int p = 0; p < np; p++) w[p] = fabs(v[p] - mu);
    qsort(w, np, sizeof *w, cmpd);
    double sd = 1.4826 * w[np / 2] + 1e-12;
    int k = 0;
    while (k < max) {
        int bp = -1; double bv = -1e300;
        for (int p = 0; p < np; p++) if (!used[p] && v[p] > bv) { bv = v[p]; bp = p; }
        if (bp < 0) break;
        double a = 0; for (int i = 0; i < m; i++) a += fabs(l[bp + i]) / 2;
        if ((bv - mu) / sd < zmin && bv < 0.6 * a) break;
        pos[k++] = bp; *sum += bv;
        for (int p = bp - m + 1; p < bp + m; p++) if (p >= 0 && p < np) used[p] = 1;
    }
    free(v); free(w); free(used);
    for (int i = 1; i < k; i++)
        for (int j = i; j > 0 && pos[j] < pos[j - 1]; j--) { int t = pos[j]; pos[j] = pos[j - 1]; pos[j - 1] = t; }
    return k;
}
/* the text, doubtful characters (margin < mmin) in lower case; returns
 * the smallest margin */
static double show(const char *t, const double *mg, double mmin, char *out, int max)
{
    double mm = 1e9; int i;
    for (i = 0; t[i] && i < max - 1; i++) {
        if (mg[i] < mm) mm = mg[i];
        out[i] = mg[i] < mmin ? (char)tolower((unsigned char)t[i]) : t[i];
    }
    out[i] = 0;
    return mm;
}
/* the agreement of the cycles: each one left out in turn, the text decoded
 * from the others against that cycle (normalised correlation, about
 * N(0,1) per cycle in noise); their sum / sqrt(their number). F: the
 * cycles (nc rows of M), G: their sum. shift: a few units of play */
static double agreement(int mode, const double *G, const double *F, const int *use, int nc, int M, int shift, int *nz)
{
    double *q = malloc(M * sizeof *q), Z = 0;
    unsigned char *bb = malloc(M);
    char lt[TXT];
    *nz = 0;
    if (!q || !bb) { free(q); free(bb); return 0; }
    for (int s = 0; s < nc; s++) {
        if (use && !use[s]) continue;
        const double *Fs = F + (size_t)s * M;
        for (int i = 0; i < M; i++) q[i] = G[i] - Fs[i];
        decode_syntax(mode, q, M, lt, sizeof lt, bb, NULL);
        double mu = 0, w2 = 0, fm = 0, fv = 0;
        for (int i = 0; i < M; i++) { mu += bb[i]; fm += Fs[i]; }
        mu /= M; fm /= M;
        for (int i = 0; i < M; i++) { w2 += (bb[i] - mu) * (bb[i] - mu); fv += (Fs[i] - fm) * (Fs[i] - fm); }
        fv /= M;
        double bz = -1e300;
        for (int r = -shift; r <= shift; r++) {
            double c = 0;
            for (int i = 0; i < M; i++) c += (bb[i] - mu) * Fs[((i + r) % M + M) % M];
            double z = c / sqrt(w2 * fv + 1e-30);
            if (z > bz) bz = z;
        }
        Z += bz; (*nz)++;
    }
    free(q); free(bb);
    return *nz ? Z / sqrt((double)*nz) : 0;
}

/* the fixed words over all the copies, then the other words cycle by
 * cycle. cand: a candidate text (from the period), or NULL. Fills res
 * (its CALL LOC), r->t0/t1, r->text; returns 1 if accepted. *cand_ok:
 * the candidate's CALL LOC found again by adding up its own copies (1),
 * contradicted (0: another text from them, or a better candidate), or no
 * copies to tell (-1) - a wrong period can give a wrong text consistent
 * from cycle to cycle, its copies do not */
static int wordwise(seg_t *sg, int ns, const char *cand, const gapstat_t *g0, int vm, double bu, cw_result_t *r, char *res, int *cand_ok, double *wmm, FILE *lg)
{
    res[0] = 0;
    *wmm = -1;                                 /* (no copies: no opinion) */
    *cand_ok = -1;
    /* 1. the cycles aligned on the carrier's end (a few units of play) */
    int nmax = 0; for (int s = 0; s < ns; s++) if (sg[s].n > nmax) nmax = sg[s].n;
    if (nmax <= 0) return 0;
    double *S = calloc(nmax + 16, sizeof *S);
    if (!S) return 0;
    int first = 1;
    for (int s = 0; s < ns; s++) {
        if (!sg[s].anch) continue;
        int bl = 0; double bv = -1e300;
        /* (on the start of the cycles only: further on, words of other
         * lengths from cycle to cycle shift the rest) */
        if (!first) for (int lag = -8; lag <= 8; lag++) {
            double v = 0;
            for (int i = 0; i < sg[s].n && i < 100; i++) { int j = i + lag; if (j >= 0 && j < nmax) v += soft(S[j]) * soft(sg[s].l[i]); }
            if (v > bv) { bv = v; bl = lag; }
        }
        for (int i = 0; i < sg[s].n; i++) { int j = i + bl; if (j >= 0 && j < nmax) S[j] += sg[s].l[i]; }
        if (lg) { char t[TXT]; decode_syntax(MODE_ANY | vm, sg[s].l, sg[s].n, t, sizeof t, NULL, NULL); V("segment %.1f (lag %d, %d units): %s\n", sg[s].t0, bl, sg[s].n, t); }
        first = 0;
    }
    /* 2. the candidates for the fixed words: the period's, the carriers'
     * (words may come before CALL LOC: "VVV", "DE"); the keyer's spacing
     * from these decodes, for the templates */
    char c[2][TXT]; int nc = 0;
    gapstat_t gst; if (g0) gst = *g0; else memset(&gst, 0, sizeof gst);
    if (cand && extract_cl(cand, c[nc], TXT)) nc++;
    {
        char t[TXT];
        if (decode_syntax_g(MODE_ANY | vm, S, nmax, t, sizeof t, NULL, NULL, &gst) > -1e299 && extract_cl(t, c[nc], TXT)) {
            V("aligned on the carriers: %s\n", t);
            if (!nc || strcmp(c[0], c[nc])) nc++;
        }
    }
    free(S);
    if (!nc) return 0;
    spacing_t spc = STD_SPACING;
    {
        int best = 0;
        if (vm) for (int v = 1; v < NV; v++) if (gst.lg[v] > gst.lg[best]) best = v;
        spc.lg = 3 + best;
        /* the word gap: the most frequent of those seen (the gaps after a
         * message, before the next copy or a carrier, are longer and
         * vary), the shorter one on a tie; 7 for a keyer exactly timed */
        if (!vm) spc.wg = 7;
        else if (gst.wn) {
            int bw = 0, bc = 0;
            for (int i = 0; i < gst.wn; i++) {
                int c = 0;
                for (int j = 0; j < gst.wn; j++) c += gst.w[j] == gst.w[i];
                if (c > bc || (c == bc && gst.w[i] < bw)) { bc = c; bw = gst.w[i]; }
            }
            spc.wg = bw;
        } else spc.wg = spc.lg + 4;
        if (spc.wg < spc.lg + 3) spc.wg = spc.lg + 3;
        if (spc.wg > 3 * spc.lg + 4) spc.wg = 3 * spc.lg + 4;
        V("spacing: letters %d units, words %d (letters seen %d/%d/%d, words %d)\n", spc.lg, spc.wg,
          gst.lg[0], gst.lg[1], gst.lg[2], gst.wn);
    }
    /* 3. the best: the most of its copies found */
    unsigned char b[TXT];
    int bi = 0; double bsum = -1e300;
    for (int k = 0; k < nc; k++) {
        int m = text_pattern(c[k], b, sizeof b, spc); double tot = 0;
        for (int s = 0; s < ns; s++) { int pos[16]; double su; find_copies(sg[s].l, sg[s].n, b, m, 4, pos, 16, &su); tot += su; }
        V("fixed words \"%s\": %.1f\n", c[k], tot);
        if (tot > bsum) { bsum = tot; bi = k; }
    }
    /* 4. all its copies, added; each cycle's apart for the agreement; the
     * text of the sum gives the copies again (3 times at most). A window
     * after the words: room for a longer word than the candidate's */
    int from_cand = cand && bi == 0 && nc > 0 && extract_cl(cand, res, CW_TEXT_LEN);
    if (cand && !from_cand && nc > 1) *cand_ok = 0;            /* a better candidate than the period's */
    res[0] = 0;
    char cl[TXT]; snprintf(cl, sizeof cl, "%s", c[bi]);
    int m = 0, pre = 40, post = 30, M = 0, ncyc = 0;     /* pre: room for the start of a longer callsign, words before */
    double *G = NULL, *Fc = NULL;
    static const int MAXC = 16;
    int (*pos)[16] = malloc(sizeof(int[16]) * ns), *npos = calloc(ns, sizeof *npos);
    if (!pos || !npos) { free(pos); free(npos); return 0; }
    /* (one more turn than the passes: the copies of the last text found) */
    int changed = 1;
    for (int it = 0; it < 5 && changed; it++) {
        m = text_pattern(cl, b, sizeof b, spc); M = pre + m + post;
        free(G); free(Fc);
        G = calloc(M, sizeof *G); Fc = calloc((size_t)ns * M, sizeof *Fc);
        if (!G || !Fc) { free(G); free(Fc); free(pos); free(npos); return 0; }
        ncyc = 0;
        for (int s = 0; s < ns; s++) {
            double su;
            npos[s] = find_copies(sg[s].l, sg[s].n, b, m, 5, pos[s], MAXC, &su);
            if (npos[s]) ncyc++;
            for (int k = 0; k < npos[s]; k++)
                for (int i = 0; i < M; i++) {
                    int j = pos[s][k] - pre + i;
                    double x = j >= 0 && j < sg[s].n ? sg[s].l[j] : 0;
                    G[i] += x; Fc[(size_t)s * M + i] += x;
                }
        }
        if (it == 4) break;                                     /* (the copies of the last text) */
        char t2[TXT], cl2[TXT];
        if (decode_syntax(MODE_ANY | vm, G, M, t2, sizeof t2, NULL, NULL) < -1e299 || !extract_cl(t2, cl2, TXT)) { changed = 0; break; }
        V("pass %d: \"%s\" (%d cycles) -> \"%s\"\n", it, cl, ncyc, cl2);
        if (it == 0 && from_cand && ncyc > 0) *cand_ok = !strcmp(cl2, cl);
        changed = strcmp(cl2, cl) != 0;
        snprintf(cl, sizeof cl, "%s", cl2);
    }
    if (!ncyc) { free(G); free(Fc); free(pos); free(npos); return 0; }
    /* the text of the sum: CALL LOC then whatever follows in the window
     * (only CALL LOC kept, with their margins) */
    char t[TXT], o[TXT]; double mg[TXT];
    /* (CALL LOC where it is in the text, the margins of its characters) */
    {
        char full[TXT], cl3[TXT]; double fm[TXT];
        t[0] = 0;
        if (decode_syntax(MODE_ANY | vm, G, M, full, sizeof full, NULL, fm) > -1e299 && extract_cl(full, cl3, TXT)) {
            char *q = strstr(full, cl3);
            int a0 = (int)(q - full), L3 = (int)strlen(cl3);
            memcpy(t, cl3, L3 + 1);
            memmove(mg, fm + a0, L3 * sizeof *mg);
        }
    }
    double mm = t[0] ? show(t, mg, M_MIN, o, sizeof o) : 0;
    if (!t[0]) o[0] = 0;
    int nz = 0;
    double Z = ncyc >= 2 ? agreement(MODE_ANY | vm, G, Fc, npos, ns, M, 0, &nz) : 0;
    int wok = t[0] && mm >= M_MIN && nz && Z >= Z_MIN;
    /* the passes going round (F1ZSA, JZ3SA, F1ZSA...): the copies do not
     * settle on one text - not sure */
    if (wok && changed) { V("word by word: the passes do not settle - not sure\n"); wok = 0; }
    if (ncyc >= 2) *wmm = mm;
    /* the message starts after the carrier: in the cycles after one,
     * nothing sure before the first copy. Copies found in the middle of
     * the message (a word taken for the callsign, varying words summed
     * into a locator) have words before them */
    {
        int anch = 0, before = 0;
        double pm[TXT]; char pt[TXT];
        for (int s = 0; s < ns; s++) {
            if (!sg[s].anch || !npos[s]) continue;
            anch++;
            int n0 = pos[s][0] - 2;
            if (n0 < 8) continue;
            if (n0 > TXT - 1) n0 = TXT - 1;
            /* (words before CALL are allowed - "VVV", "DE" - but not a
             * callsign: the copies would then be on the locator) */
            if (decode_syntax(MODE_FREE | vm, sg[s].l, n0, pt, sizeof pt, NULL, pm) > -1e299 && pt[0]) {
                char *lw = strrchr(pt, ' ');
                int a0 = lw ? (int)(lw - pt) + 1 : 0;
                double mn = 1e9;
                for (int i = a0; pt[i]; i++) if (pm[i] < mn) mn = pm[i];
                if (mn >= M_MIN && is_callsign(pt + a0)) before++;
            }
        }
        /* and, over all the copies added up (sure where one cycle is
         * not): the units before each copy silent - a copy follows at
         * least a word space (7 units), a part of a word does not */
        /* (units -7 to -3: a copy found a unit or two off, by a keyer whose
         * timing is not exact, still has silence there) */
        double B[5] = {0};
        int nb = 0;
        for (int s = 0; s < ns; s++)
            for (int k = 0; k < npos[s]; k++) {
                if (pos[s][k] < 7) continue;
                for (int i = 0; i < 5; i++) B[i] += sg[s].l[pos[s][k] - 7 + i];
                nb++;
            }
        if (nb && decode_syntax(MODE_FREE | vm, B, 5, pt, sizeof pt, NULL, pm) > -1e299 && pt[0]) {
            double mn = 1e9;
            for (int i = 0; pt[i]; i++) if (pt[i] != ' ' && pm[i] < mn) mn = pm[i];
            if (mn >= M_MIN) { V("word by word: \"%s\" just before the copies of %s\n", pt, cl); before = anch = anch ? anch : 1; }
        }
        if (anch && 2 * before >= anch) {
            V("word by word: words before %s in %d cycles of %d: not the start of the message\n", cl, before, anch);
            wok = 0;
            if (from_cand && *cand_ok == 1) *cand_ok = 0;
            if (cand) { char cc[TXT]; if (extract_cl(cand, cc, TXT) && !strcmp(cc, cl)) *cand_ok = 0; }
        }
    }
    V("word by word: %s (Z %.1f, margin %.1f) %s\n", o, Z, mm, wok ? "OK" : "?");
    snprintf(res, CW_TEXT_LEN, "%.47s", o);
    /* the time of the last copy */
    for (int s = ns - 1; s >= 0; s--)
        if (npos[s]) {
            double a = sg[s].t0 + sg[s].ph + pos[s][npos[s] - 1] * bu;
            r->t0 = a; r->t1 = a + (m - 3) * bu;
            break;
        }
    /* 5. the rest of each cycle: after each copy, up to the next (or 10 s
     * at most), the copies of a cycle added. A cycle still in progress
     * with one copy found: not yet (its next copy may be coming in, and
     * would be read as more words) */
    int tmax = (int)(10 / bu);
    for (int s = 0; s < ns && wok && r->ntext < CW_MAX_TEXTS; s++) {     /* (only after sure fixed words) */
        if (!npos[s] || (sg[s].open && npos[s] < 2) || sg[s].nomorse) continue;
        /* the copies whose words are complete: in a cycle in progress the
         * last one may be cut by the end of the audio (shorter than the
         * others' words): left out */
        int use = npos[s], len = tmax, full = 0;
        for (int k = 0; k + 1 < npos[s]; k++) {
            int w = pos[s][k + 1] - (pos[s][k] + m);
            if (w > full) full = w;
        }
        if (sg[s].open && sg[s].n - (pos[s][use - 1] + m) < full) use--;
        if (use < 1) continue;
        for (int k = 0; k < use; k++) {
            int a = pos[s][k] + m, e = k + 1 < npos[s] ? pos[s][k + 1] : sg[s].n;
            if (e - a < len) len = e - a;
        }
        if (len < 8) continue;
        double *R = calloc(len, sizeof *R);
        if (!R) break;
        for (int k = 0; k < use; k++) for (int i = 0; i < len; i++) R[i] += sg[s].l[pos[s][k] + m + i];
        if (decode_syntax(MODE_FREE | vm, R, len, t, sizeof t, NULL, mg) > -1e299 && t[0]) {
            cw_text_t *x = &r->text[r->ntext++];
            double m2 = show(t, mg, M_MIN_T, x->text, sizeof x->text);
            x->t0 = sg[s].t0; x->ok = m2 >= M_MIN_T;
            V("cycle %.1f: %s (margin %.1f) %s\n", sg[s].t0, x->text, m2, x->ok ? "OK" : "?");
        }
        free(R);
    }
    free(G); free(Fc); free(pos); free(npos);
    return wok;
}

/* how well a unit u explains the cycles: the best free text of each
 * cycle (its own phase), its score over silence, per second. Keyers whose
 * dashes and gaps are not exact multiples of the dot (2.7 and 3.8 units
 * seen) mislead the rhythm of the dots; the decodes do not */
static double unit_score(const bb_t *b, const seg_t *sg, int ns, double u, double N0)
{
    double tot = 0, dur = 0; char t[TXT];
    for (int s = 0; s < ns; s++) {
        double best = 0, bv = -1e300;
        for (double ph = 0; ph < u; ph += 0.008) {
            double v = seg_loglik(b, &sg[s], u, ph, N0);
            if (v > bv) { bv = v; best = ph; }
        }
        int m = (int)((sg[s].t1 - sg[s].t0 - best) / u);
        if (m < 8) continue;
        double *l = malloc(m * sizeof *l);
        if (!l) return -1e300;
        double z = 0;
        llr_follow(b, sg[s].t0 + best, u, m, sg[s].A, N0, l, 1.2);
        for (int i = 0; i < m; i++) z -= l[i] / 2;
        double sc = decode_syntax(MODE_FREE | MODE_VAR, l, m, t, sizeof t, NULL, NULL);
        if (sc > -1e299) { tot += sc - z; dur += m * u; }
        free(l);
    }
    return dur > 0 ? tot / dur : -1e300;
}

/* Is it Morse? The text decoded explains the units but for noise: its
 * deficit (the |llr| of the units it contradicts) against what noise alone
 * gives at this level (Monte Carlo with the same detector, fixed seed).
 * Digital OOK frames (TWIST, OPERA: chips of 0.128 s, ON for 1 or 2 chips)
 * read as Morse contradict many strong units: a Morse ON lasts 1 or 3
 * units, never 2. Returns z, the deficit in noise sds above its mean;
 * *frac: its share of all the |llr| */
static double morse_fit(const double *l, int n, const unsigned char *bits, double A, double N0, double m, double *frac)
{
    double mu = A * m * m, nn = N0 * m;
    double mo = 0, vo = 0, mf = 0, vf = 0;               /* per unit: on, off */
    unsigned long long st = 12345;
    enum { K = 4000 };
    for (int k = 0; k < K; k++) {
        double g[4];
        for (int j = 0; j < 4; j += 2) {               /* Gaussian pairs */
            st = st * 6364136223846793005ULL + 1442695040888963407ULL; double u1 = ((st >> 11) + 1) * (1.0 / 9007199254740993.0);
            st = st * 6364136223846793005ULL + 1442695040888963407ULL; double u2 = (st >> 11) * (1.0 / 9007199254740992.0);
            double r = sqrt(-2 * log(u1));
            g[j] = r * cos(2 * M_PI * u2); g[j + 1] = r * sin(2 * M_PI * u2);
        }
        double sd = sqrt(nn / 2);
        double re = sqrt(mu) + sd * g[0], im = sd * g[1];
        double S = re * re + im * im;
        double lo = log_i0(2 * sqrt(mu * S) / nn) - mu / nn;     /* an on unit */
        double co = lo < 0 ? -lo : 0;
        re = sd * g[2]; im = sd * g[3]; S = re * re + im * im;
        double lf = log_i0(2 * sqrt(mu * S) / nn) - mu / nn;     /* an off unit */
        double cf = lf > 0 ? lf : 0;
        mo += co; vo += co * co; mf += cf; vf += cf * cf;
    }
    mo /= K; vo = vo / K - mo * mo; mf /= K; vf = vf / K - mf * mf;
    double D = 0, E = 0, Vr = 0, all = 0;
    for (int i = 0; i < n; i++) {
        double a = fabs(l[i]); all += a;
        if ((l[i] > 0) != (bits[i] != 0)) D += a;
        if (bits[i]) { E += mo; Vr += vo; } else { E += mf; Vr += vf; }
    }
    *frac = all > 0 ? D / all : 0;
    /* (plus 1 % of the whole for what the model ignores: a keyer not
     * exactly timed, the edges of the elements; strong signals) */
    double sd = sqrt(Vr + (0.01 * all) * (0.01 * all));
    return sd > 0 ? (D - E) / sd : 0;
}

int cw_analyse(const float *x, long n, int fs, double fc, double tol, cw_result_t *r, FILE *lg)
{
    memset(r, 0, sizeof *r);
    if (n < 20L * fs || fs < 2000) return 0;
    double N0;
    double f = find_freq(x, n, fs, fc, tol, &N0);
    if (f < 0 || N0 < 0) return -1;
    if (N0 == 0) return 0;                                  /* digital silence */
    bb_t b;
    if (bb_make(&b, x, n, fs, f)) return -1;
    r->freq = f;
    V("tone %.2f Hz, noise %.3g per sample\n", f, N0);
    double dur = (double)b.n / BBR;

    int rc = 0, ns = 0;
    seg_t sg[MAXSEG + 1];
    double *acc = NULL, *F = NULL, *tmp = NULL;
    tune_t tu[MAXSEG];
    int nt = find_tunes(&b, N0, tu, MAXSEG);
    if (nt < 0) { rc = -1; goto out; }
    if (nt > 0) {                         /* the noise again, on the carriers */
        /* (the steady ones only: a keyed stretch taken for a carrier is
         * weaker on average - 3 dB and more) */
        tune_t st[MAXSEG]; int k = 0; double amax = 0;
        for (int i = 0; i < nt; i++) if (tu[i].A > amax) amax = tu[i].A;
        for (int i = 0; i < nt; i++) if (tu[i].A >= 0.6 * amax) st[k++] = tu[i];
        double n2 = noise_on_carriers(x, n, fs, f, st, k);
        if (n2 > 0) {
            V("noise on the carriers %.3g per sample (%.1f dB from the whole)\n", n2, 10 * log10(n2 / N0));
            N0 = n2;
            nt = find_tunes(&b, N0, tu, MAXSEG);
            if (nt < 0) { rc = -1; goto out; }
        }
    }
    for (int i = 0; i < nt; i++)
        V("carrier %.2f - %.2f s, level %.1f dB in 2500 Hz\n", tu[i].t0, tu[i].t1,
          10 * log10(2 * tu[i].A / (N0 * 2500.0 / (fs / 2.0)) + 1e-30));
    if (nt == 0) { V("no carrier\n"); goto out; }

    /* 3. the unit, then the carriers checked on its grid: a carrier is on
     * all the time. Log-likelihood ratio: all on, against on or off at
     * random (a unit: log 2 - log(1 + e^-l)); > 0: a carrier. Level: the
     * carriers' median */
    ns = make_segments(tu, nt, dur, sg);
    double bu = ns ? find_unit(&b, sg, ns, N0, lg) : 0;
    if (bu <= 0) { V("no unit\n"); goto out; }
    {
        /* the unit checked by decoding: within +-8 %, a clearly better one
         * (5 %) replaces it */
        seg_t sl[4]; int nl = 0;                       /* (the 4 longest cycles) */
        for (int k = 0; k < 4 && k < ns; k++) {
            int bi = -1;
            for (int s = 0; s < ns; s++) {
                int used = 0;
                for (int j = 0; j < nl; j++) if (sl[j].t0 == sg[s].t0) used = 1;
                if (!used && (bi < 0 || sg[s].t1 - sg[s].t0 > sg[bi].t1 - sg[bi].t0)) bi = s;
            }
            if (bi >= 0) sl[nl++] = sg[bi];
        }
        double s0 = unit_score(&b, sl, nl, bu, N0), bs = s0, ub = bu;
        for (double uu = floor(bu * 0.92 * 1000) / 1000; uu <= bu * 1.08; uu += 0.002) {
            double v = unit_score(&b, sl, nl, uu, N0);
            if (v > bs) { bs = v; ub = uu; }
        }
        for (double uu = ub - 0.001; uu <= ub + 0.0011; uu += 0.002) {
            double v = unit_score(&b, sl, nl, uu, N0);
            if (v > bs) { bs = v; ub = uu; }
        }
        if (ub != bu && bs > s0 + 0.05 * fabs(s0)) {
            V("unit by decoding: %.0f ms (%.1f against %.1f for %.0f ms)\n", ub * 1000, bs, s0, bu * 1000);
            bu = ub;
        }
        if (getenv("CWD_UNIT")) bu = atof(getenv("CWD_UNIT")) / 1000;     /* (diagnostics: a unit forced, ms) */
    }
    {
        double As[MAXSEG];
        for (int i = 0; i < nt; i++) As[i] = tu[i].A;
        qsort(As, nt, sizeof *As, cmpd);
        double Am = As[nt / 2];
        int k = 0;
        for (int i = 0; i < nt; i++) {
            /* (the level followed along, closely - 3 units either side, where
             * keyed CW always has an element: a carrier in a fade stays one) */
            double Gl = 0;
            int mu = (int)((tu[i].t1 - tu[i].t0 - 0.6) / bu), sa = 0, sb = 0;
            double *lu = mu > 0 ? malloc(mu * sizeof *lu) : NULL;
            if (lu) {
                llr_follow(&b, tu[i].t0 + 0.3, bu, mu, Am, N0, lu, 3.5 * bu);
                for (int j = 0; j < mu; j++) { double l = lu[j]; Gl += log(2) - (l < -30 ? -l : log1p(exp(-l))); }
                /* keyed: the carrier may still be in it, the CW before it
                 * taken in with it (weak signals: dense CW near the
                 * carrier's level). Its longest stretch steady on (5 %
                 * of its units "off" at most) */
                if (Gl <= 0)
                    for (int x = 0, y = 0, off = 0; y < mu; y++) {
                        off += lu[y] < 0;
                        while (off * 20 > y - x + 1) off -= lu[x++] < 0;
                        if (y + 1 - x > sb - sa) { sa = x; sb = y + 1; }
                    }
                free(lu);
            }
            else Gl = 1;
            if (Gl > 0) tu[k++] = tu[i];
            else if ((sb - sa) * bu >= 3.0) {
                double t0 = tu[i].t0 + 0.3 + sa * bu, t1 = tu[i].t0 + 0.3 + sb * bu, B = 0.5, nB = B * fs, a = 0; int kk = 0;
                for (double t = t0; t + B <= t1; t += B) { a += bb_energy(&b, t, t + B) - N0 * nB; kk++; }
                V("carrier %.2f - %.2f: keyed; its carrier %.2f - %.2f\n", tu[i].t0, tu[i].t1, t0, t1);
                tu[i].t0 = t0; tu[i].t1 = t1;
                if (kk && a > 0) tu[i].A = a / kk / (nB * nB);
                tu[k++] = tu[i];
            }
            else V("carrier %.2f - %.2f: keyed, CW and not a carrier\n", tu[i].t0, tu[i].t1);
        }
        nt = k;
        if (nt == 0) goto out;
        ns = make_segments(tu, nt, dur, sg);
        r->ncarriers = nt;
        for (int i = 0; i < nt; i++) As[i] = tu[i].A;
        qsort(As, nt, sizeof *As, cmpd);
        r->snr = 10 * log10(2 * As[nt / 2] / (N0 * 2500.0 / (fs / 2.0)) + 1e-30);
        r->unit = bu;
    }
    /* 4. per segment: its own phase (to 2 ms), then its llr */
    for (int s = 0; s < ns; s++) {
        double best = 0, bv = -1e300;
        for (double ph = 0; ph < bu; ph += 0.002) {
            double v = seg_loglik(&b, &sg[s], bu, ph, N0);
            if (v > bv) { bv = v; best = ph; }
        }
        sg[s].ph = best;
        /* the level of the elements, against the carrier's: keyers that
         * shorten their dots and dashes (0.6 to 0.7 unit on, seen) give
         * each "on" unit less than the carrier's energy; taken at the
         * carrier's, a short dot on a weak signal reads "off" (J read O).
         * The level that explains the cycle best: 1, 0.7 or 0.5 of it */
        {
            double A0 = sg[s].A, bs = bv, bk = 1;
            for (double k = 0.7; k > 0.45; k -= 0.2) {
                sg[s].A = A0 * k;
                double v = seg_loglik(&b, &sg[s], bu, best, N0);
                if (v > bs) { bs = v; bk = k; }
            }
            sg[s].A = A0 * bk;
            if (bk < 1) V("segment %.1f: its elements at %.1f of the carrier's level\n", sg[s].t0, bk);
        }
        int m = (int)((sg[s].t1 - sg[s].t0 - best) / bu);
        if (m < 1) m = 1;
        sg[s].l = malloc(m * sizeof(double)); sg[s].n = m;
        if (!sg[s].l) { rc = -1; goto out; }
        llr_follow(&b, sg[s].t0 + best, bu, m, sg[s].A, N0, sg[s].l, 1.2);
        /* after a carrier: its end found a little early leaves a unit or
         * two of it at the start (read as a dot, and the cycles aligned
         * wrong): skipped, up to 0.4 s */
        if (sg[s].anch) {
            int k = 0;
            while (k < m - 1 && k * bu < 0.4 && sg[s].l[k] > 0) k++;
            if (k > 0) {
                memmove(sg[s].l, sg[s].l + k, (m - k) * sizeof(double));
                sg[s].n = m - k;
                sg[s].t0 += k * bu;
            }
        }
    }

    /* Morse? each cycle with something in it, its own decode against
     * noise; most of them far from it: not Morse (a digital frame) */
    {
        int tested = 0, bad = 0;
        double m = bu * fs;
        for (int s = 0; s < ns; s++) {
            unsigned char *bits = malloc(sg[s].n);
            char t[TXT];
            if (!bits) continue;
            if (decode_syntax(MODE_FREE | MODE_VAR, sg[s].l, sg[s].n, t, sizeof t, bits, NULL) > -1e299) {
                int on = 0; for (int i = 0; i < sg[s].n; i++) on += bits[i];
                if (on >= 20) {
                    double frac, z = morse_fit(sg[s].l, sg[s].n, bits, sg[s].A, N0, m, &frac);
                    int no = z > 6 && frac > 0.03;
                    tested++; bad += no; sg[s].nomorse = no;
                    V("cycle %.1f: Morse explains it but %.1f %% (%.1f sd of noise)%s\n", sg[s].t0, 100 * frac, z, no ? ": not Morse" : "");
                }
            }
            free(bits);
        }
        if (bad && 2 * bad >= tested) { V("not Morse (a digital frame?): nothing\n"); goto out; }
    }

    /* the keyer's style: exact (3 units between letters), or letters spaced
     * more - from the cycles' own decodes, letters spaced 3 to 5 allowed */
    int vm = 0;
    {
        gapstat_t g; memset(&g, 0, sizeof g);
        char t[TXT];
        for (int s = 0; s < ns; s++) decode_syntax_g(MODE_FREE | MODE_VAR, sg[s].l, sg[s].n, t, sizeof t, NULL, NULL, &g);
        int wide = g.lg[1] + g.lg[2];
        if (wide >= 4 && wide > g.lg[0]) vm = MODE_VAR;
        V("letters followed by 3/4/5 units: %d/%d/%d: %s\n", g.lg[0], g.lg[1], g.lg[2], vm ? "a keyer that spaces its letters more" : "exact timing");
    }

    /* 5. the period of the message, from the autocorrelations of all the
     * segments added up (the same period adds up from cycle to cycle) */
    int L = 0;
    {
        int nmax = 0; for (int s = 0; s < ns; s++) if (sg[s].n > nmax) nmax = sg[s].n;
        double bv = -1e300;
        for (int Lc = 30; Lc <= nmax / 2 + 10; Lc++) {
            double rr = 0; long k = 0;
            for (int s = 0; s < ns; s++)
                for (int i = 0; i + Lc < sg[s].n; i++) { rr += soft(sg[s].l[i]) * soft(sg[s].l[i + Lc]); k++; }
            if (k && rr / sqrt((double)k) > bv) { bv = rr / sqrt((double)k); L = Lc; }
        }
    }
    V("message period %d units (%.1f s)\n", L, L * bu);
    char gt[TXT] = "", gcl[TXT] = "";
    gapstat_t gst0; memset(&gst0, 0, sizeof gst0);
    int gok = 0; double gs = -1e300;
    if (L > 0) {
        acc = calloc(L, sizeof *acc); tmp = malloc(L * sizeof *tmp);
        F = malloc((size_t)ns * L * sizeof *F);
        double *f1 = malloc(L * sizeof *f1);
        if (!acc || !tmp || !F || !f1) { free(f1); rc = -1; goto out; }
        for (int s = 0; s < ns; s++) {
            fold(&sg[s], L, f1);
            rotate_to_gap(f1, L, tmp);
            int br = 0; double bv = -1e300;           /* aligned on the sum so far */
            if (s > 0) for (int q = 0; q < L; q++) {
                double v = 0;
                for (int i = 0; i < L; i++) v += soft(acc[i]) * soft(f1[(i + q) % L]);
                if (v > bv) { bv = v; br = q; }
            }
            for (int i = 0; i < L; i++) { acc[i] += f1[(i + br) % L]; F[(size_t)s * L + i] = f1[(i + br) % L]; }
        }
        int rot = rotate_to_gap(acc, L, tmp);
        for (int s = 0; s < ns; s++) {
            for (int i = 0; i < L; i++) f1[i] = F[(size_t)s * L + (i + rot) % L];
            memcpy(F + (size_t)s * L, f1, L * sizeof *f1);
        }
        free(f1);
        double mg[TXT];
        gs = decode_syntax_g(MODE_ANY | vm, acc, L, gt, sizeof gt, NULL, mg, &gst0);
        if (gs > -1e299) {
            int nz = 0;
            double Z = ns >= 2 ? agreement(MODE_ANY | vm, acc, F, NULL, ns, L, 3, &nz) : 0;
            char shown[TXT];
            double mm = show(gt, mg, M_MIN, shown, sizeof shown);
            gok = mm >= M_MIN && nz && Z >= Z_MIN;
            V("period: %s (Z %.1f, margin %.1f) %s\n", shown, Z, mm > 1e8 ? 0 : mm, gok ? "OK" : "?");
            /* only CALL LOC: words that change from cycle to cycle, added,
             * can look consistent - they are the word-by-word job */
            if (!extract_cl(gt, gcl, sizeof gcl)) gok = 0;
        }
    }
    /* 7. word by word; the result: the period's CALL LOC if accepted (a
     * fixed message: all its copies count), else the word by word's */
    char wr[TXT];
    int cand_ok = -1;
    double wmm;
    int wok = wordwise(sg, ns, gs > -1e299 ? gt : NULL, &gst0, vm, bu, r, wr, &cand_ok, &wmm, lg);
    if (gok && cand_ok == 0) { V("period: not confirmed by its copies\n"); gok = 0; }
    /* the same text from its copies, but doubtful there: the period's
     * certainty is not shared - refused (a Z read as ME, sure at the
     * period, doubtful from the copies: margin under M_MIN - decoded
     * every 30 s, a margin just above it at the period came out wrong) */
    if (gok && cand_ok == 1 && wmm >= 0 && wmm < M_MIN) { V("period: doubtful from its copies (margin %.1f)\n", wmm); gok = 0; }
    /* each cycle alone: the same CALL LOC, every character sure, in two
     * cycles or more is enough - two independent decodes do not agree by
     * chance. Good signals from keyers whose timing is not exact (their
     * copies do not add up well): each cycle reads, the sums do not */
    char pc[TXT] = ""; double pct0 = 0, pct1 = 0;
    {
        char seen[MAXSEG + 1][64]; double st[MAXSEG + 1], se[MAXSEG + 1]; int nseen = 0;
        for (int s = 0; s < ns; s++) {
            char t[TXT], cl[TXT]; double mg[TXT];
            if (decode_syntax(MODE_ANY | vm, sg[s].l, sg[s].n, t, sizeof t, NULL, mg) < -1e299) continue;
            /* every CALL LOC of its text (two copies: twice), sure */
            for (char *p = t; *p; ) {
                if (!extract_cl(p, cl, sizeof cl)) break;
                char *q = strstr(p, cl);
                if (!q) break;
                int a0 = (int)(q - t), sure = 1;
                for (int i = 0; cl[i]; i++) if (cl[i] != ' ' && mg[a0 + i] < M_MIN) sure = 0;
                if (sure && nseen <= MAXSEG) {
                    int dup = 0;
                    for (int k = 0; k < nseen; k++) if (!strcmp(seen[k], cl) && st[k] == s) dup = 1;
                    if (!dup) { snprintf(seen[nseen], 64, "%.63s", cl); st[nseen] = s; se[nseen] = sg[s].t0; nseen++; }
                }
                p = q + strlen(cl);
            }
        }
        for (int k = 0; k < nseen && !pc[0]; k++) {
            int n2 = 0; double last = se[k];
            for (int j = 0; j < nseen; j++) if (!strcmp(seen[j], seen[k])) { n2++; if (se[j] > last) last = se[j]; }
            if (n2 >= 2) { snprintf(pc, sizeof pc, "%.63s", seen[k]); pct0 = last; }
        }
        if (pc[0]) {
            for (int s = 0; s < ns; s++) if (sg[s].t0 == pct0) pct1 = sg[s].t1;
            V("cycle by cycle: %s, sure in 2 cycles or more\n", pc);
        }
    }
    if (pc[0]) {
        snprintf(r->fixed, sizeof r->fixed, "%.47s", pc); r->fixed_ok = 1; r->by_cycles = 1;
        if (!(wok && !strcmp(wr, pc))) { r->t0 = pct0; r->t1 = pct1; }
        if (gok && strcmp(gcl, pc)) V("period: %s, against the cycles - left\n", gcl);
        if (wok && strcmp(wr, pc)) V("word by word: %s, against the cycles - left\n", wr);
    }
    else if (gok) { snprintf(r->fixed, sizeof r->fixed, "%.47s", gcl); r->fixed_ok = 1; }
    else if (wr[0]) { snprintf(r->fixed, sizeof r->fixed, "%.47s", wr); r->fixed_ok = wok; }
    if (r->fixed[0] && r->t1 <= 0) { r->t0 = sg[ns - 1].t0; r->t1 = sg[ns - 1].t1; }
    V("result: %s %s\n", r->fixed[0] ? r->fixed : "-", r->fixed_ok ? "OK" : "?");
out:
    for (int s = 0; s < ns; s++) free(sg[s].l);
    free(acc); free(F); free(tmp); free(b.C);
    return rc;
}

/* ---------------- the fast reading: as the ear does ----------------
 * For a signal heard well: no carriers needed, no cycles added. The
 * envelope (coherent windows of 0.4 unit, every 5 ms) cut half way
 * between the noise and the level around (the 90th percentile within
 * +-1.5 s: a fade, QSB, moves it along); where that level is under 8 dB
 * over the noise, nothing is read ('?'). The runs on and off are classed
 * by their length - dot or dash, gap in a letter, between letters,
 * between words - against the unit measured on them (a dot and its gap
 * last 2 units, whatever the keyer's weighting); an "on" longer than 5
 * units is a carrier (a word gap). No grid: keyers whose dashes and gaps
 * are not multiples of the dot stay readable. Accepted: the same
 * CALL LOC read whole twice or more, and more often than any other. */
static int cmp_r(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }

typedef struct { double t, d; int on; double q; } run_t;  /* on: 1, off: 0, unknown: -1; q: the lowest level over the noise in it */

/* the runs of the envelope (windows w, steps 5 ms) into rn (max): their
 * count, -1 if out of memory; *snr: median level over the noise where read */
static int fast_runs(const bb_t *b, double N0, double w, run_t *rn, int max, double *lvl)
{
    double h = 0.005, T = (double)b->n / BBR, m = w * b->fs, Noff = N0 * m;
    int ne = (int)((T - w) / h);
    if (ne < 100) return 0;
    double *E = malloc(ne * sizeof *E), *L = malloc(ne * sizeof *L), *tmp = malloc(1024 * sizeof *tmp);
    if (!E || !L || !tmp) { free(E); free(L); free(tmp); return -1; }
    for (int i = 0; i < ne; i++) E[i] = bb_energy(b, i * h, i * h + w);
    /* the level around: every 0.1 s, from every 3rd window within +-1.5 s */
    int W = (int)(1.5 / h), st = 20;
    for (int i = 0; i < ne; i += st) {
        int k = 0;
        for (int j = i - W; j <= i + W && k < 1024; j += 3) if (j >= 0 && j < ne) tmp[k++] = E[j];
        qsort(tmp, k, sizeof *tmp, cmp_r);
        double v = tmp[(int)(0.9 * (k - 1))];
        for (int j = i; j < i + st && j < ne; j++) L[j] = v;
    }
    int nr = 0, cur = -2; double t0 = 0, qm = 1e300;
    double sl = 0; int nl = 0;
    for (int i = 0; i <= ne && nr < max; i++) {
        int s;
        if (i == ne) s = -3;
        else {
            double sig = L[i] - Noff;
            if (sig < 5.3 * Noff) s = -1;                       /* under 8 dB: not read */
            else {
                double thr = Noff + 0.5 * sig, hy = 0.08 * sig;
                s = cur == 1 ? E[i] > thr - hy : E[i] > thr + hy;
                if (s) { sl += sig / Noff; nl++; }
            }
        }
        if (s != cur) {
            if (cur > -2 && i > 0) { rn[nr].t = t0; rn[nr].d = i * h - t0; rn[nr].on = cur; rn[nr].q = qm; nr++; }
            cur = s; t0 = i * h; qm = 1e300;
        }
        if (i < ne) { double q = (L[i] - Noff) / Noff; if (q < qm) qm = q; }
    }
    *lvl = nl ? sl / nl : 0;
    free(E); free(L); free(tmp);
    return nr;
}

/* glitches (shorter than g) merged into the runs around them */
static int fast_merge(run_t *rn, int nr, double g)
{
    int k = 0;
    for (int i = 0; i < nr; i++) {
        if (rn[i].d < g && rn[i].on >= 0 && k > 0 && i + 1 < nr && rn[k - 1].on == rn[i + 1].on) {
            rn[k - 1].d += rn[i].d + rn[i + 1].d;
            rn[k - 1].q = fmin(rn[k - 1].q, fmin(rn[i].q, rn[i + 1].q)) * 0.999;   /* (a glitch: not clean) */
            rn[k - 1].q = -fabs(rn[k - 1].q);
            i++;
            continue;
        }
        if (k > 0 && rn[k - 1].on == rn[i].on) { rn[k - 1].d += rn[i].d; rn[k - 1].q = fmin(rn[k - 1].q, rn[i].q); continue; }
        rn[k++] = rn[i];
    }
    return k;
}

/* the unit from the runs: dots and dashes (two classes of "on"), the gaps
 * in letters (the "off" shorter than most dashes): u = (dot + gap) / 2.
 * 0 if not Morse-like */
static double fast_unit(const run_t *rn, int nr)
{
    double on[4096], of[4096]; int no = 0, nf = 0;
    for (int i = 0; i < nr; i++) {
        if (rn[i].on == 1 && rn[i].d < 0.8 && no < 4096) on[no++] = rn[i].d;
    }
    if (no < 12) return 0;
    qsort(on, no, sizeof *on, cmp_r);
    double lo = log(on[no / 10]), hi = log(on[(9 * no) / 10]);
    for (int it = 0; it < 20; it++) {                       /* 2-means, log lengths */
        double sl = 0, sh = 0; int nl = 0, nh = 0;
        for (int i = 0; i < no; i++) {
            double v = log(on[i]);
            if (fabs(v - lo) < fabs(v - hi)) { sl += v; nl++; } else { sh += v; nh++; }
        }
        if (!nl || !nh) return 0;
        lo = sl / nl; hi = sh / nh;
    }
    double dot = exp(lo), dash = exp(hi);
    if (dash / dot < 2.2 || dash / dot > 6) return 0;
    for (int i = 0; i + 1 < nr; i++)
        if (rn[i].on == 0 && rn[i].d < 0.75 * dash && rn[i].d > 0.3 * dot && nf < 4096) of[nf++] = rn[i].d;
    if (nf < 8) return 0;
    qsort(of, nf, sizeof *of, cmp_r);
    double gap = of[nf / 2], u = (dot + gap) / 2;
    if (u < 0.035 || u > 0.17) return 0;                     /* 7 to 34 wpm */
    return u;
}

#define QCLEAN 31.6       /* 15 dB */
/* a copy of CALL LOC read without a doubt: its runs a .. z (z: the gap
 * after it; ws: the gap between the words), measured on themselves (its
 * own unit - the global one may come from other things on the tone, a
 * digital frame): dots alike (+-35 %), dashes alike (+-25 %), 2.2 to 4
 * dots long; gaps in letters alike; gaps between letters 2.4 units or
 * more and alike; between the words 5.5 units or more; 15 dB or more over
 * the noise everywhere and steady (within 5 dB: a dot gone in a fade
 * looks like a gap), no glitch merged */
static int copy_clean(const run_t *rn, int a, int z, int ws, FILE *lg)
{
    double sd = 0, sD = 0, sg = 0, sl = 0; int nd = 0, nD = 0, ng = 0, nl = 0;
    double dmax = 0;
    for (int i = a; i < z; i++) if (rn[i].on == 1 && rn[i].d > dmax) dmax = rn[i].d;
    /* dots / dashes: split at the middle of the shortest and longest on */
    double dmin = 1e9;
    for (int i = a; i < z; i++) if (rn[i].on == 1 && rn[i].d < dmin) dmin = rn[i].d;
    double cut = sqrt(dmin * dmax);
    for (int i = a; i < z; i++) {
        if (rn[i].on == -1 || rn[i].q < QCLEAN) { V("fast: copy not clean (level)\n"); return 0; }
        if (rn[i].on == 1) { if (rn[i].d < cut) { sd += rn[i].d; nd++; } else { sD += rn[i].d; nD++; } }
    }
    if (!nd || !nD) return 0;
    /* steady: no fading over it (a faded dot looks like a gap) */
    double qa = 1e300, qb = 0;
    for (int i = a; i < z; i++) { if (rn[i].q < qa) qa = rn[i].q; if (rn[i].q > qb) qb = rn[i].q; }
    if (qa < 0.316 * qb) { V("fast: copy not clean (fading, %.1f dB)\n", 10 * log10(qb / qa)); return 0; }
    double dot = sd / nd, dash = sD / nD;
    if (dash / dot < 2.2 || dash / dot > 4.5) { V("fast: copy not clean (dash %.2f dots)\n", dash / dot); return 0; }
    for (int i = a; i < z; i++) if (rn[i].on == 0 && rn[i].d < 1.6 * dot + 0.5 * (dash - dot)) { sg += rn[i].d; ng++; }
    if (!ng) return 0;
    double gap = sg / ng, u = (dot + gap) / 2;
    for (int i = a; i < z; i++) {
        double d = rn[i].d;
        if (rn[i].on == 1) {
            if (d < cut ? fabs(d - dot) > 0.35 * dot : fabs(d - dash) > 0.25 * dash) { V("fast: copy not clean (element %.2f u)\n", d / u); return 0; }
        }
        else if (d < 1.6 * dot + 0.5 * (dash - dot)) {
            if (fabs(d - gap) > 0.35 * gap) { V("fast: copy not clean (gap %.2f u)\n", d / u); return 0; }
        }
        else if (i == ws) { if (d < 5.5 * u) { V("fast: copy not clean (word gap %.2f u)\n", d / u); return 0; } }
        else { if (d < 2.4 * u || d > 5 * u) { V("fast: copy not clean (letter gap %.2f u)\n", d / u); return 0; } sl += d; nl++; }
    }
    if (nl) {
        double lm = sl / nl;
        for (int i = a; i < z; i++)
            if (rn[i].on == 0 && i != ws && rn[i].d >= 1.6 * dot + 0.5 * (dash - dot) && fabs(rn[i].d - lm) > 0.25 * lm) { V("fast: copy not clean (letter gaps unequal)\n"); return 0; }
    }
    return 1;
}

int cw_fast(const float *x, long n, int fs, double fc, double tol, cw_result_t *r, FILE *lg)
{
    memset(r, 0, sizeof *r);
    if (n < 10L * fs || fs < 2000) return 0;
    double N0;
    double f = find_freq(x, n, fs, fc, tol, &N0);
    if (f < 0 || N0 < 0) return -1;
    if (N0 == 0) return 0;
    bb_t b;
    if (bb_make(&b, x, n, fs, f)) return -1;
    r->freq = f;
    int max = 20000, rc = 0;
    run_t *rn = malloc(max * sizeof *rn);
    char *text = malloc(TXT * 4);
    unsigned char *ck = calloc(TXT * 4, 1);
    double *tc = malloc(TXT * 4 * sizeof *tc);
    int *r0 = malloc(TXT * 4 * sizeof *r0), *r1 = malloc(TXT * 4 * sizeof *r1);   /* each character's runs: r0 .. r1 (the gap after) */
    if (!rn || !text || !tc || !ck || !r0 || !r1) { rc = -1; goto out; }
    /* the unit from windows of 20 ms, then the runs again with 0.4 unit */
    double lvl, u = 0;
    int nr = fast_runs(&b, N0, 0.02, rn, max, &lvl);
    if (nr < 0) { rc = -1; goto out; }
    nr = fast_merge(rn, nr, 0.025);
    u = fast_unit(rn, nr);
    V("fast: tone %.2f Hz, unit %.1f ms\n", f, 1000 * u);
    {                                       /* a level even if no unit is found */
        double m = 0.02 * fs;
        r->snr = 10 * log10(lvl * N0 * m / (m * m) * 2 / (N0 * 2500.0 / (fs / 2.0)) + 1e-30);
    }
    if (u <= 0) goto out;
    /* windows of 0.4 unit; a weaker signal (under 18 dB over the noise
     * there): 0.7 unit, about a dot (the most energy of a dot for the
     * noise let in), glitches up to 0.4 unit merged */
    double wk = 0.4, gk = 0.3;
    double w = fmax(0.015, wk * u);
    nr = fast_runs(&b, N0, w, rn, max, &lvl);
    if (nr < 0) { rc = -1; goto out; }
    if (lvl < 63) {
        wk = 0.7; gk = 0.4; w = fmax(0.015, wk * u);
        nr = fast_runs(&b, N0, w, rn, max, &lvl);
        if (nr < 0) { rc = -1; goto out; }
    }
    nr = fast_merge(rn, nr, gk * u);
    double u2 = fast_unit(rn, nr);
    if (u2 > 0) u = u2;
    V("fast: unit %.1f ms (%.1f wpm), level %.1f dB over the noise in %.0f ms\n", 1000 * u, 1.2 / u, 10 * log10(lvl + 1e-9), 1000 * w);
    /* its level, given whatever is read (the copies voted on in libcw):
     * over the noise in the window, back to 2500 Hz */
    {
        double m = w * fs;
        r->unit = u;
        r->snr = 10 * log10(lvl * N0 * m / (m * m) * 2 / (N0 * 2500.0 / (fs / 2.0)) + 1e-30);
    }
    /* the text, each character with its time */
    /* clean: every run of the character far from the limits of its class
     * and 15 dB or more over the noise; and the gap after it too */
    char sym[16]; int nsy = 0, nt = 0, cln = 1, ri0 = 0, brk = 0, after_unk = 1; double ts = 0;
    int cap = TXT * 4 - 4;
#define ON_CLEAN(d) ((d) < 2 * u ? (d) > 0.4 * u && (d) < 1.5 * u : (d) > 2.3 * u && (d) < 4 * u)
    for (int i = 0; i <= nr && nt < cap; i++) {
        int end = i == nr;
        if (!end && rn[i].on == 1 && rn[i].d <= 5 * u) {
            if (!nsy) { ts = rn[i].t; cln = 1; ri0 = i; brk = after_unk || i == 0; after_unk = 0; }
            if (!(rn[i].q >= QCLEAN && ON_CLEAN(rn[i].d))) cln = 0;
            if (nsy < 15) sym[nsy++] = rn[i].d < 2 * u ? '.' : '-';
            else nsy = 99;
            continue;
        }
        /* an off, a carrier or not read: the letter ends unless a gap in it */
        if (!end && rn[i].on == 0 && rn[i].d < 2 * u && i > 0) {
            if (rn[i].d < 0.5 * u || rn[i].d > 1.7 * u || rn[i].q < QCLEAN) cln = 0;
            continue;
        }
        /* the gap after the letter: clear (not 1.7 to 2.6 units, nor 4.6 to
         * 5.8 - between letter and word) */
        if (!end && nsy && (rn[i].on != 0 || (rn[i].d > 1.7 * u && rn[i].d < 2.6 * u) || (rn[i].d > 4.6 * u && rn[i].d < 5.8 * u) || rn[i].q < QCLEAN)) cln = 0;
        if (rn[i].on == -1 || end) brk = 1;          /* cut by a stretch not read, or the end */
        if (nsy) {
            char c = '?';
            if (nsy < 16 && !brk) {
                sym[nsy] = 0;
                for (int q = 0; q < NSYM; q++) if (!strcmp(CODE[q], sym)) { c = ALPHA[q]; break; }
            }
            tc[nt] = ts; ck[nt] = cln && c != '?'; r0[nt] = ri0; r1[nt] = i; text[nt++] = c; nsy = 0;
        }
        if (end) break;
        int sp = rn[i].on != 0 || rn[i].d >= 5 * u;
        if (rn[i].on == -1) after_unk = 1;           /* (the next letter may have lost its start) */
        if (sp && nt > 0 && text[nt - 1] != ' ') { tc[nt] = rn[i].t; text[nt++] = ' '; }
        if (rn[i].on == 1 && nt + 2 < cap && (nt < 2 || text[nt - 2] != '=')) {   /* a carrier */
            tc[nt] = rn[i].t; text[nt++] = '='; tc[nt] = rn[i].t + rn[i].d; text[nt++] = ' ';
            if (lg && getenv("CWD_CLEAN")) fprintf(lg, "carrier %.2f +%.2f\n", rn[i].t, rn[i].d);
        }
    }
    text[nt] = 0;
    V("fast: %s\n", text);
    /* what was read, for display: the end of it */
    {
        int a = nt > CW_LIVE_LEN - 1 ? nt - (CW_LIVE_LEN - 1) : 0;
        memcpy(r->live, text + a, nt - a + 1);
        r->live_end = nt ? tc[nt - 1] : 0;
    }
    if (lg && getenv("CWD_CLEAN")) { for (int i = 0; i < nt; i++) fputc(text[i] == ' ' ? ' ' : ck[i] ? '+' : '-', lg); fputc('\n', lg); }
    /* the CALL LOC read whole: each pair of words */
    {
        char *wd[2048]; double wt[2048], we[2048]; int nw = 0, wa[2048], wz[2048];
        for (int i = 0; i < nt && nw < 2048; ) {
            while (i < nt && text[i] == ' ') i++;
            if (i >= nt) break;
            int a = i;
            while (i < nt && text[i] != ' ') i++;
            wa[nw] = a; wz[nw] = i - 1;
            wd[nw] = text + a; wt[nw] = tc[a]; we[nw] = i < nt ? tc[i] : tc[i - 1]; nw++;
            if (i < nt) text[i++] = 0;
        }
        char cl[64][48]; int cn[64] = {0}, cc[64] = {0}, ncl = 0; double c0[64], c1[64];
        for (int i = 0; i + 1 < nw; i++) {
            char c[TXT];
            /* the locator after the callsign, or after a carrier that
             * follows it (F5ZVJ, its tune, JN24GB) */
            int j = i + 1, tn = 0;
            if (!strcmp(wd[j], "=")) { if (j + 1 >= nw) continue; j++; tn = 1; }
            if (strlen(wd[i]) + strlen(wd[j]) + 2 > 40) continue;
            snprintf(c, sizeof c, "%s %s", wd[i], wd[j]);
            /* every copy, characters not read included, for the
             * reconstruction (libcw: the copies of the passes kept) */
            if (is_call_loc_wild(c) && r->ncopy < CW_MAX_COPIES) {
                int kn = 0, L = 0;
                for (const char *q = c; *q; q++) if (*q != ' ') { L++; kn += *q != '?'; }
                if (kn * 5 >= L * 3) {
                    cw_copy_t *cp = &r->copy[r->ncopy++];
                    cp->t = wt[i]; cp->t1 = we[j];
                    snprintf(cp->cl, sizeof cp->cl, "%s", c);
                    cp->clean = kn == L && (tn ? copy_clean(rn, r0[wa[i]], r1[wz[i]], -1, NULL) && copy_clean(rn, r0[wa[j]], r1[wz[j]], -1, NULL)
                                             : copy_clean(rn, r0[wa[i]], r1[wz[j]], r1[wz[i]], NULL));
                }
            }
            if (!is_call_loc(c)) continue;
            int k;
            for (k = 0; k < ncl; k++) if (!strcmp(cl[k], c)) break;
            if (k == ncl) { if (ncl == 64) continue; snprintf(cl[ncl++], 48, "%s", c); }
            cn[k]++; c0[k] = wt[i]; c1[k] = we[j];
            if (tn ? copy_clean(rn, r0[wa[i]], r1[wz[i]], -1, lg) && copy_clean(rn, r0[wa[j]], r1[wz[j]], -1, lg)
                   : copy_clean(rn, r0[wa[i]], r1[wz[j]], r1[wz[i]], lg)) cc[k]++;
        }
        int bi = -1, second = 0;
        for (int k = 0; k < ncl; k++) {
            V("fast: %s read %d times (%d clean)\n", cl[k], cn[k], cc[k]);
            if (bi < 0 || cn[k] > cn[bi]) { if (bi >= 0) second = cn[bi]; bi = k; }
            else if (cn[k] > second) second = cn[k];
        }
        /* twice; or once, clean, and nothing else read (a strong signal
         * read without a doubt, as the ear does at the first copy) */
        if (bi >= 0 && ((cn[bi] >= 2 && cn[bi] > second) || (ncl == 1 && cc[bi] >= 1))) {
            snprintf(r->fixed, sizeof r->fixed, "%s", cl[bi]);
            r->fixed_ok = 1; r->t0 = c0[bi]; r->t1 = c1[bi];

            V("fast: %s OK\n", r->fixed);
        }
    }
out:
    free(rn); free(text); free(tc); free(ck); free(r0); free(r1); free(b.C);
    return rc;
}
