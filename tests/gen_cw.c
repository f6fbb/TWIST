/*
 * gen_cw.c - simulator of CW beacons (the tests of cwd, libcw), after the TWIST-Keyer
 * (github.com/f6fbb/TWIST-Keyer): its Morse table and timing (unit =
 * 1200/wpm ms, an integer; 3 units between letters, 7 between words, a
 * space after a space 7 more), its default script:
 *
 *   loop k:  k % 4 == 0 (with -T):  TWIST L frame, CW "  ", TUNE tune2
 *            else:                  CW "<msg>  " twice, TUNE tune1
 *            CW "  "
 *
 * <msg> is the -m text where {V} is replaced by a telemetry value that
 * changes from one loop to the next (12.4V, 9.8V...: a field of variable
 * value and length). SNR: power of the carrier while on over the noise in
 * 2500 Hz (the convention of the TWIST tests).
 *
 *   gen_cw [options] out.wav
 *     -s snr      dB (default -10)        -w wpm      10..20 (15)
 *     -f hz       CW and tune tone (800)  -F hz       TWIST tone (1500)
 *     -c call     (F5ZZO)                 -l loc      (JN03XX)
 *     -m msg      ("{CALL} {LOC}")        -n loops    (4)
 *     -T          a TWIST L frame one loop out of four
 *     -t s,s      tune lengths: normal, after TWIST (32,16.63)
 *     -q s,depth  fading: period s, depth 0..1 (none)
 *     -d hz/min   frequency drift (0)     -p ppm      keyer clock error (0)
 *     -r fs       sample rate (8000)      -S seed     (1)
 *     -a dB       the CW messages this much below the carriers (0; 99: none -
 *                 noise only between the carriers, to measure false decodes)
 *     -0 s        silence before the first loop (5)
 *     -x file     the truth: one line per loop (start time, text sent)
 *
 * Writes 16-bit mono WAV.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "libtwist.h"

/* --- the TWIST-Keyer's Morse table, from the space (0x20) to 'Z':
 * read from the right, 0 = dot, 1 = dash, the leading 1 ends it */
static const uint8_t morse[] = {
    0, 0b1101011, 0b1010010, 0, 0b11001000, 0, 0b100010, 0b1011110, 0b101101, 0b1101101,
    0, 0b101010, 0b1110011, 0b1100001, 0b1101010, 0b101001,
    0b111111, 0b111110, 0b111100, 0b111000, 0b110000, 0b100000, 0b100001, 0b100011, 0b100111, 0b101111,
    0b1000111, 0b1010101, 0, 0b110001, 0, 0b1001100, 0b1010110,
    0b110, 0b10001, 0b10101, 0b1001, 0b10, 0b10100, 0b1011, 0b10000, 0b100, 0b11110,
    0b1101, 0b10010, 0b111, 0b101, 0b1111, 0b10110, 0b11011, 0b1010, 0b1000, 0b11,
    0b1100, 0b11000, 0b1110, 0b11001, 0b11101, 0b10011,
};

/* --- the keying, as on-intervals in seconds */
typedef struct { double t0, t1, f; double g; } on_t;
static on_t *ons; static int nons, cap;
static double cur_g = 1;                /* the gain of what is keyed now */
static void on(double t0, double t1, double f)
{
    if (nons == cap) { cap = cap ? 2 * cap : 1024; ons = realloc(ons, cap * sizeof *ons); }
    ons[nons++] = (on_t){t0, t1, f, cur_g};
}

static int after_char = 0;      /* the keyer's cw_after_char */
/* keys text in CW from t, unit u s, tone f; returns the end time */
static double cw(double t, const char *text, double u, double f)
{
    for (const char *p = text; *p; p++) {
        int c = toupper((unsigned char)*p);
        if (c < 0x20 || c > 'Z') c = ' ';
        uint8_t m = morse[c - 0x20];
        if (m == 0) { t += (after_char ? 4 : 7) * u; after_char = 0; continue; }
        for (; m != 1; m >>= 1) {
            int dash = m & 1;
            on(t, t + (dash ? 3 : 1) * u, f);
            t += (dash ? 4 : 2) * u;
        }
        t += 2 * u;             /* 3 units after the letter, its last unit included */
        after_char = 1;
    }
    return t;
}

/* uniform in [0, 1): splitmix64 (the same everywhere, Windows included) */
static unsigned long long rng_state = 1;
static double uni(void)
{
    unsigned long long z = (rng_state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    z ^= z >> 31;
    return (z >> 11) * (1.0 / 9007199254740992.0);
}

static double gauss(void)
{
    static int has; static double g2;
    if (has) { has = 0; return g2; }
    double u1, u2;
    do u1 = uni(); while (u1 <= 1e-300);
    u2 = uni();
    double r = sqrt(-2 * log(u1));
    g2 = r * sin(2 * M_PI * u2); has = 1;
    return r * cos(2 * M_PI * u2);
}

static void put16(FILE *f, int v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); }
static void put32(FILE *f, long v) { put16(f, v & 0xffff); put16(f, (v >> 16) & 0xffff); }

int main(int argc, char **argv)
{
    double snr = -10, wpm = 15, fcw = 800, ftw = 1500, tune1 = 32, tune2 = 16.63, cwatt = 0;
    double qper = 0, qdep = 0, drift = 0, ppm = 0, lead = 5;
    int loops = 4, twist = 0, fs = 8000;
    long seed = 1;
    const char *call = "F5ZZO", *loc = "JN03XX", *tmpl = "{CALL} {LOC}", *truth = NULL, *out = NULL;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) { out = a; continue; }
        if (a[1] == 'T') { twist = 1; continue; }
        if (i + 1 >= argc) { fprintf(stderr, "gen_cw: %s needs a value\n", a); return 2; }
        const char *v = argv[++i];
        switch (a[1]) {
        case 's': snr = atof(v); break;      case 'w': wpm = atof(v); break;
        case 'f': fcw = atof(v); break;      case 'F': ftw = atof(v); break;
        case 'c': call = v; break;           case 'l': loc = v; break;
        case 'm': tmpl = v; break;           case 'n': loops = atoi(v); break;
        case 't': sscanf(v, "%lf,%lf", &tune1, &tune2); break;
        case 'q': sscanf(v, "%lf,%lf", &qper, &qdep); break;
        case 'd': drift = atof(v); break;    case 'p': ppm = atof(v); break;
        case 'r': fs = atoi(v); break;       case 'S': seed = atol(v); break;
        case 'a': cwatt = atof(v); break;
        case '0': lead = atof(v); break;     case 'x': truth = v; break;
        default: fprintf(stderr, "gen_cw: unknown option %s\n", a); return 2;
        }
    }
    if (!out) { fprintf(stderr, "usage: gen_cw [options] out.wav (see the source)\n"); return 2; }
    rng_state = (unsigned long long)seed * 0x2545F4914F6CDD1DULL + 1;

    /* the keyer's clock: unit = integer ms, every duration * (1 + ppm) */
    double k = 1 + ppm * 1e-6;
    double cwg = pow(10, -cwatt / 20);       /* the CW's amplitude / the carriers' */
    double u = floor(1200.0 / wpm) / 1000.0 * k;
    FILE *tf = truth ? fopen(truth, "w") : NULL;
    double t = lead;
    unsigned char chips[TWL_MAX_CHIPS];
    int nch = twt_encode(TWL_PROTO_TWL, call, loc, chips, TWL_MAX_CHIPS);
    if (twist && nch <= 0) { fprintf(stderr, "gen_cw: cannot encode TWIST L %s %s\n", call, loc); return 1; }
    double tchip = 0.128 * k;
    for (int l = 0; l < loops; l++) {
        if (twist && l % 4 == 0) {
            for (int c = 0; c < nch; c++) if (chips[c]) on(t + c * tchip, t + (c + 1) * tchip, ftw);
            if (tf) fprintf(tf, "%.3f TWIST %s %s\n", t, call, loc);
            t += nch * tchip;
            t = cw(t, "  ", u, fcw);
            on(t, t + tune2 * k, fcw); t += tune2 * k;
        } else {
            /* the message, telemetry {V} changing each loop */
            char msg[128] = "", v[16];
            snprintf(v, sizeof v, "%.1fV", 12.4 - 0.7 * l);
            for (const char *p = tmpl; *p; ) {
                if (!strncmp(p, "{CALL}", 6)) { strcat(msg, call); p += 6; }
                else if (!strncmp(p, "{LOC}", 5)) { strcat(msg, loc); p += 5; }
                else if (!strncmp(p, "{V}", 3)) { strcat(msg, v); p += 3; }
                else { size_t n = strlen(msg); msg[n] = *p++; msg[n + 1] = 0; }
            }
            if (tf) fprintf(tf, "%.3f CW %s\n", t, msg);
            char sent[140]; snprintf(sent, sizeof sent, "%s  ", msg);
            cur_g = cwg;
            t = cw(t, sent, u, fcw);
            t = cw(t, sent, u, fcw);
            cur_g = 1;
            if (tf) fprintf(tf, "%.3f TUNE %.3f\n", t, tune1 * k);
            on(t, t + tune1 * k, fcw); t += tune1 * k;
        }
        t = cw(t, "  ", u, fcw);
    }
    t += 3;
    if (tf) fclose(tf);

    /* the signal: a continuous tone (phase kept) gated by the keying with
     * 5 ms raised-cosine edges, fading, drift; then the noise */
    long n = (long)(t * fs);
    double *x = calloc(n, sizeof *x);
    double sigma = 0.05;                                 /* noise std */
    double amp = sqrt(2 * sigma * sigma * 2500.0 / (fs / 2.0) * pow(10, snr / 10));
    double tr = 0.005;
    for (int i = 0; i < nons; i++) {
        long a = (long)(ons[i].t0 * fs), b = (long)(ons[i].t1 * fs);
        for (long j = a; j < b && j < n; j++) {
            double tt = (double)j / fs, g = 1;
            double e0 = tt - ons[i].t0, e1 = ons[i].t1 - tt;
            if (e0 < tr) g *= 0.5 - 0.5 * cos(M_PI * e0 / tr);
            if (e1 < tr) g *= 0.5 - 0.5 * cos(M_PI * e1 / tr);
            if (qper > 0) g *= 1 - qdep * (0.5 - 0.5 * cos(2 * M_PI * tt / qper));
            /* phase of a tone at f + drift*t/60 */
            double ph = 2 * M_PI * (ons[i].f * tt + drift / 120.0 * tt * tt);
            x[j] += amp * ons[i].g * g * cos(ph);
        }
    }
    for (long j = 0; j < n; j++) x[j] += sigma * gauss();

    FILE *f = fopen(out, "wb");
    if (!f) { perror(out); return 1; }
    fwrite("RIFF", 1, 4, f); put32(f, 36 + 2 * n); fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16); put16(f, 1); put16(f, 1); put32(f, fs); put32(f, 2L * fs); put16(f, 2); put16(f, 16);
    fwrite("data", 1, 4, f); put32(f, 2 * n);
    for (long j = 0; j < n; j++) {
        double v = x[j] * 32767 * 0.5;
        put16(f, (int)lrint(v > 32767 ? 32767 : v < -32768 ? -32768 : v));
    }
    fclose(f);
    fprintf(stderr, "gen_cw: %s, %.1f s, %d loops, unit %.0f ms, SNR %.1f dB\n", out, t, loops, u * 1000, snr);
    free(x); free(ons);
    return 0;
}
